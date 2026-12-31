#include <GLFW/glfw3.h>
#define GLFW_EXPOSE_NATIVE_X11
#include <GLFW/glfw3native.h>
#include <X11/Xatom.h>
#include <X11/Xlib.h>
#include "wayland_output_monitor.h"

#include <chrono>
#include <cstring>
#include <functional>
#include <iostream>
#include <thread>

namespace {
    int unexpectedError = GLFW_NO_ERROR;
    bool userInputObserved = false;

    void inputKeyCallback(GLFWwindow*, int, int, int action, int) {
        if (action == GLFW_PRESS) {
            userInputObserved = true;
        }
    }

    void inputMouseButtonCallback(GLFWwindow*, int, int action, int) {
        if (action == GLFW_PRESS) {
            userInputObserved = true;
        }
    }

    void errorCallback(int code, const char* description) {
        unexpectedError = code;
        std::cerr << "GLFW error " << code << ": "
                  << (description ? description : "(no description)") << '\n';
    }

    bool waitUntil(const std::function<bool()>& predicate, int timeoutMs = 2500) {
        const auto deadline = std::chrono::steady_clock::now() +
            std::chrono::milliseconds(timeoutMs);
        while (std::chrono::steady_clock::now() < deadline) {
            glfwPollEvents();
            if (predicate()) {
                return true;
            }
            std::this_thread::sleep_for(std::chrono::milliseconds(10));
        }
        glfwPollEvents();
        return predicate();
    }

    bool x11WindowHasFrameExtents(Display* display, Window window) {
        const Atom property = XInternAtom(display, "_NET_FRAME_EXTENTS", False);
        Atom actualType = None;
        int actualFormat = 0;
        unsigned long itemCount = 0;
        unsigned long bytesAfter = 0;
        unsigned char* data = nullptr;
        const int status = XGetWindowProperty(display, window, property, 0, 4, False,
            XA_CARDINAL, &actualType, &actualFormat, &itemCount, &bytesAfter, &data);
        bool decorated = false;
        if (status == Success && actualType == XA_CARDINAL && actualFormat == 32 &&
            itemCount == 4 && data) {
            const auto* extents = reinterpret_cast<const unsigned long*>(data);
            decorated = extents[0] + extents[1] + extents[2] + extents[3] > 0;
        }
        if (data) {
            XFree(data);
        }
        return decorated;
    }

    bool x11WindowHasAtom(Display* display, Window window, const char* propertyName, const char* atomName) {
        const Atom property = XInternAtom(display, propertyName, False);
        const Atom expected = XInternAtom(display, atomName, False);
        Atom actualType = None;
        int actualFormat = 0;
        unsigned long itemCount = 0;
        unsigned long bytesAfter = 0;
        unsigned char* data = nullptr;
        const int status = XGetWindowProperty(display, window, property, 0, 128, False,
            XA_ATOM, &actualType, &actualFormat, &itemCount, &bytesAfter, &data);
        bool found = false;
        if (status == Success && actualType == XA_ATOM && actualFormat == 32 && data) {
            const auto* atoms = reinterpret_cast<const Atom*>(data);
            for (unsigned long i = 0; i < itemCount; ++i) {
                if (atoms[i] == expected) {
                    found = true;
                    break;
                }
            }
        }
        if (data) {
            XFree(data);
        }
        return found;
    }

    bool expect(bool condition, const char* message) {
        if (!condition) {
            std::cerr << "ERROR: " << message << '\n';
            return false;
        }
        std::cout << "OK: " << message << '\n';
        return true;
    }
} // namespace

int main(int argc, char** argv) {
    if (argc < 2 || argc > 3) {
        std::cerr << "Usage: window_system_integration x11|wayland [interactive]\n";
        return 2;
    }

    const bool expectWayland = std::strcmp(argv[1], "wayland") == 0;
    const bool expectUnmappedX11 = std::strcmp(argv[1], "x11-unmapped") == 0;
    const bool interactiveWayland = argc == 3 && std::strcmp(argv[2], "interactive") == 0;
    if ((!expectWayland && !expectUnmappedX11 && std::strcmp(argv[1], "x11") != 0) ||
        (argc == 3 && !interactiveWayland)) {
        std::cerr << "ERROR: expected x11, x11-unmapped, wayland, or wayland interactive\n";
        return 2;
    }

    glfwSetErrorCallback(errorCallback);
    if (!glfwInit()) {
        std::cerr << "ERROR: glfwInit failed\n";
        return 1;
    }

    if (expectUnmappedX11) {
#if GLFW_VERSION_MAJOR > 3 || (GLFW_VERSION_MAJOR == 3 && GLFW_VERSION_MINOR >= 4)
        if (glfwGetPlatform() != GLFW_PLATFORM_X11) {
            std::cerr << "ERROR: the unmapped-window regression test did not select X11\n";
            glfwTerminate();
            return 1;
        }
#endif
        glfwWindowHint(GLFW_CLIENT_API, GLFW_NO_API);
        glfwWindowHint(GLFW_VISIBLE, GLFW_TRUE);
        glfwWindowHint(GLFW_DECORATED, GLFW_FALSE);
        const auto started = std::chrono::steady_clock::now();
        GLFWwindow* window = glfwCreateWindow(
            640, 480, "SDRPP-FULL unmapped X11 regression", nullptr, nullptr);
        const auto elapsed = std::chrono::duration_cast<std::chrono::milliseconds>(
            std::chrono::steady_clock::now() - started).count();
        if (!window) {
            std::cerr << "ERROR: GLFW could not create the X11 window under the non-mapping WM\n";
            glfwTerminate();
            return 1;
        }
        glfwDestroyWindow(window);
        glfwTerminate();
        if (elapsed > 1500) {
            std::cerr << "ERROR: glfwCreateWindow exceeded the 1500 ms bound ("
                      << elapsed << " ms) when the WM withheld MapRequest handling\n";
            return 1;
        }
        std::cout << "OK: GLFW X11 window creation returned in " << elapsed
                  << " ms when the WM withheld MapRequest handling\n";
        return 0;
    }

    bool ok = true;
#if GLFW_VERSION_MAJOR > 3 || (GLFW_VERSION_MAJOR == 3 && GLFW_VERSION_MINOR >= 4)
    const int platform = glfwGetPlatform();
    ok &= expect(platform == (expectWayland ? GLFW_PLATFORM_WAYLAND : GLFW_PLATFORM_X11), "GLFW selected the requested native display backend");
#else
    ok &= expect(false, "GLFW 3.4+ platform identification is available");
#endif

    int monitorCount = 0;
    GLFWmonitor** monitors = glfwGetMonitors(&monitorCount);
    ok &= expect(monitors != nullptr && monitorCount > 0, "at least one display output is enumerated");
    if (!monitors || monitorCount <= 0) {
        glfwTerminate();
        return 1;
    }

    for (int i = 0; i < monitorCount; ++i) {
        float scaleX = 1.0f, scaleY = 1.0f;
        glfwGetMonitorContentScale(monitors[i], &scaleX, &scaleY);
        const GLFWvidmode* mode = glfwGetVideoMode(monitors[i]);
        std::cout << "DISPLAY: index=" << i << " name=" << glfwGetMonitorName(monitors[i])
                  << " scale=" << scaleX << "x" << scaleY;
        if (mode) {
            std::cout << " mode=" << mode->width << "x" << mode->height;
        }
        std::cout << '\n';
    }

    std::cout << "STEP: applying X11/Wayland window hints" << std::endl;
    // X11 asks the WM for estimated frame extents while the window is still
    // unmapped, as required by EWMH. Wayland windows are created visible.
    glfwWindowHint(GLFW_VISIBLE, expectWayland ? GLFW_TRUE : GLFW_FALSE);
    glfwWindowHint(GLFW_RESIZABLE, GLFW_TRUE);
    glfwWindowHint(GLFW_DECORATED, GLFW_TRUE);
    std::cout << "STEP: entering glfwCreateWindow (800x600)" << std::endl;
    GLFWwindow* window = glfwCreateWindow(800, 600, "SDRPP-FULL window-system test", nullptr, nullptr);
    std::cout << "STEP: glfwCreateWindow returned " << (window ? "a valid window" : "nullptr") << std::endl;
    if (!window) {
        std::cerr << "ERROR: GLFW window creation failed\n";
        glfwTerminate();
        return 1;
    }
    std::cout << "STEP: entering glfwMakeContextCurrent" << std::endl;
    glfwMakeContextCurrent(window);
    std::cout << "STEP: glfwMakeContextCurrent returned" << std::endl;
    glfwSwapInterval(0);
    std::cout << "STEP: glfwSwapInterval returned" << std::endl;
    glfwPollEvents();
    std::cout << "STEP: initial glfwPollEvents returned" << std::endl;

    float windowScaleX = 1.0f, windowScaleY = 1.0f;
    glfwGetWindowContentScale(window, &windowScaleX, &windowScaleY);
    std::cout << "WINDOW_SCALE: x=" << windowScaleX << " y=" << windowScaleY << '\n';

    Display* x11Display = nullptr;
    Window x11Window = 0;
    if (!expectWayland) {
        // Use a separate X11 connection for protocol assertions. glfwPollEvents()
        // consumes events from GLFW's own connection, so sharing it would steal
        // PropertyNotify events before the EWMH checks can observe them.
        x11Display = XOpenDisplay(nullptr);
        x11Window = glfwGetX11Window(window);
        ok &= expect(x11Display != nullptr && x11Window != 0,
            "independent X11 display and native window handle are available");

        if (x11Display && x11Window) {
            Atom* protocols = nullptr;
            int protocolCount = 0;
            bool hasDeleteWindowProtocol = false;
            if (x11Display && x11Window &&
                XGetWMProtocols(x11Display, x11Window, &protocols, &protocolCount)) {
                const Atom deleteWindow = XInternAtom(x11Display, "WM_DELETE_WINDOW", False);
                for (int i = 0; i < protocolCount; ++i) {
                    hasDeleteWindowProtocol = hasDeleteWindowProtocol || protocols[i] == deleteWindow;
                }
            }
            if (protocols) {
                XFree(protocols);
            }
            ok &= expect(hasDeleteWindowProtocol, "X11 window registers ICCCM WM_DELETE_WINDOW");

            // EWMH requires clients to request estimated frame extents while the
            // window is unmapped. Mirror Openbox's own extentsrequest test: declare
            // the normal window type first and subscribe to its property updates.
            const Atom windowType = XInternAtom(x11Display, "_NET_WM_WINDOW_TYPE", False);
            const Atom normalWindowType = XInternAtom(x11Display, "_NET_WM_WINDOW_TYPE_NORMAL", False);
            const Atom frameExtents = XInternAtom(x11Display, "_NET_FRAME_EXTENTS", False);
            const Atom requestFrameExtents = XInternAtom(
                x11Display, "_NET_REQUEST_FRAME_EXTENTS", False);
            XSelectInput(x11Display, x11Window, PropertyChangeMask);
            XChangeProperty(x11Display, x11Window, windowType, XA_ATOM, 32,
                PropModeReplace, reinterpret_cast<const unsigned char*>(&normalWindowType), 1);
            XSync(x11Display, False);

            // Discard the PropertyNotify generated by setting _NET_WM_WINDOW_TYPE;
            // the next matching notification must be Openbox's EWMH response.
            XEvent propertyEvent{};
            while (XCheckTypedWindowEvent(x11Display, x11Window, PropertyNotify, &propertyEvent)) {}

            XEvent requestEvent{};
            requestEvent.xclient.type = ClientMessage;
            requestEvent.xclient.window = x11Window;
            requestEvent.xclient.message_type = requestFrameExtents;
            requestEvent.xclient.format = 32;
            requestEvent.xclient.data.l[0] = 0;
            requestEvent.xclient.data.l[1] = 0;
            requestEvent.xclient.data.l[2] = 0;
            requestEvent.xclient.data.l[3] = 0;
            requestEvent.xclient.data.l[4] = 0;
            const bool requestSent = XSendEvent(
                x11Display, DefaultRootWindow(x11Display), False,
                SubstructureNotifyMask | SubstructureRedirectMask, &requestEvent) != 0;
            XFlush(x11Display);
            ok &= expect(requestSent, "X11 frame-extents request was sent to the root window");
            const auto hasOpenboxFrame = [&]() {
                while (XCheckTypedWindowEvent(
                    x11Display, x11Window, PropertyNotify, &propertyEvent)) {
                    if (propertyEvent.xproperty.atom == frameExtents &&
                        x11WindowHasFrameExtents(x11Display, x11Window)) {
                        return true;
                    }
                }
                return false;
            };
            ok &= expect(waitUntil(hasOpenboxFrame),
                "Openbox publishes estimated EWMH frame extents for an unmapped normal window");

            glfwShowWindow(window);
            const auto isMapped = [&]() {
                XWindowAttributes attributes{};
                return XGetWindowAttributes(x11Display, x11Window, &attributes) != 0 &&
                    attributes.map_state == IsViewable;
            };
            ok &= expect(waitUntil(isMapped), "Openbox maps the decorated X11 window after the frame-extents request");
        }
    }

    if (expectWayland) {
        GLFWmonitor* surfaceMonitor = nullptr;
        const bool surfaceEnteredOutput = waitUntil([&]() {
            surfaceMonitor = glfwGetWaylandWindowOutputMonitor(window);
            return surfaceMonitor != nullptr;
        });
        ok &= expect(surfaceEnteredOutput, "Wayland surface reports the output it entered");

        bool surfaceMonitorIsConnected = false;
        for (int i = 0; i < monitorCount; ++i) {
            surfaceMonitorIsConnected = surfaceMonitorIsConnected || monitors[i] == surfaceMonitor;
        }
        ok &= expect(surfaceMonitorIsConnected, "Wayland surface output resolves to a connected GLFW monitor");
    }

    ok &= expect(glfwGetWindowAttrib(window, GLFW_DECORATED) == GLFW_TRUE, "decorated window hint is retained");
    ok &= expect(glfwGetWindowAttrib(window, GLFW_RESIZABLE) == GLFW_TRUE, "resizable window hint is retained");

    glfwSetWindowSize(window, 720, 480);
    const auto hasRequestedSize = [&]() {
        int width = 0, height = 0;
        glfwGetWindowSize(window, &width, &height);
        return width == 720 && height == 480;
    };
    ok &= expect(waitUntil(hasRequestedSize), "window resize request is applied");

    if (!expectWayland) {
        constexpr const char* clipboardText = "SDRPP-FULL native clipboard integration";
        glfwSetClipboardString(window, clipboardText);
        const auto hasClipboardText = [&]() {
            const char* value = glfwGetClipboardString(window);
            return value && std::strcmp(value, clipboardText) == 0;
        };
        ok &= expect(waitUntil(hasClipboardText), "X11 clipboard text can be written and read through GLFW");
    }
    else if (interactiveWayland) {
        std::cout << "INPUT: click this window or press a key within 20 seconds to test Wayland clipboard\n";
        glfwSetKeyCallback(window, inputKeyCallback);
        glfwSetMouseButtonCallback(window, inputMouseButtonCallback);
        if (waitUntil([]() { return userInputObserved; }, 20000)) {
            constexpr const char* clipboardText = "SDRPP-FULL native Wayland clipboard integration";
            glfwSetClipboardString(window, clipboardText);
            const auto hasClipboardText = [&]() {
                const char* value = glfwGetClipboardString(window);
                return value && std::strcmp(value, clipboardText) == 0;
            };
            ok &= expect(waitUntil(hasClipboardText), "Wayland clipboard text can be written and read after real input");
        }
        else {
            std::cout << "SKIP: no real key or mouse input was received for Wayland clipboard verification\n";
        }
    }
    else {
        std::cout << "SKIP: headless Wayland compositor has no physical input serial for clipboard ownership\n";
    }

    glfwMaximizeWindow(window);
    const auto isMaximized = [&]() { return glfwGetWindowAttrib(window, GLFW_MAXIMIZED) == GLFW_TRUE; };
    ok &= expect(waitUntil(isMaximized), "window manager/compositor applies maximize state");
    if (!expectWayland && x11Display && x11Window) {
        const auto hasEwmhMaximize = [&]() {
            return x11WindowHasAtom(x11Display, x11Window, "_NET_WM_STATE", "_NET_WM_STATE_MAXIMIZED_VERT") &&
                x11WindowHasAtom(x11Display, x11Window, "_NET_WM_STATE", "_NET_WM_STATE_MAXIMIZED_HORZ");
        };
        ok &= expect(waitUntil(hasEwmhMaximize), "Openbox applies both EWMH maximize state atoms");
    }

    glfwRestoreWindow(window);
    const auto isRestored = [&]() { return glfwGetWindowAttrib(window, GLFW_MAXIMIZED) == GLFW_FALSE; };
    ok &= expect(waitUntil(isRestored), "window manager/compositor restores windowed state");
    if (!expectWayland && x11Display && x11Window) {
        const auto hasNoEwmhMaximize = [&]() {
            return !x11WindowHasAtom(x11Display, x11Window, "_NET_WM_STATE", "_NET_WM_STATE_MAXIMIZED_VERT") &&
                !x11WindowHasAtom(x11Display, x11Window, "_NET_WM_STATE", "_NET_WM_STATE_MAXIMIZED_HORZ");
        };
        ok &= expect(waitUntil(hasNoEwmhMaximize), "Openbox clears both EWMH maximize state atoms after restore");
    }

    for (int i = 0; i < monitorCount; ++i) {
        const GLFWvidmode* mode = glfwGetVideoMode(monitors[i]);
        if (!mode || mode->width <= 0 || mode->height <= 0) {
            ok &= expect(false, "every enumerated monitor exposes a valid video mode");
            continue;
        }

        glfwSetWindowMonitor(window, monitors[i], 0, 0, mode->width, mode->height, GLFW_DONT_CARE);
        const auto isFullscreen = [&]() {
            return glfwGetWindowMonitor(window) == monitors[i] &&
                (expectWayland || (x11Display && x11Window && x11WindowHasAtom(x11Display, x11Window, "_NET_WM_STATE", "_NET_WM_STATE_FULLSCREEN")));
        };
        const bool entered = waitUntil(isFullscreen);
        ok &= expect(entered, "fullscreen transition targets an enumerated monitor and publishes EWMH state");

        glfwSetWindowMonitor(window, nullptr, 80, 80, 720, 480, GLFW_DONT_CARE);
        const auto isWindowed = [&]() {
            return glfwGetWindowMonitor(window) == nullptr &&
                (expectWayland || (x11Display && x11Window && !x11WindowHasAtom(x11Display, x11Window, "_NET_WM_STATE", "_NET_WM_STATE_FULLSCREEN")));
        };
        const bool restored = waitUntil(isWindowed);
        ok &= expect(restored, "fullscreen exit returns to windowed mode");
    }

    ok &= expect(unexpectedError == GLFW_NO_ERROR, "window, clipboard, maximize and fullscreen operations produced no GLFW errors");

    glfwDestroyWindow(window);
    if (x11Display) {
        XCloseDisplay(x11Display);
    }
    glfwTerminate();
    return ok ? 0 : 1;
}

#include <GLFW/glfw3.h>
#include "wayland_output_monitor.h"

#include <chrono>
#include <cstring>
#include <functional>
#include <iostream>
#include <thread>

namespace {
    int unexpectedError = GLFW_NO_ERROR;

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
    if (argc != 2) {
        std::cerr << "Usage: window_system_integration x11|wayland\n";
        return 2;
    }

    const bool expectWayland = std::strcmp(argv[1], "wayland") == 0;
    if (!expectWayland && std::strcmp(argv[1], "x11") != 0) {
        std::cerr << "ERROR: expected backend must be x11 or wayland\n";
        return 2;
    }

    glfwSetErrorCallback(errorCallback);
    if (!glfwInit()) {
        std::cerr << "ERROR: glfwInit failed\n";
        return 1;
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

    glfwWindowHint(GLFW_VISIBLE, GLFW_TRUE);
    glfwWindowHint(GLFW_RESIZABLE, GLFW_TRUE);
    glfwWindowHint(GLFW_DECORATED, GLFW_TRUE);
    GLFWwindow* window = glfwCreateWindow(800, 600, "SDRPP-FULL window-system test", nullptr, nullptr);
    if (!window) {
        std::cerr << "ERROR: GLFW window creation failed\n";
        glfwTerminate();
        return 1;
    }
    glfwMakeContextCurrent(window);
    glfwSwapInterval(0);
    glfwPollEvents();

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
        // X11 selection ownership is synchronous enough for this headless
        // test. Wayland clipboard ownership requires a compositor-issued
        // input serial; Weston headless has no physical input device, so
        // clipboard is validated only in interactive Wayland desktop runs.
        constexpr const char* clipboardText = "SDRPP-FULL native clipboard integration";
        glfwSetClipboardString(window, clipboardText);
        const auto hasClipboardText = [&]() {
            const char* value = glfwGetClipboardString(window);
            return value && std::strcmp(value, clipboardText) == 0;
        };
        ok &= expect(waitUntil(hasClipboardText), "X11 clipboard text can be written and read through GLFW");
    }
    else {
        std::cout << "SKIP: Wayland clipboard requires a live input serial; headless compositor has no physical input\n";
    }

    glfwMaximizeWindow(window);
    const auto isMaximized = [&]() { return glfwGetWindowAttrib(window, GLFW_MAXIMIZED) == GLFW_TRUE; };
    ok &= expect(waitUntil(isMaximized), "window manager/compositor applies maximize state");

    glfwRestoreWindow(window);
    const auto isRestored = [&]() { return glfwGetWindowAttrib(window, GLFW_MAXIMIZED) == GLFW_FALSE; };
    ok &= expect(waitUntil(isRestored), "window manager/compositor restores windowed state");

    for (int i = 0; i < monitorCount; ++i) {
        const GLFWvidmode* mode = glfwGetVideoMode(monitors[i]);
        if (!mode || mode->width <= 0 || mode->height <= 0) {
            ok &= expect(false, "every enumerated monitor exposes a valid video mode");
            continue;
        }

        glfwSetWindowMonitor(window, monitors[i], 0, 0, mode->width, mode->height, GLFW_DONT_CARE);
        const auto isFullscreen = [&]() { return glfwGetWindowMonitor(window) == monitors[i]; };
        const bool entered = waitUntil(isFullscreen);
        ok &= expect(entered, "fullscreen transition targets an enumerated monitor");

        glfwSetWindowMonitor(window, nullptr, 80, 80, 720, 480, GLFW_DONT_CARE);
        const auto isWindowed = [&]() { return glfwGetWindowMonitor(window) == nullptr; };
        const bool restored = waitUntil(isWindowed);
        ok &= expect(restored, "fullscreen exit returns to windowed mode");
    }

    ok &= expect(unexpectedError == GLFW_NO_ERROR, "window, clipboard, maximize and fullscreen operations produced no GLFW errors");

    glfwDestroyWindow(window);
    glfwTerminate();
    return ok ? 0 : 1;
}

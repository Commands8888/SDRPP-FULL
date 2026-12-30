#include <backend.h>
#include <backend_common.h>
#include "imgui.h"
#include "imgui_impl_glfw.h"
#include "imgui_impl_opengl3.h"
#include <GLFW/glfw3.h>
#include "monitor_selection.h"
#if defined(__linux__)
#include "wayland_output_monitor.h"
#endif
#include <utils/flog.h>
#include <utils/opengl_include_code.h>
#include <version.h>
#include <core.h>
#include <filesystem>
#include <vector>
#include <cstdlib>
#include <cmath>
#include <stb_image.h>
#include <stb_image_resize.h>

// Compatibility definitions for window identity hints introduced in GLFW
// 3.4. Linux release packages bundle GLFW 3.5.1; the runtime version check
// below also keeps older downstream system-GLFW builds safe.
#ifndef GLFW_WAYLAND_APP_ID
#define GLFW_WAYLAND_APP_ID 0x00026001
#endif
#ifndef GLFW_X11_CLASS_NAME
#define GLFW_X11_CLASS_NAME 0x00024001
#endif
#ifndef GLFW_X11_INSTANCE_NAME
#define GLFW_X11_INSTANCE_NAME 0x00024002
#endif

// Must match the .desktop file basename and its StartupWMClass key so that
// desktop shells (GNOME, KDE) can map the window to its launcher icon.
#define SDRPP_APP_ID "sdrpp-full"

namespace backend {
    // Set Wayland app_id and X11 WM_CLASS for the next created window.
    static void setWindowIdentityHints() {
#ifndef __APPLE__
        int major = 0, minor = 0, rev = 0;
        glfwGetVersion(&major, &minor, &rev);
        // X11 class hints exist since GLFW 3.3
        if (major > 3 || (major == 3 && minor >= 3)) {
            glfwWindowHintString(GLFW_X11_CLASS_NAME, SDRPP_APP_ID);
            glfwWindowHintString(GLFW_X11_INSTANCE_NAME, SDRPP_APP_ID);
        }
        // Wayland app_id hint exists since GLFW 3.4; older libs would raise
        // GLFW_INVALID_ENUM, so only set it when the runtime library supports it
        if (major > 3 || (major == 3 && minor >= 4)) {
            glfwWindowHintString(GLFW_WAYLAND_APP_ID, SDRPP_APP_ID);
        }
#endif
    }

    const char* OPENGL_VERSIONS_GLSL[] = {
        "#version 120",
        "#version 300 es",
        "#version 120"
    };

    const int OPENGL_VERSIONS_MAJOR[] = {
        3,
        3,
        2
    };

    const int OPENGL_VERSIONS_MINOR[] = {
        0,
        1,
        1
    };

    const bool OPENGL_VERSIONS_IS_ES[] = {
        false,
        true,
        false
    };

    #define OPENGL_VERSION_COUNT (sizeof(OPENGL_VERSIONS_GLSL) / sizeof(char*))

    bool maximized = false;
    bool fullScreen = false;
    int winHeight;
    int winWidth;
    bool _maximized = maximized;
    int fsWidth, fsHeight, fsPosX, fsPosY;
    int _winWidth, _winHeight;
    GLFWwindow* window;
    common::ScaleState scaleState;

    static void glfw_error_callback(int error, const char* description) {
        flog::error("Glfw Error {0}: {1}", error, description);
    }

    static const char* glfwPlatformName(int platform) {
#if GLFW_VERSION_MAJOR > 3 || (GLFW_VERSION_MAJOR == 3 && GLFW_VERSION_MINOR >= 4)
        switch (platform) {
            case GLFW_PLATFORM_WIN32:   return "Win32";
            case GLFW_PLATFORM_COCOA:   return "Cocoa";
            case GLFW_PLATFORM_WAYLAND: return "Wayland";
            case GLFW_PLATFORM_X11:     return "X11";
            case GLFW_PLATFORM_NULL:    return "Null";
            default:                    return "unknown";
        }
#else
        (void)platform;
        return "unknown (GLFW before 3.4)";
#endif
    }

    static bool isWaylandPlatform() {
#if GLFW_VERSION_MAJOR > 3 || (GLFW_VERSION_MAJOR == 3 && GLFW_VERSION_MINOR >= 4)
        return glfwGetPlatform() == GLFW_PLATFORM_WAYLAND;
#else
        return false;
#endif
    }

    static void logGLFWPlatformInfo() {
        flog::info("GLFW version: {0}", glfwGetVersionString());
#if defined(__linux__) && (GLFW_VERSION_MAJOR > 3 || (GLFW_VERSION_MAJOR == 3 && GLFW_VERSION_MINOR >= 4))
        flog::info("GLFW compiled backends: Wayland={0}, X11={1}",
            glfwPlatformSupported(GLFW_PLATFORM_WAYLAND) ? "yes" : "no",
            glfwPlatformSupported(GLFW_PLATFORM_X11) ? "yes" : "no");
#endif
#if GLFW_VERSION_MAJOR > 3 || (GLFW_VERSION_MAJOR == 3 && GLFW_VERSION_MINOR >= 4)
        flog::info("GLFW platform selected: {0}", glfwPlatformName(glfwGetPlatform()));
#else
        flog::info("GLFW platform selected: {0}", glfwPlatformName(0));
#endif
    }

    // Wayland deliberately does not expose global window coordinates. Keep
    // the saved size for fullscreen restoration, but only query the position
    // on platforms where GLFW can provide it.
    static void saveWindowedGeometry() {
        glfwGetWindowSize(window, &fsWidth, &fsHeight);
        fsPosX = 0;
        fsPosY = 0;
        if (!isWaylandPlatform()) {
            glfwGetWindowPos(window, &fsPosX, &fsPosY);
        }
    }

    // Resolve the monitor at the moment fullscreen is requested. X11 exposes
    // global window coordinates, so choose the display with the greatest
    // overlap (and the nearest display when the window is temporarily off-screen).
    // Wayland intentionally has no global window coordinates; use the output
    // scale reported for this surface to find the matching monitor, falling
    // back to the primary monitor when multiple outputs are indistinguishable.
    static GLFWmonitor* selectFullscreenMonitor() {
        int monitorCount = 0;
        GLFWmonitor** monitors = glfwGetMonitors(&monitorCount);
        if (!monitors || monitorCount <= 0) {
            flog::error("Fullscreen: no connected monitor is available");
            return nullptr;
        }

        int primaryIndex = 0;
        GLFWmonitor* primary = glfwGetPrimaryMonitor();
        for (int i = 0; i < monitorCount; ++i) {
            if (monitors[i] == primary) {
                primaryIndex = i;
                break;
            }
        }

        // An explicit zero-based override is useful on Wayland installations
        // where multiple monitors report the same scale and the protocol does
        // not expose global window positions.
        if (const char* overrideValue = std::getenv("SDRPP_FULLSCREEN_MONITOR")) {
            char* end = nullptr;
            const long requestedIndex = std::strtol(overrideValue, &end, 10);
            if (end != overrideValue && *end == '\0' &&
                requestedIndex >= 0 && requestedIndex < monitorCount) {
                const int index = static_cast<int>(requestedIndex);
                flog::info("Fullscreen target monitor overridden: {0} ({1})",
                    glfwGetMonitorName(monitors[index]), index);
                return monitors[index];
            }
            flog::warn("Ignoring invalid SDRPP_FULLSCREEN_MONITOR value '{0}'", overrideValue);
        }

        int selectedIndex = primaryIndex;
        if (isWaylandPlatform()) {
            bool selectedBySurfaceOutput = false;
#if defined(__linux__)
            GLFWmonitor* surfaceOutput = glfwGetWaylandWindowOutputMonitor(window);
            if (surfaceOutput) {
                for (int i = 0; i < monitorCount; ++i) {
                    if (monitors[i] == surfaceOutput) {
                        selectedIndex = i;
                        selectedBySurfaceOutput = true;
                        break;
                    }
                }
            }
#endif
            if (!selectedBySurfaceOutput) {
                float windowScaleX = 1.0f, windowScaleY = 1.0f;
                glfwGetWindowContentScale(window, &windowScaleX, &windowScaleY);
                std::vector<monitor_selection::Scale> monitorScales;
                monitorScales.reserve(static_cast<std::size_t>(monitorCount));
                for (int i = 0; i < monitorCount; ++i) {
                    float scaleX = 1.0f, scaleY = 1.0f;
                    glfwGetMonitorContentScale(monitors[i], &scaleX, &scaleY);
                    monitorScales.push_back({scaleX, scaleY});
                }
                selectedIndex = monitor_selection::selectByScale(
                    windowScaleX, windowScaleY, monitorScales, primaryIndex);
            }
        }
        else {
            int windowX = 0, windowY = 0, windowWidth = 0, windowHeight = 0;
            glfwGetWindowPos(window, &windowX, &windowY);
            glfwGetWindowSize(window, &windowWidth, &windowHeight);
            std::vector<monitor_selection::Rect> monitorRects;
            monitorRects.reserve(static_cast<std::size_t>(monitorCount));
            for (int i = 0; i < monitorCount; ++i) {
                int monitorX = 0, monitorY = 0;
                glfwGetMonitorPos(monitors[i], &monitorX, &monitorY);
                const GLFWvidmode* mode = glfwGetVideoMode(monitors[i]);
                monitorRects.push_back({
                    monitorX, monitorY,
                    mode ? mode->width : 0,
                    mode ? mode->height : 0
                });
            }
            selectedIndex = monitor_selection::selectByOverlap(
                {windowX, windowY, windowWidth, windowHeight}, monitorRects, primaryIndex);
        }

        if (selectedIndex < 0 || selectedIndex >= monitorCount) {
            selectedIndex = primaryIndex;
        }
        flog::info("Fullscreen target monitor: {0} ({1})",
            glfwGetMonitorName(monitors[selectedIndex]), selectedIndex);
        return monitors[selectedIndex];
    }

    static bool enterFullscreenOnWindowMonitor() {
        GLFWmonitor* targetMonitor = selectFullscreenMonitor();
        if (!targetMonitor) {
            return false;
        }
        const GLFWvidmode* mode = glfwGetVideoMode(targetMonitor);
        if (!mode) {
            flog::error("Fullscreen: selected monitor has no current video mode");
            return false;
        }
        glfwSetWindowMonitor(window, targetMonitor, 0, 0,
            mode->width, mode->height, GLFW_DONT_CARE);
        if (glfwGetWindowMonitor(window) != targetMonitor) {
            flog::error("Fullscreen request was not accepted for monitor '{0}'",
                glfwGetMonitorName(targetMonitor));
            return false;
        }
        return true;
    }

    static bool supportsProgrammaticCursorWarp() {
#if GLFW_VERSION_MAJOR > 3 || (GLFW_VERSION_MAJOR == 3 && GLFW_VERSION_MINOR >= 4)
        const int platform = glfwGetPlatform();
        return platform != GLFW_PLATFORM_WAYLAND && platform != GLFW_PLATFORM_NULL;
#else
        return true;
#endif
    }

    static void maximized_callback(GLFWwindow* window, int n) {
        if (n == GLFW_TRUE) {
            maximized = true;
        }
        else {
            maximized = false;
        }
    }

    static void logWindowFramebufferScaleIfChanged() {
        static float lastScaleX = -1.0f;
        static float lastScaleY = -1.0f;
        int logicalWidth = 0, logicalHeight = 0, framebufferWidth = 0, framebufferHeight = 0;
        glfwGetWindowSize(window, &logicalWidth, &logicalHeight);
        glfwGetFramebufferSize(window, &framebufferWidth, &framebufferHeight);
        if (logicalWidth <= 0 || logicalHeight <= 0) { return; }

        float scaleX = (float)framebufferWidth / (float)logicalWidth;
        float scaleY = (float)framebufferHeight / (float)logicalHeight;
        if (std::fabs(scaleX - lastScaleX) > 0.01f || std::fabs(scaleY - lastScaleY) > 0.01f) {
            flog::info("GLFW framebuffer scale: x={0:.2f}, y={1:.2f}", scaleX, scaleY);
            lastScaleX = scaleX;
            lastScaleY = scaleY;
        }
    }

    static void onWindowContentScaleChanged(GLFWwindow* w, float xscale, float yscale) {
        if (!std::isfinite(xscale) || xscale <= 0.0f) { return; }
        if (std::isfinite(yscale) && yscale > 0.0f && std::fabs(xscale - yscale) > 0.01f) {
            flog::warn("GLFW reported non-uniform content scale (x={0:.2f}, y={1:.2f}); using the horizontal scale for the uniform UI",
                xscale, yscale);
        }
        common::queueContentScale(scaleState, xscale);
    }

    void setUserScaleFactor(float newFactor) {
        common::setUserScaleFactor(scaleState, newFactor);
    }

    int init(std::string resDir) {
        // Load config
        core::configManager.acquire();
        winWidth = core::configManager.conf["windowSize"]["w"];
        winHeight = core::configManager.conf["windowSize"]["h"];
        maximized = core::configManager.conf["maximized"];
        fullScreen = core::configManager.conf["fullscreen"];
        core::configManager.release();
        float userScaleFactor = common::configUserScaleFactor();

        // Keep GLFW's automatic platform selection so the current session
        // determines whether native Wayland or X11 is the usable backend.
        glfwSetErrorCallback(glfw_error_callback);
#if GLFW_VERSION_MAJOR > 3 || (GLFW_VERSION_MAJOR == 3 && GLFW_VERSION_MINOR >= 4)
        glfwInitHint(GLFW_PLATFORM, GLFW_ANY_PLATFORM);
#endif
        if (!glfwInit()) {
            return 1;
        }
        logGLFWPlatformInfo();
        flog::info("GLFW cursor warp support: {0}",
            supportsProgrammaticCursorWarp() ? "available" : "unavailable on native Wayland");

#if GLFW_VERSION_MAJOR > 3 || (GLFW_VERSION_MAJOR == 3 && GLFW_VERSION_MINOR >= 4)
        // Keep a full-resolution OpenGL framebuffer on high-DPI displays.
        // Dear ImGui receives logical window dimensions and the framebuffer
        // ratio separately in ImGui_ImplGlfw_NewFrame().
        glfwWindowHint(GLFW_SCALE_FRAMEBUFFER, GLFW_TRUE);
#endif

    #ifdef __APPLE__
        // GL 3.2 + GLSL 150
        const char* glsl_version = "#version 150";
        glfwWindowHint(GLFW_CONTEXT_VERSION_MAJOR, 3);
        glfwWindowHint(GLFW_CONTEXT_VERSION_MINOR, 2);
        glfwWindowHint(GLFW_OPENGL_PROFILE, GLFW_OPENGL_CORE_PROFILE); // 3.2+ only
        glfwWindowHint(GLFW_OPENGL_FORWARD_COMPAT, GL_TRUE);           // Required on Mac

        // Create window with graphics context
        window = glfwCreateWindow(winWidth, winHeight, "SDRPP v" VERSION_STR, NULL, NULL);
        if (window == NULL) {
            flog::error("Failed to create the GLFW window");
            glfwTerminate();
            return 1;
        }
        glfwMakeContextCurrent(window);
    #else
        const char* glsl_version = "#version 120";
        for (int i = 0; i < OPENGL_VERSION_COUNT; i++) {
            glsl_version = OPENGL_VERSIONS_GLSL[i];
            glfwWindowHint(GLFW_CLIENT_API, OPENGL_VERSIONS_IS_ES[i] ? GLFW_OPENGL_ES_API : GLFW_OPENGL_API);
            glfwWindowHint(GLFW_CONTEXT_VERSION_MAJOR, OPENGL_VERSIONS_MAJOR[i]);
            glfwWindowHint(GLFW_CONTEXT_VERSION_MINOR, OPENGL_VERSIONS_MINOR[i]);
            setWindowIdentityHints();

            // Create window with graphics context
            window = glfwCreateWindow(winWidth, winHeight, "SDRPP v" VERSION_STR, NULL, NULL);
            if (window == NULL) {
                flog::info("OpenGL {0}.{1} {2}was not supported", OPENGL_VERSIONS_MAJOR[i], OPENGL_VERSIONS_MINOR[i], OPENGL_VERSIONS_IS_ES[i] ? "ES " : "");
                continue;
            }
            flog::info("Using OpenGL {0}.{1}{2}", OPENGL_VERSIONS_MAJOR[i], OPENGL_VERSIONS_MINOR[i], OPENGL_VERSIONS_IS_ES[i] ? " ES" : "");
            glfwMakeContextCurrent(window);
            break;
        }

    #endif

        if (!window) {
            flog::error("Failed to create a GLFW window with any available OpenGL context");
            glfwTerminate();
            return 1;
        }

        // Query both axes. ImGui uses a uniform UI scale, so the horizontal
        // content scale remains the canonical value; report anisotropic values
        // rather than silently hiding a compositor/display configuration issue.
        float xscale = 1.0f, yscale = 1.0f;
        glfwGetWindowContentScale(window, &xscale, &yscale);
        if (!std::isfinite(xscale) || xscale <= 0.0f) { xscale = 1.0f; }
        if (!std::isfinite(yscale) || yscale <= 0.0f) { yscale = xscale; }
        flog::info("GLFW window content scale: x={0:.2f}, y={1:.2f}", xscale, yscale);
        if (std::fabs(xscale - yscale) > 0.01f) {
            flog::warn("GLFW reported non-uniform content scale (x={0:.2f}, y={1:.2f}); using the horizontal scale for the uniform UI",
                xscale, yscale);
        }

        int logicalWidth = 0, logicalHeight = 0, framebufferWidth = 0, framebufferHeight = 0;
        glfwGetWindowSize(window, &logicalWidth, &logicalHeight);
        glfwGetFramebufferSize(window, &framebufferWidth, &framebufferHeight);
        float framebufferScaleX = logicalWidth > 0 ? (float)framebufferWidth / (float)logicalWidth : 1.0f;
        float framebufferScaleY = logicalHeight > 0 ? (float)framebufferHeight / (float)logicalHeight : 1.0f;
        flog::info("GLFW framebuffer scale: x={0:.2f}, y={1:.2f}", framebufferScaleX, framebufferScaleY);

        common::initScaleState(scaleState, resDir, xscale, userScaleFactor, isWaylandPlatform());

        // Wayland has no protocol for per-window icons. Desktop shells resolve
        // the launcher icon through the app_id and the installed .desktop file.
        if (isWaylandPlatform()) {
            flog::info("GLFW window icon: supplied by desktop entry (native Wayland)");
        }
        else {
            const std::string iconPath = resDir + "/icons/sdrpp.png";
            if (!std::filesystem::is_regular_file(iconPath)) {
                flog::error("Icon file '{0}' doesn't exist!", iconPath);
                return 1;
            }

            GLFWimage icons[10]{};
            icons[0].pixels = stbi_load(iconPath.c_str(), &icons[0].width, &icons[0].height, nullptr, 4);
            const int iconSizes[9] = {16, 24, 32, 48, 64, 96, 128, 196, 256};
            bool iconsReady = icons[0].pixels != nullptr;
            for (int i = 1; i < 10; ++i) {
                icons[i].width = icons[i].height = iconSizes[i - 1];
                icons[i].pixels = static_cast<unsigned char*>(
                    malloc(static_cast<size_t>(iconSizes[i - 1]) * iconSizes[i - 1] * 4));
                iconsReady = iconsReady && icons[i].pixels != nullptr;
            }

            if (iconsReady) {
                for (int i = 1; i < 10; ++i) {
                    const int size = iconSizes[i - 1];
                    stbir_resize_uint8(icons[0].pixels, icons[0].width, icons[0].height,
                        icons[0].width * 4, icons[i].pixels, size, size, size * 4, 4);
                }
                glfwSetWindowIcon(window, 10, icons);
                flog::info("GLFW window icon: set per-window through GLFW");
            }
            else {
                flog::warn("Could not prepare all window icon sizes; using the desktop-provided icon");
            }

            stbi_image_free(icons[0].pixels);
            for (int i = 1; i < 10; ++i) {
                free(icons[i].pixels);
            }
        }

        // Add callback for max/min if GLFW supports it
    #if (GLFW_VERSION_MAJOR == 3) && (GLFW_VERSION_MINOR >= 3)
        if (maximized) {
            glfwMaximizeWindow(window);
        }

        glfwSetWindowMaximizeCallback(window, maximized_callback);
    #endif

        // Setup Dear ImGui context
        IMGUI_CHECKVERSION();
        ImGui::CreateContext();
        ImGuiIO& io = ImGui::GetIO();
        (void)io;
        io.IniFilename = NULL;

        // Setup Platform/Renderer bindings
        ImGui_ImplGlfw_InitForOpenGL(window, true);
        glfwSetWindowContentScaleCallback(window, onWindowContentScaleChanged);

        if (!ImGui_ImplOpenGL3_Init(glsl_version)) {
            // If init fail, try to fall back on GLSL 1.2
            flog::warn("Could not init using OpenGL with normal GLSL version, falling back to GLSL 1.2");
            if (!ImGui_ImplOpenGL3_Init("#version 120")) {
                flog::error("Failed to initialize OpenGL with GLSL 1.2");
                return -1;
            }
        }

        // Set window size and fullscreen state
        glfwGetWindowSize(window, &_winWidth, &_winHeight);
        if (fullScreen) {
            flog::info("Fullscreen: ON");
            saveWindowedGeometry();
            if (!enterFullscreenOnWindowMonitor()) {
                flog::warn("Fullscreen startup request could not be applied; keeping the windowed state");
                fullScreen = false;
            }
        }

        // Everything went according to plan
        return 0;
    }

    void beginFrame() {
        // Start the Dear ImGui frame
        ImGui_ImplOpenGL3_NewFrame();
        ImGui_ImplGlfw_NewFrame();
        ImGui::NewFrame();
    }

    void render(bool vsync) {
        // Rendering
        int display_w, display_h;
        glfwGetFramebufferSize(window, &display_w, &display_h);
        common::renderOpenGLFrame(display_w, display_h);

        glfwSwapInterval(vsync);
        glfwSwapBuffers(window);
    }

    float getContentScale() {
        return scaleState.detectedContentScale;
    }

    float getUIScale() {
        return common::effectiveUIScale(scaleState);
    }

    float getFontRasterScale() {
        return common::effectiveFontRasterScale(scaleState);
    }

    void getMouseScreenPos(double& x, double& y) {
        glfwGetCursorPos(window, &x, &y);
    }

    void setMouseScreenPos(double x, double y) {
        // The Wayland protocol deliberately does not allow clients to warp the
        // pointer. Do not call GLFW or synthesize an ImGui event in that case.
        if (!supportsProgrammaticCursorWarp()) {
            return;
        }
        glfwSetCursorPos(window, x, y);
        ImGui_ImplGlfw_CursorPosCallback(window, x, y);
    }

    int renderLoop() {
        // Main loop
        while (!glfwWindowShouldClose(window)) {
            glfwPollEvents();
            logWindowFramebufferScaleIfChanged();

            common::applyPendingScaleChanges(scaleState, scaleState.detectedContentScale, false);

            beginFrame();
            
            if (_maximized != maximized) {
                _maximized = maximized;
                core::configManager.acquire();
                core::configManager.conf["maximized"] = _maximized;
                if (!maximized) {
                    glfwSetWindowSize(window, core::configManager.conf["windowSize"]["w"], core::configManager.conf["windowSize"]["h"]);
                }
                core::configManager.release(true);
            }

            glfwGetWindowSize(window, &_winWidth, &_winHeight);

            if (ImGui::IsKeyPressed(GLFW_KEY_F11)) {
                if (!fullScreen) {
                    flog::info("Fullscreen: ON");
                    saveWindowedGeometry();
                    if (enterFullscreenOnWindowMonitor()) {
                        fullScreen = true;
                        core::configManager.acquire();
                        core::configManager.conf["fullscreen"] = true;
                        core::configManager.release();
                    }
                }
                else {
                    flog::info("Fullscreen: OFF");
                    if (isWaylandPlatform()) {
                        // Wayland does not provide global window coordinates;
                        // restore the saved size and let the compositor choose position.
                        glfwSetWindowMonitor(window, nullptr, 0, 0, fsWidth, fsHeight, 0);
                    }
                    else {
                        glfwSetWindowMonitor(window, nullptr, fsPosX, fsPosY, fsWidth, fsHeight, 0);
                    }
                    if (glfwGetWindowMonitor(window) == nullptr) {
                        fullScreen = false;
                        core::configManager.acquire();
                        core::configManager.conf["fullscreen"] = false;
                        core::configManager.release();
                    }
                    else {
                        flog::error("Fullscreen exit request was not accepted; keeping fullscreen state");
                    }
                }
            }

            if ((_winWidth != winWidth || _winHeight != winHeight) && !maximized && _winWidth > 0 && _winHeight > 0) {
                winWidth = _winWidth;
                winHeight = _winHeight;
                core::configManager.acquire();
                core::configManager.conf["windowSize"]["w"] = winWidth;
                core::configManager.conf["windowSize"]["h"] = winHeight;
                core::configManager.release(true);
            }

            if (winWidth > 0 && winHeight > 0) {
                common::drawMainWindow(ImVec2(_winWidth, _winHeight));
            }

            render();
        }

        return 0;
    }

    int end() {
        // Cleanup
        ImGui_ImplOpenGL3_Shutdown();
        ImGui_ImplGlfw_Shutdown();
        ImGui::DestroyContext();

        glfwDestroyWindow(window);
        glfwTerminate();

        return 0; // TODO: Int really needed?
    }
}

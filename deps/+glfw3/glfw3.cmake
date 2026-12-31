#
# GLFW — windowing/input library used by the SDR++ GLFW backend on
# Windows/Linux/macOS. Android uses a native EGL+ANativeWindow backend and
# does not need this dependency.
#
# Use one official, pinned GLFW release for all bundled desktop builds.
# Linux packages compile both native display backends into the same static
# library; display-server and GPU client libraries remain host-provided.
set(_glfw3_cmake_args
    -DGLFW_BUILD_DOCS=OFF
    -DGLFW_BUILD_EXAMPLES=OFF
    -DGLFW_BUILD_TESTS=OFF
    -DGLFW_INSTALL=ON
    -DGLFW_LIBRARY_TYPE=STATIC
    -DCMAKE_POSITION_INDEPENDENT_CODE=ON)

if (CMAKE_SYSTEM_NAME STREQUAL "Linux")
    list(APPEND _glfw3_cmake_args
        -DGLFW_BUILD_WAYLAND=ON
        -DGLFW_BUILD_X11=ON)
endif ()

set(_glfw3_patch_args "")
if (CMAKE_SYSTEM_NAME STREQUAL "Linux")
    # Track the wl_output(s) entered by the application surface so fullscreen
    # can target the output actually hosting the window. The patch is pinned
    # to the official GLFW 3.5.1 source archive and fails closed on source drift.
    list(APPEND _glfw3_patch_args
        PATCH_COMMAND ${CMAKE_COMMAND} -DGLFW_SOURCE_DIR=<SOURCE_DIR>
            -P ${CMAKE_CURRENT_LIST_DIR}/patches/patch_wayland_window_monitor.cmake)
endif ()

if (MSVC)
    list(APPEND _glfw3_cmake_args -DUSE_MSVC_RUNTIME_LIBRARY_DLL=ON)
endif ()

add_cmake_project(glfw3
    URL https://github.com/glfw/glfw/releases/download/3.5.1/glfw-3.5.1.zip
    URL_HASH SHA256=ea79bc5feffc254c87291980c2d0bce9acebb68c4983b79f961dcd2cb8a611a0
    ${_glfw3_patch_args}
    CMAKE_ARGS
        ${_glfw3_cmake_args}
)

sdrpp_validate_dep(glfw3
    TARGET         glfw
    LIB_NAMES      glfw3dll glfw3 glfw
    DLL_NAMES      glfw3.dll
    HEADER         glfw3.h
    INCLUDE_SUBDIR GLFW
    REQUIRES_CONFIG)

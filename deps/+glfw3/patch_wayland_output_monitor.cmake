if (NOT DEFINED GLFW_SOURCE_DIR)
    message(FATAL_ERROR "GLFW_SOURCE_DIR must point to the extracted GLFW source tree")
endif ()

set(_glfw_wayland_source "${GLFW_SOURCE_DIR}/src/wl_window.c")
if (NOT EXISTS "${_glfw_wayland_source}")
    message(FATAL_ERROR "The pinned GLFW Wayland source file was not found: ${_glfw_wayland_source}")
endif ()

file(READ "${_glfw_wayland_source}" _glfw_wayland_content)
string(FIND "${_glfw_wayland_content}" "glfwGetWaylandWindowOutputMonitor" _glfw_wayland_api_position)
if (_glfw_wayland_api_position EQUAL -1)
    set(_glfw_wayland_api [=[
/*
 * SDR++ extension: return the most recently entered wl_output for a window.
 * GLFW tracks this information for output scaling but does not expose it
 * through the public API. The caller must compare the returned monitor against
 * glfwGetMonitors() before use, as outputs can be disconnected.
 */
GLFWAPI GLFWmonitor* glfwGetWaylandWindowOutputMonitor(GLFWwindow* handle)
{
    _GLFW_REQUIRE_INIT_OR_RETURN(NULL);

    _GLFWwindow* window = (_GLFWwindow*) handle;
    assert(window != NULL);

    if (window->wl.outputScaleCount == 0)
        return NULL;

    struct wl_output* output = window->wl.outputScales[window->wl.outputScaleCount - 1].output;\n    return (GLFWmonitor*) wl_output_get_user_data(output);
}
]=])
    file(APPEND "${_glfw_wayland_source}" "\n\n${_glfw_wayland_api}\n")
    message(STATUS "Applied SDR++ Wayland surface-output query to GLFW 3.5.1")
else ()
    message(STATUS "SDR++ Wayland surface-output query is already present in GLFW")
endif ()

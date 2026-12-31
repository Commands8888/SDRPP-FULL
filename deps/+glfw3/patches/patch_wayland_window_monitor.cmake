if (NOT DEFINED GLFW_SOURCE_DIR OR NOT IS_DIRECTORY "${GLFW_SOURCE_DIR}")
    message(FATAL_ERROR "GLFW_SOURCE_DIR must point to the extracted GLFW source tree")
endif ()

set(_platform_header "${GLFW_SOURCE_DIR}/src/wl_platform.h")
set(_window_source "${GLFW_SOURCE_DIR}/src/wl_window.c")
set(_monitor_source "${GLFW_SOURCE_DIR}/src/wl_monitor.c")
foreach (_file IN ITEMS "${_platform_header}" "${_window_source}" "${_monitor_source}")
    if (NOT EXISTS "${_file}")
        message(FATAL_ERROR "Pinned GLFW 3.5.1 Wayland source file is missing: ${_file}")
    endif ()
endforeach ()

# Retain the GLFW monitor associated with each wl_output entered by the
# application surface. This is internal bookkeeping; no global Wayland
# coordinates are fabricated or exposed.
file(READ "${_platform_header}" _platform)
set(_scale_old [=[
typedef struct _GLFWscaleWayland
{
    struct wl_output*           output;
    int32_t                     factor;
} _GLFWscaleWayland;
]=])
set(_scale_new [=[
typedef struct _GLFWscaleWayland
{
    struct wl_output*           output;
    int32_t                     factor;
    _GLFWmonitor*               monitor;
} _GLFWscaleWayland;
]=])
string(FIND "${_platform}" "_GLFWmonitor*               monitor;" _monitor_field)
if (_monitor_field EQUAL -1)
    string(FIND "${_platform}" "${_scale_old}" _scale_pos)
    if (_scale_pos EQUAL -1)
        message(FATAL_ERROR "Could not locate GLFW 3.5.1 _GLFWscaleWayland definition")
    endif ()
    string(REPLACE "${_scale_old}" "${_scale_new}" _platform "${_platform}")
    file(WRITE "${_platform_header}" "${_platform}")
endif ()

file(READ "${_window_source}" _window)
set(_scale_init_old [=[
(_GLFWscaleWayland) { output, monitor->wl.scale };
]=])
set(_scale_init_new [=[
(_GLFWscaleWayland) { output, monitor->wl.scale, monitor };
]=])
string(FIND "${_window}" "(_GLFWscaleWayland) { output, monitor->wl.scale, monitor };" _scale_init_new_pos)
if (_scale_init_new_pos EQUAL -1)
    string(FIND "${_window}" "${_scale_init_old}" _scale_init_old_pos)
    if (_scale_init_old_pos EQUAL -1)
        message(FATAL_ERROR "Could not locate GLFW 3.5.1 surface-enter output initializer")
    endif ()
    string(REPLACE "${_scale_init_old}" "${_scale_init_new}" _window "${_window}")
endif ()

# Keep output-enter ordering stable when a surface leaves an output. The last
# remaining entered output is then a deterministic fullscreen target.
set(_leave_old [=[
            window->wl.outputScales[i] =
                window->wl.outputScales[window->wl.outputScaleCount - 1];
            window->wl.outputScaleCount--;
]=])
set(_leave_new [=[
            for (size_t j = i + 1; j < window->wl.outputScaleCount; j++)
                window->wl.outputScales[j - 1] = window->wl.outputScales[j];
            window->wl.outputScaleCount--;
]=])
string(FIND "${_window}" "${_leave_new}" _leave_new_pos)
if (_leave_new_pos EQUAL -1)
    string(FIND "${_window}" "${_leave_old}" _leave_old_pos)
    if (_leave_old_pos EQUAL -1)
        message(FATAL_ERROR "Could not locate GLFW 3.5.1 surface-leave output removal")
    endif ()
    string(REPLACE "${_leave_old}" "${_leave_new}" _window "${_window}")
endif ()

# Expose the most recently entered, still-connected output for the main window.
# The caller must only use this on the Wayland platform.
set(_api_marker "glfwGetWaylandWindowOutputMonitor")
string(FIND "${_window}" "${_api_marker}" _api_pos)
if (_api_pos EQUAL -1)
    set(_api [=[
/* SDR++ extension: monitor associated with the most recently entered output. */
GLFWAPI GLFWmonitor* glfwGetWaylandWindowOutputMonitor(GLFWwindow* handle)
{
    _GLFW_REQUIRE_INIT_OR_RETURN(NULL);

    if (_glfw.platform.platformID != GLFW_PLATFORM_WAYLAND)
    {
        _glfwInputError(GLFW_PLATFORM_UNAVAILABLE,
                        "Wayland: Platform not initialized");
        return NULL;
    }

    _GLFWwindow* window = (_GLFWwindow*) handle;
    assert(window != NULL);
    if (window->wl.outputScaleCount == 0)
        return NULL;

    return (GLFWmonitor*) window->wl.outputScales[window->wl.outputScaleCount - 1].monitor;
}
]=])
    set(_wayland_guard "#endif // _GLFW_WAYLAND")
    string(FIND "${_window}" "${_wayland_guard}" _wayland_guard_pos)
    if (_wayland_guard_pos EQUAL -1)
        message(FATAL_ERROR "Could not locate GLFW 3.5.1 Wayland source guard")
    endif ()
    string(REPLACE "${_wayland_guard}" "${_api}\n\n${_wayland_guard}" _window "${_window}")
endif ()
file(WRITE "${_window_source}" "${_window}")

# A monitor can be unplugged while a window still records its wl_output.
# Remove those entries before GLFW destroys the monitor and its output proxy.
file(READ "${_monitor_source}" _monitor)
set(_free_old [=[
void _glfwFreeMonitorWayland(_GLFWmonitor* monitor)
{
    if (monitor->wl.output)
        wl_output_destroy(monitor->wl.output);
}
]=])
set(_free_new [=[
void _glfwFreeMonitorWayland(_GLFWmonitor* monitor)
{
    for (_GLFWwindow* window = _glfw.windowListHead; window; window = window->next)
    {
        GLFWbool affected = GLFW_FALSE;
        for (size_t i = 0; i < window->wl.outputScaleCount; )
        {
            if (window->wl.outputScales[i].monitor == monitor)
            {
                for (size_t j = i + 1; j < window->wl.outputScaleCount; j++)
                    window->wl.outputScales[j - 1] = window->wl.outputScales[j];
                window->wl.outputScaleCount--;
                affected = GLFW_TRUE;
            }
            else
                i++;
        }
        if (affected)
            _glfwUpdateBufferScaleFromOutputsWayland(window);
    }

    if (monitor->wl.output)
        wl_output_destroy(monitor->wl.output);
}
]=])
string(FIND "${_monitor}" "window->wl.outputScales[i].monitor == monitor" _hotplug_marker)
if (_hotplug_marker EQUAL -1)
    string(FIND "${_monitor}" "${_free_old}" _free_old_pos)
    if (_free_old_pos EQUAL -1)
        message(FATAL_ERROR "Could not locate GLFW 3.5.1 monitor destruction function")
    endif ()
    string(REPLACE "${_free_old}" "${_free_new}" _monitor "${_monitor}")
    file(WRITE "${_monitor_source}" "${_monitor}")
endif ()

message(STATUS "Applied SDR++ active-output tracking to GLFW 3.5.1")

if (NOT DEFINED GLFW_SOURCE_DIR)
    message(FATAL_ERROR "GLFW_SOURCE_DIR must point to the extracted GLFW source tree")
endif ()

set(_glfw_wayland_source "${GLFW_SOURCE_DIR}/src/wl_window.c")
set(_glfw_wayland_platform_header "${GLFW_SOURCE_DIR}/src/wl_platform.h")
set(_glfw_wayland_monitor_source "${GLFW_SOURCE_DIR}/src/wl_monitor.c")
foreach (_glfw_file IN ITEMS "${_glfw_wayland_source}" "${_glfw_wayland_platform_header}" "${_glfw_wayland_monitor_source}")
    if (NOT EXISTS "${_glfw_file}")
        message(FATAL_ERROR "The pinned GLFW Wayland source file was not found: ${_glfw_file}")
    endif ()
endforeach ()

# Keep the monitor association alongside GLFW's existing wl_output / scale
# records. A monitor pointer can later become stale after hot-unplug, so the
# SDR++ query returns it as an opaque value and callers must first compare it
# against glfwGetMonitors() before dereferencing or using it.
file(READ "${_glfw_wayland_platform_header}" _glfw_wayland_platform_content)
set(_glfw_scale_struct_old [=[
typedef struct _GLFWscaleWayland
{
    struct wl_output*           output;
    int32_t                     factor;
} _GLFWscaleWayland;
]=])
set(_glfw_scale_struct_new [=[
typedef struct _GLFWscaleWayland
{
    struct wl_output*           output;
    int32_t                     factor;
    _GLFWmonitor*               monitor;
} _GLFWscaleWayland;
]=])
string(FIND "${_glfw_wayland_platform_content}" "_GLFWmonitor*               monitor;" _glfw_monitor_field_position)
if (_glfw_monitor_field_position EQUAL -1)
    string(FIND "${_glfw_wayland_platform_content}" "${_glfw_scale_struct_old}" _glfw_scale_struct_position)
    if (_glfw_scale_struct_position EQUAL -1)
        message(FATAL_ERROR "Could not locate the expected GLFW 3.5.1 Wayland scale record")
    endif ()
    string(REPLACE "${_glfw_scale_struct_old}" "${_glfw_scale_struct_new}"
        _glfw_wayland_platform_content "${_glfw_wayland_platform_content}")
    file(WRITE "${_glfw_wayland_platform_header}" "${_glfw_wayland_platform_content}")
endif ()

file(READ "${_glfw_wayland_source}" _glfw_wayland_content)
set(_glfw_scale_record_old [=[
(_GLFWscaleWayland) { output, monitor->wl.scale };
]=])
set(_glfw_scale_record_new [=[
(_GLFWscaleWayland) { output, monitor->wl.scale, monitor };
]=])
string(FIND "${_glfw_wayland_content}" "${_glfw_scale_record_new}" _glfw_scale_record_new_position)
if (_glfw_scale_record_new_position EQUAL -1)
    string(FIND "${_glfw_wayland_content}" "${_glfw_scale_record_old}" _glfw_scale_record_old_position)
    if (_glfw_scale_record_old_position EQUAL -1)
        message(FATAL_ERROR "Could not locate the expected GLFW 3.5.1 Wayland output-scale initializer")
    endif ()
    string(REPLACE "${_glfw_scale_record_old}" "${_glfw_scale_record_new}"
        _glfw_wayland_content "${_glfw_wayland_content}")
endif ()

string(FIND "${_glfw_wayland_content}" "glfwGetWaylandWindowOutputMonitor" _glfw_wayland_api_position)
if (_glfw_wayland_api_position EQUAL -1)
    set(_glfw_wayland_api [=[
/*
 * SDR++ extension: return the monitor associated with the most recently
 * entered wl_output for a window. The hot-unplug path removes disconnected
 * outputs before freeing their monitor objects; callers still verify the
 * monitor against glfwGetMonitors() before selecting it.
 */
GLFWAPI GLFWmonitor* glfwGetWaylandWindowOutputMonitor(GLFWwindow* handle)
{
    _GLFW_REQUIRE_INIT_OR_RETURN(NULL);

    _GLFWwindow* window = (_GLFWwindow*) handle;
    assert(window != NULL);

    if (window->wl.outputScaleCount == 0)
        return NULL;

    return (GLFWmonitor*) window->wl.outputScales[window->wl.outputScaleCount - 1].monitor;
}
]=])
    string(APPEND _glfw_wayland_content "\n\n${_glfw_wayland_api}\n")
endif ()

file(WRITE "${_glfw_wayland_source}" "${_glfw_wayland_content}")

# GLFW releases monitor objects on hot-unplug. Remove that monitor from every
# window's tracked output list before the object and wl_output proxy are freed.
# This keeps the query from returning a dangling monitor pointer and immediately
# recalculates any affected window framebuffer scale from its remaining outputs.
file(READ "${_glfw_wayland_monitor_source}" _glfw_wayland_monitor_content)
set(_glfw_free_monitor_old [=[
void _glfwFreeMonitorWayland(_GLFWmonitor* monitor)
{
    if (monitor->wl.output)
        wl_output_destroy(monitor->wl.output);
}
]=])
set(_glfw_free_monitor_new [=[
void _glfwFreeMonitorWayland(_GLFWmonitor* monitor)
{
    for (_GLFWwindow* window = _glfw.windowListHead; window; window = window->next)
    {
        GLFWbool affected = GLFW_FALSE;
        for (size_t i = 0; i < window->wl.outputScaleCount; )
        {
            if (window->wl.outputScales[i].monitor == monitor)
            {
                window->wl.outputScales[i] =
                    window->wl.outputScales[window->wl.outputScaleCount - 1];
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
string(FIND "${_glfw_wayland_monitor_content}" "window->wl.outputScales[i].monitor == monitor" _glfw_hotplug_cleanup_position)
if (_glfw_hotplug_cleanup_position EQUAL -1)
    string(FIND "${_glfw_wayland_monitor_content}" "${_glfw_free_monitor_old}" _glfw_free_monitor_position)
    if (_glfw_free_monitor_position EQUAL -1)
        message(FATAL_ERROR "Could not locate the expected GLFW 3.5.1 Wayland monitor cleanup function")
    endif ()
    string(REPLACE "${_glfw_free_monitor_old}" "${_glfw_free_monitor_new}"
        _glfw_wayland_monitor_content "${_glfw_wayland_monitor_content}")
    file(WRITE "${_glfw_wayland_monitor_source}" "${_glfw_wayland_monitor_content}")
endif ()

message(STATUS "Applied SDR++ Wayland surface-output monitor query to GLFW 3.5.1")

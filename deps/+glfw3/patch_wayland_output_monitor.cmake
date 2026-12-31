if (NOT DEFINED GLFW_SOURCE_DIR)
    message(FATAL_ERROR "GLFW_SOURCE_DIR must point to the extracted GLFW source tree")
endif ()

set(_glfw_wayland_source "${GLFW_SOURCE_DIR}/src/wl_window.c")
set(_glfw_wayland_platform_header "${GLFW_SOURCE_DIR}/src/wl_platform.h")
set(_glfw_wayland_monitor_source "${GLFW_SOURCE_DIR}/src/wl_monitor.c")
set(_glfw_x11_source "${GLFW_SOURCE_DIR}/src/x11_window.c")
foreach (_glfw_file IN ITEMS "${_glfw_wayland_source}" "${_glfw_wayland_platform_header}" "${_glfw_wayland_monitor_source}" "${_glfw_x11_source}")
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

# Preserve surface-enter order: the public query returns the last active output.
# GLFW's default swap-with-last removal changes that order when a non-last output
# is left, which can select the wrong fullscreen monitor.
set(_glfw_leave_stable_marker "for (size_t j = i + 1; j < window->wl.outputScaleCount; j++)")
string(FIND "${_glfw_wayland_content}" "${_glfw_leave_stable_marker}" _glfw_leave_stable_position)
if (_glfw_leave_stable_position EQUAL -1)
    set(_glfw_leave_swap_old [=[
            window->wl.outputScales[i] =
                window->wl.outputScales[window->wl.outputScaleCount - 1];
            window->wl.outputScaleCount--;
    ]=])
    set(_glfw_leave_swap_new [=[
            for (size_t j = i + 1; j < window->wl.outputScaleCount; j++)
                window->wl.outputScales[j - 1] = window->wl.outputScales[j];
            window->wl.outputScaleCount--;
    ]=])
    string(FIND "${_glfw_wayland_content}" "${_glfw_leave_swap_old}" _glfw_leave_swap_position)
    if (_glfw_leave_swap_position EQUAL -1)
        message(FATAL_ERROR "Could not locate the expected GLFW 3.5.1 Wayland surface-leave removal")
    endif ()
    string(REPLACE "${_glfw_leave_swap_old}" "${_glfw_leave_swap_new}"
        _glfw_wayland_content "${_glfw_wayland_content}")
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

# GLFW 3.5.1 can spin forever while waiting for VisibilityNotify when Xlib
# already has unrelated events queued. waitForX11Event() returns immediately
# whenever XPending() is non-zero, so its timeout never advances. Wait directly
# on the X connection socket after the event-specific XCheck* query instead.
# The same wait pattern is used by the _NET_FRAME_EXTENTS handshake.
file(READ "${_glfw_x11_source}" _glfw_x11_content)
set(_glfw_x11_wait_helper_old [=[
static GLFWbool waitForX11Event(double* timeout)
{
    struct pollfd fd = { ConnectionNumber(_glfw.x11.display), POLLIN };

    while (!XPending(_glfw.x11.display))
    {
        if (!_glfwPollPOSIX(&fd, 1, timeout))
            return GLFW_FALSE;
    }

    return GLFW_TRUE;
}
]=])
set(_glfw_x11_wait_helper_new [=[
static GLFWbool waitForX11Event(double* timeout)
{
    struct pollfd fd = { ConnectionNumber(_glfw.x11.display), POLLIN };

    while (!XPending(_glfw.x11.display))
    {
        if (!_glfwPollPOSIX(&fd, 1, timeout))
            return GLFW_FALSE;
    }

    return GLFW_TRUE;
}

// Waits for new X11 socket data without treating unrelated events already
// queued inside Xlib as a reason to return immediately.
static GLFWbool waitForX11SocketEvent(double* timeout)
{
    struct pollfd fd = { ConnectionNumber(_glfw.x11.display), POLLIN };
    XFlush(_glfw.x11.display);
    return _glfwPollPOSIX(&fd, 1, timeout);
}
]=])
string(FIND "${_glfw_x11_content}" "static GLFWbool waitForX11SocketEvent" _glfw_x11_socket_wait_position)
if (_glfw_x11_socket_wait_position EQUAL -1)
    string(FIND "${_glfw_x11_content}" "${_glfw_x11_wait_helper_old}" _glfw_x11_wait_helper_position)
    if (_glfw_x11_wait_helper_position EQUAL -1)
        message(FATAL_ERROR "Could not locate the expected GLFW 3.5.1 X11 event-wait helper")
    endif ()
    string(REPLACE "${_glfw_x11_wait_helper_old}" "${_glfw_x11_wait_helper_new}"
        _glfw_x11_content "${_glfw_x11_content}")
endif ()

string(FIND "${_glfw_x11_content}" "if (!waitForX11SocketEvent(&timeout))" _glfw_x11_visibility_wait_position)
if (_glfw_x11_visibility_wait_position EQUAL -1)
    string(FIND "${_glfw_x11_content}" "if (!waitForX11Event(&timeout))" _glfw_x11_old_wait_position)
    if (_glfw_x11_old_wait_position EQUAL -1)
        message(FATAL_ERROR "Could not locate the GLFW 3.5.1 X11 visibility/frame-extents wait calls")
    endif ()
    string(REPLACE "if (!waitForX11Event(&timeout))" "if (!waitForX11SocketEvent(&timeout))"
        _glfw_x11_content "${_glfw_x11_content}")
endif ()

# Both waits must use the socket-specific path (window visibility and the
# _NET_FRAME_EXTENTS handshake); leave generic event polling unchanged.
string(REGEX MATCHALL "waitForX11SocketEvent\\(&timeout\\)" _glfw_x11_socket_wait_calls "${_glfw_x11_content}")
list(LENGTH _glfw_x11_socket_wait_calls _glfw_x11_socket_wait_count)
if (NOT _glfw_x11_socket_wait_count EQUAL 2)
    message(FATAL_ERROR "Expected exactly two bounded X11 socket waits, found ${_glfw_x11_socket_wait_count}")
endif ()
file(WRITE "${_glfw_x11_source}" "${_glfw_x11_content}")

message(STATUS "Applied SDR++ Wayland output tracking and bounded X11 event waits to GLFW 3.5.1")

#pragma once

#include <GLFW/glfw3.h>

#if defined(__linux__)
extern "C" {
GLFWAPI GLFWmonitor* glfwGetWaylandWindowOutputMonitor(GLFWwindow* window);
}
#endif

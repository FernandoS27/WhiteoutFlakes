// Dear ImGui's GLFW backend, whole, but for one call it makes every frame: it
// sets the window's mouse passthrough whether or not that changed, and on
// Windows each time costs the window two style messages. Wrapped here, so the
// submodule stays the original.

#include <GLFW/glfw3.h>

namespace {

void SetChangedWindowAttrib(GLFWwindow* window, int attrib, int value) {
    if (glfwGetWindowAttrib(window, attrib) != value)
        glfwSetWindowAttrib(window, attrib, value);
}

} // namespace

#define glfwSetWindowAttrib SetChangedWindowAttrib
#include "backends/imgui_impl_glfw.cpp"

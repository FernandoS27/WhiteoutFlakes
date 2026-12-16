#pragma once

// How a GLFW window's units relate to its pixels. Windows and X11 measure a
// window in pixels and report the display's scale as its content scale; Cocoa
// measures it in points and gives the framebuffer the extra pixels, so there the
// content scale is already paid for by the framebuffer.
//
// Include after <GLFW/glfw3.h>.

namespace whiteout::flakes {

/// Framebuffer pixels per window unit: 2 on a Retina Mac, 1 where window units
/// are pixels.
inline float FramebufferDensity(GLFWwindow* window) {
    int winW = 0;
    int winH = 0;
    int fbW = 0;
    int fbH = 0;
    glfwGetWindowSize(window, &winW, &winH);
    glfwGetFramebufferSize(window, &fbW, &fbH);
    if (winW <= 0 || fbW <= 0)
        return 1.0f;
    return static_cast<float>(fbW) / static_cast<float>(winW);
}

/// What a size in 96-DPI pixels is multiplied by to become window units, for
/// a window opened at framebuffer scale @p scale on the primary monitor.
inline float WindowUnitsPerPixel(float scale) {
#if defined(__APPLE__)
    // Points: the monitor's backing scale enlarges them already.
    if (GLFWmonitor* primary = glfwGetPrimaryMonitor()) {
        float xs = 1.0f;
        float ys = 1.0f;
        glfwGetMonitorContentScale(primary, &xs, &ys);
        if (xs > 0.0f)
            return scale / xs;
    }
#endif
    return scale;
}

} // namespace whiteout::flakes

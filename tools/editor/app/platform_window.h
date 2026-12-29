#pragma once

// ============================================================================
// The viewer's window: GLFW, DPI awareness, the icon and title-bar chrome, the
// ImGui input backend and the swap-chain target the frame is presented to.
//
// Windows runs a modal message loop while a border or the title bar is dragged,
// so the frame loop stops for the whole drag. The resize and refresh callbacks
// still fire inside it, so the window paints from there (`redraw`) — and never
// polls events from inside that dispatch.
// ============================================================================

#include "backend_names.h"
#include "render_target.h"
#include "whiteout/flakes/gfx_types.h"
#include "whiteout/flakes/types.h"

#include <atomic>
#include <functional>
#include <optional>
#include <string>
#include <vector>

struct GLFWwindow;

namespace whiteout::flakes::renderer {
class RenderService;
}

namespace whiteout::flakes {

enum class InterfaceTheme : unsigned char; // imgui_theme.h

struct WindowEvents {
    /// Paint one frame from inside a GLFW callback. Re-entrant calls are dropped.
    std::function<void()> redraw;
    std::function<void(i32 button, i32 action, f64 x, f64 y)> mouseButton;
    std::function<void(f64 x, f64 y)> cursorPos;
    std::function<void(f64 yoffset)> scroll;
    /// The user asked the window to close — its close button, Alt+F4. False
    /// keeps it open. `RequestClose` does not ask.
    std::function<bool()> closing;
    /// Files handed to the application, as UTF-8 paths: dropped on the window,
    /// opened from the Finder, or handed over by another launch of this exe
    /// (platform/viewer_instance.h).
    std::function<void(std::vector<std::string> paths)> openPaths;
    // ---- A Mac's alone: nothing raises these anywhere else ----
    /// Two fingers on a trackpad, in `scroll`'s units. True when taken; false
    /// leaves the event to `scroll`, as a wheel's.
    std::function<bool(f64 xoffset, f64 yoffset)> trackpadScroll;
    /// A pinch, as the share the fingers moved apart by.
    std::function<void(f64 amount)> magnify;
};

class PlatformWindow {
public:
    explicit PlatformWindow(renderer::RenderService& service);
    ~PlatformWindow();

    PlatformWindow(const PlatformWindow&) = delete;
    PlatformWindow& operator=(const PlatformWindow&) = delete;

    /// `visible == false` keeps the window hidden: the full app runs but
    /// nothing appears on screen. @p dpiScale pins the scale instead of asking
    /// the monitor. The device comes up here, after the ImGui context it needs:
    /// the backend chosen, or the next that works (tools::BackendOrder). The
    /// window is shown once one does.
    bool Open(i32 width, i32 height, const tools::BackendChoice& choice, bool visible,
              std::optional<f32> dpiScale, WindowEvents events);
    /// ImGui, the device and the window, in that order.
    void Close();

    bool ShouldClose() const;
    void RequestClose();
    /// Dispatch pending events, unless this frame is being painted from inside a
    /// callback — polling again there would recurse through the same queue.
    void PollEvents();
    /// Match the swap chain to the framebuffer. The resize callback alone misses
    /// sizes during the maximise transition and on DPI changes. False while
    /// minimised: swap chains reject a zero extent.
    bool SyncFramebufferSize();
    void BeginImGuiFrame();
    /// Dispatch events and report whether Esc is down: how a capture that owns
    /// the frame loop is stopped, and what keeps the window alive meanwhile.
    bool PollEscape();
    void SetTitle(const char* title);
    /// A Mac window's document mark: the dot in its close button while edits
    /// are unsaved, and the file behind its title. Nothing anywhere else.
    void SetDocument(const std::string& path, bool edited);
    /// Minimise the window: what `--mcp-test-iconify` checks the agent's
    /// renders survive (MCP_SERVER_PLAN.md F7).
    void Iconify();
    /// False for the hidden window of a scripted run (Open's `visible`).
    bool Visible() const;

    // ---- What the wait between two frames asks (app/frame_pace.h) ----
    /// Not minimised: there is a frame to draw into.
    bool Restored() const;
    /// Restored, and the graphics backend has not said that nothing of the
    /// window can be seen (gfx::IGFXDevice::IsShown).
    bool Shown() const;
    /// The window the user is working in.
    bool Focused() const;
    /// Seconds since the user last did anything to this window: 0 while a key
    /// or a button is held.
    f64 SinceInput() const;
    /// Sleep until something comes in, `Wake` is called or @p seconds pass.
    void WaitForEvents(f64 seconds);
    /// End the wait under way, or the next one. From any thread, while the
    /// window is open.
    void Wake();
    /// Whether `Wake` was called since this last asked.
    bool TakeWake();

    /// The interface's colours (imgui_theme.h), and the title bar tinted to
    /// the menu strip they give. The window comes up in the dark one.
    void SetInterfaceTheme(InterfaceTheme theme);
    /// A press or a release of the mouse's left or right button, as GLFW would
    /// report one: for the capture harness, which has no mouse.
    void PostMouseButton(bool right, bool down);

    GLFWwindow* Handle() const {
        return window_;
    }
    renderer::RenderTargetId Target() const {
        return target_;
    }
    /// What the device came up as, which need not be what Open was asked for.
    const tools::BackendTry& Backend() const {
        return backend_;
    }

private:
    void InitImGui(std::optional<f32> dpiScale);
    /// The device and the swap chain on it; false leaves neither.
    bool OpenDevice(const tools::BackendTry& attempt, i32 width, i32 height);
    /// Bake the atlas again when the language shown has letters it left out: a
    /// pack written since it was baked. Between frames, before NewFrame.
    void KeepFontsCurrent();
    void OnFramebufferResize(i32 w, i32 h);
    void RedrawFromCallback();
    void NoteInput();

    static void FramebufferSizeCallback(GLFWwindow* w, int width, int height);
    static void WindowRefreshCallback(GLFWwindow* w);
    static void MouseButtonCallback(GLFWwindow* w, int button, int action, int mods);
    /// The one GLFW calls: it routes the button onto the panels' or the
    /// viewport's own (Preferences ▸ Mouse, ui/mouse_setup.h) and hands it on to Dear ImGui's,
    /// which hands on to the one above.
    static void HandedMouseButtonCallback(GLFWwindow* w, int button, int action, int mods);
    static void CursorPosCallback(GLFWwindow* w, double x, double y);
    static void ScrollCallback(GLFWwindow* w, double xoff, double yoff);
    static void KeyCallback(GLFWwindow* w, int key, int scancode, int action, int mods);
    static void CharCallback(GLFWwindow* w, unsigned int codepoint);
    static void WindowFocusCallback(GLFWwindow* w, int focused);
    static void WindowCloseCallback(GLFWwindow* w);
    static void DropCallback(GLFWwindow* w, int count, const char** paths);
#if defined(__APPLE__)
    /// A Control-click is the right button's on a Mac, until that press ends.
    bool controlClick_ = false;
#endif

    renderer::RenderService& service_;
    WindowEvents events_;
    GLFWwindow* window_ = nullptr;
    tools::BackendTry backend_;
    renderer::RenderTargetId target_ = 0;
    bool imguiInitialised_ = false;
    void (*imguiMouseButton_)(GLFWwindow*, int, int, int) = nullptr;
    i32 lastFbW_ = 0;
    i32 lastFbH_ = 0;
    bool inCallbackRedraw_ = false;
    f64 lastInput_ = 0.0; ///< On GLFW's clock.
    std::atomic<bool> woken_{false};
#if defined(_WIN32)
    void* waitTimer_ = nullptr; ///< WaitForEvents' HANDLE.
#endif
    /// Dear ImGui's window layout, kept in the settings file: none for a
    /// hidden run; for a shown one read on the first frame, fitted to the
    /// display once it has room, then saved whenever ImGui would have written
    /// its imgui.ini.
    enum class Layout : u8 { NotKept, Unread, Unfitted, Kept };
    Layout layout_ = Layout::NotKept;
    /// The Localizer's generation KeepFontsCurrent last looked at.
    u32 fontGeneration_ = 0;
    /// Letters a font has that a rebuild still left out, being outside the
    /// ranges that font is baked over: never rebuilt for again. Sorted.
    std::vector<u32> unbaked_;
};

} // namespace whiteout::flakes

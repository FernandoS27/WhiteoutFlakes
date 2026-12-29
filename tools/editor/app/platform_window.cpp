#include "app/platform_window.h"

#if defined(__APPLE__)
#include "app/mac_app.h"
#endif
#include "imgui_app_icon.h"
#include "imgui_saved_sizes.h"
#include "imgui_theme.h"
#include "localization.h"
#include "platform/viewer_instance.h"
#include "renderer/imgui/imgui_renderer.h"
#include "renderer/render_pipeline.h"
#include "renderer/render_service.h"
#include "settings_ini.h"
#include "text_shaping.h"
#include "ui/mouse_setup.h"
#include "ui/ui_metrics.h"
#include "whiteout/flakes/util/path_utf8.h"

#include "gfx/gfx.h"

#include <imgui.h>
#include <imgui_impl_glfw.h>

// glfwCreateWindowSurface (cross-platform) for the Vulkan backend. Including
// <vulkan/vulkan.h> before <GLFW/glfw3.h> makes it visible without GLFW pulling
// in its own copy of the header.
#include <vulkan/vulkan.h>
#define GLFW_INCLUDE_NONE
#include <GLFW/glfw3.h>
#include "glfw_scale.h"
#if defined(__APPLE__)
// MoltenVK 1.4 + GLFW 3.4: glfwCreateWindowSurface sets the contentView's layer
// before flipping wantsLayer=YES, which leaves the CAMetalLayer un-installed on
// macOS 13+ and fails vkCreateMetalSurfaceEXT. The shim in
// vulkan_surface_macos.mm does it in the right order.
#define GLFW_EXPOSE_NATIVE_COCOA
#include <GLFW/glfw3native.h>
namespace whiteout::flakes {
VkResult CreateVulkanSurfaceMacOS(VkInstance instance, void* nsWindow, VkSurfaceKHR* outSurface);
void SetCocoaWindowChrome(void* nsWindow, float r, float g, float b, bool dark);
} // namespace whiteout::flakes
#endif
#if defined(_WIN32)
#include "resource.h" // IDI_WHITEOUT_ICON
#define GLFW_EXPOSE_NATIVE_WIN32
#include <GLFW/glfw3native.h>
#include <dwmapi.h>
#pragma comment(lib, "dwmapi.lib")
// Newer DWM attributes, defined locally so no particular SDK is needed.
#ifndef DWMWA_USE_IMMERSIVE_DARK_MODE
#define DWMWA_USE_IMMERSIVE_DARK_MODE 20
#endif
#ifndef DWMWA_BORDER_COLOR
#define DWMWA_BORDER_COLOR 34
#endif
#ifndef DWMWA_CAPTION_COLOR
#define DWMWA_CAPTION_COLOR 35
#endif
// Per-monitor V2 DPI context — declared in Win10 1607+ SDKs; older ones need
// the cast-from-int the SDK header itself uses.
#ifndef DPI_AWARENESS_CONTEXT_PER_MONITOR_AWARE_V2
#define DPI_AWARENESS_CONTEXT_PER_MONITOR_AWARE_V2 ((DPI_AWARENESS_CONTEXT) - 4)
#endif
#endif

#include <algorithm>
#include <cmath>
#include <cstdio>
#include <cstring>
#include <string>

namespace whiteout::flakes {

namespace {

// The GLFW backend's clipboard writer, which every copy now passes through
// i18n::Unshape first: shaped text means nothing to other programs (D14).
void (*s_setClipboard)(ImGuiContext*, const char*) = nullptr;

void SetClipboardUnshaped(ImGuiContext* ctx, const char* text) {
    s_setClipboard(ctx, i18n::Unshape(text).c_str());
}

#if defined(_WIN32)
// Per-monitor V2 awareness before any HWND exists. Without it Windows
// bitmap-stretches the whole window on scaled displays, which is what makes
// ImGui glyphs soft. SetProcessDpiAwarenessContext is Windows 10 1703+.
void EnableDpiAwareness() {
    using SetCtxFn = BOOL(WINAPI*)(DPI_AWARENESS_CONTEXT);
    HMODULE user32 = ::GetModuleHandleW(L"user32.dll");
    auto setCtx = user32 ? reinterpret_cast<SetCtxFn>(::GetProcAddress(user32, "SetProcessDpiAwarenessContext"))
                         : nullptr;
    if (!setCtx || !setCtx(DPI_AWARENESS_CONTEXT_PER_MONITOR_AWARE_V2))
        ::SetProcessDPIAware();
}
#endif

// The embedded icon. A Mac's and a window manager's are not the window's to set.
void ApplyWindowIcon(GLFWwindow* window) {
#if defined(_WIN32)
    // GLFW's glfwSetWindowIcon takes RGBA pixels; the embedded Win32 resource is
    // already what WM_SETICON wants.
    HWND hwnd = glfwGetWin32Window(window);
    HMODULE hMod = nullptr;
    ::GetModuleHandleExW(GET_MODULE_HANDLE_EX_FLAG_FROM_ADDRESS, reinterpret_cast<LPCWSTR>(&ApplyWindowIcon),
                         &hMod);
    HINSTANCE hInst = hMod ? reinterpret_cast<HINSTANCE>(hMod) : ::GetModuleHandle(nullptr);
    if (HICON hIcon = ::LoadIconW(hInst, MAKEINTRESOURCEW(IDI_WHITEOUT_ICON))) {
        ::SendMessageW(hwnd, WM_SETICON, ICON_BIG, reinterpret_cast<LPARAM>(hIcon));
        ::SendMessageW(hwnd, WM_SETICON, ICON_SMALL, reinterpret_cast<LPARAM>(hIcon));
    }
#else
    (void)window;
#endif
}

// The title bar and border tinted to the ImGui menu bar of the interface in
// use, so the OS chrome runs into the menu strip, and the title's own ink told
// which of the two grounds it stands on.
void TintWindowChrome(GLFWwindow* window) {
    const std::array<unsigned char, 3> bar = MenuBarBgRgb();
    const bool dark = ActiveInterfaceTheme() != InterfaceTheme::Light;
#if defined(_WIN32)
    HWND hwnd = glfwGetWin32Window(window);
    // Silently ignored on older Windows.
    const BOOL useDark = dark ? TRUE : FALSE;
    const COLORREF chrome = RGB(bar[0], bar[1], bar[2]);
    ::DwmSetWindowAttribute(hwnd, DWMWA_USE_IMMERSIVE_DARK_MODE, &useDark, sizeof(useDark));
    ::DwmSetWindowAttribute(hwnd, DWMWA_CAPTION_COLOR, &chrome, sizeof(chrome));
    ::DwmSetWindowAttribute(hwnd, DWMWA_BORDER_COLOR, &chrome, sizeof(chrome));
#elif defined(__APPLE__)
    SetCocoaWindowChrome(glfwGetCocoaWindow(window), bar[0] / 255.0f, bar[1] / 255.0f, bar[2] / 255.0f, dark);
#else
    (void)window;
    (void)bar;
    (void)dark;
#endif
}

// The swap-chain handle the gfx layer expects for @p api: an HWND on Windows, a
// VkSurfaceKHR built here for Vulkan elsewhere (so gfx need not branch on
// xcb / xlib / wayland), the NSWindow* for Metal, and the GLFWwindow* itself for
// WebGPU, whose backend pulls the native handles through glfw3native.
bool MakeSwapHandle(renderer::RenderService& service, GLFWwindow* window, gfx::GfxApi api, void*& out) {
#if defined(_WIN32)
    (void)service;
    (void)api;
    out = static_cast<void*>(glfwGetWin32Window(window));
    return true;
#else
    if (api == gfx::GfxApi::Vulkan) {
        gfx::IGFXDevice* dev = service.Pipeline().Gfx();
        VkInstance instance = dev ? static_cast<VkInstance>(dev->GetNativeInstance()) : nullptr;
        VkSurfaceKHR surface = VK_NULL_HANDLE;
#if defined(__APPLE__)
        VkResult sr = instance ? CreateVulkanSurfaceMacOS(instance, glfwGetCocoaWindow(window), &surface)
                               : VK_ERROR_INITIALIZATION_FAILED;
#else
        VkResult sr = instance ? glfwCreateWindowSurface(instance, window, nullptr, &surface)
                               : VK_ERROR_INITIALIZATION_FAILED;
#endif
        if (!instance || sr != VK_SUCCESS) {
            std::fprintf(stderr, "Vulkan surface creation FAILED (instance=%p, VkResult=%d)\n",
                         (void*)instance, (int)sr);
            return false;
        }
        // A 64-bit non-dispatchable handle on x86_64, packed into the void*.
        std::memcpy(&out, &surface, sizeof(out));
        return true;
    }
#if defined(__APPLE__)
    if (api == gfx::GfxApi::Metal) {
        out = (void*)glfwGetCocoaWindow(window);
        return true;
    }
#endif
    if (api == gfx::GfxApi::WebGPU) {
        out = static_cast<void*>(window);
        return true;
    }
    std::fprintf(stderr, "Backend not supported on this platform\n");
    return false;
#endif
}

} // namespace

PlatformWindow::PlatformWindow(renderer::RenderService& service) : service_(service) {}

PlatformWindow::~PlatformWindow() {
    Close();
}

bool PlatformWindow::Open(i32 width, i32 height, const tools::BackendChoice& choice, bool visible,
                          std::optional<f32> dpiScale, WindowEvents events) {
    events_ = std::move(events);
#if defined(_WIN32)
    EnableDpiAwareness();
#endif
#if defined(__APPLE__)
    mac::InstallOpenHandler();
#endif
    if (!glfwInit()) {
        std::fprintf(stderr, "glfwInit FAILED\n");
        return false;
    }

    // No OpenGL context: the swap chain goes through the engine's gfx layer.
    glfwWindowHint(GLFW_CLIENT_API, GLFW_NO_API);
    glfwWindowHint(GLFW_RESIZABLE, GLFW_TRUE);
    // Shown at the end, so that a computer where nothing works sees no window
    // come and go.
    glfwWindowHint(GLFW_VISIBLE, GLFW_FALSE);

    // The size is in logical (96-DPI) pixels: scaled for the primary monitor so
    // a 1280x720 viewer does not shrink to a quarter of a 4K 200 % display.
    f32 initialScale = 1.0f;
    if (dpiScale) {
        initialScale = *dpiScale;
    } else if (GLFWmonitor* primary = glfwGetPrimaryMonitor()) {
        f32 xs = 1.0f, ys = 1.0f;
        glfwGetMonitorContentScale(primary, &xs, &ys);
        if (xs > 0.0f)
            initialScale = xs;
    }
    initialScale = WindowUnitsPerPixel(initialScale);
    window_ = glfwCreateWindow(static_cast<i32>(static_cast<f32>(width) * initialScale),
                               static_cast<i32>(static_cast<f32>(height) * initialScale), ui::kWindowTitle,
                               nullptr, nullptr);
    if (!window_) {
        std::fprintf(stderr, "glfwCreateWindow FAILED\n");
        glfwTerminate();
        return false;
    }
    glfwSetWindowUserPointer(window_, this);
    glfwSetFramebufferSizeCallback(window_, &PlatformWindow::FramebufferSizeCallback);
    glfwSetWindowRefreshCallback(window_, &PlatformWindow::WindowRefreshCallback);
    glfwSetMouseButtonCallback(window_, &PlatformWindow::MouseButtonCallback);
    glfwSetCursorPosCallback(window_, &PlatformWindow::CursorPosCallback);
    glfwSetScrollCallback(window_, &PlatformWindow::ScrollCallback);
    // Before InitImGui, whose own hand on to these three.
    glfwSetKeyCallback(window_, &PlatformWindow::KeyCallback);
    glfwSetCharCallback(window_, &PlatformWindow::CharCallback);
    glfwSetWindowFocusCallback(window_, &PlatformWindow::WindowFocusCallback);
    glfwSetWindowCloseCallback(window_, &PlatformWindow::WindowCloseCallback);
    glfwSetDropCallback(window_, &PlatformWindow::DropCallback);
#if defined(__APPLE__)
    mac::InstallGestureMonitor();
#endif
    ApplyWindowIcon(window_);

    // The ImGui context before InitDevice: InitBlsShaders calls
    // RenderService::EnsureImGui, whose renderer reads io.Fonts on first Render.
    InitImGui(dpiScale);
    // The layout is the settings file's (BeginImGuiFrame), never an imgui.ini
    // in the working directory, which for a model double-clicked in Explorer
    // is that model's folder. A hidden run reads and writes none.
    ImGui::GetIO().IniFilename = nullptr;
    layout_ = visible ? Layout::Unread : Layout::NotKept;
    // A picture of the interface shows two controls with one id in any build.
    if (!visible)
        ImGui::GetIO().ConfigDebugHighlightIdConflicts = true;
    // After it: the tint is the style's menu bar.
    TintWindowChrome(window_);

    const std::optional<tools::BackendTry> opened = tools::OpenFirstBackend(
        choice, [&](const tools::BackendTry& attempt) { return OpenDevice(attempt, width, height); });
    if (!opened) {
        Close();
        return false;
    }
    backend_ = *opened;
    if (visible) {
        // Its size and refresh callbacks come in from inside the call; the app
        // is not ready to draw a frame yet.
        inCallbackRedraw_ = true;
        glfwShowWindow(window_);
        inCallbackRedraw_ = false;
    }
    NoteInput();
    return true;
}

bool PlatformWindow::OpenDevice(const tools::BackendTry& attempt, i32 width, i32 height) {
    if (!service_.Pipeline().InitDevice(attempt.api, attempt.software)) {
        std::fprintf(stderr, "Pipeline().InitDevice FAILED\n");
        return false;
    }

    i32 fbW = width;
    i32 fbH = height;
    glfwGetFramebufferSize(window_, &fbW, &fbH);
    if (fbW <= 0)
        fbW = width;
    if (fbH <= 0)
        fbH = height;

    void* swapHandle = nullptr;
    if (MakeSwapHandle(service_, window_, attempt.api, swapHandle))
        target_ = service_.Pipeline().CreateSwapChainTarget(swapHandle, fbW, fbH);
    if (target_ == 0) {
        std::fprintf(stderr, "CreateSwapChainTarget FAILED\n");
        service_.Pipeline().Shutdown();
        return false;
    }
    service_.Pipeline().SetPrimaryTarget(target_);
    lastFbW_ = fbW;
    lastFbH_ = fbH;
    return true;
}

void PlatformWindow::InitImGui(std::optional<f32> dpiScale) {
    IMGUI_CHECKVERSION();
    ImGui::CreateContext();
    ImGui::GetIO().ConfigFlags |= ImGuiConfigFlags_NavEnableKeyboard;
    ApplyImGuiTheme();

    // Fonts and style sizes at the monitor's content scale: glyphs rasterise at
    // the scaled size instead of being upsampled, which is what fixes soft text.
    f32 xs = 1.0f;
    f32 ys = 1.0f;
    if (dpiScale)
        xs = ys = *dpiScale;
    else
        glfwGetWindowContentScale(window_, &xs, &ys);
    // The glyphs of every catalog, shipped or a pack: each one's text and its
    // own name, which the Language menu shows in its script.
    FontExtras extras;
    extras.catalogDirs = {io::PathToUtf8(AssetDir() / "lang"), io::PathToUtf8(LanguagesDir())};
    // Thai and Devanagari shaped into glyphs of their own (text_shaping.h): the
    // atlas bakes them, and the Localizer writes its values in them. The
    // pre-baked ones are cached beside the settings.
    extras.addSources = [dirs = extras.catalogDirs](float unitScale) {
        shaping::AddAtlasSource(AssetDir() / "fonts", SettingsIniPath().parent_path() / "shaped_glyphs.bin", dirs,
                                unitScale);
    };
    // Dear ImGui lays out in window units: where those are points, the
    // framebuffer's density is the glyphs' to use, not the layout's.
    const f32 density = FramebufferDensity(window_);
    ApplyImGuiDpiScale(xs / density, io::PathToUtf8(AssetDir() / "fonts"), extras, density);
    ui::RegisterSavedSizes(ImGuiDpiScale());
    i18n::Localizer::instance().setShaping({&shaping::ShapeValue, &shaping::UnshapeText, &shaping::FirstStrongRtl});
    // After the fonts, because the atlas it packs into is the one they were just
    // baked into, and before the renderer uploads that atlas.
    ui::BakeAppIcon(xs);

    // GLFW handles input only; the engine adapter draws.
    ImGui_ImplGlfw_InitForOther(window_, true);
    ImGuiPlatformIO& platformIo = ImGui::GetPlatformIO();
    s_setClipboard = platformIo.Platform_SetClipboardTextFn;
    if (s_setClipboard)
        platformIo.Platform_SetClipboardTextFn = &SetClipboardUnshaped;
    // Over Dear ImGui's own callback, which hands a press on to the camera's:
    // the mouse's setup routes a button before either reads one.
    imguiMouseButton_ = glfwSetMouseButtonCallback(window_, &PlatformWindow::HandedMouseButtonCallback);
    imguiInitialised_ = true;
}

void PlatformWindow::SetInterfaceTheme(InterfaceTheme theme) {
    ApplyInterfaceTheme(theme);
    if (window_)
        TintWindowChrome(window_);
}

void PlatformWindow::Close() {
    if (imguiInitialised_) {
        // As ImGui saves its imgui.ini on the way out; unchanged, nothing is written.
        if (layout_ == Layout::Unfitted || layout_ == Layout::Kept)
            SaveImGuiLayout(ImGui::SaveIniSettingsToMemory());
        layout_ = Layout::NotKept;
        ImGui_ImplGlfw_Shutdown();
        ImGui::DestroyContext();
        imguiInitialised_ = false;
    }
    if (service_.Pipeline().IsDeviceReady())
        service_.Pipeline().Shutdown();
    if (window_) {
        glfwDestroyWindow(window_);
        window_ = nullptr;
        glfwTerminate();
    }
#if defined(_WIN32)
    if (waitTimer_) {
        ::CloseHandle(waitTimer_);
        waitTimer_ = nullptr;
    }
#endif
    target_ = 0;
}

bool PlatformWindow::ShouldClose() const {
    return !window_ || glfwWindowShouldClose(window_);
}

void PlatformWindow::RequestClose() {
    if (window_)
        glfwSetWindowShouldClose(window_, GLFW_TRUE);
}

void PlatformWindow::PollEvents() {
    if (inCallbackRedraw_)
        return;
    glfwPollEvents();
#if defined(__APPLE__)
    if (const f64 pinch = mac::TakeMagnify(); pinch != 0.0) {
        NoteInput();
        if (events_.magnify)
            events_.magnify(pinch);
    }
    if (std::vector<std::string> paths = mac::TakeOpenedPaths(); !paths.empty() && events_.openPaths)
        events_.openPaths(std::move(paths));
#endif
    // The launch that handed these over let the window come forward.
    if (std::vector<std::string> paths = platform::TakeHandedDocuments(); !paths.empty()) {
        if (glfwGetWindowAttrib(window_, GLFW_ICONIFIED))
            glfwRestoreWindow(window_);
        glfwFocusWindow(window_);
        if (events_.openPaths)
            events_.openPaths(std::move(paths));
    }
}

bool PlatformWindow::SyncFramebufferSize() {
    i32 fbW = 0;
    i32 fbH = 0;
    glfwGetFramebufferSize(window_, &fbW, &fbH);
    if (fbW <= 0 || fbH <= 0)
        return false;
    if ((fbW != lastFbW_ || fbH != lastFbH_) && service_.Pipeline().IsDeviceReady()) {
        service_.Pipeline().ResizePrimaryTarget(fbW, fbH);
        lastFbW_ = fbW;
        lastFbH_ = fbH;
    }
    return true;
}

void PlatformWindow::KeepFontsCurrent() {
    const i18n::Localizer& localizer = i18n::Localizer::instance();
    if (!imguiInitialised_ || localizer.generation() == fontGeneration_)
        return;
    fontGeneration_ = localizer.generation();
    const std::string text = localizer.shownText();
    std::vector<unsigned> missing = MissingGlyphs(text);
    std::erase_if(missing, [&](unsigned c) { return std::binary_search(unbaked_.begin(), unbaked_.end(), c); });
    if (missing.empty())
        return;
    RebuildFontAtlas();
    // In pixels, as InitImGui bakes it: the layout's scale leaves the density out.
    ui::BakeAppIcon(ImGuiDpiScale() * FramebufferDensity(window_));
    if (auto* imgui = service_.ImGui())
        imgui->InvalidateFontAtlas();
    std::fprintf(stderr, "[fonts] the atlas was baked again for %zu letters\n", missing.size());
    for (unsigned c : MissingGlyphs(text))
        if (auto at = std::lower_bound(unbaked_.begin(), unbaked_.end(), c); at == unbaked_.end() || *at != c)
            unbaked_.insert(at, c);
}

void PlatformWindow::BeginImGuiFrame() {
    KeepFontsCurrent();
    ImGui_ImplGlfw_NewFrame();
    if (layout_ == Layout::Unread) {
        const std::string text = LoadImGuiLayout();
        ImGui::LoadIniSettingsFromMemory(text.c_str(), text.size());
        layout_ = Layout::Unfitted;
    }
    ImGui::NewFrame();
    if (layout_ == Layout::Unfitted && ui::FitSavedWindows())
        layout_ = Layout::Kept;
    ImGuiIO& io = ImGui::GetIO();
    if (io.WantSaveIniSettings) {
        if (layout_ == Layout::Kept)
            SaveImGuiLayout(ImGui::SaveIniSettingsToMemory());
        io.WantSaveIniSettings = false;
    }
}

bool PlatformWindow::PollEscape() {
    glfwPollEvents();
    return window_ && glfwGetKey(window_, GLFW_KEY_ESCAPE) == GLFW_PRESS;
}

void PlatformWindow::Iconify() {
    if (window_)
        glfwIconifyWindow(window_);
}

bool PlatformWindow::Visible() const {
    return window_ && glfwGetWindowAttrib(window_, GLFW_VISIBLE) == GLFW_TRUE;
}

bool PlatformWindow::Restored() const {
    i32 w = 0;
    i32 h = 0;
    if (window_)
        glfwGetFramebufferSize(window_, &w, &h);
    return w > 0 && h > 0;
}

bool PlatformWindow::Shown() const {
    return Restored() && service_.Pipeline().IsShown(target_);
}

bool PlatformWindow::Focused() const {
    return window_ && glfwGetWindowAttrib(window_, GLFW_FOCUSED) == GLFW_TRUE;
}

void PlatformWindow::NoteInput() {
    lastInput_ = glfwGetTime();
}

f64 PlatformWindow::SinceInput() const {
    if (!window_)
        return 0.0;
    for (int button = GLFW_MOUSE_BUTTON_1; button <= GLFW_MOUSE_BUTTON_LAST; ++button)
        if (glfwGetMouseButton(window_, button) == GLFW_PRESS)
            return 0.0;
    for (int key = GLFW_KEY_SPACE; key <= GLFW_KEY_LAST; ++key)
        if (glfwGetKey(window_, key) == GLFW_PRESS)
            return 0.0;
    return glfwGetTime() - lastInput_;
}

void PlatformWindow::WaitForEvents(f64 seconds) {
    if (!window_ || seconds <= 0.0)
        return;
#if defined(_WIN32)
    // glfwWaitEventsTimeout counts in the system timer's 15.6 ms steps, which
    // makes 30 frames a second uneven.
#ifndef CREATE_WAITABLE_TIMER_HIGH_RESOLUTION // Windows 10 1803
#define CREATE_WAITABLE_TIMER_HIGH_RESOLUTION 0x00000002
#endif
    if (!waitTimer_)
        waitTimer_ = ::CreateWaitableTimerExW(nullptr, nullptr, CREATE_WAITABLE_TIMER_HIGH_RESOLUTION,
                                              TIMER_ALL_ACCESS);
    if (!waitTimer_)
        waitTimer_ = ::CreateWaitableTimerExW(nullptr, nullptr, 0, TIMER_ALL_ACCESS);
    LARGE_INTEGER due;
    due.QuadPart = -static_cast<LONGLONG>(seconds * 1.0e7); // from now, in 100 ns
    if (waitTimer_ && ::SetWaitableTimer(waitTimer_, &due, 0, nullptr, nullptr, FALSE)) {
        const HANDLE timer = waitTimer_;
        ::MsgWaitForMultipleObjectsEx(1, &timer, INFINITE, QS_ALLINPUT, MWMO_INPUTAVAILABLE);
        return;
    }
    ::MsgWaitForMultipleObjectsEx(0, nullptr, static_cast<DWORD>(std::ceil(seconds * 1000.0)), QS_ALLINPUT,
                                  MWMO_INPUTAVAILABLE);
#else
    glfwWaitEventsTimeout(seconds);
#endif
}

void PlatformWindow::Wake() {
    woken_ = true;
    glfwPostEmptyEvent();
}

bool PlatformWindow::TakeWake() {
    return woken_.exchange(false);
}

void PlatformWindow::SetTitle(const char* title) {
    if (window_)
        glfwSetWindowTitle(window_, i18n::Unshape(title).c_str());
}

void PlatformWindow::SetDocument([[maybe_unused]] const std::string& path, [[maybe_unused]] bool edited) {
#if defined(__APPLE__)
    if (window_)
        mac::SetDocument(glfwGetCocoaWindow(window_), path, edited);
#endif
}

void PlatformWindow::OnFramebufferResize(i32 w, i32 h) {
    if (w <= 0 || h <= 0 || !service_.Pipeline().IsDeviceReady())
        return;
    if (w == lastFbW_ && h == lastFbH_)
        return;
    service_.Pipeline().ResizePrimaryTarget(w, h);
    lastFbW_ = w;
    lastFbH_ = h;
    // Paint the new size now: inside the modal sizing loop the grown swap chain
    // would otherwise stay unpresented for the whole drag.
    RedrawFromCallback();
}

void PlatformWindow::RedrawFromCallback() {
    if (inCallbackRedraw_ || !window_ || target_ == 0 || !events_.redraw)
        return;
    if (!service_.Pipeline().IsDeviceReady())
        return;
    inCallbackRedraw_ = true;
    events_.redraw();
    inCallbackRedraw_ = false;
}

void PlatformWindow::FramebufferSizeCallback(GLFWwindow* w, int width, int height) {
    if (auto* self = static_cast<PlatformWindow*>(glfwGetWindowUserPointer(w)))
        self->OnFramebufferResize(width, height);
}

void PlatformWindow::WindowRefreshCallback(GLFWwindow* w) {
    if (auto* self = static_cast<PlatformWindow*>(glfwGetWindowUserPointer(w)))
        self->RedrawFromCallback();
}

void PlatformWindow::HandedMouseButtonCallback(GLFWwindow* w, int button, int action, int mods) {
    auto* self = static_cast<PlatformWindow*>(glfwGetWindowUserPointer(w));
    if (!self || !self->imguiMouseButton_)
        return;
    self->NoteInput();
    // Where Dear ImGui wants the mouse (a panel, a menu, any popup) a press
    // reads the panels' buttons, and elsewhere the viewport's: the line the
    // camera already stands down at, with the same frame of lag.
    const bool panels = ImGui::GetCurrentContext() && ImGui::GetIO().WantCaptureMouse;
    button = mouse::Route(button, action == GLFW_PRESS, panels ? mouse::Area::Panels : mouse::Area::View);
    if (button >= 0)
        self->imguiMouseButton_(w, button, action, mods);
}

void PlatformWindow::PostMouseButton(bool right, bool down) {
    if (window_)
        HandedMouseButtonCallback(window_, right ? GLFW_MOUSE_BUTTON_RIGHT : GLFW_MOUSE_BUTTON_LEFT,
                                  down ? GLFW_PRESS : GLFW_RELEASE, 0);
}

void PlatformWindow::MouseButtonCallback(GLFWwindow* w, int button, int action, [[maybe_unused]] int mods) {
    auto* self = static_cast<PlatformWindow*>(glfwGetWindowUserPointer(w));
    if (!self || !self->events_.mouseButton)
        return;
#if defined(__APPLE__)
    // A Control-click is a right click here, as Dear ImGui already reads it:
    // the camera has to agree, or one press would both pan and open a menu.
    if (button == GLFW_MOUSE_BUTTON_LEFT) {
        if (action == GLFW_PRESS)
            self->controlClick_ = (mods & GLFW_MOD_CONTROL) != 0;
        if (self->controlClick_)
            button = GLFW_MOUSE_BUTTON_RIGHT;
        if (action == GLFW_RELEASE)
            self->controlClick_ = false;
    }
#endif
    f64 x = 0.0, y = 0.0;
    glfwGetCursorPos(w, &x, &y);
    self->events_.mouseButton(button, action, x, y);
}

void PlatformWindow::CursorPosCallback(GLFWwindow* w, double x, double y) {
    auto* self = static_cast<PlatformWindow*>(glfwGetWindowUserPointer(w));
    if (!self)
        return;
    self->NoteInput();
    if (self->events_.cursorPos)
        self->events_.cursorPos(x, y);
}

void PlatformWindow::KeyCallback(GLFWwindow* w, int, int, int, int) {
    if (auto* self = static_cast<PlatformWindow*>(glfwGetWindowUserPointer(w)))
        self->NoteInput();
}

void PlatformWindow::CharCallback(GLFWwindow* w, unsigned int) {
    if (auto* self = static_cast<PlatformWindow*>(glfwGetWindowUserPointer(w)))
        self->NoteInput();
}

void PlatformWindow::WindowFocusCallback(GLFWwindow* w, int focused) {
    if (auto* self = static_cast<PlatformWindow*>(glfwGetWindowUserPointer(w)); self && focused)
        self->NoteInput();
}

void PlatformWindow::ScrollCallback(GLFWwindow* w, [[maybe_unused]] double xoff, double yoff) {
    auto* self = static_cast<PlatformWindow*>(glfwGetWindowUserPointer(w));
    if (self)
        self->NoteInput();
#if defined(__APPLE__)
    // A trackpad's two fingers are offered as that first; a wheel never is.
    // The coasting after they lift moves nothing: a view that kept turning
    // could not be put where it was aimed.
    if (self && self->events_.trackpadScroll && mac::ScrollIsPrecise()) {
        const bool coasting = mac::ScrollIsMomentum();
        if (self->events_.trackpadScroll(coasting ? 0.0 : xoff, coasting ? 0.0 : yoff))
            return;
    }
#endif
    if (self && self->events_.scroll)
        self->events_.scroll(yoff);
}

void PlatformWindow::DropCallback(GLFWwindow* w, int count, const char** paths) {
    auto* self = static_cast<PlatformWindow*>(glfwGetWindowUserPointer(w));
    if (self)
        self->NoteInput();
    if (self && self->events_.openPaths && count > 0)
        self->events_.openPaths(std::vector<std::string>(paths, paths + count));
}

// GLFW has already raised the close flag when this runs; clearing it again is
// how a close is refused.
void PlatformWindow::WindowCloseCallback(GLFWwindow* w) {
    auto* self = static_cast<PlatformWindow*>(glfwGetWindowUserPointer(w));
    if (self && self->events_.closing && !self->events_.closing())
        glfwSetWindowShouldClose(w, GLFW_FALSE);
}

} // namespace whiteout::flakes

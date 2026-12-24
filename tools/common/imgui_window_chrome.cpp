#include "imgui_window_chrome.h"

#include "imgui_saved_sizes.h"

#include <imgui_internal.h>

#include <algorithm>
#include <string>
#include <unordered_map>
#include <vector>

namespace whiteout::flakes::ui {

namespace {

struct WindowState {
    bool minimized = false;
    bool maximized = false;
    /// Put back at the rectangle it had before it was maximized, next Begin.
    bool restore = false;
    /// Raised next Begin: it just came back from the tray.
    bool focus = false;
    bool closeRequested = false;
    /// First begun last frame, at a size only its contents knew.
    bool settling = false;
    ImVec2 restorePos{0, 0};
    ImVec2 restoreSize{0, 0};
    /// The frame it last asked the tray to list it, which order it went in,
    /// what the tray calls it and whether the tray may close it.
    i32 listedFrame = -1;
    u64 order = 0;
    std::string title;
    bool closable = false;
};

std::unordered_map<ImGuiID, WindowState> s_windows;
WindowChromeText s_text;
ImVec2 s_areaMin{0, 0};
ImVec2 s_areaMax{0, 0};
f32 s_trayHeight = 0.0f;
u64 s_order = 0;

ImU32 TitleColour(const ImGuiWindow* window) {
    const ImGuiContext& g = *GImGui;
    const bool lit = g.NavWindow && g.NavWindow->RootWindowForTitleBarHighlight == window->RootWindowForTitleBarHighlight;
    return ImGui::GetColorU32(lit ? ImGuiCol_TitleBgActive : ImGuiCol_TitleBg);
}

void DrawTitleIcon(ImDrawList* dl, TitleIcon icon, const ImRect& bb, ImU32 col) {
    const ImVec2 c = bb.GetCenter();
    const f32 r = std::floor(bb.GetWidth() * 0.30f);
    const f32 t = 1.0f;
    switch (icon) {
    case TitleIcon::Minimize:
        dl->AddLine(ImVec2(c.x - r, c.y + r * 0.6f), ImVec2(c.x + r + 1.0f, c.y + r * 0.6f), col, t);
        break;
    case TitleIcon::Maximize:
        dl->AddRect(ImVec2(c.x - r, c.y - r), ImVec2(c.x + r + 1.0f, c.y + r + 1.0f), col, 0.0f, 0, t);
        break;
    case TitleIcon::Restore: {
        const f32 o = std::floor(r * 0.45f);
        dl->AddRect(ImVec2(c.x - r + o, c.y - r), ImVec2(c.x + r + 1.0f, c.y + r + 1.0f - o), col, 0.0f, 0, t);
        dl->AddRectFilled(ImVec2(c.x - r, c.y - r + o), ImVec2(c.x + r + 1.0f - o, c.y + r + 1.0f),
                          ImGui::GetColorU32(ImGuiCol_TitleBgActive));
        dl->AddRect(ImVec2(c.x - r, c.y - r + o), ImVec2(c.x + r + 1.0f - o, c.y + r + 1.0f), col, 0.0f, 0, t);
        break;
    }
    case TitleIcon::Close:
        dl->AddLine(ImVec2(c.x - r, c.y - r), ImVec2(c.x + r, c.y + r), col, t);
        dl->AddLine(ImVec2(c.x + r, c.y - r), ImVec2(c.x - r, c.y + r), col, t);
        break;
    case TitleIcon::Float: {
        // A panel lifted off: a frame, and an arrow leaving it up and right.
        const f32 o = std::floor(r * 0.5f);
        dl->AddRect(ImVec2(c.x - r, c.y - r + o), ImVec2(c.x + r + 1.0f - o, c.y + r + 1.0f), col, 0.0f, 0, t);
        dl->AddLine(ImVec2(c.x, c.y), ImVec2(c.x + r, c.y - r), col, t);
        dl->AddLine(ImVec2(c.x + r, c.y - r), ImVec2(c.x + r - o - 1.0f, c.y - r), col, t);
        dl->AddLine(ImVec2(c.x + r, c.y - r), ImVec2(c.x + r, c.y - r + o + 1.0f), col, t);
        break;
    }
    case TitleIcon::Dock:
        // A frame with its right third filled: the panel against the edge.
        dl->AddRect(ImVec2(c.x - r, c.y - r), ImVec2(c.x + r + 1.0f, c.y + r + 1.0f), col, 0.0f, 0, t);
        dl->AddRectFilled(ImVec2(c.x + r * 0.25f, c.y - r), ImVec2(c.x + r + 1.0f, c.y + r + 1.0f), col);
        break;
    case TitleIcon::DockLeft:
        dl->AddRect(ImVec2(c.x - r, c.y - r), ImVec2(c.x + r + 1.0f, c.y + r + 1.0f), col, 0.0f, 0, t);
        dl->AddRectFilled(ImVec2(c.x - r, c.y - r), ImVec2(c.x - r * 0.25f + 1.0f, c.y + r + 1.0f), col);
        break;
    }
}

void ToggleMaximized(WindowState& state, const ImGuiWindow* window) {
    if (state.maximized) {
        state.maximized = false;
        // Maximized by a call before it was ever seen: nothing to go back to.
        state.restore = state.restoreSize.x > 0.0f;
        return;
    }
    state.restorePos = window->Pos;
    state.restoreSize = window->SizeFull;
    state.maximized = true;
}

void Minimize(WindowState& state) {
    state.minimized = true;
    state.order = ++s_order;
    // The keys go back to the view rather than to a window nobody sees.
    ImGui::FocusWindow(nullptr);
}

/// What the next Begin asks for, kept on the display: a size no larger, and a
/// first place all of the window fits in.
void FitFirstPlace(const char* name, ImGuiID id, WindowState& state, bool fitsContents) {
    ImGuiContext& g = *GImGui;
    ImGuiNextWindowData& next = g.NextWindowData;
    ImGuiWindow* window = ImGui::FindWindowByID(id);
    ImVec2 size(0.0f, 0.0f);
    if ((next.HasFlags & ImGuiNextWindowDataFlags_HasSize) != 0) {
        const ImVec2 fitted = FitWindowSize(next.SizeVal);
        next.SizeVal = ImVec2(next.SizeVal.x > 0.0f ? fitted.x : 0.0f, next.SizeVal.y > 0.0f ? fitted.y : 0.0f);
        size = next.SizeVal;
    }
    if (window && !state.settling)
        return;
    ImVec2 pos;
    if (window) {
        // Its contents are measured now, and nothing of it has been seen yet.
        state.settling = false;
        size = ImGui::CalcWindowNextAutoFitSize(window);
        const bool asked = window->SetWindowPosVal.x != FLT_MAX;
        pos = asked ? ImVec2(window->SetWindowPosVal.x - window->SetWindowPosPivot.x * size.x,
                             window->SetWindowPosVal.y - window->SetWindowPosPivot.y * size.y)
                    : window->Pos;
    } else if (fitsContents) {
        state.settling = true;
        return;
    } else if (size.x <= 0.0f || size.y <= 0.0f || ImGui::FindWindowSettingsByID(ImHashStr(name)) != nullptr) {
        return;
    } else if ((next.HasFlags & ImGuiNextWindowDataFlags_HasPos) != 0) {
        pos = ImVec2(next.PosVal.x - next.PosPivotVal.x * size.x, next.PosVal.y - next.PosPivotVal.y * size.y);
    } else {
        // Where ImGui puts a window nobody places.
        const ImGuiViewport* vp = ImGui::GetMainViewport();
        pos = ImVec2(vp->Pos.x + 60.0f, vp->Pos.y + 60.0f);
    }
    const ImVec2 fitted = FitWindowPos(pos, size);
    if (fitted.x != pos.x || fitted.y != pos.y)
        ImGui::SetNextWindowPos(fitted, ImGuiCond_Always);
}

} // namespace

void SetWindowChrome(const WindowChromeText& text, const ImVec2& areaMin, const ImVec2& areaMax) {
    s_text = text;
    s_areaMin = areaMin;
    s_areaMax = areaMax;
}

bool TitleBarButton(const char* id, TitleIcon icon, i32 slot, const char* tooltip) {
    ImGuiContext& g = *GImGui;
    ImGuiWindow* window = g.CurrentWindow;
    if (!window || window->SkipItems || (window->Flags & ImGuiWindowFlags_NoTitleBar))
        return false;
    const ImGuiStyle& style = g.Style;
    const ImRect title = window->TitleBarRect();
    const f32 size = g.FontSize;
    const f32 step = size + style.ItemInnerSpacing.x;
    const ImVec2 at(title.Max.x - style.FramePadding.x - size - step * static_cast<f32>(slot),
                    title.Min.y + style.FramePadding.y);
    const ImRect bb(at, ImVec2(at.x + size, at.y + size));
    const ImGuiID bid = window->GetID(id);

    ImGui::PushClipRect(title.Min, title.Max, false);
    ImDrawList* dl = window->DrawList;
    // The title text runs to the bar's end when ImGui draws no buttons of its
    // own; the button's column is painted over it. The theme's inactive title
    // is see-through, so it goes down on the window's ground.
    const f32 border = std::max(window->WindowBorderSize, 1.0f);
    const ImVec2 coverMin(bb.Min.x - style.ItemInnerSpacing.x, title.Min.y + border);
    const ImVec2 coverMax(slot == 0 ? title.Max.x - border : bb.Max.x, title.Max.y);
    dl->AddRectFilled(coverMin, coverMax, ImGui::GetColorU32(ImGuiCol_WindowBg));
    dl->AddRectFilled(coverMin, coverMax, TitleColour(window));

    ImGui::ItemAdd(bb, bid, nullptr, ImGuiItemFlags_NoNav);
    bool hovered = false;
    bool held = false;
    const bool pressed = ImGui::ButtonBehavior(bb, bid, &hovered, &held);
    if (hovered || held)
        dl->AddRectFilled(bb.Min, bb.Max, ImGui::GetColorU32(held ? ImGuiCol_ButtonActive : ImGuiCol_ButtonHovered),
                          style.FrameRounding);
    DrawTitleIcon(dl, icon, bb, ImGui::GetColorU32(ImGuiCol_Text));
    ImGui::PopClipRect();
    if (hovered && !held && tooltip && tooltip[0] != '\0')
        ImGui::SetTooltip("%s", tooltip);
    return pressed;
}

bool TitleBarDoubleClicked() {
    const ImGuiContext& g = *GImGui;
    const ImGuiWindow* window = g.CurrentWindow;
    if (!window || (window->Flags & ImGuiWindowFlags_NoTitleBar) || !ImGui::IsMouseDoubleClicked(ImGuiMouseButton_Left))
        return false;
    // Not on a button: the buttons are items, which set the hovered id -- last
    // frame's too, for a button a host adds after this is read.
    return g.HoveredWindow == window && g.HoveredId == 0 && g.HoveredIdPreviousFrame == 0 &&
           window->TitleBarRect().Contains(g.IO.MousePos);
}

bool IsWindowMinimized(ImGuiID id) {
    const auto it = s_windows.find(id);
    return it != s_windows.end() && it->second.minimized;
}

bool IsWindowMaximized(ImGuiID id) {
    const auto it = s_windows.find(id);
    return it != s_windows.end() && it->second.maximized;
}

void SetWindowMaximized(ImGuiID id, bool maximized) {
    WindowState& state = s_windows[id];
    if (state.maximized != maximized) {
        const ImGuiWindow* window = ImGui::FindWindowByID(id);
        if (maximized && window) {
            state.restorePos = window->Pos;
            state.restoreSize = window->SizeFull;
        }
        state.maximized = maximized;
        state.restore = !maximized && state.restoreSize.x > 0.0f;
    }
}

void ForgetWindow(ImGuiID id) {
    s_windows.erase(id);
}

void SetWindowMinimized(ImGuiID id, bool minimized) {
    WindowState& state = s_windows[id];
    if (state.minimized == minimized)
        return;
    if (minimized) {
        Minimize(state);
    } else {
        state.minimized = false;
        state.focus = true;
    }
}

void HideNextWindow(const char* name) {
    // Decremented by Begin before it is read, so two hide one frame.
    if (ImGuiWindow* window = ImGui::FindWindowByName(name))
        window->HiddenFramesCanSkipItems = 2;
}

void ListInTray(const char* name, bool closable) {
    WindowState& state = s_windows[ImHashStr(name)];
    state.listedFrame = ImGui::GetFrameCount();
    state.title.assign(name, ImGui::FindRenderedTextEnd(name));
    state.closable = closable;
}

bool TakeTrayClose(ImGuiID id) {
    const auto it = s_windows.find(id);
    if (it == s_windows.end() || !it->second.closeRequested)
        return false;
    it->second.closeRequested = false;
    return true;
}

bool BeginToolWindow(const char* name, bool* open, ImGuiWindowFlags flags, u32 chrome) {
    const ImGuiID id = ImHashStr(name);
    WindowState& state = s_windows[id];
    flags |= ImGuiWindowFlags_NoCollapse;
    const bool sizes = (flags & (ImGuiWindowFlags_AlwaysAutoResize | ImGuiWindowFlags_NoResize)) == 0 &&
                       (chrome & ToolWindowChrome_NoMaximize) == 0;
    if ((chrome & ToolWindowChrome_NoMinimize) != 0)
        state.minimized = false;
    if (TakeTrayClose(id) && open) {
        *open = false;
        state.minimized = false;
        state.maximized = false;
    }
    if (state.minimized || (open && !*open)) {
        if (state.minimized)
            ListInTray(name, open != nullptr);
        HideNextWindow(name);
        ImGui::Begin(name, nullptr, flags);
        return false;
    }

    if (state.maximized && sizes) {
        const ImVec2 max(s_areaMax.x, std::max(s_areaMin.y + 1.0f, s_areaMax.y - s_trayHeight));
        ImGui::SetNextWindowPos(s_areaMin, ImGuiCond_Always);
        ImGui::SetNextWindowSize(ImVec2(s_areaMax.x - s_areaMin.x, max.y - s_areaMin.y), ImGuiCond_Always);
        flags |= ImGuiWindowFlags_NoMove | ImGuiWindowFlags_NoResize;
    } else if (state.restore) {
        ImGui::SetNextWindowPos(state.restorePos, ImGuiCond_Always);
        ImGui::SetNextWindowSize(state.restoreSize, ImGuiCond_Always);
        state.restore = false;
    }
    if (state.focus) {
        ImGui::SetNextWindowFocus();
        state.focus = false;
    }
    if (!state.maximized)
        FitFirstPlace(name, id, state, (flags & ImGuiWindowFlags_AlwaysAutoResize) != 0);
    if (!ImGui::Begin(name, nullptr, flags))
        return false;

    const ImGuiWindow* window = ImGui::GetCurrentWindow();
    i32 slot = 0;
    if (open && TitleBarButton("##chrome.close", TitleIcon::Close, slot++, s_text.close))
        *open = false;
    if (sizes && TitleBarButton("##chrome.maximize", state.maximized ? TitleIcon::Restore : TitleIcon::Maximize,
                                slot++, state.maximized ? s_text.restore : s_text.maximize))
        ToggleMaximized(state, window);
    if ((chrome & ToolWindowChrome_NoMinimize) == 0 &&
        TitleBarButton("##chrome.minimize", TitleIcon::Minimize, slot++, s_text.minimize))
        Minimize(state);
    if (sizes && TitleBarDoubleClicked())
        ToggleMaximized(state, window);
    return true;
}

void DrawWindowTray(const ImVec2& min, const ImVec2& max) {
    const i32 frame = ImGui::GetFrameCount();
    std::vector<std::pair<u64, ImGuiID>> listed;
    for (const auto& [id, state] : s_windows)
        if (state.minimized && state.listedFrame == frame)
            listed.emplace_back(state.order, id);
    if (listed.empty()) {
        s_trayHeight = 0.0f;
        return;
    }
    std::sort(listed.begin(), listed.end());

    const ImGuiStyle& style = ImGui::GetStyle();
    const f32 inset = style.ItemSpacing.y;
    const f32 room = std::max(max.x - min.x - inset * 4.0f, 1.0f);
    ImGui::SetNextWindowPos(ImVec2(min.x + inset, max.y - inset), ImGuiCond_Always, ImVec2(0.0f, 1.0f));
    constexpr ImGuiWindowFlags kFlags = ImGuiWindowFlags_NoDecoration | ImGuiWindowFlags_AlwaysAutoResize |
                                        ImGuiWindowFlags_NoSavedSettings | ImGuiWindowFlags_NoFocusOnAppearing |
                                        ImGuiWindowFlags_NoNav | ImGuiWindowFlags_NoMove | ImGuiWindowFlags_NoDocking;
    ImGui::PushStyleVar(ImGuiStyleVar_WindowPadding, ImVec2(inset, inset));
    if (ImGui::Begin("##windowtray", nullptr, kFlags)) {
        for (usize i = 0; i < listed.size(); ++i) {
            WindowState& state = s_windows[listed[i].second];
            ImGui::PushID(static_cast<int>(listed[i].second));
            // Wrapped onto a new row rather than off the edge.
            const f32 width = ImGui::CalcTextSize(state.title.c_str()).x + style.FramePadding.x * 2.0f;
            if (i > 0) {
                ImGui::SameLine();
                if (ImGui::GetCursorPosX() + width > room)
                    ImGui::NewLine();
            }
            if (ImGui::Button(state.title.c_str())) {
                state.minimized = false;
                state.focus = true;
            }
            if (ImGui::IsItemHovered() && s_text.trayRestore[0] != '\0')
                ImGui::SetTooltip("%s", s_text.trayRestore);
            if (ImGui::BeginPopupContextItem("##traymenu")) {
                if (ImGui::MenuItem(s_text.trayRestore)) {
                    state.minimized = false;
                    state.focus = true;
                }
                if (state.closable && ImGui::MenuItem(s_text.trayClose))
                    state.closeRequested = true;
                ImGui::EndPopup();
            }
            ImGui::PopID();
        }
        s_trayHeight = ImGui::GetWindowHeight() + inset;
    }
    ImGui::End();
    ImGui::PopStyleVar();
}

f32 WindowTrayHeight() {
    return s_trayHeight;
}

u32 MinimizedWindowCount() {
    // Listed this frame or the last: one closed while minimized is not waiting.
    const i32 frame = ImGui::GetFrameCount();
    u32 count = 0;
    for (const auto& [id, state] : s_windows)
        if (state.minimized && state.listedFrame >= frame - 1)
            ++count;
    return count;
}

void RestoreMinimizedWindows() {
    for (auto& [id, state] : s_windows)
        if (state.minimized) {
            state.minimized = false;
            state.focus = true;
        }
}

void ResetWindowPlacements() {
    for (auto& [id, state] : s_windows) {
        // Out of the view it filled, for a window that asks for no first size.
        if (ImGuiWindow* window = state.maximized && state.restoreSize.x > 0.0f ? ImGui::FindWindowByID(id) : nullptr) {
            ImGui::SetWindowPos(window, state.restorePos);
            ImGui::SetWindowSize(window, state.restoreSize);
        }
        state.minimized = false;
        state.maximized = false;
        state.restore = false;
    }
    // What the saved layout remembers goes (the sizes in imgui_saved_sizes.h
    // too), and every window takes the place it asks for on first use again.
    // One not up now is left out of the next save, or the file would keep its
    // old place for the next run.
    ImGuiContext& g = *GImGui;
    ImGui::ClearIniSettings();
    constexpr ImGuiCond kFirstUse = ImGuiCond_Once | ImGuiCond_FirstUseEver;
    for (ImGuiWindow* window : g.Windows) {
        if (window->Flags & ImGuiWindowFlags_ChildWindow)
            continue;
        window->SetWindowPosAllowFlags |= kFirstUse;
        window->SetWindowSizeAllowFlags |= kFirstUse;
        window->SetWindowCollapsedAllowFlags |= kFirstUse;
        if (!window->Active && !window->WasActive)
            window->Flags |= ImGuiWindowFlags_NoSavedSettings;
    }
    ImGui::MarkIniSettingsDirty();
}

} // namespace whiteout::flakes::ui

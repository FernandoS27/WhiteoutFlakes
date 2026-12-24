#include "imgui_saved_sizes.h"

#include "imgui_window_chrome.h"

#include <imgui_internal.h>

#include <algorithm>
#include <charconv>
#include <cmath>
#include <cstring>
#include <map>
#include <string>
#include <string_view>
#include <unordered_map>
#include <utility>
#include <vector>

namespace whiteout::flakes::ui {

namespace {

constexpr const char* kTypeName = "Flakes";
constexpr const char* kEntryName = "Sizes";
constexpr const char* kSectionsName = "Sections";
constexpr const char* kDisplayName = "Display";

/// What the section holds under a key: a window's size, or a pane's length in
/// `size.x`. An axis at 0 holds nothing.
struct Saved {
    ImVec2 size{0.0f, 0.0f};
    bool window = false;
    /// The axes the window fits to its contents, which are never saved.
    bool fitX = false;
    bool fitY = false;
};

/// A window's size the last frame it showed: a change between two frames in
/// a row is the user's drag.
struct Seen {
    ImVec2 size{0.0f, 0.0f};
    i32 frame = -1;
};

std::unordered_map<std::string, Saved> s_saved;
/// The sections open or closed against the way they come.
std::map<std::string, bool> s_sections;
std::unordered_map<ImGuiID, Seen> s_seen;
/// This display's scale, and in percent the one the loaded layout was made at:
/// 0 for one an older build saved, which is taken as it is.
f32 s_scale = 1.0f;
i32 s_loadedPercent = 0;
/// When the layout was last cleared: the windows up then go back to their
/// first sizes at once, as ImGui's own do.
i32 s_clearedFrame = -100;

bool JustCleared() {
    return ImGui::GetFrameCount() - s_clearedFrame <= 1;
}

/// Never too small for a title and a few rows.
ImVec2 MinWindowSize() {
    const ImGuiStyle& style = ImGui::GetStyle();
    return ImVec2(std::max(style.WindowMinSize.x, ImGui::GetFontSize() * 10.0f),
                  std::max(style.WindowMinSize.y, ImGui::GetFrameHeight() * 4.0f));
}

/// A display with less room than any window (a minimized one has none) fits
/// nothing: the size stays as asked.
f32 FitAxis(f32 v, f32 lo, f32 room) {
    return room < lo ? std::max(v, lo) : std::clamp(v, lo, room);
}

void ClearAll(ImGuiContext*, ImGuiSettingsHandler*) {
    s_saved.clear();
    s_sections.clear();
    s_clearedFrame = ImGui::GetFrameCount();
}

void* ReadOpen(ImGuiContext*, ImGuiSettingsHandler*, const char* name) {
    if (std::strcmp(name, kSectionsName) == 0)
        return &s_sections;
    if (std::strcmp(name, kDisplayName) == 0)
        return &s_loadedPercent;
    return std::strcmp(name, kEntryName) == 0 ? &s_saved : nullptr;
}

void ReadLine(ImGuiContext*, ImGuiSettingsHandler*, void* entry, const char* line) {
    const char* eq = std::strchr(line, '=');
    if (eq == nullptr || eq == line)
        return;
    if (entry == &s_sections) {
        if (eq[1] == '0' || eq[1] == '1')
            s_sections[std::string(line, eq)] = eq[1] == '1';
        return;
    }
    const char* end = eq + std::strlen(eq);
    if (entry == &s_loadedPercent) {
        i32 percent = 0;
        if (std::string_view(line, eq) == "Scale" && std::from_chars(eq + 1, end, percent).ec == std::errc{} &&
            percent >= 25 && percent <= 800)
            s_loadedPercent = percent;
        return;
    }
    int x = 0;
    int y = 0;
    const auto [next, ec] = std::from_chars(eq + 1, end, x);
    if (ec != std::errc{})
        return;
    const bool pair = next != end && *next == ',' && std::from_chars(next + 1, end, y).ec == std::errc{};
    // Past any display is no size; the fit to the display does the rest.
    constexpr int kMost = 1 << 15;
    const auto axis = [](int v) { return v > 0 && v < kMost ? static_cast<f32>(v) : 0.0f; };
    Saved& saved = s_saved[std::string(line, eq)];
    saved.window = pair;
    saved.size = ImVec2(axis(x), pair ? axis(y) : 0.0f);
}

void WriteAll(ImGuiContext*, ImGuiSettingsHandler* handler, ImGuiTextBuffer* out) {
    std::vector<const std::pair<const std::string, Saved>*> rows;
    for (const auto& row : s_saved)
        if (row.second.size.x > 0.0f || row.second.size.y > 0.0f)
            rows.push_back(&row);
    out->appendf("[%s][%s]\nScale=%d\n\n", handler->TypeName, kDisplayName,
                 static_cast<int>(std::lround(s_scale * 100.0f)));
    if (!s_sections.empty()) {
        out->appendf("[%s][%s]\n", handler->TypeName, kSectionsName);
        for (const auto& [key, open] : s_sections)
            out->appendf("%s=%d\n", key.c_str(), open ? 1 : 0);
        out->append("\n");
    }
    if (rows.empty())
        return;
    // In key order, so an unchanged layout writes the same text.
    std::sort(rows.begin(), rows.end(), [](const auto* a, const auto* b) { return a->first < b->first; });
    out->appendf("[%s][%s]\n", handler->TypeName, kEntryName);
    for (const auto* row : rows) {
        const int x = static_cast<int>(std::lround(row->second.size.x));
        if (row->second.window)
            out->appendf("%s=%d,%d\n", row->first.c_str(), x, static_cast<int>(std::lround(row->second.size.y)));
        else
            out->appendf("%s=%d\n", row->first.c_str(), x);
    }
    out->append("\n");
}

} // namespace

void RegisterSavedSizes(f32 displayScale) {
    s_scale = displayScale;
    if (ImGui::FindSettingsHandler(kTypeName))
        return;
    ImGuiSettingsHandler handler;
    handler.TypeName = kTypeName;
    handler.TypeHash = ImHashStr(kTypeName);
    handler.ClearAllFn = ClearAll;
    handler.ReadOpenFn = ReadOpen;
    handler.ReadLineFn = ReadLine;
    handler.WriteAllFn = WriteAll;
    ImGui::AddSettingsHandler(&handler);
}

ImVec2 FitWindowSize(ImVec2 size) {
    const ImVec2 room = ImGui::GetMainViewport()->WorkSize;
    const ImVec2 lo = MinWindowSize();
    return ImVec2(FitAxis(size.x, lo.x, room.x), FitAxis(size.y, lo.y, room.y));
}

ImVec2 FitWindowPos(ImVec2 pos, ImVec2 size) {
    const ImGuiViewport* vp = ImGui::GetMainViewport();
    const ImVec2 lo = MinWindowSize();
    const f32 w = std::max(size.x, lo.x);
    const f32 h = std::max(size.y, lo.y);
    return ImVec2(std::clamp(pos.x, vp->WorkPos.x, std::max(vp->WorkPos.x, vp->WorkPos.x + vp->WorkSize.x - w)),
                  std::clamp(pos.y, vp->WorkPos.y, std::max(vp->WorkPos.y, vp->WorkPos.y + vp->WorkSize.y - h)));
}

ImVec2 SetNextWindowSavedSize(const char* key, ImVec2 fallback, ImGuiCond cond) {
    Saved& saved = s_saved[key];
    saved.window = true;
    saved.fitX = fallback.x <= 0.0f;
    saved.fitY = fallback.y <= 0.0f;
    const ImVec2 fitted = FitWindowSize(ImVec2(saved.size.x > 0.0f ? saved.size.x : fallback.x,
                                               saved.size.y > 0.0f ? saved.size.y : fallback.y));
    const ImVec2 size(saved.fitX ? 0.0f : fitted.x, saved.fitY ? 0.0f : fitted.y);
    ImGui::SetNextWindowSize(size, JustCleared() ? ImGuiCond_Always : cond);
    return size;
}

void KeepWindowSize(const char* key) {
    const ImGuiWindow* window = ImGui::GetCurrentWindow();
    Seen& seen = s_seen[window->ID];
    const i32 frame = ImGui::GetFrameCount();
    const bool steady = seen.frame == frame - 1;
    const ImVec2 was = seen.size;
    seen.frame = frame;
    seen.size = window->SizeFull;
    // Filling the view is no size of its own, and the way back from it no
    // drag; nor is going back to the first size when the layout is cleared.
    if (IsWindowMaximized(window->ID)) {
        seen.frame = -1;
        return;
    }
    if (!steady || JustCleared())
        return;
    Saved& saved = s_saved[key];
    const bool x = !saved.fitX && std::abs(seen.size.x - was.x) >= 0.5f;
    const bool y = !saved.fitY && std::abs(seen.size.y - was.y) >= 0.5f;
    if (!x && !y)
        return;
    saved.window = true;
    saved.size = ImVec2(saved.fitX ? 0.0f : seen.size.x, saved.fitY ? 0.0f : seen.size.y);
    ImGui::MarkIniSettingsDirty();
}

f32 SavedLength(const char* key, f32 fallback, f32 min, f32 max) {
    const auto it = s_saved.find(key);
    const f32 length = it != s_saved.end() && it->second.size.x > 0.0f ? it->second.size.x : fallback;
    return std::clamp(length, min, std::max(min, max));
}

void SetSavedLength(const char* key, f32 length) {
    Saved& saved = s_saved[key];
    if (!saved.window && saved.size.x == length)
        return;
    saved.window = false;
    saved.size = ImVec2(length, 0.0f);
    ImGui::MarkIniSettingsDirty();
}

bool SavedOpen(const char* key, bool fallback) {
    const auto it = s_sections.find(key);
    return it != s_sections.end() ? it->second : fallback;
}

void SetSavedOpen(const char* key, bool open, bool fallback) {
    if (SavedOpen(key, fallback) == open)
        return;
    if (open == fallback)
        s_sections.erase(key);
    else
        s_sections[key] = open;
    ImGui::MarkIniSettingsDirty();
}

bool LayoutJustCleared() {
    return JustCleared();
}

bool FitSavedWindows() {
    ImGuiContext& g = *GImGui;
    const ImGuiViewport* vp = ImGui::GetMainViewport();
    const ImVec2 lo = MinWindowSize();
    if (vp->WorkSize.x < lo.x || vp->WorkSize.y < lo.y)
        return false;
    const f32 grown = s_loadedPercent > 0 ? s_scale * 100.0f / static_cast<f32>(s_loadedPercent) : 1.0f;
    s_loadedPercent = 0;
    for (auto& [key, saved] : s_saved)
        saved.size = ImVec2(saved.size.x * grown, saved.size.y * grown);
    for (ImGuiWindowSettings* s = g.SettingsWindows.begin(); s != nullptr; s = g.SettingsWindows.next_chunk(s)) {
        if (s->WantDelete || s->IsChild || (s->ViewportId != 0 && s->ViewportId != vp->ID))
            continue;
        ImVec2 size(s->Size.x * grown, s->Size.y * grown);
        if (size.x > 0.0f && size.y > 0.0f)
            size = FitWindowSize(size);
        // Kept relative to the viewport.
        const ImVec2 pos = FitWindowPos(ImVec2(vp->Pos.x + s->Pos.x * grown, vp->Pos.y + s->Pos.y * grown), size);
        s->Size = ImVec2ih(size);
        s->Pos = ImVec2ih(ImVec2(pos.x - vp->Pos.x, pos.y - vp->Pos.y));
    }
    return true;
}

} // namespace whiteout::flakes::ui

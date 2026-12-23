#include "ui/pick_lists.h"

#include "edit/anim_clip_read.h"
#include "edit/list_click.h"
#include "localization.h"
#include "ui/text_layout.h"
#include "ui/widgets.h"

#include <imgui_internal.h> // MixedValue, and the arrows kept from the navigation

#include <algorithm>
#include <cctype>
#include <cstdio>

namespace whiteout::flakes::ui {

namespace {

/// The fewest rows a drop-down is searched from, and the most it shows.
constexpr usize kSearchFrom = 10;
constexpr usize kMostRows = 14;

char Lower(char c) {
    return static_cast<char>(std::tolower(static_cast<unsigned char>(c)));
}

/// The drop-down that is open: one is at a time, so one is kept.
struct OpenSearch {
    char typed[96] = {};
    i32 at = -1;    ///< The row lit among those up, -1 until one is.
    i32 shown = 0;  ///< How many were up as of the last frame.
    i32 count = 0;  ///< The same, counted this frame.
    f32 widest = 0.0f;
    bool fresh = false;
    bool moved = false;
    bool enter = false;
} s_search;

/// A label's words, without the id after them.
std::string_view Words(const char* label) {
    const std::string_view all = label;
    return all.substr(0, all.find("##"));
}

} // namespace

bool NameMatches(std::string_view name, std::string_view typed) {
    const std::string plain = i18n::Unshape(name);
    return typed.empty() ||
           std::search(plain.begin(), plain.end(), typed.begin(), typed.end(),
                       [](char a, char b) { return Lower(a) == Lower(b); }) != plain.end();
}

// ---- The searched drop-down --------------------------------------------------

SearchCombo::SearchCombo(const char* label, const char* preview, usize rows, ImGuiComboFlags flags)
    : field_(rows >= kSearchFrom) {
    open_ = ImGui::BeginCombo(label, preview, flags | (field_ ? ImGuiComboFlags_HeightLargest : 0));
    if (!open_ || !field_)
        return;
    OpenSearch& s = s_search;
    if (ImGui::IsWindowAppearing()) {
        s = {};
        s.fresh = true;
        ImGui::SetKeyboardFocusHere();
    }
    const f32 em = ImGui::GetFontSize();
    const f32 width = std::clamp(s.widest + ImGui::GetStyle().ScrollbarSize + em,
                                 std::max(ImGui::GetContentRegionAvail().x, em * 14.0f), em * 32.0f);
    ImGui::SetNextItemWidth(width);
    s.enter = ImGui::InputTextWithHint("##search", i18n::tr("curves.search"), s.typed, sizeof(s.typed),
                                       ImGuiInputTextFlags_EnterReturnsTrue);
    s.moved = false;
    if (ImGui::IsItemEdited()) {
        s.at = 0;
        s.moved = true;
    }
    // The arrows are the rows' while the field has the keyboard, and not the
    // navigation's, which would take it out of the field.
    static const ImGuiID kOwner = ImHashStr("##searchCombo");
    for (const auto& [key, step] : {std::pair{ImGuiKey_DownArrow, 1}, std::pair{ImGuiKey_UpArrow, -1}}) {
        ImGui::SetKeyOwner(key, kOwner);
        if (s.shown > 0 && ImGui::IsKeyPressed(key, ImGuiInputFlags_Repeat, kOwner)) {
            s.at = std::clamp(s.at + step, 0, s.shown - 1);
            s.moved = true;
        }
    }
    s.count = 0;
    s.widest = 0.0f;
    const f32 height = ImGui::GetTextLineHeightWithSpacing() * static_cast<f32>(std::min(rows, kMostRows)) +
                       ImGui::GetStyle().ItemSpacing.y;
    ImGui::BeginChild("##rows", ImVec2(width, height));
}

SearchCombo::~SearchCombo() {
    if (!open_)
        return;
    if (field_) {
        if (s_search.count == 0)
            ImGui::TextDisabled("%s", i18n::tr("edit.list.none_found"));
        s_search.shown = s_search.count;
        s_search.fresh = false;
        ImGui::EndChild();
    }
    ImGui::EndCombo();
}

bool SearchCombo::Shows(const char* name) const {
    return !field_ || NameMatches(Words(name), s_search.typed);
}

bool SearchCombo::Row(const char* name, bool selected, bool enabled, f32 height, bool stay) {
    const ImGuiSelectableFlags plain = (enabled ? 0 : ImGuiSelectableFlags_Disabled) |
                                       (stay ? ImGuiSelectableFlags_NoAutoClosePopups : 0);
    if (!field_)
        return ImGui::Selectable(name, selected, plain, ImVec2(0.0f, height));
    OpenSearch& s = s_search;
    s.widest = std::max(s.widest, ImGui::CalcTextSize(name, nullptr, true).x);
    if (!Shows(name))
        return false;
    const i32 index = s.count++;
    if (s.fresh && selected)
        s.at = index;
    const bool lit = index == s.at;
    bool taken = ImGui::Selectable(name, selected, plain | (lit ? ImGuiSelectableFlags_Highlight : 0), ImVec2(0.0f, height));
    if (lit && (s.fresh || s.moved))
        ImGui::SetScrollHereY(0.5f);
    // Enter with nothing lit takes the first.
    taken = taken || (enabled && s.enter && (lit || (s.at < 0 && index == 0)));
    if (taken && !stay)
        ImGui::CloseCurrentPopup();
    return taken;
}

bool AnimationRows(SearchCombo& combo, const ::whiteout::models::wem::Document& document, std::span<const u32> clips,
                   u32& clip) {
    const u32 was = clip;
    for (const u32 c : clips) {
        if (c >= document.clips.size())
            continue;
        const std::string& name = document.clips[c].name;
        ImGui::PushID(static_cast<int>(c));
        if (combo.Row(name.empty() ? "-" : name.c_str(), c == was))
            clip = c;
        ImGui::PopID();
    }
    return clip != was;
}

bool AnimationCombo(const char* label, const char* preview, const ::whiteout::models::wem::Document& document,
                    const edit::TimelineClips& clips, u32& clip, const char* none) {
    const u32 was = clip;
    SearchCombo combo(label, preview, clips.animations.size() + clips.globalLoops.size());
    if (!combo)
        return false;
    if (none && combo.Row(none, was == ::whiteout::models::wem::kInvalidIndex))
        clip = ::whiteout::models::wem::kInvalidIndex;
    AnimationRows(combo, document, clips.animations, clip);
    if (std::any_of(clips.globalLoops.begin(), clips.globalLoops.end(),
                    [&](u32 c) { return c < document.clips.size() && combo.Shows(document.clips[c].name.c_str()); }))
        ImGui::SeparatorText(i18n::tr("timeline.global_loops"));
    AnimationRows(combo, document, clips.globalLoops, clip);
    return clip != was;
}

// ---- Boxes -------------------------------------------------------------------

void TickList::Begin() {
    rows_.clear();
    on_.clear();
    ticked_.reset();
    menu_ = false;
}

void TickList::Tick(const char* label, u32 id, bool on, bool mixed, bool offered) {
    if (!offered) {
        ImGui::BeginDisabled();
        ImGui::Checkbox(label, &on);
        ImGui::EndDisabled();
        return;
    }
    rows_.push_back(id);
    on_.push_back(on ? 1 : 0);
    ImGui::PushItemFlag(ImGuiItemFlags_MixedValue, mixed);
    bool value = on;
    if (ImGui::Checkbox(label, &value)) {
        // One standing for several takes them all in.
        on_.back() = value || mixed ? 1 : 0;
        ticked_ = id;
    }
    ImGui::PopItemFlag();
    menu_ = menu_ || (ImGui::IsItemHovered() && ImGui::IsMouseReleased(ImGuiMouseButton_Right));
}

std::optional<TickList::Change> TickList::End() {
    std::optional<Change> change;
    if (ticked_) {
        const usize at = static_cast<usize>(std::find(rows_.begin(), rows_.end(), *ticked_) - rows_.begin());
        change = Change{edit::ListTick(anchor_, *ticked_, ImGui::GetIO().KeyShift, rows_), on_[at] != 0};
    }
    if (menu_)
        ImGui::OpenPopup("##ticks");
    if (ImGui::BeginPopup("##ticks")) {
        if (ImGui::MenuItem(i18n::tr("edit.select_all")))
            change = Every(true);
        if (ImGui::MenuItem(i18n::tr("edit.select_none")))
            change = Every(false);
        ImGui::EndPopup();
    }
    return change;
}

void ApplyTicks(const TickList::Change& change, std::vector<u32>& list) {
    for (const u32 row : change.rows) {
        const auto at = std::find(list.begin(), list.end(), row);
        if (change.on && at == list.end())
            list.push_back(row);
        else if (!change.on && at != list.end())
            list.erase(at);
    }
    std::sort(list.begin(), list.end());
}

void SeveralPicked(usize picked, const char* name) {
    if (picked < 2)
        return;
    char line[256];
    i18n::Format(line, sizeof(line), "edit.list.several", static_cast<unsigned>(picked), name);
    WrappedTextDisabled(line);
}

// ---- The animations ----------------------------------------------------------

int FilterWithEvery(char* filter, usize size, const char* hintKey) {
    const ImGuiStyle& style = ImGui::GetStyle();
    const char* all = i18n::tr("edit.select_all");
    const char* none = i18n::tr("edit.select_none");
    const f32 buttons = ImGui::CalcTextSize(all).x + ImGui::CalcTextSize(none).x + style.FramePadding.x * 4.0f +
                        style.ItemInnerSpacing.x * 2.0f;
    ImGui::SetNextItemWidth(std::max(ImGui::GetContentRegionAvail().x - buttons, ImGui::GetFontSize() * 4.0f));
    // Two of these may stand in one panel, beside a search of the panel's own.
    ImGui::PushID(hintKey);
    ImGui::InputTextWithHint("##filter", i18n::tr(hintKey), filter, size);
    int pressed = -1;
    ImGui::SameLine(0.0f, style.ItemInnerSpacing.x);
    if (ImGui::Button(all))
        pressed = 1;
    ImGui::SameLine(0.0f, style.ItemInnerSpacing.x);
    if (ImGui::Button(none))
        pressed = 0;
    ImGui::PopID();
    return pressed;
}

AnimationChecklist::Result AnimationChecklist::Build(const char* id, std::span<const AnimationRow> rows,
                                                     std::vector<u32>& ticked, bool* all, u32 playing, f32 height,
                                                     const char* nameTip) {
    Result result;
    ImGui::PushID(id);
    const int every = FilterWithEvery(filter_, sizeof(filter_), "dialog.export.search");
    const bool whole = all != nullptr && *all;
    std::optional<TickList::Change> change;
    if (ImGui::BeginChild("##clips", ImVec2(0.0f, height), ImGuiChildFlags_Borders)) {
        ticks_.Begin();
        bool any = false;
        for (const AnimationRow& row : rows) {
            if (!NameMatches(row.name, filter_))
                continue;
            any = true;
            ImGui::PushID(static_cast<int>(row.clip));
            ticks_.Tick("##tick", row.clip,
                        whole || std::find(ticked.begin(), ticked.end(), row.clip) != ticked.end());
            ImGui::SameLine();
            char seconds[32];
            std::snprintf(seconds, sizeof(seconds), "%.2fs", static_cast<double>(row.seconds));
            const f32 room = ImGui::GetContentRegionAvail().x - ImGui::CalcTextSize(seconds).x -
                             ImGui::GetStyle().ItemSpacing.x;
            const std::string name = row.name.empty() ? "-" : std::string(row.name);
            if (PickRow(name.c_str(), row.clip == playing, ImGuiSelectableFlags_None,
                        ImVec2(std::max(room, 1.0f), 0.0f)))
                result.clicked = row.clip;
            if (nameTip)
                ImGui::SetItemTooltip("%s", i18n::tr(nameTip));
            ImGui::SameLine();
            RowQuiet(row.clip == playing, seconds);
            ImGui::PopID();
        }
        change = ticks_.End();
        if (!any)
            ImGui::TextDisabled("%s", i18n::tr("edit.list.none_found"));
    }
    ImGui::EndChild();
    if (every >= 0)
        change = ticks_.Every(every == 1);
    if (change) {
        if (whole) {
            ticked.clear();
            for (const AnimationRow& row : rows)
                ticked.push_back(row.clip);
            *all = false;
        }
        ApplyTicks(*change, ticked);
        result.changed = true;
    }
    ImGui::PopID();
    return result;
}

} // namespace whiteout::flakes::ui

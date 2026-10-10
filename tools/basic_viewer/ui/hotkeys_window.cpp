#include "ui/hotkeys_window.h"

#include "imgui_palette.h"
#include "imgui_window_chrome.h"
#include "localization.h"
#include "settings_ini.h"
#include "ui/ui_metrics.h"

#include <imgui.h>

#include <algorithm>
#include <cctype>
#include <cstdio>
#include <cstring>
#include <vector>

namespace whiteout::flakes {

namespace {

using hotkeys::Binding;
using hotkeys::Command;
using hotkeys::Hotkey;

constexpr ImVec4 kWarn{0.95f, 0.6f, 0.35f, 1.0f};

constexpr const char* kGroupKeys[] = {
    "hotkey.group.general",   "hotkey.group.transform", "hotkey.group.view",
    "hotkey.group.selection", "hotkey.group.levels",    "hotkey.group.animation",
    "hotkey.group.mesh",      "hotkey.group.uv",        "hotkey.group.skin",
    "hotkey.group.physics",   "hotkey.group.effects",   "hotkey.group.workshop",
    "hotkey.group.normals",
};
static_assert(std::size(kGroupKeys) == static_cast<usize>(hotkeys::Group::Count));

struct Place {
    u16 bit;
    const char* key;
};
constexpr Place kPlaces[] = {
    {hotkeys::kPreview, "ribbon.mode.preview"}, {hotkeys::kNodes, "ribbon.mode.nodes"},
    {hotkeys::kMesh, "ribbon.mode.mesh"},       {hotkeys::kUv, "ribbon.mode.uv"},
    {hotkeys::kSkin, "ribbon.mode.skin"},       {hotkeys::kMaterials, "ribbon.mode.materials"},
    {hotkeys::kAnimations, "ribbon.mode.animations"}, {hotkeys::kProfiles, "ribbon.mode.profiles"},
    {hotkeys::kWorkshop, "ribbon.mode.workshop"}, {hotkeys::kPhysics, "ribbon.mode.physics"},
    {hotkeys::kEffects, "ribbon.mode.effects"}, {hotkeys::kNormals, "ribbon.mode.normals"},
    {hotkeys::kFly, "hotkeys.where.fly"},
};

std::string CommandName(Hotkey hotkey) {
    return i18n::tr((std::string("hotkey.") + hotkeys::Info(hotkey).name).c_str());
}

std::string Where(u16 scope) {
    if (scope == hotkeys::kEverywhere)
        return i18n::tr("hotkeys.where.everywhere");
    std::string s;
    for (const Place& p : kPlaces)
        if (scope & p.bit)
            s += (s.empty() ? "" : ", ") + std::string(i18n::tr(p.key));
    return s;
}

std::string Lower(std::string s) {
    std::transform(s.begin(), s.end(), s.begin(),
                   [](char c) { return static_cast<char>(std::tolower(static_cast<unsigned char>(c))); });
    return s;
}

/// Whether a key of @p hotkey answers the search: "x" is the X key alone, not
/// every chord with an x in it; longer text ("ctrl", "shift+p") is a part.
bool BoundTo(Hotkey hotkey, const std::string& filter) {
    for (const Binding& b : hotkeys::Bindings(hotkey)) {
        const std::string label = Lower(hotkeys::Label(b));
        if (filter.size() == 1 ? label == filter : label.find(filter) != std::string::npos)
            return true;
#if defined(__APPLE__)
        // The label is glyphs there; "cmd" and "control" are what gets typed.
        std::string words = Lower(hotkeys::Text(b));
        for (const auto& [from, to] : {std::pair{"super+", "control+"}, std::pair{"ctrl+", "cmd+"}})
            if (const usize at = words.find(from); at != std::string::npos)
                words.replace(at, std::strlen(from), to);
        if (filter.size() > 1 && words.find(filter) != std::string::npos)
            return true;
#endif
    }
    return false;
}

/// Keys a binding can be: not the modifiers themselves, the locks or the
/// mouse and gamepad, which ImGui also names.
bool Bindable(ImGuiKey key) {
    if (key >= ImGuiKey_LeftCtrl && key <= ImGuiKey_Menu)
        return false;
    if (key == ImGuiKey_CapsLock || key == ImGuiKey_ScrollLock || key == ImGuiKey_NumLock)
        return false;
    return key < ImGuiKey_GamepadStart;
}

bool IsLetterOrDigit(ImGuiKey key) {
    return (key >= ImGuiKey_0 && key <= ImGuiKey_9) || (key >= ImGuiKey_A && key <= ImGuiKey_Z);
}

} // namespace

void HotkeysWindow::StopListening() {
    listening_ = Hotkey::Count;
    hotkeys::SetCapturing(false);
}

bool HotkeysWindow::Listen() {
    const ImGuiIO& io = ImGui::GetIO();
    // Alt is the orbit camera's, so no command can be under it.
    if (io.KeyAlt)
        return false;
    for (i32 k = ImGuiKey_NamedKey_BEGIN; k < ImGuiKey_NamedKey_END; ++k) {
        const ImGuiKey key = static_cast<ImGuiKey>(k);
        if (!Bindable(key) || !ImGui::IsKeyPressed(key, false))
            continue;
        const ImGuiKeyChord mods = hotkeys::BindingModsHeld();
        Binding binding{key | mods, 0};
        // A punctuation key is kept as the character it typed, so the binding
        // follows the keyboard layout as the transport's defaults do.
        if (!hotkeys::Info(listening_).held && (mods & ~ImGuiMod_Shift) == 0 && !IsLetterOrDigit(key))
            for (const ImWchar typed : io.InputQueueCharacters)
                if (typed > ' ' && typed < 0x7F && !std::isalnum(static_cast<int>(typed)))
                    binding = Binding{ImGuiKey_None, static_cast<char>(typed)};
        std::vector<Binding> bindings(hotkeys::Bindings(listening_).begin(), hotkeys::Bindings(listening_).end());
        if (slot_ < bindings.size())
            bindings[slot_] = binding;
        else
            bindings.push_back(binding);
        // The same key twice is one binding.
        for (usize i = 0; i < bindings.size(); ++i)
            for (usize j = bindings.size(); j-- > i + 1;)
                if (bindings[j] == bindings[i])
                    bindings.erase(bindings.begin() + static_cast<std::ptrdiff_t>(j));
        hotkeys::SetBindings(listening_, std::move(bindings));
        hotkeys::Save(SettingsIniPath());
        return true;
    }
    return false;
}

void HotkeysWindow::Build() {
    if (!open_) {
        if (listening_ != Hotkey::Count)
            StopListening();
        return;
    }
    const bool listening = listening_ != Hotkey::Count;
    ImGui::SetNextWindowSize(ImVec2(ui::kHotkeysWindowWidth, ui::kHotkeysWindowHeight), ImGuiCond_FirstUseEver);
    // No keyboard navigation while a key is awaited: Enter or Space would also
    // press the focused button, which is the one that started listening.
    const bool shown = ui::BeginToolWindow(i18n::tr("hotkeys.title"), &open_,
                                           listening ? ImGuiWindowFlags_NoNav : ImGuiWindowFlags_None);
    if (listening && Listen())
        StopListening();
    if (!shown) {
        ImGui::End();
        return;
    }

    ImGui::TextWrapped("%s", i18n::tr("hotkeys.intro"));
    char buffer[128];
    std::snprintf(buffer, sizeof(buffer), "%s", filter_.c_str());
    ImGui::SetNextItemWidth(-ImGui::CalcTextSize(i18n::tr("hotkeys.reset_all")).x -
                            ImGui::GetStyle().FramePadding.x * 2.0f - ImGui::GetStyle().ItemSpacing.x);
    if (ImGui::InputTextWithHint("##hotkeyfilter", i18n::tr("hotkeys.search"), buffer, sizeof(buffer)))
        filter_ = buffer;
    ImGui::SameLine();
    if (ImGui::Button(i18n::tr("hotkeys.reset_all"))) {
        StopListening();
        hotkeys::ResetAll();
        hotkeys::Save(SettingsIniPath());
    }
    if (listening_ != Hotkey::Count) {
        ImGui::TextColored(ui::ChromeInk(kWarn), "%s", i18n::tr("hotkeys.listening"));
        ImGui::SameLine();
        if (ImGui::SmallButton(i18n::tr("app.cancel")))
            StopListening();
    }
    ImGui::Separator();

    ImGui::BeginChild("##hotkeyrows");
    const std::string filter = Lower(filter_);
    for (usize g = 0; g < static_cast<usize>(hotkeys::Group::Count); ++g) {
        std::vector<const Command*> rows;
        for (const Command& c : hotkeys::Commands()) {
            if (static_cast<usize>(c.group) != g)
                continue;
            // One character is a key being looked up, not a word.
            const bool named = filter.size() > 1 && Lower(CommandName(c.id)).find(filter) != std::string::npos;
            if (!filter.empty() && !named && !BoundTo(c.id, filter))
                continue;
            rows.push_back(&c);
        }
        if (rows.empty())
            continue;
        if (!ImGui::CollapsingHeader(i18n::tr(kGroupKeys[g]), ImGuiTreeNodeFlags_DefaultOpen))
            continue;
        constexpr ImGuiTableFlags kFlags = ImGuiTableFlags_RowBg | ImGuiTableFlags_BordersInnerH |
                                           ImGuiTableFlags_SizingStretchProp;
        if (ImGui::BeginTable(kGroupKeys[g], 3, kFlags)) {
            ImGui::TableSetupColumn(i18n::tr("hotkeys.column.command"), ImGuiTableColumnFlags_WidthStretch, 1.0f);
            ImGui::TableSetupColumn(i18n::tr("hotkeys.column.keys"), ImGuiTableColumnFlags_WidthStretch, 1.3f);
            ImGui::TableSetupColumn(i18n::tr("hotkeys.column.where"), ImGuiTableColumnFlags_WidthStretch, 0.8f);
            ImGui::TableHeadersRow();
            for (const Command* c : rows)
                BuildRow(*c);
            ImGui::EndTable();
        }
    }
    ImGui::EndChild();
    ImGui::End();
}

void HotkeysWindow::BuildRow(const Command& command) {
    ImGui::PushID(command.name);
    ImGui::TableNextRow();
    ImGui::TableNextColumn();
    ImGui::AlignTextToFramePadding();
    ImGui::TextUnformatted(CommandName(command.id).c_str());
    if (command.held && ImGui::IsItemHovered())
        ImGui::SetTooltip("%s", i18n::tr("hotkeys.held.tip"));

    ImGui::TableNextColumn();
    const std::vector<Binding> bindings(hotkeys::Bindings(command.id).begin(), hotkeys::Bindings(command.id).end());
    // Two bindings and the + side by side, however narrow the column is.
    const ImGuiStyle& style = ImGui::GetStyle();
    const f32 w = std::min(ui::kHotkeyButtonWidth, (ImGui::GetContentRegionAvail().x - ImGui::GetFrameHeight() -
                                                    style.ItemSpacing.x * 2.0f) * 0.5f);
    std::vector<Hotkey> clashes;
    for (usize i = 0; i <= bindings.size(); ++i) {
        const bool waiting = listening_ == command.id && slot_ == i;
        const bool adding = i == bindings.size();
        // One empty slot for a new binding, and a second only once the first
        // is taken.
        if (adding && !waiting && bindings.size() >= 2)
            break;
        if (i != 0)
            ImGui::SameLine();
        ImGui::PushID(static_cast<int>(i));
        std::string label = waiting ? std::string(i18n::tr("hotkeys.press")) : adding ? "+" : hotkeys::Label(bindings[i]);
        if (waiting)
            ImGui::PushStyleColor(ImGuiCol_Button, ImGui::GetStyleColorVec4(ImGuiCol_ButtonActive));
        if (ImGui::Button(label.c_str(), ImVec2(adding && !waiting ? 0.0f : w, 0.0f))) {
            if (waiting) {
                StopListening();
            } else {
                listening_ = command.id;
                slot_ = i;
                hotkeys::SetCapturing(true);
            }
        }
        if (waiting)
            ImGui::PopStyleColor();
        if (!adding) {
            if (ImGui::IsItemClicked(ImGuiMouseButton_Right)) {
                std::vector<Binding> rest = bindings;
                rest.erase(rest.begin() + static_cast<std::ptrdiff_t>(i));
                hotkeys::SetBindings(command.id, std::move(rest));
                hotkeys::Save(SettingsIniPath());
                StopListening();
            }
            if (ImGui::IsItemHovered())
                ImGui::SetTooltip("%s", i18n::tr("hotkeys.binding.tip"));
            for (const Hotkey other : hotkeys::Conflicts(command.id, bindings[i]))
                if (std::find(clashes.begin(), clashes.end(), other) == clashes.end())
                    clashes.push_back(other);
        } else if (ImGui::IsItemHovered() && !waiting) {
            ImGui::SetTooltip("%s", i18n::tr("hotkeys.add.tip"));
        }
        ImGui::PopID();
    }
    if (!hotkeys::IsDefault(command.id)) {
        ImGui::SameLine();
        if (ImGui::SmallButton(i18n::tr("hotkeys.reset"))) {
            hotkeys::ResetBindings(command.id);
            hotkeys::Save(SettingsIniPath());
        }
        if (ImGui::IsItemHovered()) {
            std::string defaults;
            for (const Binding& b : hotkeys::Defaults(command.id))
                defaults += (defaults.empty() ? "" : ", ") + hotkeys::Label(b);
            char tip[256];
            std::snprintf(tip, sizeof(tip), i18n::tr("hotkeys.reset.tip"),
                          defaults.empty() ? i18n::tr("hotkey.none") : defaults.c_str());
            ImGui::SetTooltip("%s", tip);
        }
    }
    if (!clashes.empty()) {
        std::string names;
        for (const Hotkey other : clashes)
            names += (names.empty() ? "" : ", ") + CommandName(other);
        char line[512];
        std::snprintf(line, sizeof(line), i18n::tr("hotkeys.conflict"), names.c_str());
        ImGui::PushStyleColor(ImGuiCol_Text, ui::ChromeInk(kWarn));
        ImGui::TextWrapped("%s", line);
        ImGui::PopStyleColor();
    }

    ImGui::TableNextColumn();
    ImGui::AlignTextToFramePadding();
    ImGui::TextDisabled("%s", Where(command.scope).c_str());
    ImGui::PopID();
}

} // namespace whiteout::flakes

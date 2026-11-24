#include "edit/sc2_events.h"

#include "edit/game_names.h"

#include <algorithm>
#include <cctype>
#include <charconv>
#include <cstdio>
#include <cstdlib>
#include <optional>

namespace whiteout::flakes::edit {

namespace {

/// What each event does and what its option holds, as StarCraft II 4.8's
/// event handler reads it. The examples are the shipped files' own spellings
/// (the `[.m3-carry]` census's `events` dump), or the handler's grammar where
/// no file ships one.
struct Sc2EventRow {
    std::string_view event;
    const char* tipKey;
    std::string_view example;
    Sc2OptionKind kind = Sc2OptionKind::Free;
    /// Does nothing with no option: the handler returns, or finds nothing.
    bool needed = false;
};

constexpr Sc2EventRow kRows[] = {
    {"Evt_Sound", "edit.sc2event.sound.tip", "Terran_ExplosionLarge", Sc2OptionKind::Sound, true},
    {"Evt_Simulate", "edit.sc2event.simulate.tip", ""},
    {"Evt_Splat", "edit.sc2event.splat.tip", "Splat_ProtossBuildingDeath.m3", Sc2OptionKind::Splat, true},
    {"Evt_Spawn", "edit.sc2event.spawn.tip", "Assets/Units/Zerg/Broodling/Broodling.m3", Sc2OptionKind::Model, true},
    {"Evt_FootPrintLeft", "edit.sc2event.footprint.tip", ""},
    {"Evt_FootPrintRight", "edit.sc2event.footprint.tip", ""},
    {"Evt_Impact", "edit.sc2event.impact.tip", ""},
    {"Evt_FallIntoWater", "edit.sc2event.impact.tip", ""},
    {"Evt_Light", "edit.sc2event.light.tip", "CutsceneTerran07 0", Sc2OptionKind::Light, true},
    {"Evt_Fade", "edit.sc2event.fade.tip", "OUT 0 FF000000", Sc2OptionKind::Fade, true},
    {"Evt_Fog", "edit.sc2event.fog.tip", "In 30 808080 70 0", Sc2OptionKind::Fog, true},
    {"Evt_RTT", "edit.sc2event.rtt.tip", "PT15_Cam_Reflection 1", Sc2OptionKind::Camera, true},
    {"Evt_MoviePlay", "edit.sc2event.movie.tip", "SM_PT05_TV.ogv", Sc2OptionKind::Video},
    {"Evt_MoviePause", "edit.sc2event.movie.tip", "SM_PT05_TV.ogv", Sc2OptionKind::Video},
    {"Evt_MovieRestart", "edit.sc2event.movie.tip", "SM_PT05_TV.ogv", Sc2OptionKind::Video},
    {"Evt_SeqBegin", "edit.sc2event.seq_begin.tip", ""},
};

/// What the game knows but no artist should key: the end marker the export
/// writes itself, an event the handler does nothing with, and one that reads
/// the model data's event list at index -1 for a key from a file.
constexpr std::string_view kNotOffered[] = {"Evt_SeqEnd", "Evt_AtRest", "Evt_ModelData"};

const Sc2EventRow* RowOf(std::string_view event) {
    for (const Sc2EventRow& row : kRows)
        if (row.event == event)
            return &row;
    return nullptr;
}

/// @p option's words, as the game's handlers split it: on spaces, a run of
/// them one gap (`CutsceneTerran18  0` ships).
std::vector<std::string_view> Words(std::string_view option) {
    std::vector<std::string_view> words;
    for (usize at = 0; at < option.size();) {
        const usize end = std::min(option.find(' ', at), option.size());
        if (end > at)
            words.push_back(option.substr(at, end - at));
        at = end + 1;
    }
    return words;
}

bool SameWord(std::string_view a, std::string_view b) {
    return a.size() == b.size() && std::equal(a.begin(), a.end(), b.begin(), [](char x, char y) {
               return std::tolower(static_cast<unsigned char>(x)) == std::tolower(static_cast<unsigned char>(y));
           });
}

std::optional<u32> Number(std::string_view word, int base = 10) {
    u32 value = 0;
    const auto [end, error] = std::from_chars(word.data(), word.data() + word.size(), value, base);
    if (error != std::errc{} || end != word.data() + word.size())
        return std::nullopt;
    return value;
}

// strtof, not from_chars: floating-point from_chars needs macOS 26's libc++.
f32 Real(std::string_view word) {
    return std::strtof(std::string(word).c_str(), nullptr);
}

std::string Spelled(const char* format, auto... values) {
    char text[160];
    std::snprintf(text, sizeof(text), format, values...);
    return text;
}

/// @p name with @p event taken off its front where it begins with it, and the
/// space after; null where it does not.
std::optional<std::string> SuffixAfter(const std::string& name, std::string_view event) {
    if (event.empty() || name.compare(0, event.size(), event) != 0)
        return std::nullopt;
    if (name.size() == event.size())
        return std::string();
    if (name[event.size()] != ' ')
        return std::nullopt;
    return name.substr(event.size());
}

} // namespace

std::vector<std::string_view> Sc2OfferedEvents(wem::ProfileId profile) {
    std::vector<std::string_view> out;
    for (const char* name : GameNames(profile, GameNameList::Events))
        if (std::find(std::begin(kNotOffered), std::end(kNotOffered), std::string_view(name)) == std::end(kNotOffered))
            out.emplace_back(name);
    return out;
}

const char* Sc2EventTipKey(std::string_view event) {
    const Sc2EventRow* row = RowOf(event);
    return row ? row->tipKey : nullptr;
}

std::string_view Sc2EventOptionExample(std::string_view event) {
    const Sc2EventRow* row = RowOf(event);
    return row ? row->example : std::string_view();
}

Sc2OptionKind Sc2OptionKindOf(std::string_view event) {
    const Sc2EventRow* row = RowOf(event);
    return row ? row->kind : Sc2OptionKind::Free;
}

bool Sc2OptionNeeded(std::string_view event) {
    const Sc2EventRow* row = RowOf(event);
    return row && row->needed;
}

Sc2Fog ParseSc2Fog(std::string_view option) {
    const std::vector<std::string_view> words = Words(option);
    Sc2Fog fog;
    fog.in = words.empty() || SameWord(words[0], "IN");
    if (!fog.in)
        return fog;
    if (words.size() > 1)
        fog.density = Real(words[1]);
    if (words.size() > 2)
        fog.rgb = Number(words[2], 16).value_or(fog.rgb) & 0xFFFFFFu;
    if (words.size() > 3)
        fog.falloff = Real(words[3]);
    if (words.size() > 4)
        fog.height = Real(words[4]);
    return fog;
}

std::string FormatSc2Fog(const Sc2Fog& fog) {
    if (!fog.in)
        return "Out";
    return Spelled("In %g %06X %g %g", static_cast<double>(fog.density), fog.rgb, static_cast<double>(fog.falloff),
                   static_cast<double>(fog.height));
}

Sc2RttPick ParseSc2Rtt(std::string_view option) {
    const std::vector<std::string_view> words = Words(option);
    Sc2RttPick rtt;
    if (!words.empty())
        rtt.camera = std::string(words[0]);
    if (words.size() > 1)
        rtt.channel = std::clamp(Number(words[1]).value_or(1), 1u, kSc2RttChannels);
    return rtt;
}

std::string FormatSc2Rtt(const Sc2RttPick& rtt) {
    return rtt.camera.empty() ? std::string() : rtt.camera + Spelled(" %u", rtt.channel);
}

std::string Sc2AssetPath(std::string_view listed) {
    // `/assets/`, not `assets/`: the mod's own folder is `base.sc2assets`.
    if (const usize at = listed.find("/assets/"); at != std::string_view::npos)
        return std::string(listed.substr(at + 1));
    return std::string(listed);
}

std::vector<std::string> Sc2ModelCameras(const wem::NodeTree& tree) {
    std::vector<std::string> cameras;
    for (const wem::Node& node : tree.nodes)
        if (node.kind == wem::NodeKind::Camera && !node.removed && !node.name.empty() &&
            std::find(cameras.begin(), cameras.end(), node.name) == cameras.end())
            cameras.push_back(node.name);
    return cameras;
}

std::vector<std::string> Sc2ModelVideos(const wem::Document& document) {
    std::vector<std::string> videos;
    for (const wem::TextureRef& texture : document.textures) {
        const std::string_view path = texture.path;
        if (path.size() < 4 || !SameWord(path.substr(path.size() - 4), ".ogv"))
            continue;
        const usize slash = path.find_last_of("/\\");
        std::string name(slash == std::string_view::npos ? path : path.substr(slash + 1));
        if (std::find(videos.begin(), videos.end(), name) == videos.end())
            videos.push_back(std::move(name));
    }
    return videos;
}

std::string Sc2EventNodeName(const wem::NodeTree& tree, std::string_view event) {
    if (!NodeNameTaken(tree, event))
        return std::string(event);
    for (u32 n = 1;; ++n) {
        char number[16];
        std::snprintf(number, sizeof(number), " %02u", n);
        std::string name = std::string(event) + number;
        if (!NodeNameTaken(tree, name))
            return name;
    }
}

NodeProps WithSc2Event(const wem::NodeTree& tree, u32 node, std::string event, std::string option) {
    NodeProps props = CaptureNodeProps(tree, node);
    auto* payload = std::get_if<wem::EventPayload>(&props.payload);
    if (!payload)
        return props;
    // Read before the payload moves under it: `Evt_Sound 01` follows a new
    // event with its number, a name of the user's own stays.
    const std::optional<std::string> rest = SuffixAfter(props.name, payload->sc2Event);
    if (rest && !event.empty() && event != payload->sc2Event) {
        props.name = event + *rest;
        // Another node's name already: the next number free.
        if (NodeNameTaken(tree, props.name))
            props.name = Sc2EventNodeName(tree, event);
    }
    payload->sc2Event = std::move(event);
    payload->sc2Option = std::move(option);
    return props;
}

std::string Sc2EventBrief(const wem::Node& node) {
    const auto* event = std::get_if<wem::EventPayload>(&node.payload);
    if (!event || event->sc2Event.empty())
        return {};
    return event->sc2Option.empty() ? event->sc2Event : event->sc2Event + "  " + event->sc2Option;
}

} // namespace whiteout::flakes::edit

// An event node's form: Warcraft III's codes and StarCraft II's events, with
// their pickers (node_fields.h).

#include "ui/services/node_fields.h"

#include "app/storage_explorer_host.h"
#include "app/viewer_app.h"
#include "documents/document_manager.h"
#include "edit/anim_events.h"
#include "edit/edit_document.h"
#include "edit/edit_session.h"
#include "edit/event_objects.h"
#include "edit/facefx_edit.h"
#include "edit/sc2_effect_fields.h"
#include "edit/sc2_events.h"
#include "export/texture_io.h"
#include "imgui_palette.h"
#include "io/file_content_provider.h"
#include "io/load_task.h"
#include "io/progress.h"
#include "io/sc2/sc2_event_data.h"
#include "session/storage_session.h"
#include "texture_thumbnail_cache.h"
#include "ui/form_kit.h"
#include "ui/sc2_forces_form.h"
#include "ui/services/curve_editor.h"
#include "ui/services/node_overlay.h"
#include "ui/text_layout.h"
#include "ui/ui_context.h"
#include "whiteout/flakes/content_provider.h"

#include <imgui.h>
#include <imgui_internal.h>
#include <imgui_stdlib.h>

#include <algorithm>
#include <cfloat>
#include <cmath>
#include <cstdio>
#include <cstring>
#include <memory>
#include <optional>
#include <span>
#include <string>
#include <utility>

namespace whiteout::flakes {

namespace wem = ::whiteout::models::wem;

namespace {

using form_kit::T;

} // namespace

/// The lists of one install, by the key of the install and game they were
/// read for; held weakly by the read, which may land after the panel is gone.
struct NodeInspector::Sc2Lists {
    std::string key;
    bool reading = false;
    std::shared_ptr<const io::Sc2EventLists> lists;
};

void NodeInspector::Fields::Event(const wem::EventPayload& event) {
    ImGui::PushID("event");
    // By value: a pick replaces the payload these were read from.
    const wem::EventCategory category = event.category;
    const std::string code = event.code;
    const bool playsMixed = spread_.Mixed(&event.category, sizeof(event.category));
    const bool codeMixed = spread_.Mixed(&event.code, sizeof(event.code));
    const ImVec4 warn = ImGui::GetStyleColorVec4(ImGuiCol_PlotHistogram);
    const auto set = [&](wem::EventCategory to, std::string which) {
        edit::NodePropsEdit edit =
            edit::SetNodeProps(tree_, node_, edit::WithEvent(tree_, node_, to, std::move(which)));
        spread_.Touch(&event.category, sizeof(event.category));
        panel_.CommitForm(session_, tree_, std::move(edit));
    };

    static constexpr wem::EventCategory kOffered[] = {
        wem::EventCategory::Sound,      wem::EventCategory::Splat,     wem::EventCategory::Footprint,
        wem::EventCategory::UberSplat,  wem::EventCategory::SpawnModel, wem::EventCategory::MorphShow,
        wem::EventCategory::MorphHide,  wem::EventCategory::None,
    };
    if (ImGui::BeginCombo(T("edit.event.plays"), playsMixed ? ui::kMixed : T(edit::EventCategoryKey(category)))) {
        for (const wem::EventCategory offered : kOffered) {
            const std::string tip = std::string(edit::EventCategoryKey(offered)) + ".tip";
            const bool now = offered == category && !playsMixed;
            if (ImGui::Selectable(T(edit::EventCategoryKey(offered)), now) && !now) {
                // The code stays where the new category's table has it too:
                // blood is a splat and a spawned model under one code.
                const std::optional<io::EventTable> to = edit::EventTableOf(offered);
                const bool kept = to ? edit::FindEventRow(edit::EventRows(*to), code) != nullptr
                                     : offered != wem::EventCategory::None &&
                                           !edit::EventTableOf(category).has_value();
                set(offered, kept ? code : std::string());
                panel_.eventPick_ = to.has_value() && !kept;
            }
            if (ImGui::IsItemHovered(ImGuiHoveredFlags_DelayShort))
                ImGui::SetTooltip("%s", T(tip.c_str()));
        }
        ImGui::EndCombo();
    }
    // Which one is a question of what they play.
    if (playsMixed) {
        ImGui::PopID();
        return;
    }

    const std::optional<io::EventTable> table = edit::EventTableOf(category);
    const std::vector<io::EventRow>* rows = table ? &edit::EventRows(*table) : nullptr;
    const io::EventRow* row = rows ? edit::FindEventRow(*rows, code) : nullptr;
    if (rows) {
        PickerLook look;
        look.mixed = codeMixed;
        EventPicker(look, *rows, row, category, code, set);
    }

    if (category != wem::EventCategory::None) {
        // The code as it is written, for one no table lists.
        const std::string held = codeMixed ? std::string() : code;
        if (panel_.eventCodeNode_ != node_ || (!ImGui::IsAnyItemActive() && panel_.eventCode_ != held)) {
            panel_.eventCodeNode_ = node_;
            panel_.eventCode_ = held;
        }
        ImGui::InputTextWithHint(T("edit.event.code"), codeMixed ? ui::kMixed : "", &panel_.eventCode_);
        if (ImGui::IsItemDeactivatedAfterEdit() && panel_.eventCode_ != held)
            set(category, panel_.eventCode_);
        if (ImGui::IsItemHovered(ImGuiHoveredFlags_DelayNormal))
            ImGui::SetTooltip("%s", T(table ? "edit.event.code.tip" : "edit.event.code.morph.tip"));
    }

    // What the pick comes to in the game.
    if (category == wem::EventCategory::None) {
        ImGui::PushStyleColor(ImGuiCol_Text, ImGui::GetStyleColorVec4(ImGuiCol_TextDisabled));
        ui::WrappedText(T("edit.event.category.none.tip"));
        ImGui::PopStyleColor();
    } else if (codeMixed) {
        // Each its own.
    } else if (rows && rows->empty()) {
        ImGui::PushStyleColor(ImGuiCol_Text, ImGui::GetStyleColorVec4(ImGuiCol_TextDisabled));
        ui::WrappedText(T("edit.event.no_tables"));
        ImGui::PopStyleColor();
    } else if (rows && !code.empty() && (!row || row->asset.empty())) {
        char line[256];
        std::snprintf(line, sizeof(line), T(row ? "edit.event.no_asset" : "edit.event.no_row"), code.c_str());
        ImGui::PushStyleColor(ImGuiCol_Text, ui::ChromeInk(warn));
        ui::WrappedText(line);
        ImGui::PopStyleColor();
    } else if (row) {
        ImGui::PushStyleColor(ImGuiCol_Text, ImGui::GetStyleColorVec4(ImGuiCol_TextDisabled));
        ui::WrappedText(row->asset.c_str());
        ImGui::PopStyleColor();
    }
    if (category != wem::EventCategory::None && !code.empty() && !spread_.Several()) {
        char line[160];
        std::snprintf(line, sizeof(line), T("edit.event.written"),
                      wem::EventObjectName(tree_.nodes[node_]).c_str());
        ImGui::TextDisabled("%s", line);
        if (ImGui::IsItemHovered())
            ImGui::SetTooltip("%s", T("edit.event.written.tip"));
    }

    FiresIn();
    ImGui::PopID();
}

void NodeInspector::Fields::Sc2Event(wem::EventPayload& event) {
    ImGui::PushID("sc2event");
    // By value: a pick replaces the payload these were read from.
    const std::string fired = event.sc2Event;
    const std::string option = event.sc2Option;
    const bool firedMixed = spread_.Mixed(&event.sc2Event, sizeof(event.sc2Event));
    const bool optionMixed = spread_.Mixed(&event.sc2Option, sizeof(event.sc2Option));
    const auto set = [&](std::string to, std::string withOption) {
        edit::NodePropsEdit edit = edit::SetNodeProps(
            tree_, node_, edit::WithSc2Event(tree_, node_, std::move(to), std::move(withOption)));
        spread_.Touch(&event.sc2Event, sizeof(event.sc2Event));
        panel_.CommitForm(session_, tree_, std::move(edit));
    };
    const std::vector<std::string_view> offered = edit::Sc2OfferedEvents(session_.DrawnProfile());
    if (ImGui::BeginCombo(T("edit.sc2event.fires"),
                          firedMixed      ? ui::kMixed
                          : fired.empty() ? T("edit.sc2event.none")
                                          : fired.c_str(),
                          ImGuiComboFlags_HeightLarge)) {
        for (const std::string_view name : offered) {
            const std::string text(name);
            const bool lit = text == fired && !firedMixed;
            if (ImGui::Selectable(text.c_str(), lit) && !lit) {
                // An option says something to one kind of event alone: kept
                // from a footprint to the other, a movie to a movie.
                const char* was = edit::Sc2EventTipKey(fired);
                const char* now = edit::Sc2EventTipKey(name);
                const bool kept = !firedMixed && !optionMixed && was && now && std::strcmp(was, now) == 0;
                set(text, kept ? option : std::string());
                // What the game lists, offered straight away.
                const edit::Sc2OptionKind kind = edit::Sc2OptionKindOf(name);
                panel_.eventPick_ = !kept && (kind == edit::Sc2OptionKind::Sound ||
                                              kind == edit::Sc2OptionKind::Light ||
                                              kind == edit::Sc2OptionKind::Splat);
            }
            if (const char* tip = edit::Sc2EventTipKey(name); tip && ImGui::IsItemHovered(ImGuiHoveredFlags_DelayShort))
                ImGui::SetTooltip("%s", T(tip));
        }
        ImGui::EndCombo();
    }
    // Its option is a question of which it fires.
    if (firedMixed) {
        ImGui::PopID();
        return;
    }
    if (const char* tip = edit::Sc2EventTipKey(fired); tip && ImGui::IsItemHovered(ImGuiHoveredFlags_DelayNormal))
        ImGui::SetTooltip("%s", T(tip));

    // The option as typed, over an example of how the game's files spell
    // it; while the fields below drag it, it follows them.
    const ImGuiID typing = ImGui::GetID(T("edit.sc2event.option"));
    const std::string held = optionMixed ? std::string() : option;
    if (panel_.eventCodeNode_ != node_ || (ImGui::GetActiveID() != typing && panel_.eventCode_ != held)) {
        panel_.eventCodeNode_ = node_;
        panel_.eventCode_ = held;
    }
    const std::string example(edit::Sc2EventOptionExample(fired));
    ImGui::InputTextWithHint(T("edit.sc2event.option"), optionMixed ? ui::kMixed : example.c_str(),
                             &panel_.eventCode_);
    if (ImGui::IsItemDeactivatedAfterEdit() && panel_.eventCode_ != held)
        set(fired, panel_.eventCode_);
    if (ImGui::IsItemHovered(ImGuiHoveredFlags_DelayNormal))
        ImGui::SetTooltip("%s", T("edit.sc2event.option.tip"));
    // What an option says is read off one: over several that differ, the text
    // above sets them alike first.
    if (optionMixed) {
        ImGui::PopID();
        return;
    }
    Sc2Option(event, fired, option, set);

    const ImVec4 warn = ImGui::GetStyleColorVec4(ImGuiCol_PlotHistogram);
    const char* warning = nullptr;
    if (fired.empty() || std::find(offered.begin(), offered.end(), std::string_view(fired)) == offered.end())
        warning = fired.empty() ? "edit.sc2event.none.tip" : "edit.sc2event.unknown";
    else if (option.empty() && edit::Sc2OptionNeeded(fired))
        warning = fired == "Evt_Fade" ? "edit.sc2event.fade.empty" : "edit.sc2event.option.needed";
    if (warning) {
        ImGui::PushStyleColor(ImGuiCol_Text, ui::ChromeInk(warn));
        ui::WrappedText(T(warning));
        ImGui::PopStyleColor();
    }
    // The bone the game finds it on.
    const std::string bone = wem::Sc2EventBoneName(tree_.nodes[node_].name, event);
    if (!fired.empty() && bone != tree_.nodes[node_].name && !spread_.Several()) {
        char line[160];
        std::snprintf(line, sizeof(line), T("edit.event.written"), bone.c_str());
        ImGui::TextDisabled("%s", line);
        if (ImGui::IsItemHovered())
            ImGui::SetTooltip("%s", T("edit.sc2event.written.tip"));
    }
    FiresIn();
    ImGui::PopID();
}

template <class Set>
void NodeInspector::Fields::Sc2Option(wem::EventPayload& event, const std::string& fired, const std::string& option, Set&& set) {
    const auto pick = [&](std::string to) { set(fired, std::move(to)); };
    switch (edit::Sc2OptionKindOf(fired)) {
    case edit::Sc2OptionKind::Sound:
        Sc2ListPick(io::Sc2EventList::Sounds, "edit.sc2event.sound.pick", option, pick);
        break;
    case edit::Sc2OptionKind::Splat:
        Sc2ListPick(io::Sc2EventList::Splats, "edit.sc2event.splat.pick", option, pick);
        break;
    case edit::Sc2OptionKind::Light: {
        const edit::Sc2LightPick light = edit::ParseSc2Light(option);
        Sc2ListPick(io::Sc2EventList::Lights, "edit.sc2event.light.pick", light.id, [&](std::string id) {
            edit::Sc2LightPick next = light;
            next.id = std::move(id);
            pick(edit::FormatSc2Light(next));
        });
        if (light.id.empty())
            break;
        Live("blend", event.sc2Option, [&](std::string& v) {
            edit::Sc2LightPick now = edit::ParseSc2Light(v);
            i32 ms = static_cast<i32>(std::min<u32>(now.blendMs, 600000));
            if (!ImGui::DragInt(T("edit.sc2event.light.blend"), &ms, 10.0f, 0, 600000, "%d ms",
                                ImGuiSliderFlags_AlwaysClamp))
                return false;
            now.blendMs = static_cast<u32>(ms);
            v = edit::FormatSc2Light(now);
            return true;
        });
        if (ImGui::IsItemHovered(ImGuiHoveredFlags_DelayNormal))
            ImGui::SetTooltip("%s", T("edit.sc2event.light.blend.tip"));
        break;
    }
    case edit::Sc2OptionKind::Model:
        if (ImGui::SmallButton(T("edit.field.effect.storage"))) {
            panel_.PickFromStorage(node_, NodeInspector::Browse::Model);
            panel_.pickNotice_ = "edit.sc2event.spawn.pick_storage";
        }
        if (panel_.pickArrived_ && panel_.pickNode_ == node_) {
            panel_.pickArrived_ = false;
            pick(edit::Sc2AssetPath(panel_.picked_));
        } else if (panel_.pickNotice_ && panel_.pickNode_ == node_) {
            ui::WrappedText(T(panel_.pickNotice_));
        }
        break;
    case edit::Sc2OptionKind::Camera:
        Sc2Rtt(event, option, pick);
        break;
    case edit::Sc2OptionKind::Video:
        Sc2Video(option, pick);
        break;
    case edit::Sc2OptionKind::Fade:
        Sc2Fade(event, option, pick);
        break;
    case edit::Sc2OptionKind::Fog:
        Sc2Fog(event, option, pick);
        break;
    case edit::Sc2OptionKind::Free:
        break;
    }
}

template <class Pick>
void NodeInspector::Fields::Sc2Rtt(wem::EventPayload& event, const std::string& option, Pick&& pick) {
    const edit::Sc2RttPick rtt = edit::ParseSc2Rtt(option);
    const std::vector<std::string> cameras = edit::Sc2ModelCameras(tree_);
    if (ImGui::BeginCombo(T("edit.sc2event.rtt.camera"),
                          rtt.camera.empty() ? T("edit.event.which.pick") : rtt.camera.c_str())) {
        for (const std::string& camera : cameras)
            if (ImGui::Selectable(camera.c_str(), camera == rtt.camera) && camera != rtt.camera) {
                edit::Sc2RttPick next = rtt;
                next.camera = camera;
                pick(edit::FormatSc2Rtt(next));
            }
        ImGui::EndCombo();
    }
    if (!rtt.camera.empty())
        Live("channel", event.sc2Option, [&](std::string& v) {
            edit::Sc2RttPick now = edit::ParseSc2Rtt(v);
            i32 channel = static_cast<i32>(now.channel);
            if (!ImGui::SliderInt(T("edit.sc2event.rtt.channel"), &channel, 1,
                                  static_cast<i32>(edit::kSc2RttChannels), "%d", ImGuiSliderFlags_AlwaysClamp))
                return false;
            now.channel = static_cast<u32>(channel);
            v = edit::FormatSc2Rtt(now);
            return true;
        });
    const char* note = cameras.empty() ? "edit.sc2event.rtt.none"
                       : !rtt.camera.empty() &&
                               std::find(cameras.begin(), cameras.end(), rtt.camera) == cameras.end()
                           ? "edit.sc2event.rtt.missing"
                           : nullptr;
    if (note) {
        ImGui::PushStyleColor(ImGuiCol_Text, ui::ChromeInk(ImGui::GetStyleColorVec4(ImGuiCol_PlotHistogram)));
        ui::WrappedText(T(note));
        ImGui::PopStyleColor();
    }
}

template <class Pick>
void NodeInspector::Fields::Sc2Video(const std::string& option, Pick&& pick) {
    const std::vector<std::string> videos = edit::Sc2ModelVideos(session_.Document());
    if (ImGui::BeginCombo(T("edit.sc2event.movie.video"),
                          option.empty() ? T("edit.sc2event.movie.all") : option.c_str())) {
        if (ImGui::Selectable(T("edit.sc2event.movie.all"), option.empty()) && !option.empty())
            pick(std::string());
        for (const std::string& video : videos)
            if (ImGui::Selectable(video.c_str(), video == option) && video != option)
                pick(video);
        ImGui::EndCombo();
    }
    const char* note = videos.empty() ? "edit.sc2event.movie.none"
                       : !option.empty() && std::find(videos.begin(), videos.end(), option) == videos.end()
                           ? "edit.sc2event.movie.missing"
                           : nullptr;
    if (note) {
        ImGui::PushStyleColor(ImGuiCol_Text, ui::ChromeInk(ImGui::GetStyleColorVec4(ImGuiCol_PlotHistogram)));
        ui::WrappedText(T(note));
        ImGui::PopStyleColor();
    }
}

template <class Pick>
void NodeInspector::Fields::Sc2Fade(wem::EventPayload& event, const std::string& option, Pick&& pick) {
    const edit::Sc2Fade fade = edit::ParseSc2Fade(option);
    for (const bool in : {true, false}) {
        if (!in)
            ImGui::SameLine();
        if (ImGui::RadioButton(T(in ? "edit.sc2event.fade.in" : "edit.sc2event.fade.out"), fade.in == in) &&
            (fade.in != in || option.empty())) {
            edit::Sc2Fade next = fade;
            next.in = in;
            pick(edit::FormatSc2Fade(next));
        }
    }
    Live("ms", event.sc2Option, [&](std::string& v) {
        edit::Sc2Fade now = edit::ParseSc2Fade(v);
        i32 ms = static_cast<i32>(std::min<u32>(now.ms, 600000));
        if (!ImGui::DragInt(T("edit.sc2event.fade.ms"), &ms, 10.0f, 0, 600000, "%d ms",
                            ImGuiSliderFlags_AlwaysClamp))
            return false;
        now.ms = static_cast<u32>(ms);
        v = edit::FormatSc2Fade(now);
        return true;
    });
    if (!fade.in)
        Live("colour", event.sc2Option, [&](std::string& v) {
            edit::Sc2Fade now = edit::ParseSc2Fade(v);
            f32 argb[4] = {static_cast<f32>((now.argb >> 16) & 0xFF) / 255.0f,
                           static_cast<f32>((now.argb >> 8) & 0xFF) / 255.0f,
                           static_cast<f32>(now.argb & 0xFF) / 255.0f,
                           static_cast<f32>(now.argb >> 24) / 255.0f};
            if (!ImGui::ColorEdit4(T("edit.sc2event.color"), argb, ImGuiColorEditFlags_AlphaBar))
                return false;
            const auto byte = [](f32 c) { return static_cast<u32>(std::lround(std::clamp(c, 0.0f, 1.0f) * 255.0f)); };
            now.argb = byte(argb[3]) << 24 | byte(argb[0]) << 16 | byte(argb[1]) << 8 | byte(argb[2]);
            v = edit::FormatSc2Fade(now);
            return true;
        });
    static constexpr const char* kCurveKeys[] = {"edit.sc2event.curve.lin", "edit.sc2event.curve.exp",
                                                 "edit.sc2event.curve.sin", "edit.sc2event.curve.sqrt"};
    if (ImGui::BeginCombo(T("edit.sc2event.fade.curve"), T(kCurveKeys[fade.curve % std::size(kCurveKeys)]))) {
        for (u8 c = 0; c < std::size(kCurveKeys); ++c)
            if (ImGui::Selectable(T(kCurveKeys[c]), c == fade.curve) && c != fade.curve) {
                edit::Sc2Fade next = fade;
                next.curve = c;
                pick(edit::FormatSc2Fade(next));
            }
        ImGui::EndCombo();
    }
}

template <class Pick>
void NodeInspector::Fields::Sc2Fog(wem::EventPayload& event, const std::string& option, Pick&& pick) {
    const edit::Sc2Fog fog = edit::ParseSc2Fog(option);
    for (const bool in : {true, false}) {
        if (!in)
            ImGui::SameLine();
        if (ImGui::RadioButton(T(in ? "edit.sc2event.fog.in" : "edit.sc2event.fog.out"), fog.in == in) &&
            (fog.in != in || option.empty())) {
            edit::Sc2Fog next = fog;
            next.in = in;
            pick(edit::FormatSc2Fog(next));
        }
    }
    if (!fog.in)
        return;
    const auto percent = [&](const char* id, const char* key, f32 edit::Sc2Fog::*field) {
        Live(id, event.sc2Option, [&](std::string& v) {
            edit::Sc2Fog now = edit::ParseSc2Fog(v);
            if (!ImGui::DragFloat(T(key), &(now.*field), 0.1f, 0.0f, 1000.0f, "%.2f%%",
                                  ImGuiSliderFlags_AlwaysClamp))
                return false;
            v = edit::FormatSc2Fog(now);
            return true;
        });
    };
    percent("density", "edit.sc2event.fog.density", &edit::Sc2Fog::density);
    Live("colour", event.sc2Option, [&](std::string& v) {
        edit::Sc2Fog now = edit::ParseSc2Fog(v);
        f32 rgb[3] = {static_cast<f32>((now.rgb >> 16) & 0xFF) / 255.0f,
                      static_cast<f32>((now.rgb >> 8) & 0xFF) / 255.0f, static_cast<f32>(now.rgb & 0xFF) / 255.0f};
        if (!ImGui::ColorEdit3(T("edit.sc2event.color"), rgb))
            return false;
        const auto byte = [](f32 c) { return static_cast<u32>(std::lround(std::clamp(c, 0.0f, 1.0f) * 255.0f)); };
        now.rgb = byte(rgb[0]) << 16 | byte(rgb[1]) << 8 | byte(rgb[2]);
        v = edit::FormatSc2Fog(now);
        return true;
    });
    percent("falloff", "edit.sc2event.fog.falloff", &edit::Sc2Fog::falloff);
    Live("height", event.sc2Option, [&](std::string& v) {
        edit::Sc2Fog now = edit::ParseSc2Fog(v);
        if (!ImGui::DragFloat(T("edit.sc2event.fog.height"), &now.height, 0.1f, 0.0f, 0.0f, "%.2f"))
            return false;
        v = edit::FormatSc2Fog(now);
        return true;
    });
}

template <class Pick>
void NodeInspector::Fields::Sc2ListPick(io::Sc2EventList list, const char* label, const std::string& picked, Pick&& pick) {
    bool reading = false;
    const io::Sc2EventLists* lists = Sc2Lists(reading);
    if (!lists) {
        panel_.eventPick_ = panel_.eventPick_ && reading;
        ImGui::PushStyleColor(ImGuiCol_Text, ImGui::GetStyleColorVec4(ImGuiCol_TextDisabled));
        ui::WrappedText(T(reading ? "edit.sc2event.list.reading" : "edit.sc2event.list.closed"));
        ImGui::PopStyleColor();
        return;
    }
    const std::vector<io::EventRow>& rows = lists->Of(list);
    PickerLook look;
    look.label = label;
    look.none = "edit.sc2event.list.empty";
    look.custom = "edit.sc2event.search.custom";
    look.codeWidth = "WWWWWWWWWWWWWWW";
    EventPicker(look, rows, edit::FindEventRow(rows, picked), wem::EventCategory::None, picked,
                [&](wem::EventCategory, std::string code) { pick(std::move(code)); });
}

const io::Sc2EventLists* NodeInspector::Fields::Sc2Lists(bool& reading) {
    io::FileContentProvider& provider = panel_.ctx_.app.Session().Provider();
    reading = false;
    if (provider.Game() != ProductId::Sc2)
        return nullptr;
    const bool heroes = session_.DrawnProfile() == wem::ProfileId::Heroes;
    const std::string key = provider.InstallPath() + "|" + provider.HotsInstallPath() + (heroes ? "|h" : "|s");
    if (!panel_.sc2Lists_)
        panel_.sc2Lists_ = std::make_shared<NodeInspector::Sc2Lists>();
    NodeInspector::Sc2Lists& slot = *panel_.sc2Lists_;
    reading = slot.reading;
    if (slot.reading || (slot.key == key && slot.lists))
        return slot.key == key ? slot.lists.get() : nullptr;
    slot.key = key;
    slot.lists.reset();
    slot.reading = reading = true;
    auto read = std::make_shared<io::Sc2EventLists>();
    io::IContentProvider* source = &provider;
    std::weak_ptr<NodeInspector::Sc2Lists> weak = panel_.sc2Lists_;
    panel_.ctx_.app.Tasks().Run(
        T("edit.sc2event.list.reading"),
        [read, source, heroes](io::ProgressMonitor& monitor) {
            *read = io::ReadSc2EventLists(*source, heroes, &monitor);
            return io::TaskResult::Ok();
        },
        [weak, read, key](const io::TaskOutcome& done) {
            const std::shared_ptr<NodeInspector::Sc2Lists> slot = weak.lock();
            if (!slot)
                return;
            slot->reading = false;
            // Empty when it failed, which is not asked again.
            if (slot->key == key)
                slot->lists = done.ok ? read : std::make_shared<io::Sc2EventLists>();
        },
        /*cancellable=*/true, /*modal=*/false);
    return nullptr;
}

void NodeInspector::Fields::FiresIn() {
    // One event's own: when each fires is read on its row of the timeline.
    if (spread_.Several())
        return;
    const wem::Document& document = session_.Document();
    std::string firesIn;
    for (u32 c = 0; c < document.clips.size(); ++c) {
        const usize times = document.clips[c].model == session_.ModelIndex()
                                ? edit::EventTimes(document, c, node_).size()
                                : 0;
        if (times > 0)
            firesIn += (firesIn.empty() ? "" : ", ") + document.clips[c].name + " (" + std::to_string(times) + ")";
    }
    if (firesIn.empty()) {
        ImGui::PushStyleColor(ImGuiCol_Text, ui::ChromeInk(ImGui::GetStyleColorVec4(ImGuiCol_PlotHistogram)));
        ui::WrappedText(T("edit.event.fires_nowhere"));
        ImGui::PopStyleColor();
    } else {
        std::string line(T("animpanel.events.tip"));
        if (const usize at = line.find("%s"); at != std::string::npos)
            line.replace(at, 2, firesIn);
        ImGui::PushStyleColor(ImGuiCol_Text, ImGui::GetStyleColorVec4(ImGuiCol_TextDisabled));
        ui::WrappedText(line.c_str());
        ImGui::PopStyleColor();
    }
}

template <class Set>
void NodeInspector::Fields::EventPicker(const PickerLook& look, const std::vector<io::EventRow>& rows, const io::EventRow* row,
                 wem::EventCategory category, const std::string& code, Set&& set) {
    std::string preview = look.mixed     ? std::string(ui::kMixed)
                          : code.empty() ? std::string(T("edit.event.which.pick"))
                                         : code;
    if (row && !row->label.empty() && !look.mixed)
        preview += "  " + edit::EventRowTitle(*row);
    // Wide enough for a code, a name and a file whatever the panel is.
    const f32 em = ImGui::GetFontSize();
    ImGui::SetNextWindowSizeConstraints(ImVec2(em * 30.0f, 0.0f), ImVec2(FLT_MAX, FLT_MAX));
    const bool open = ImGui::BeginCombo(T(look.label), preview.c_str(), ImGuiComboFlags_HeightLargest);
    if (panel_.eventPick_ && !open) {
        // The category just changed under the old code: ask straight away.
        // A combo's popup is named off its own id (`BeginCombo`).
        panel_.eventPick_ = false;
        ImGui::OpenPopup(ImHashStr("##ComboPopup", 0, ImGui::GetItemID()));
    }
    if (!open)
        return;
    if (ImGui::IsWindowAppearing()) {
        // Empty, but for a shot's.
        panel_.eventSearch_ = std::exchange(panel_.eventShotSearch_, {});
        ImGui::SetKeyboardFocusHere();
    }
    ImGui::SetNextItemWidth(-FLT_MIN);
    const bool entered = ImGui::InputTextWithHint("##search", T("edit.event.search.hint"), &panel_.eventSearch_,
                                                  ImGuiInputTextFlags_EnterReturnsTrue);
    if (panel_.eventFoundRows_ != rows.data() || panel_.eventFoundCount_ != rows.size() ||
        panel_.eventFoundCategory_ != static_cast<u8>(category) || panel_.eventFoundQuery_ != panel_.eventSearch_) {
        panel_.eventFound_ = edit::SearchEventRows(rows, panel_.eventSearch_, category);
        panel_.eventFoundRows_ = rows.data();
        panel_.eventFoundCount_ = rows.size();
        panel_.eventFoundCategory_ = static_cast<u8>(category);
        panel_.eventFoundQuery_ = panel_.eventSearch_;
    }
    const std::vector<u32>& found = panel_.eventFound_;
    std::string typed = panel_.eventSearch_;
    while (!typed.empty() && typed.back() == ' ')
        typed.pop_back();
    // Offered only where nothing was found: a word that finds rows is a search.
    const bool custom = found.empty() && !typed.empty() && typed.find(' ') == std::string::npos;

    std::optional<std::string> picked;
    if (entered && !found.empty())
        picked = rows[found.front()].code;
    else if (entered && custom)
        picked = typed;

    char count[64];
    i18n::Format(count, sizeof(count), "edit.event.search.count", static_cast<int>(found.size()),
                 static_cast<int>(rows.size()));
    ImGui::TextDisabled("%s", count);
    const f32 line = ImGui::GetTextLineHeightWithSpacing();
    const f32 codeWidth = ImGui::CalcTextSize(look.codeWidth).x;
    if (ImGui::BeginChild("##rows", ImVec2(0.0f, line * 14.0f))) {
        if (custom) {
            char label[320];
            std::snprintf(label, sizeof(label), T(look.custom), typed.c_str());
            if (ImGui::Selectable(label))
                picked = typed;
        }
        ImGuiListClipper clipper;
        clipper.Begin(static_cast<int>(found.size()), line);
        while (clipper.Step()) {
            for (int i = clipper.DisplayStart; i < clipper.DisplayEnd; ++i) {
                const io::EventRow& item = rows[found[static_cast<usize>(i)]];
                ImGui::PushID(i);
                if (ImGui::Selectable("##row", &item == row && !look.mixed, ImGuiSelectableFlags_SpanAllColumns))
                    picked = item.code;
                if (ImGui::IsItemHovered(ImGuiHoveredFlags_DelayShort) && !item.asset.empty())
                    ImGui::SetTooltip("%s", item.asset.c_str());
                ImGui::SameLine(0.0f, 0.0f);
                ImGui::TextUnformatted(item.code.c_str());
                // A code past its column (a long sound id) pushes the rest on.
                if (ImGui::GetItemRectSize().x + ImGui::GetStyle().ItemSpacing.x > codeWidth)
                    ImGui::SameLine(0.0f, ImGui::GetFontSize());
                else
                    ImGui::SameLine(codeWidth);
                if (item.label.empty())
                    ImGui::TextDisabled("%s", item.asset.c_str());
                else
                    ImGui::TextUnformatted(edit::EventRowTitle(item).c_str());
                ImGui::PopID();
            }
        }
        if (rows.empty()) {
            ImGui::PushStyleColor(ImGuiCol_Text, ImGui::GetStyleColorVec4(ImGuiCol_TextDisabled));
            ui::WrappedText(T(look.none));
            ImGui::PopStyleColor();
        }
    }
    ImGui::EndChild();
    if (picked) {
        ImGui::CloseCurrentPopup();
        if (*picked != code || look.mixed)
            set(category, std::move(*picked));
    }
    ImGui::EndCombo();
}

} // namespace whiteout::flakes

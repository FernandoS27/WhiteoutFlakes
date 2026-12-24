#include "edit/select_combine.h"
#include "ui/pick_lists.h"
#include "ui/text_layout.h"
#include "ui/track_controls.h"
#include "ui/workspaces/workshop/anim_layers/anim_layers_editor.h"
#include "ui/workspaces/workshop/tool_foot.h"

#include "app/viewer_app.h"
#include "documents/playback_controller.h"
#include "documents/workshop_state.h"
#include "edit/anim_clip_read.h"
#include "edit/anim_clips.h"
#include "edit/edit_document.h"
#include "edit/edit_session.h"
#include "edit/skin_state.h"
#include "imgui_ribbon.h"
#include "localization.h"
#include "number_fields.h"
#include "ui/form_kit.h"
#include "ui/hotkeys.h"
#include "ui/ui_context.h"
#include "ui/ui_metrics.h"
#include "ui/widgets.h"
#include "ui/workspaces/workshop/anim_layers/layer_strip.h"

#include <imgui_stdlib.h>

#include <algorithm>
#include <cmath>
#include <cstdio>
#include <optional>
#include <string>
#include <utility>

namespace whiteout::flakes {

namespace {

namespace wem = ::whiteout::models::wem;
using tools::CurveGraphResult;
namespace curves = tools::curves;

using form_kit::T;
using form_kit::Note;
using form_kit::Tip;

/// A form row: the label, then the field from a fixed column.
void Label(const char* key, const char* tip) {
    ImGui::AlignTextToFramePadding();
    ImGui::TextUnformatted(T(key));
    Tip(tip);
    ImGui::SameLine(ui::kSettingsFieldWidth * 0.55f);
}

/// What the Tracks list calls @p tracks of @p clip.
std::string TracksLabel(const wem::Document& document, u32 model, u32 clip, const edit::LayerTracks& tracks) {
    char label[256];
    switch (tracks.kind) {
    case edit::LayerTracks::Kind::TrackSet: {
        const auto& sets = document.models[model].trackSets;
        std::snprintf(label, sizeof(label), T("layers.tracks.set"),
                      tracks.index < sets.size() ? sets[tracks.index].name.c_str() : "?");
        return label;
    }
    case edit::LayerTracks::Kind::Container: {
        const bool known = clip < document.clips.size() && tracks.index < document.clips[clip].containers.size();
        std::string name = known ? document.clips[clip].containers[tracks.index].name : std::string();
        if (name.empty())
            name = std::to_string(tracks.index);
        std::snprintf(label, sizeof(label), T("layers.tracks.container"), name.c_str());
        return label;
    }
    case edit::LayerTracks::Kind::All:
        break;
    }
    return T("layers.tracks.all");
}

/// A combo of @p model's animations; true when one was picked into @p clip.
bool SourceCombo(const char* id, const wem::Document& document, u32 model, u32& clip, const char* none) {
    const bool known = edit::IsLayerSource(document, model, clip);
    const std::vector<u32> animations = edit::ListTimelineClips(document, model).animations;
    ImGui::SetNextItemWidth(ImGui::GetContentRegionAvail().x);
    ui::SearchCombo combo(id, known ? document.clips[clip].name.c_str() : none, animations.size());
    return combo && ui::AnimationRows(combo, document, animations, clip);
}

} // namespace

AnimLayersEditor::AnimLayersEditor(UiContext& ctx) : ctx_(ctx) {}

edit::AnimLayer* AnimLayersEditor::Selected() {
    WorkshopState& ws = ctx_.app.Edit().Workshop();
    std::vector<edit::AnimLayer>& layers = ws.layering.layers;
    return ws.layersSelected >= 0 && static_cast<usize>(ws.layersSelected) < layers.size()
               ? &layers[static_cast<usize>(ws.layersSelected)]
               : nullptr;
}

void AnimLayersEditor::Build(edit::EditSession& session, ToolFoot& foot) {
    WorkshopState& ws = ctx_.app.Edit().Workshop();
    const wem::Document& document = session.Document();
    const u32 model = session.ModelIndex();
    ws.layering.mirrorAxis = static_cast<wem::skinning::MirrorAxis>(session.SkinTools().mirrorAxis);
    if (ws.layersSelected >= static_cast<i32>(ws.layering.layers.size()))
        ws.layersSelected = static_cast<i32>(ws.layering.layers.size()) - 1;
    // The keys picked on one layer mean nothing on another.
    if (keysFor_ != ws.layersSelected) {
        keys_.clear();
        keysFor_ = ws.layersSelected;
        dragging_ = false;
    }
    const bool haveMain = edit::IsLayerSource(document, model, ws.layering.main.clip);
    foot.message = &ws.layersStatus;
    foot.main = {"layers.bake.button", "layers.bake.tip",
                 edit::LayerBakeRefusal(document, model, ws.layering, ws.layersName), false,
                 [this] { ctx_.app.Edit().BakeWorkshopLayers(); }};
    if (ws.layersBaked < document.clips.size())
        foot.other = {"layers.rebake", "layers.rebake.tip",
                      foot.main.refusal                              ? foot.main.refusal
                      : edit::LayersUse(ws.layering, ws.layersBaked) ? "layers.rebake.source"
                                                                     : nullptr,
                      false, [this] { ctx_.app.Edit().BakeWorkshopLayers(/*replace=*/true); }};
    if (!haveMain)
        Note("layers.intro");
    BuildMain(session);
    if (!haveMain)
        return;
    BuildLayers(session);
    if (edit::AnimLayer* layer = Selected())
        BuildSelected(session, *layer, false);
    else
        BuildSelected(session, ws.layering.main, true);
    if (Selected())
        BuildWeights(session);
    BuildBake(session);
}

void AnimLayersEditor::BuildMain(edit::EditSession& session) {
    const wem::Document& document = session.Document();
    const u32 model = session.ModelIndex();
    WorkshopState& ws = ctx_.app.Edit().Workshop();
    edit::AnimLayering& layering = ws.layering;
    ImGui::SeparatorText(T("layers.main"));
    const std::string before = layering.main.name;
    u32 picked = layering.main.clip;
    if (SourceCombo("##layersmain", document, model, picked, T("layers.main.none"))) {
        layering.main = edit::NewLayer(document, picked);
        ws.layersSelected = -1;
        // The name follows the main until the hand types its own.
        const std::string suffix = std::string(" ") + T("layers.suffix");
        if (ws.layersName.empty() || ws.layersName == before + suffix)
            ws.layersName = layering.main.name + suffix;
        ctx_.app.Edit().SeekWorkshopLayers(0);
    }
    Tip("layers.main.tip");
    if (!edit::IsLayerSource(document, model, layering.main.clip))
        return;
    // The output's length: where the last bar ends, until typed.
    Label("layers.length", "layers.length.tip");
    i32 length = static_cast<i32>(edit::LayeringMs(document, layering));
    ImGui::SetNextItemWidth(ui::kSettingsFieldWidth * 0.6f);
    if (ui::DragInt("##outputlength", &length, 5.0f, 1, 600000, "%d ms", ImGuiSliderFlags_AlwaysClamp))
        layering.lengthMs = static_cast<u32>(std::max(length, 1));
    Tip("layers.length.tip");
    ImGui::SameLine();
    ImGui::BeginDisabled(layering.lengthMs == 0);
    if (ImGui::Button(T("layers.bar.fit_output")))
        layering.lengthMs = 0;
    ImGui::EndDisabled();
    Tip("layers.bar.fit_output.tip");
}

void AnimLayersEditor::BuildLayers(edit::EditSession& session) {
    const wem::Document& document = session.Document();
    const u32 model = session.ModelIndex();
    WorkshopState& ws = ctx_.app.Edit().Workshop();
    std::vector<edit::AnimLayer>& layers = ws.layering.layers;
    ImGui::SeparatorText(T("layers.list"));
    Note(layers.empty() ? "layers.none" : "layers.list.note");

    std::optional<usize> removed;
    std::optional<std::pair<usize, i32>> moved;
    const f32 buttons = (ImGui::GetFrameHeight() + ImGui::GetStyle().ItemSpacing.x) * 3.0f;
    for (usize i = 0; i < layers.size(); ++i) {
        edit::AnimLayer& layer = layers[i];
        ImGui::PushID(static_cast<int>(i));
        ImGui::Checkbox("##on", &layer.enabled);
        Tip("layers.enabled.tip");
        ImGui::SameLine();
        const f32 side = ImGui::GetTextLineHeight() * 0.6f;
        const ImVec2 at = ImGui::GetCursorScreenPos();
        const f32 mid = at.y + ImGui::GetFrameHeight() * 0.5f;
        ImGui::GetWindowDrawList()->AddRectFilled(ImVec2(at.x, mid - side * 0.5f), ImVec2(at.x + side, mid + side * 0.5f),
                                                  LayerColour(i), side * 0.25f);
        ImGui::Dummy(ImVec2(side, ImGui::GetFrameHeight()));
        ImGui::SameLine();
        const bool known = edit::IsLayerSource(document, model, layer.clip);
        std::string label = layer.name + "  \xC2\xB7  " + TracksLabel(document, model, layer.clip, layer.tracks);
        const bool picked = ws.layersSelected == static_cast<i32>(i);
        // One that is off reads quieter, and is picked and set like the rest.
        const bool quiet = !known || !layer.enabled;
        if (quiet)
            ImGui::PushStyleColor(ImGuiCol_Text, ui::RowQuietInk(picked));
        const f32 width = std::max(ImGui::GetContentRegionAvail().x - buttons, 40.0f);
        if (ui::PickRow((label + "##layer").c_str(), picked, ImGuiSelectableFlags_AllowOverlap,
                        ImVec2(width, ImGui::GetFrameHeight())))
            ws.layersSelected = static_cast<i32>(i);
        if (quiet)
            ImGui::PopStyleColor();
        const bool turned = LayerRowMenu(ws.layering, ws.layersSelected, i);
        if (turned) {
            ImGui::PopID();
            break;
        }
        ImGui::SameLine();
        ImGui::BeginDisabled(i == 0);
        if (ImGui::ArrowButton("##earlier", ImGuiDir_Up))
            moved = std::pair{i, -1};
        ImGui::EndDisabled();
        Tip("layers.earlier.tip");
        ImGui::SameLine();
        ImGui::BeginDisabled(i + 1 >= layers.size());
        if (ImGui::ArrowButton("##later", ImGuiDir_Down))
            moved = std::pair{i, 1};
        ImGui::EndDisabled();
        Tip("layers.later.tip");
        ImGui::SameLine();
        if (track_ui::IconButton("##remove", ui::Icon::Delete))
            removed = i;
        if (ImGui::IsItemHovered())
            ui::Tooltip(hotkeys::WithKeys(T("layers.remove"), hotkeys::Hotkey::Delete).c_str());
        ImGui::PopID();
    }
    if (moved) {
        edit::MoveLayer(ws.layering, ws.layersSelected, moved->first, moved->second);
        keysFor_ = ws.layersSelected;
    }
    if (removed) {
        const bool picked = ws.layersSelected == static_cast<i32>(*removed);
        edit::RemoveLayer(ws.layering, ws.layersSelected, *removed);
        // The layer the keys were picked on is still the one shown.
        if (!picked)
            keysFor_ = ws.layersSelected;
    }

    u32 added = wem::kInvalidIndex;
    if (SourceCombo("##layersadd", document, model, added, T("layers.add"))) {
        layers.push_back(edit::NewLayer(document, added));
        ws.layersSelected = static_cast<i32>(layers.size()) - 1;
    }
    Tip("layers.add.tip");
}

void AnimLayersEditor::BuildSelected(edit::EditSession& session, edit::AnimLayer& layer, bool main) {
    const wem::Document& document = session.Document();
    const u32 model = session.ModelIndex();
    WorkshopState& ws = ctx_.app.Edit().Workshop();
    ImGui::SeparatorText(main ? (std::string(T("layers.strip.main")) + ": " + layer.name).c_str() : layer.name.c_str());
    ImGui::PushID(main ? "mainbar" : "layerbar");
    if (!main) {
        Label("layers.animation", "layers.add.tip");
        u32 clip = layer.clip;
        if (SourceCombo("##clip", document, model, clip, layer.name.c_str())) {
            layer.clip = clip;
            layer.name = document.clips[clip].name;
            // A container of the old clip names nothing in the new one.
            if (layer.tracks.kind == edit::LayerTracks::Kind::Container)
                layer.tracks = {};
        }
        Label("layers.tracks", "layers.tracks.tip");
        ImGui::SetNextItemWidth(ImGui::GetContentRegionAvail().x);
        if (ImGui::BeginCombo("##tracks", TracksLabel(document, model, layer.clip, layer.tracks).c_str())) {
            for (const edit::LayerTracks& choice : edit::LayerTrackChoices(document, model, layer.clip))
                if (ImGui::Selectable(TracksLabel(document, model, layer.clip, choice).c_str(), choice == layer.tracks))
                    layer.tracks = choice;
            ImGui::EndCombo();
        }
        Tip("layers.tracks.tip");
        if (edit::IsLayerSource(document, model, layer.clip) &&
            edit::LaidChannels(document, model, layer, ws.layering.mirrorAxis).empty())
            ui::Warn(ui::kWarnAmber, T("layers.tracks.nothing"));
    }
    if (!edit::IsLayerSource(document, model, layer.clip)) {
        ImGui::PopID();
        return;
    }

    // The bar, in numbers: what the strip's drags write.
    edit::LayerBar& bar = layer.bar;
    const u32 clipMs = edit::ClipMs(document.clips[layer.clip]);
    const f32 field = ui::kSettingsFieldWidth * 0.6f;
    Label("layers.bar.start", "layers.start.tip");
    ImGui::SetNextItemWidth(field);
    ui::DragInt("##start", &bar.startMs, 5.0f, -600000, 600000, "%d ms", ImGuiSliderFlags_AlwaysClamp);
    Tip("layers.start.tip");
    Label("layers.bar.length", "layers.bar.length.tip");
    i32 length = static_cast<i32>(edit::BarMs(bar, clipMs));
    ImGui::SetNextItemWidth(field);
    if (ui::DragInt("##length", &length, 5.0f, 1, 600000, "%d ms", ImGuiSliderFlags_AlwaysClamp))
        bar.lengthMs = static_cast<u32>(std::max(length, 1));
    Tip("layers.bar.length.tip");
    ImGui::SameLine();
    ImGui::BeginDisabled(bar.lengthMs == 0);
    if (ImGui::Button(T("layers.bar.one_cycle")))
        bar.lengthMs = 0;
    ImGui::EndDisabled();
    Label("layers.bar.speed", "layers.bar.speed.tip");
    f32 speed = 100.0f / edit::ClampedScale(bar.scale);
    ImGui::SetNextItemWidth(field);
    if (ui::DragFloat("##speed", &speed, 1.0f, 5.0f, 2000.0f, "%.0f %%", ImGuiSliderFlags_AlwaysClamp))
        bar.scale = edit::ClampedScale(100.0f / std::max(speed, 1.0f));
    Tip("layers.bar.speed.tip");
    ImGui::Checkbox(T("layers.bar.repeat"), &bar.repeat);
    Tip("layers.bar.repeat.tip");
    ImGui::SameLine();
    ImGui::Checkbox(T("layers.bar.reverse"), &bar.reversed);
    Tip("layers.bar.reverse.tip");
    ImGui::SameLine();
    ImGui::Checkbox(T("layers.bar.mirror"), &bar.mirrored);
    Tip("layers.bar.mirror.tip");
    if (!main) {
        i32 in = static_cast<i32>(bar.blendInMs);
        i32 out = static_cast<i32>(bar.blendOutMs);
        Label("layers.bar.blend_in", "layers.bar.blend.tip");
        ImGui::SetNextItemWidth(field);
        if (ui::DragInt("##blendin", &in, 5.0f, 0, 600000, "%d ms", ImGuiSliderFlags_AlwaysClamp))
            bar.blendInMs = static_cast<u32>(std::max(in, 0));
        Tip("layers.bar.blend.tip");
        Label("layers.bar.blend_out", "layers.bar.blend.tip");
        ImGui::SetNextItemWidth(field);
        if (ui::DragInt("##blendout", &out, 5.0f, 0, 600000, "%d ms", ImGuiSliderFlags_AlwaysClamp))
            bar.blendOutMs = static_cast<u32>(std::max(out, 0));
        Tip("layers.bar.blend.tip");
    }
    ImGui::PopID();
}

void AnimLayersEditor::BuildWeights(edit::EditSession& session) {
    const wem::Document& document = session.Document();
    WorkshopState& ws = ctx_.app.Edit().Workshop();
    std::vector<edit::AnimLayer>& layers = ws.layering.layers;
    const u32 length = edit::LayeringMs(document, ws.layering);
    edit::AnimLayer* layer = Selected();
    ImGui::SeparatorText(T("layers.weight"));

    // The selected layer's controller, and its keys.
    static constexpr const char* kCurves[] = {"layers.curve.linear", "layers.curve.ease", "layers.curve.step"};
    const edit::WeightCurve curve = layer ? edit::WeightCurveOf(layer->weight) : edit::WeightCurve::Linear;
    ImGui::SetNextItemWidth(ui::kSettingsFieldWidth * 0.55f);
    if (ImGui::BeginCombo("##curve", T(kCurves[static_cast<usize>(curve)]))) {
        for (usize c = 0; c < std::size(kCurves); ++c)
            if (ImGui::Selectable(T(kCurves[c]), static_cast<usize>(curve) == c) && layer)
                edit::SetWeightKeys(layer->weight, edit::WeightKeys(layer->weight), static_cast<edit::WeightCurve>(c));
        ImGui::EndCombo();
    }
    Tip("layers.curve.tip");
    ImGui::SameLine();
    if (ImGui::Button(T("layers.key")) && layer) {
        std::vector<edit::WeightKey> keys = edit::WeightKeys(layer->weight);
        keys.push_back(edit::WeightKey{ws.layersMs, edit::LayerWeightAt(layer->weight, static_cast<f32>(ws.layersMs))});
        edit::SetWeightKeys(layer->weight, std::move(keys), curve);
        keys_ = {ws.layersMs};
    }
    Tip("layers.key.tip");
    ImGui::SameLine();
    if (addMode_)
        ImGui::PushStyleColor(ImGuiCol_Button, ImGui::GetStyleColorVec4(ImGuiCol_ButtonActive));
    const bool toggled = ImGui::Button(T("layers.add_keys"));
    if (addMode_)
        ImGui::PopStyleColor();
    if (toggled)
        addMode_ = !addMode_;
    Tip("layers.add_keys.tip");
    ImGui::SameLine();
    ImGui::BeginDisabled(keys_.empty());
    if (ImGui::Button(T("layers.delete_keys")))
        EraseSelectedKeys();
    ImGui::EndDisabled();
    if (ImGui::IsItemHovered(ImGuiHoveredFlags_AllowWhenDisabled))
        ui::Tooltip(hotkeys::WithKeys(T("layers.delete_keys.tip"), hotkeys::Hotkey::Delete).c_str());

    // Every layer's weight, the selected one's on top with its keys.
    points_.clear();
    lines_.clear();
    dots_.clear();
    bands_.clear();
    selectedLine_ = -1;
    const auto sampled = [&](const edit::AnimLayer& of) {
        std::vector<ImVec2> points;
        std::vector<f32> at;
        constexpr u32 kSteps = 200;
        for (u32 s = 0; s <= kSteps; ++s)
            at.push_back(static_cast<f32>(length) * static_cast<f32>(s) / kSteps);
        for (const edit::WeightKey& key : edit::WeightKeys(of.weight)) {
            at.push_back(static_cast<f32>(key.ms));
            // Where a step jumps, it jumps straight up.
            if (key.ms > 0)
                at.push_back(static_cast<f32>(key.ms) - 0.01f);
        }
        std::sort(at.begin(), at.end());
        for (const f32 ms : at)
            if (ms >= 0.0f && ms <= static_cast<f32>(length))
                points.emplace_back(ms, edit::LayerWeightAt(of.weight, ms));
        return points;
    };
    points_.reserve(layers.size());
    for (usize i = 0; i < layers.size(); ++i) {
        if (!layers[i].enabled || static_cast<i32>(i) == ws.layersSelected)
            continue;
        points_.push_back(sampled(layers[i]));
        tools::CurveLine line;
        line.color = LayerColour(i);
        line.dimmed = true;
        line.solidToMs = static_cast<f32>(length);
        lines_.push_back(line);
    }
    if (layer) {
        const u32 clipMs = edit::ClipMs(document.clips[layer->clip]);
        const f64 barEnd = static_cast<f64>(edit::BarEndMs(layer->bar, clipMs));
        points_.push_back(sampled(*layer));
        tools::CurveLine line;
        line.color = LayerColour(static_cast<usize>(ws.layersSelected));
        line.solidFromMs = static_cast<f32>(std::max(layer->bar.startMs, 0));
        line.solidToMs = static_cast<f32>(std::min<f64>(barEnd, length));
        selectedLine_ = static_cast<i32>(lines_.size());
        lines_.push_back(line);
        for (const edit::WeightKey& key : edit::WeightKeys(layer->weight)) {
            tools::CurveDot dot;
            dot.ms = static_cast<f32>(key.ms);
            dot.value = key.value;
            dot.color = LayerColour(static_cast<usize>(ws.layersSelected));
            dot.selected = std::find(keys_.begin(), keys_.end(), key.ms) != keys_.end();
            dots_.push_back(dot);
        }
        // Outside its bar the layer lays nothing, whatever it weighs.
        if (layer->bar.startMs > 0)
            bands_.push_back(tools::CurveBand{0.0f, static_cast<f32>(std::min<i64>(layer->bar.startMs, length))});
        if (barEnd < length)
            bands_.push_back(tools::CurveBand{static_cast<f32>(std::max(barEnd, 0.0)), static_cast<f32>(length)});
    }
    for (usize l = 0; l < lines_.size(); ++l)
        lines_[l].points = points_[l];

    if (length != fittedFor_ || !graph_.fitted) {
        curves::Fit(graph_.view, 0.0, static_cast<f64>(length), 0.0, 1.0, 0.08f);
        graph_.fitted = true;
        fittedFor_ = length;
    }
    tools::CurveGraphInput in;
    in.lines = lines_;
    in.dots = dots_;
    in.bands = bands_;
    in.playheadMs = static_cast<f32>(ws.layersMs);
    in.durationMs = length;
    in.editable = layer != nullptr;
    in.addMode = addMode_ && layer != nullptr;
    in.minLabelSpacing = ui::kTimelineLabelSpacing;
    const ImVec2 size(ImGui::GetContentRegionAvail().x, ui::kLayerGraphHeight);
    HandleGraph(tools::CurveGraph("##layerweights", in, graph_, size), length);
}

void AnimLayersEditor::HandleGraph(const CurveGraphResult& result, u32 length) {
    edit::AnimLayer* layer = Selected();
    if (result.seek)
        ctx_.app.Edit().SeekWorkshopLayers(
            static_cast<u32>(std::clamp(std::lround(result.seekMs), 0l, static_cast<long>(length))));
    if (!layer)
        return;
    const std::vector<edit::WeightKey> keys = edit::WeightKeys(layer->weight);
    const edit::WeightCurve curve = edit::WeightCurveOf(layer->weight);
    const auto selected = [&](u32 ms) { return std::find(keys_.begin(), keys_.end(), ms) != keys_.end(); };
    const auto dotMs = [&](i32 dot) -> std::optional<u32> {
        if (dot < 0 || static_cast<usize>(dot) >= keys.size())
            return std::nullopt;
        return keys[static_cast<usize>(dot)].ms;
    };

    if (const auto ms = dotMs(result.clickedDot))
        edit::CombineKeys(keys_, edit::CombineOf(result.ctrl, result.shift, edit::SelectGesture::Click), {*ms});
    if (result.clickedEmpty && !result.ctrl && !result.shift)
        keys_.clear();
    if (result.marqueeEnded) {
        std::vector<u32> boxed;
        const f32 m0 = std::min(result.marqueeMs0, result.marqueeMs1);
        const f32 m1 = std::max(result.marqueeMs0, result.marqueeMs1);
        const f32 v0 = std::min(result.marqueeValue0, result.marqueeValue1);
        const f32 v1 = std::max(result.marqueeValue0, result.marqueeValue1);
        for (const edit::WeightKey& key : keys)
            if (static_cast<f32>(key.ms) >= m0 && static_cast<f32>(key.ms) <= m1 && key.value >= v0 &&
                key.value <= v1)
                boxed.push_back(key.ms);
        edit::CombineKeys(keys_, edit::CombineOf(result.ctrl, result.shift, edit::SelectGesture::Drag), boxed);
    }

    if (result.cancelled && dragging_) {
        edit::SetWeightKeys(layer->weight, restore_, curve);
        keys_ = restored_;
        dragging_ = false;
        return;
    }
    // An Add click keys the line where it was clicked, and a drag carries on
    // as a move of that key.
    if (result.add && (result.addLine == selectedLine_ || result.addLine < 0)) {
        const u32 ms = static_cast<u32>(std::clamp(std::lround(result.addMs), 0l, static_cast<long>(length)));
        restore_ = keys;
        restored_ = keys_;
        std::vector<edit::WeightKey> added = keys;
        added.push_back(edit::WeightKey{ms, std::clamp(result.addValue, 0.0f, 1.0f)});
        edit::SetWeightKeys(layer->weight, added, curve);
        before_ = edit::WeightKeys(layer->weight);
        keys_ = {ms};
        moving_ = keys_;
        dragging_ = true;
    }
    if (result.moveBegan) {
        if (const auto ms = dotMs(result.moveDot); ms && !selected(*ms))
            keys_ = {*ms};
        restore_ = before_ = keys;
        restored_ = moving_ = keys_;
        dragging_ = true;
    }
    if (dragging_ && result.moving) {
        // The unmoved keys first, so a moved key wins a tie for its time.
        std::vector<edit::WeightKey> placed;
        std::vector<edit::WeightKey> moved;
        std::vector<u32> nowAt;
        for (const edit::WeightKey& key : before_) {
            if (std::find(moving_.begin(), moving_.end(), key.ms) == moving_.end()) {
                placed.push_back(key);
                continue;
            }
            const i64 ms = std::clamp<i64>(std::lround(static_cast<f32>(key.ms) + result.moveMs), 0, length);
            moved.push_back(edit::WeightKey{static_cast<u32>(ms), std::clamp(key.value + result.moveValue, 0.0f, 1.0f)});
            nowAt.push_back(static_cast<u32>(ms));
        }
        placed.insert(placed.end(), moved.begin(), moved.end());
        edit::SetWeightKeys(layer->weight, std::move(placed), curve);
        keys_ = std::move(nowAt);
    }
    if (result.moveEnded)
        dragging_ = false;
    if (result.hovered && !dragging_ && result.hoveredLine >= 0 && result.hoveredLine != selectedLine_ &&
        static_cast<usize>(result.hoveredLine) < lines_.size())
        ImGui::SetTooltip("%s", T("layers.graph.other"));
}

bool AnimLayersEditor::Erase() {
    if (EraseSelectedKeys())
        return true;
    if (!Selected())
        return false;
    WorkshopState& ws = ctx_.app.Edit().Workshop();
    edit::RemoveLayer(ws.layering, ws.layersSelected, static_cast<usize>(ws.layersSelected));
    return true;
}

void AnimLayersEditor::StepBack() {
    addMode_ = false;
}

bool AnimLayersEditor::EraseSelectedKeys() {
    edit::AnimLayer* layer = Selected();
    if (!layer || keys_.empty())
        return false;
    std::vector<edit::WeightKey> kept;
    for (const edit::WeightKey& key : edit::WeightKeys(layer->weight))
        if (std::find(keys_.begin(), keys_.end(), key.ms) == keys_.end())
            kept.push_back(key);
    edit::SetWeightKeys(layer->weight, std::move(kept), edit::WeightCurveOf(layer->weight));
    keys_.clear();
    return true;
}

void AnimLayersEditor::BuildBake(edit::EditSession& session) {
    const wem::Document& document = session.Document();
    const u32 model = session.ModelIndex();
    WorkshopState& ws = ctx_.app.Edit().Workshop();
    ImGui::SeparatorText(T("layers.bake"));
    ImGui::SetNextItemWidth(ImGui::GetContentRegionAvail().x);
    ImGui::InputTextWithHint("##layersname", T("layers.name"), &ws.layersName);
    Tip("layers.name.tip");
    // The last bake's own name is not one taken: that is the one to replace.
    if (edit::ClipNameTaken(document, model, ws.layersBaked, ws.layersName))
        ui::Warn(ui::kWarnAmber, T("animations.name.duplicate"));
}

} // namespace whiteout::flakes

#include "ui/soft_editor.h"

#include "app/viewer_app.h"
#include "documents/workshop_state.h"
#include "edit/anim_edits.h"
#include "edit/anim_sample.h"
#include "edit/bake_status.h"
#include "edit/edit_document.h"
#include "edit/edit_session.h"
#include "edit/element_selection.h"
#include "edit/physics_problems.h"
#include "edit/physics_simulate.h"
#include "edit/pose_stage_edits.h"
#include "edit/soft_edits.h"
#include "edit/soft_state.h"
#include "imgui_palette.h"
#include "imgui_ribbon.h"
#include "localization.h"
#include "ui/hotkeys.h"
#include "ui/select_glyphs.h"
#include "ui/soft_overlay.h"
#include "ui/ui_context.h"

#include <imgui.h>
#include <imgui_stdlib.h>
#include <whiteout/models/wem/geometry/attributes.h>
#include <whiteout/models/wem/physics/soft_drip.h>
#include <whiteout/models/wem/physics/soft_lumps.h>
#include <whiteout/models/wem/physics/soft_step.h>

#include <algorithm>
#include <cstdio>
#include <span>
#include <string>
#include <vector>

namespace whiteout::flakes {

namespace {

namespace wem = ::whiteout::models::wem;
namespace geom = ::whiteout::models::wem::geom;

const char* T(const char* key) {
    return i18n::tr(key);
}

/// @p key's text with the key as its ImGui id.
std::string Id(const char* key) {
    return std::string(T(key)) + "###" + key;
}

void Tip(const char* key) {
    if (ImGui::IsItemHovered(ImGuiHoveredFlags_AllowWhenDisabled))
        ImGui::SetTooltip("%s", T(key));
}

void KeyTip(const char* key, hotkeys::Hotkey hotkey) {
    if (ImGui::IsItemHovered(ImGuiHoveredFlags_AllowWhenDisabled))
        ui::Tooltip(hotkeys::WithKeys(T(key), hotkey).c_str());
}

void Note(const char* text) {
    ImGui::PushStyleColor(ImGuiCol_Text, ImGui::GetStyleColorVec4(ImGuiCol_TextDisabled));
    ImGui::TextWrapped("%s", text);
    ImGui::PopStyleColor();
}

/// A button lit while @p on.
bool Toggle(const char* key, bool on) {
    if (on)
        ImGui::PushStyleColor(ImGuiCol_Button, ImGui::GetStyleColorVec4(ImGuiCol_ButtonActive));
    const bool pressed = ImGui::Button(Id(key).c_str());
    if (on)
        ImGui::PopStyleColor();
    return pressed;
}

/// A row of buttons, the one that is @p value lit: a switch between @p keys.
/// Each has the tip `<key>.tip`, its keys as bound now.
bool Switch(std::span<const char* const> keys, int& value) {
    bool changed = false;
    for (int i = 0; i < static_cast<int>(keys.size()); ++i) {
        if (i > 0)
            ImGui::SameLine(0.0f, ImGui::GetStyle().ItemInnerSpacing.x);
        const bool lit = value == i;
        if (lit)
            ImGui::PushStyleColor(ImGuiCol_Button, ImGui::GetStyleColorVec4(ImGuiCol_ButtonActive));
        if (ImGui::Button(Id(keys[i]).c_str()) && !lit) {
            value = i;
            changed = true;
        }
        if (lit)
            ImGui::PopStyleColor();
        if (ImGui::IsItemHovered(ImGuiHoveredFlags_AllowWhenDisabled))
            ui::Tooltip(hotkeys::Expand(T((std::string(keys[i]) + ".tip").c_str())).c_str());
    }
    return changed;
}

/// The next button on this row when it fits, else on the next.
void Flow(const char* label) {
    const ImGuiStyle& style = ImGui::GetStyle();
    const f32 width = ImGui::CalcTextSize(label, nullptr, true).x + style.FramePadding.x * 2.0f;
    const f32 right = ImGui::GetWindowPos().x + ImGui::GetContentRegionMax().x;
    if (ImGui::GetItemRectMax().x + style.ItemSpacing.x + width <= right)
        ImGui::SameLine();
}

const char* NameOf(const wem::Mesh& mesh, u32 index, std::string& scratch) {
    if (!mesh.name.empty())
        return mesh.name.c_str();
    scratch = "#" + std::to_string(index);
    return scratch.c_str();
}

/// The saved selections any mesh of @p model holds, each once.
std::vector<std::string> SavedSelections(const wem::Model& model) {
    std::vector<std::string> sets;
    for (const wem::Mesh& mesh : model.meshes)
        for (const geom::AttrLayer& layer : mesh.attributes.layers()) {
            const std::string set = geom::selectionSetOf(layer.name);
            if (!set.empty() && std::find(sets.begin(), sets.end(), set) == sets.end())
                sets.push_back(set);
        }
    std::sort(sets.begin(), sets.end());
    return sets;
}

u64 KeyOf(const edit::EditSession& session, u32 salt) {
    return (session.Serial() << 40) ^ (static_cast<u64>(session.Generation()) << 12) ^ salt;
}

/// One entry of a setting that is one of a few.
struct Option {
    int value;
    const char* key;
    /// Listed. One a later phase builds is shown only where a document holds it.
    bool built = true;
};

/// A combo over @p options; true when another was picked.
template <class E>
bool Choose(const char* key, E& value, std::span<const Option> options) {
    const char* shown = "";
    for (const Option& option : options)
        if (option.value == static_cast<int>(value))
            shown = T(option.key);
    bool changed = false;
    ImGui::SetNextItemWidth(ImGui::GetContentRegionAvail().x * 0.5f);
    if (ImGui::BeginCombo(Id(key).c_str(), shown)) {
        for (const Option& option : options) {
            const bool current = option.value == static_cast<int>(value);
            if (!option.built && !current)
                continue;
            if (ImGui::Selectable(T(option.key), current) && !current) {
                value = static_cast<E>(option.value);
                changed = true;
            }
        }
        ImGui::EndCombo();
    }
    return changed;
}

/// A share, shown as a percentage.
bool Share(const char* key, f32& value, f32 low, f32 high) {
    f32 shown = value * 100.0f;
    ImGui::SetNextItemWidth(ImGui::GetContentRegionAvail().x * 0.5f);
    if (!ImGui::SliderFloat(Id(key).c_str(), &shown, low * 100.0f, high * 100.0f, "%.0f %%",
                            ImGuiSliderFlags_AlwaysClamp))
        return false;
    value = shown / 100.0f;
    return true;
}

bool Number(const char* key, f32& value, f32 low, f32 high, const char* format) {
    ImGui::SetNextItemWidth(ImGui::GetContentRegionAvail().x * 0.5f);
    return ImGui::SliderFloat(Id(key).c_str(), &value, low, high, format, ImGuiSliderFlags_AlwaysClamp);
}

constexpr Option kAlong[] = {{static_cast<int>(wem::SoftAlong::Surface), "soft.along.surface"},
                             {static_cast<int>(wem::SoftAlong::Bones), "soft.along.bones"}};
constexpr Option kPulse[] = {{static_cast<int>(wem::SoftPulse::None), "soft.pulse.none"},
                             {static_cast<int>(wem::SoftPulse::Breathe), "soft.pulse.breathe"},
                             {static_cast<int>(wem::SoftPulse::Heartbeat), "soft.pulse.heartbeat"},
                             {static_cast<int>(wem::SoftPulse::Rate), "soft.pulse.rate"}};
constexpr Option kShape[] = {{static_cast<int>(wem::SoftBulgeShape::Round), "soft.bulge.round"},
                             {static_cast<int>(wem::SoftBulgeShape::Ring), "soft.bulge.ring"}};
// Contact comes with the colliders (§8.2).
constexpr Option kFrom[] = {{static_cast<int>(wem::SoftComesFrom::Spans), "soft.from.spans"},
                            {static_cast<int>(wem::SoftComesFrom::Times), "soft.from.times"},
                            {static_cast<int>(wem::SoftComesFrom::Events), "soft.from.events"},
                            {static_cast<int>(wem::SoftComesFrom::Contact), "soft.from.contact"}};
constexpr Option kPattern[] = {{static_cast<int>(wem::SoftWobblePattern::Jelly), "soft.pattern.jelly"},
                               {static_cast<int>(wem::SoftWobblePattern::Sway), "soft.pattern.sway"},
                               {static_cast<int>(wem::SoftWobblePattern::Roll), "soft.pattern.roll"},
                               {static_cast<int>(wem::SoftWobblePattern::Random), "soft.pattern.random"}};
constexpr Option kMode[] = {{static_cast<int>(wem::SoftSquashMode::Auto), "soft.squash.auto"},
                            {static_cast<int>(wem::SoftSquashMode::Keyed), "soft.squash.keyed"}};
constexpr Option kAnchor[] = {{static_cast<int>(wem::SoftAnchor::Bottom), "soft.anchor.bottom"},
                              {static_cast<int>(wem::SoftAnchor::Centre), "soft.anchor.centre"},
                              {static_cast<int>(wem::SoftAnchor::Pivot), "soft.anchor.pivot"}};

constexpr Option kPresets[] = {
    {static_cast<int>(wem::SoftJigglePreset::Custom), "soft.jiggle.preset.custom"},
    {static_cast<int>(wem::SoftJigglePreset::Jelly), "soft.jiggle.preset.jelly"},
    {static_cast<int>(wem::SoftJigglePreset::Fat), "soft.jiggle.preset.fat"},
    {static_cast<int>(wem::SoftJigglePreset::Muscle), "soft.jiggle.preset.muscle"},
    {static_cast<int>(wem::SoftJigglePreset::Rubber), "soft.jiggle.preset.rubber"},
    {static_cast<int>(wem::SoftJigglePreset::WaterBalloon), "soft.jiggle.preset.water_balloon"},
    {static_cast<int>(wem::SoftJigglePreset::Water), "soft.jiggle.preset.water"},
    {static_cast<int>(wem::SoftJigglePreset::Slime), "soft.jiggle.preset.slime"}};

constexpr Option kMeltOrder[] = {{static_cast<int>(wem::SoftMeltOrder::Top), "soft.melt.order.top"},
                                 {static_cast<int>(wem::SoftMeltOrder::Bottom), "soft.melt.order.bottom"},
                                 {static_cast<int>(wem::SoftMeltOrder::AllAtOnce), "soft.melt.order.all"}};
constexpr Option kRipplePlays[] = {{static_cast<int>(wem::SoftRipplePlays::Once), "soft.ripple.plays.once"},
                                   {static_cast<int>(wem::SoftRipplePlays::Loops), "soft.ripple.plays.loops"}};
constexpr Option kThrough[] = {{static_cast<int>(wem::SoftThrough::Skin), "soft.ripple.through.skin"},
                               {static_cast<int>(wem::SoftThrough::Body), "soft.ripple.through.body"}};

constexpr Option kDripPresets[] = {{static_cast<int>(wem::SoftDripPreset::Custom), "soft.jiggle.preset.custom"},
                                   {static_cast<int>(wem::SoftDripPreset::Wax), "soft.drip.wax"},
                                   {static_cast<int>(wem::SoftDripPreset::Slime), "soft.jiggle.preset.slime"},
                                   {static_cast<int>(wem::SoftDripPreset::Blood), "soft.drip.blood"},
                                   {static_cast<int>(wem::SoftDripPreset::Paint), "soft.drip.paint"},
                                   {static_cast<int>(wem::SoftDripPreset::Chocolate), "soft.drip.chocolate"},
                                   {static_cast<int>(wem::SoftDripPreset::Honey), "soft.drip.honey"},
                                   {static_cast<int>(wem::SoftDripPreset::Water), "soft.jiggle.preset.water"}};

/// A place's radius, of the body's size: what its slider and its rim's handle
/// in the view both keep to.
constexpr f32 kLeastRadius = 0.02f;
constexpr f32 kMostRadius = 1.5f;

/// The kinds, in the order *Add* lists them.
constexpr wem::SoftEffectKind kAddable[] = {wem::SoftEffectKind::Inflate, wem::SoftEffectKind::Bulge,
                                            wem::SoftEffectKind::Jiggle,  wem::SoftEffectKind::Wobble,
                                            wem::SoftEffectKind::Blobify, wem::SoftEffectKind::Drip,
                                            wem::SoftEffectKind::SquashStretch,
                                            wem::SoftEffectKind::Melt,    wem::SoftEffectKind::Ripple};

} // namespace

SoftEditor::SoftEditor(UiContext& ctx, SoftOverlay& overlay) : ctx_(ctx), overlay_(overlay) {}

SoftEditor::~SoftEditor() = default;

void SoftEditor::Build(edit::EditSession& session) {
    ViewerApp& app = ctx_.app;
    WorkshopState::Soft& soft = app.Edit().Workshop().soft;
    const wem::Model& model = session.Document().models[session.ModelIndex()];
    if (soft.body != 0 && model.physics.softBody(soft.body) == nullptr)
        soft.PickBody(0);
    if (!soft.looked) {
        soft.looked = true;
        if (soft.body == 0 && !soft.choosing && !model.physics.soft.empty())
            soft.PickBody(model.physics.soft.front().id);
    }
    // *Make the lumps real bones*: confirmed, then once its bake has landed.
    if (soft.toBones) {
        soft.toBones = false;
        StartBones(session);
        return;
    }
    if (bonesFor_ == session.Serial() && !app.Edit().BakingIn(session.Serial())) {
        bonesFor_ = 0;
        if (MakeBones(session))
            return;
    }
    ImGui::SeparatorText(T("soft.title"));
    BuildPicker(session);
    // A step that commits stops the panel there for the frame: what it was
    // drawing from is the document as it was. The rest is kept as tall as it
    // last stood, so a scrolled panel does not jump to its end and back.
    const u64 stood = (session.Serial() << 32) ^ session.Generation();
    const f32 top = ImGui::GetCursorPosY();
    if (soft.body == 0)
        BuildChoosing(session);
    else
        BuildBody(session);
    const f32 drawn = ImGui::GetCursorPosY() - top;
    if (((session.Serial() << 32) ^ session.Generation()) != stood && drawn < height_)
        ImGui::Dummy(ImVec2(0.0f, height_ - drawn));
    else
        height_ = drawn;
    if (!soft.status.empty())
        Note(soft.status.c_str());
    BuildFold(session);
}

void SoftEditor::Play(edit::EditSession& session) {
    WorkshopState::Soft& soft = ctx_.app.Edit().Workshop().soft;
    if (!edit::IsModelClip(session.Document(), session.ModelIndex(), soft.clip) || soft.playing)
        return;
    soft.TogglePlay(edit::ClipMs(session.Document().clips[soft.clip]));
}

void SoftEditor::StartBones(edit::EditSession& session) {
    const u32 modelIndex = session.ModelIndex();
    session.Settle();
    overlay_.EndStroke(session, false);
    edit::CancelSoftEffect(session.Document(), modelIndex, session.State<edit::SoftState>().hold);
    // What needs the bake gets it first: a lump's motion is in a baked
    // animation's keys alone, and the bodies are gone after.
    toBake_ = edit::SoftClipsToBake(session.Document(), modelIndex);
    if (toBake_.empty()) {
        MakeBones(session);
        return;
    }
    bonesFor_ = session.Serial();
    ctx_.app.Edit().StartBake(toBake_);
}

bool SoftEditor::MakeBones(edit::EditSession& session) {
    WorkshopState::Soft& soft = ctx_.app.Edit().Workshop().soft;
    const u32 modelIndex = session.ModelIndex();
    // A bake stopped or refused wrote nothing, and the bodies stay: made
    // bones now, those animations would lose their effects.
    if (!edit::SoftClipsToBake(session.Document(), modelIndex).empty()) {
        soft.status = T("soft.to_bones.stopped");
        return false;
    }
    edit::SoftBonesReport report;
    if (!session.Commit(edit::SoftToBones(session.Document(), modelIndex, session.Profile(), &report)))
        return false;
    char line[256];
    std::snprintf(line, sizeof line, T("soft.to_bones.done"), report.bones, report.keys);
    soft.status = line;
    soft.PickBody(0);
    return true;
}

void SoftEditor::SayUnbaked(u32 unbaked) {
    if (unbaked == 0)
        return;
    WorkshopState::Soft& soft = ctx_.app.Edit().Workshop().soft;
    char line[160];
    std::snprintf(line, sizeof line, T("soft.remade.unbaked"), unbaked);
    if (!soft.status.empty())
        soft.status += " ";
    soft.status += line;
}

void SoftEditor::BuildPicker(edit::EditSession& session) {
    WorkshopState::Soft& soft = ctx_.app.Edit().Workshop().soft;
    const wem::Model& model = session.Document().models[session.ModelIndex()];
    // With none made there is nothing to pick among: the panel is on the choice.
    if (model.physics.soft.empty())
        return;
    ImGui::AlignTextToFramePadding();
    ImGui::TextUnformatted(T("soft.bodies"));
    Tip("soft.body.tip");
    ImGui::SameLine();
    // Lit while the panel is on a body not made yet.
    if (Toggle("soft.body.new", soft.body == 0) && soft.body != 0) {
        soft.PickBody(0);
        soft.choosing = true;
    }
    Tip("soft.body.new.tip");
    for (const wem::SoftBody& each : model.physics.soft) {
        // Its meshes, its Drip's strands aside: what the row lights in the view.
        std::vector<u32> meshes = each.meshes;
        std::erase(meshes, each.drips);
        char summary[96];
        std::snprintf(summary, sizeof summary, T("soft.body.row"), static_cast<unsigned>(meshes.size()),
                      static_cast<unsigned>(each.effects.size()));
        ImGui::PushID(static_cast<int>(each.id));
        const f32 right = ImGui::GetContentRegionAvail().x;
        if (ImGui::Selectable(each.name.c_str(), each.id == soft.body, 0,
                              ImVec2(std::max(right - ImGui::CalcTextSize(summary).x - ImGui::GetStyle().ItemSpacing.x,
                                              ImGui::GetFontSize() * 4.0f),
                                     0.0f)) &&
            each.id != soft.body) {
            soft.PickBody(each.id);
            soft.choosing = false;
        }
        if (ImGui::IsItemHovered())
            overlay_.LightFromList(meshes);
        ImGui::SameLine();
        ImGui::TextDisabled("%s", summary);
        ImGui::PopID();
    }
    ImGui::Spacing();
}

bool SoftEditor::BuildMeshes(edit::EditSession& session) {
    WorkshopState::Soft& soft = ctx_.app.Edit().Workshop().soft;
    const u32 modelIndex = session.ModelIndex();
    const wem::Model& model = session.Document().models[modelIndex];
    const wem::SoftBody* body = soft.body != 0 ? model.physics.softBody(soft.body) : nullptr;
    const RowsKey key{session.Serial(), session.Generation(), session.SelectionSerial(), soft.body};
    if (!(rowsFor_ == key)) {
        rowsFor_ = key;
        rows_ = edit::SoftMeshRows(session.Document(), modelIndex, soft.body);
        rowOffered_.assign(model.meshes.size(), 1);
        rowWhole_.assign(model.meshes.size(), 0);
        rowChosen_.assign(model.meshes.size(), 0);
        if (body == nullptr) {
            // The choice is the Mesh workspace's selection, picked among the
            // meshes the view shows: whole where every point of a mesh is in it.
            const std::vector<u8> pickable = overlay_.Pickable(session);
            for (usize m = 0; m < pickable.size() && m < rowOffered_.size(); ++m)
                rowOffered_[m] = pickable[m];
            for (const wem::SoftMeshPoints& part : overlay_.Chosen(session))
                if (part.mesh < rowChosen_.size())
                    rowChosen_[part.mesh] = static_cast<u32>(part.vertices.size());
            for (const edit::SoftMeshRow& row : rows_)
                if (row.mesh < rowWhole_.size())
                    rowWhole_[row.mesh] = row.points > 0 && rowChosen_[row.mesh] >= row.points ? 1 : 0;
        }
    }
    if (rows_.empty())
        return false;
    ImGui::TextUnformatted(T("soft.meshes"));
    Tip("soft.meshes.tip");
    // Past eight rows the list scrolls: a building has dozens of meshes.
    const usize shown = std::min<usize>(rows_.size(), 8);
    const f32 height = static_cast<f32>(shown) * ImGui::GetFrameHeightWithSpacing() + ImGui::GetStyle().CellPadding.y;
    u32 pressed = wem::kInvalidIndex;
    bool tick = false;
    if (ImGui::BeginTable("##softmeshes", 2,
                          ImGuiTableFlags_SizingStretchProp | ImGuiTableFlags_RowBg |
                              (rows_.size() > shown ? ImGuiTableFlags_ScrollY : 0),
                          ImVec2(0.0f, rows_.size() > shown ? height : 0.0f))) {
        std::string scratch;
        for (const edit::SoftMeshRow& row : rows_) {
            if (row.mesh >= model.meshes.size())
                continue;
            const u32 m = row.mesh;
            // What the row is: the body's or chosen, and whether a tick can change that.
            const bool whole = body != nullptr ? row.held == row.points : rowWhole_[m] != 0;
            const u32 has = body != nullptr ? row.held : rowChosen_[m];
            bool ticked = body != nullptr ? row.held > 0 : whole;
            const char* why = nullptr;
            if (!ticked && row.refusal != nullptr)
                why = row.refusal;
            else if (!ticked && row.free == 0 && row.rides == 0)
                why = "soft.refused.taken";
            const bool offered = rowOffered_[m] != 0 && why == nullptr;
            ImGui::PushID(static_cast<int>(m));
            ImGui::TableNextRow();
            ImGui::TableNextColumn();
            ImGui::BeginDisabled(!offered);
            if (ImGui::Checkbox(NameOf(model.meshes[m], m, scratch), &ticked)) {
                pressed = m;
                tick = ticked;
            }
            ImGui::EndDisabled();
            bool hovered = ImGui::IsItemHovered(ImGuiHoveredFlags_AllowWhenDisabled);
            if (hovered && why != nullptr)
                ImGui::SetTooltip("%s", T(why));
            ImGui::TableNextColumn();
            char line[160];
            const wem::SoftBody* other = row.other != 0 ? model.physics.softBody(row.other) : nullptr;
            if (has > 0 && !whole)
                std::snprintf(line, sizeof line, T("soft.meshes.part"), has, row.points);
            else if (has == 0 && row.rides > 0)
                std::snprintf(line, sizeof line, "%s", T("soft.riders"));
            else if (has == 0 && other != nullptr)
                std::snprintf(line, sizeof line, T("soft.meshes.other"), other->name.c_str());
            else
                std::snprintf(line, sizeof line, T("soft.meshes.points"), row.points);
            ImGui::TextDisabled("%s", line);
            hovered = hovered || ImGui::IsItemHovered();
            // The mesh lit in the view: one that lies under another is found by its row.
            if (hovered) {
                const u32 one[] = {m};
                overlay_.LightFromList(one);
            }
            ImGui::PopID();
        }
        ImGui::EndTable();
    }
    if (pressed == wem::kInvalidIndex)
        return false;
    const u32 one[] = {pressed};
    if (body == nullptr) {
        // Taken whole or let go, and the view armed so the choice shows.
        if (tick)
            overlay_.ChooseMeshes(session, one, true);
        else
            overlay_.LetMeshesGo(session, one);
        soft.choosing = true;
        return false;
    }
    // In or out of the body, its effects and where they act kept. Another
    // body's points of the mesh are not this one's to take.
    wem::SoftMeshPoints part = wem::SoftPointsOfMesh(model, pressed);
    const std::span<const u32> bodyOf =
        model.meshes[pressed].attributes.get<u32>(geom::names::kSoftBody, geom::Domain::Vertex);
    const u32 id = body->id;
    std::erase_if(part.vertices,
                  [&](u32 v) { return tick && v < bodyOf.size() && bodyOf[v] != 0 && bodyOf[v] != id; });
    const std::span<const wem::SoftMeshPoints> named(&part, 1);
    const std::span<const wem::SoftMeshPoints> none;
    // Its last mesh does not leave it, and the panel says what does instead.
    if (const char* refusal = edit::CanChangeSoftRegion(session.Document(), modelIndex, id, tick ? named : none,
                                                        tick ? none : named)) {
        soft.status = T(refusal);
        return false;
    }
    const wem::SoftEffect* drip = edit::SoftDripOf(*body);
    const bool strands = drip != nullptr && !drip->drip->strandNodes.empty();
    edit::SoftState& st = session.State<edit::SoftState>();
    session.Settle();
    overlay_.EndStroke(session, false);
    edit::CancelSoftEffect(session.Document(), modelIndex, st.hold);
    session.BeginGroup(T("soft.meshes"));
    wem::SoftMakeReport report;
    u32 unbaked = 0;
    const bool done = session.Commit(
        edit::ChangeSoftRegion(session.Document(), modelIndex, session.Profile(), id, tick ? named : none,
                               tick ? none : named, &report, &unbaked));
    // A Drip's strands hang from the body as it was: built again, in the one step.
    if (done && strands) {
        edit::SoftDripReport built;
        session.Commit(edit::RemakeSoftDrip(session.Document(), modelIndex, session.Profile(), id, &built));
        unbaked = std::max(unbaked, built.unbaked);
    }
    session.EndGroup();
    if (done) {
        char line[256];
        std::snprintf(line, sizeof line, T("soft.remade"), report.asTheyAre, report.copies, report.surface.made);
        soft.status = line;
        SayUnbaked(unbaked);
        soft.lump = ~0u;
    }
    return done;
}

void SoftEditor::BuildCount(const edit::SoftReadout& read) {
    char line[256];
    std::snprintf(line, sizeof line, T("soft.region.count"), read.count.points, read.modelPoints,
                  static_cast<unsigned>(read.count.shells.size()), static_cast<unsigned>(read.count.bones.size()));
    ImGui::TextWrapped("%s", line);
    Tip("soft.region.count.tip");
    std::snprintf(line, sizeof line, T("soft.region.by_bones"), static_cast<double>(read.count.byBones[0] * 100.0f),
                  static_cast<double>(read.count.byBones[1] * 100.0f),
                  static_cast<double>((read.count.byBones[2] + read.count.byBones[3]) * 100.0f));
    Note(line);
    Tip("soft.region.by_bones.tip");
}

void SoftEditor::BuildLumpLines(const edit::SoftReadout& read, bool made) {
    char line[256];
    std::snprintf(line, sizeof line, T("soft.lumps.bones"), read.asTheyAre, read.copies);
    ImGui::TextWrapped("%s", line);
    Tip("soft.lumps.bones.tip");
    if (read.copies > 0 && read.ridden + read.below + read.staged > 0) {
        std::snprintf(line, sizeof line, T("soft.lumps.why"), read.ridden, read.below, read.staged);
        Note(line);
    }
    const u32 spread = read.surface - read.claimed;
    if (spread > 0) {
        std::snprintf(line, sizeof line, T("soft.lumps.reach"), spread, read.surfaceBones,
                      static_cast<double>(read.reach * 100.0f));
        Note(line);
    }
    if (made && read.claimed > 0) {
        std::snprintf(line, sizeof line, T("soft.lumps.claimed"), read.claimed);
        Note(line);
    }
    if (made && read.riders > 0) {
        std::snprintf(line, sizeof line, T("soft.lumps.riders"), read.riders, read.riderPoints);
        Note(line);
    }
    std::snprintf(line, sizeof line, T("soft.lumps.added"), read.added());
    Note(line);
    Tip("soft.lumps.added.tip");
}

void SoftEditor::BuildChoosing(edit::EditSession& session) {
    ViewerApp& app = ctx_.app;
    WorkshopState::Soft& soft = app.Edit().Workshop().soft;
    edit::SoftState& st = session.State<edit::SoftState>();
    if (!st.formSeeded) {
        st.form.copyAll = edit::SoftCopiesEveryBone(session.Profile());
        st.formSeeded = true;
    }
    const wem::Model& model = session.Document().models[session.ModelIndex()];
    Note(T("soft.intro"));

    ImGui::SeparatorText(T("soft.region"));
    // The ways to choose (§5.1): each writes the Mesh workspace's own selection.
    if (Toggle("soft.choose", soft.choosing))
        soft.choosing = !soft.choosing;
    KeyTip("soft.choose.tip", hotkeys::Hotkey::SoftChoose);
    // What a click in the view takes while it is armed, as the Fracture's.
    ImGui::AlignTextToFramePadding();
    ImGui::TextUnformatted(T("soft.pick"));
    ImGui::SameLine();
    static constexpr const char* kPicks[] = {"soft.pick.meshes", "soft.pick.faces"};
    int pick = soft.pickMeshes ? 0 : 1;
    if (Switch(kPicks, pick)) {
        soft.pickMeshes = pick == 0;
        soft.choosing = true;
    }
    // And how a drag picks, the glyphs every Selection group has; whole meshes
    // are always taken through.
    ImGui::SameLine();
    edit::ElementTools& tools = session.ElementToolState();
    ui::DragGlyphs(true, tools.lasso, soft.pickMeshes ? nullptr : &tools.through);
    const bool add = ImGui::GetIO().KeyShift;
    // The selection's own glyphs in the tool's words (select_glyphs.h); no key
    // runs them here.
    using V = ui::SelectVerb;
    constexpr hotkeys::Hotkey kNoKeys = hotkeys::Hotkey::Count;
    if (ui::SelectButton(V::All, {.label = T("soft.choose.model"), .tipKey = "soft.choose.model.tip", .keys = kNoKeys})) {
        overlay_.ChooseModel(session);
        soft.choosing = true;
    }
    Flow(T("soft.choose.material"));
    if (ImGui::Button(Id("soft.choose.material").c_str()))
        ImGui::OpenPopup("##softmaterials");
    Tip("soft.choose.material.tip");
    if (ImGui::BeginPopup("##softmaterials")) {
        for (u32 s = 0; s < model.materialSlots.size(); ++s) {
            ImGui::PushID(static_cast<int>(s));
            const std::string label =
                model.materialSlots[s].empty() ? "#" + std::to_string(s) : model.materialSlots[s];
            if (ImGui::Selectable(label.c_str())) {
                const u32 one[] = {s};
                overlay_.ChooseMaterials(session, one, add);
                soft.choosing = true;
            }
            ImGui::PopID();
        }
        ImGui::EndPopup();
    }
    Flow(T("soft.choose.bone"));
    const std::vector<u32>& bones = session.Selection().Items();
    ImGui::BeginDisabled(bones.empty());
    if (ImGui::Button(Id("soft.choose.bone").c_str())) {
        overlay_.ChooseBones(session, bones, add);
        soft.choosing = true;
    }
    ImGui::EndDisabled();
    Tip(bones.empty() ? "soft.choose.bone.none" : "soft.choose.bone.tip");
    if (const std::vector<std::string> sets = SavedSelections(model); !sets.empty()) {
        Flow(T("soft.choose.saved"));
        if (ImGui::Button(Id("soft.choose.saved").c_str()))
            ImGui::OpenPopup("##softsets");
        Tip("soft.choose.saved.tip");
        if (ImGui::BeginPopup("##softsets")) {
            for (const std::string& set : sets)
                if (ImGui::Selectable(set.c_str())) {
                    overlay_.ChooseSaved(session, set, add);
                    soft.choosing = true;
                }
            ImGui::EndPopup();
        }
    }
    // What the selection's own commands do to the choice.
    struct Command {
        V verb;
        const char* key;
        edit::ElementCommand command;
    };
    static constexpr Command kCommands[] = {
        {V::Grow, "soft.choose.grow", edit::ElementCommand::Grow},
        {V::Shrink, "soft.choose.shrink", edit::ElementCommand::Shrink},
        {V::Linked, "soft.choose.linked", edit::ElementCommand::Linked},
        {V::None, "soft.choose.none", edit::ElementCommand::None},
    };
    for (usize i = 0; i < std::size(kCommands); ++i) {
        if (i != 0)
            ImGui::SameLine();
        if (ui::SelectButton(kCommands[i].verb, {.label = T(kCommands[i].key), .keys = kNoKeys, .compact = true}))
            overlay_.Command(session, kCommands[i].command);
    }
    // The brush paints faces: whole meshes have none.
    if (!soft.pickMeshes) {
        ImGui::SameLine();
        ImGui::Checkbox(Id("soft.choose.brush").c_str(), &session.PhysicsView().faceBrush);
        Tip("soft.choose.brush.tip");
    }
    BuildMeshes(session);

    const std::vector<wem::SoftMeshPoints>& region = overlay_.Chosen(session);
    if (region.empty()) {
        Note(T("soft.region.none"));
        return;
    }
    // Counted, and proposed (§6.2), once a choice.
    const auto key = [&] {
        return KeyOf(session, session.SelectionSerial()) ^ (static_cast<u64>(st.form.detail) << 32) ^
               (st.form.copyAll ? 1ull << 39 : 0ull) ^ (st.form.chainsAsTheyAre ? 1ull << 38 : 0ull);
    };
    if (st.chosenFor != key()) {
        if (!st.detailByHand)
            st.form.detail = edit::ProposedSoftDetail(
                wem::CountSoftRegion(model, region, edit::SoftTargetOf(session.Profile()).cap));
        st.chosen = edit::ReadSoftRegion(session.Document(), session.ModelIndex(), session.Profile(), region, st.form);
        st.chosenFor = key();
    }
    BuildCount(st.chosen);
    f32 blend = st.form.blend * 100.0f;
    ImGui::SetNextItemWidth(ImGui::GetContentRegionAvail().x * 0.5f);
    if (ImGui::SliderFloat(Id("soft.blend").c_str(), &blend, 0.0f, 50.0f, "%.0f %%"))
        st.form.blend = std::clamp(blend / 100.0f, 0.0f, 0.5f);
    Tip("soft.blend.tip");

    if (ImGui::CollapsingHeader(Id("soft.lumps").c_str(), ImGuiTreeNodeFlags_DefaultOpen)) {
        BuildLumpLines(st.chosen, false);
        ImGui::Checkbox(Id("soft.copy_all").c_str(), &st.form.copyAll);
        Tip("soft.copy_all.tip");
        ImGui::SameLine();
        // Copy every bone copies a chain's bones too: the box says nothing there.
        ImGui::BeginDisabled(st.form.copyAll);
        ImGui::Checkbox(Id("soft.chains").c_str(), &st.form.chainsAsTheyAre);
        ImGui::EndDisabled();
        Tip(st.form.copyAll ? "soft.chains.copied.tip" : "soft.chains.tip");
        int detail = static_cast<int>(st.form.detail);
        ImGui::SetNextItemWidth(ImGui::GetContentRegionAvail().x * 0.5f);
        if (ImGui::SliderInt(Id("soft.detail").c_str(), &detail, 0, 96)) {
            st.form.detail = static_cast<u32>(std::clamp(detail, 0, 96));
            st.detailByHand = true;
        }
        Tip("soft.detail.tip");
    }

    ImGui::SetNextItemWidth(ImGui::GetContentRegionAvail().x * 0.6f);
    ImGui::InputTextWithHint(Id("soft.name").c_str(), edit::kSoftDefaultName, &st.form.name);
    Tip("soft.name.tip");
    if (refusalFor_ != key()) {
        refusalFor_ = key();
        refusal_ = edit::CanMakeSoft(session.Document(), session.ModelIndex(), region);
    }
    const char* refusal = refusal_;
    ImGui::BeginDisabled(refusal != nullptr);
    ImGui::PushStyleColor(ImGuiCol_Button, ImGui::GetStyleColorVec4(ImGuiCol_ButtonActive));
    const bool make = ImGui::Button(Id("soft.make").c_str(), ImVec2(ImGui::GetContentRegionAvail().x, 0.0f));
    ImGui::PopStyleColor();
    ImGui::EndDisabled();
    Tip(refusal != nullptr ? refusal : "soft.make.tip");
    if (make) {
        session.Settle();
        edit::SoftMakeOptions options = st.form;
        options.insideFound = true;
        u32 made = 0;
        wem::SoftMakeReport report;
        if (session.Commit(edit::MakeSoft(session.Document(), session.ModelIndex(), session.Profile(), region,
                                          options, &made, &report))) {
            // The points the Region line counts, not the welded ones the lanes were solved over.
            const u32 points =
                edit::ReadSoftBody(session.Document(), session.ModelIndex(), session.Profile(), made).count.points;
            char line[256];
            std::snprintf(line, sizeof line, T("soft.made"), points, report.asTheyAre, report.copies,
                          report.surface.made);
            soft.status = line;
            soft.PickBody(made);
            soft.choosing = false;
            st.form.name.clear();
            st.detailByHand = false;
            // The points are the body's now: the selection that chose them is let go.
            overlay_.Command(session, edit::ElementCommand::None);
        }
    }
}

void SoftEditor::Remake(edit::EditSession& session) {
    const WorkshopState::Soft& soft = ctx_.app.Edit().Workshop().soft;
    const wem::SoftBody* body = session.Document().models[session.ModelIndex()].physics.softBody(soft.body);
    if (body == nullptr)
        return;
    wem::SoftBody settings = *body;
    settings.blend = blend_;
    settings.detail = static_cast<u32>(std::clamp(detail_, 0, 96));
    RemakeAs(session, settings);
}

void SoftEditor::RemakeAs(edit::EditSession& session, const wem::SoftBody& settings) {
    WorkshopState::Soft& soft = ctx_.app.Edit().Workshop().soft;
    session.Settle();
    wem::SoftMakeReport report;
    u32 unbaked = 0;
    if (session.Commit(edit::RemakeSoft(session.Document(), session.ModelIndex(), session.Profile(), settings,
                                        &report, &unbaked))) {
        char line[256];
        std::snprintf(line, sizeof line, T("soft.remade"), report.asTheyAre, report.copies, report.surface.made);
        soft.status = line;
        // The lumps are numbered again, so their baked tracks went (§11.4).
        SayUnbaked(unbaked);
        soft.lump = ~0u;
    }
}

void SoftEditor::BuildBody(edit::EditSession& session) {
    ViewerApp& app = ctx_.app;
    WorkshopState::Soft& soft = app.Edit().Workshop().soft;
    edit::SoftState& st = session.State<edit::SoftState>();
    const u32 modelIndex = session.ModelIndex();
    const wem::Model& model = session.Document().models[modelIndex];
    const wem::SoftBody& body = *model.physics.softBody(soft.body);
    // The fields follow the document while none is held.
    if (!held_ || editingFor_ != body.id) {
        editingFor_ = body.id;
        name_ = body.name;
        blend_ = body.blend;
        detail_ = static_cast<int>(body.detail);
        held_ = false;
    }
    const u64 key = KeyOf(session, body.id);
    if (st.readFor != key) {
        st.readFor = key;
        st.readout = edit::ReadSoftBody(session.Document(), modelIndex, session.Profile(), body.id);
    }
    const edit::SoftReadout& read = st.readout;

    ImGui::SetNextItemWidth(ImGui::GetContentRegionAvail().x * 0.6f);
    ImGui::InputText(Id("soft.name").c_str(), &name_);
    if (ImGui::IsItemActive())
        held_ = true;
    if (ImGui::IsItemDeactivated()) {
        held_ = false;
        const bool taken = std::any_of(model.physics.soft.begin(), model.physics.soft.end(),
                                       [&](const wem::SoftBody& other) { return other.id != body.id && other.name == name_; });
        if (!name_.empty() && !taken && name_ != body.name) {
            wem::SoftBody renamed = body;
            renamed.name = name_;
            session.Settle();
            session.Commit(edit::SetSoft(session.Document(), modelIndex, renamed));
            return;
        }
    }
    Tip("soft.name.tip");

    if (ImGui::CollapsingHeader(Id("soft.region").c_str(), ImGuiTreeNodeFlags_DefaultOpen)) {
        BuildCount(read);
        if (read.allOrNone > 0) {
            char line[200];
            std::snprintf(line, sizeof line, T("soft.region.all_or_none"), read.allOrNone);
            Note(line);
        }
        if (ImGui::SmallButton(Id("soft.fold").c_str()))
            soft.folding = true;
        Tip("soft.fold.tip");
        if (BuildMeshes(session))
            return;
        BuildInside(session);
        if (BuildMeets(session))
            return;
        f32 blend = blend_ * 100.0f;
        ImGui::SetNextItemWidth(ImGui::GetContentRegionAvail().x * 0.5f);
        if (ImGui::SliderFloat(Id("soft.blend").c_str(), &blend, 0.0f, 50.0f, "%.0f %%"))
            blend_ = std::clamp(blend / 100.0f, 0.0f, 0.5f);
        held_ = held_ || ImGui::IsItemActive();
        if (ImGui::IsItemDeactivated()) {
            held_ = false;
            if (ImGui::IsItemDeactivatedAfterEdit()) {
                Remake(session);
                return;
            }
        }
        Tip("soft.blend.tip");
        if (Toggle("soft.paint", soft.painting))
            soft.TogglePaint();
        KeyTip("soft.paint.tip", hotkeys::Hotkey::SoftPaint);
        if (soft.painting)
            BuildBrush(session);
    }

    if (ImGui::CollapsingHeader(Id("soft.lumps").c_str(), ImGuiTreeNodeFlags_DefaultOpen)) {
        BuildLumpLines(read, true);
        bool copyAll = body.copyAll;
        bool chains = body.chainsAsTheyAre;
        const bool copyChanged = ImGui::Checkbox(Id("soft.copy_all").c_str(), &copyAll);
        Tip("soft.copy_all.tip");
        ImGui::SameLine();
        ImGui::BeginDisabled(body.copyAll);
        const bool chainsChanged = ImGui::Checkbox(Id("soft.chains").c_str(), &chains);
        ImGui::EndDisabled();
        Tip(body.copyAll ? "soft.chains.copied.tip" : "soft.chains.tip");
        if (copyChanged || chainsChanged) {
            wem::SoftBody settings = body;
            settings.copyAll = copyAll;
            settings.chainsAsTheyAre = chains;
            RemakeAs(session, settings);
            return;
        }
        ImGui::SetNextItemWidth(ImGui::GetContentRegionAvail().x * 0.5f);
        ImGui::SliderInt(Id("soft.detail").c_str(), &detail_, 0, 96);
        held_ = held_ || ImGui::IsItemActive();
        if (ImGui::IsItemDeactivated()) {
            held_ = false;
            if (ImGui::IsItemDeactivatedAfterEdit()) {
                Remake(session);
                return;
            }
        }
        Tip("soft.detail.tip");
        if (!read.lanesForProfile) {
            ImGui::TextColored(ui::ChromeInk(ImVec4(0.95f, 0.7f, 0.35f, 1.0f)), "%s", T("soft.lanes.other"));
            ImGui::SameLine();
            if (ImGui::SmallButton(Id("soft.remake").c_str())) {
                Remake(session);
                return;
            }
            Tip("soft.remake.tip");
        }
        BuildFollows(session);
    }

    effectActive_ = false;
    if (BuildEffects(session))
        return;
    // A setting let go is one edit: the value the view was shown.
    if (st.hold.held() && !effectActive_ && !overlay_.Dragging()) {
        session.Settle();
        // Where a Drip's strands hang and how thick they are is in its bones
        // and its mesh: they are built again with the setting, in the one step.
        const u32 held = st.hold.body;
        const wem::SoftBody* tried = session.Document().models[modelIndex].physics.softBody(held);
        const wem::SoftEffect* shown = tried ? tried->effect(st.hold.before.id) : nullptr;
        const bool strands = shown != nullptr && edit::SoftDripNeedsStrands(st.hold.before, *shown);
        if (strands)
            session.BeginGroup(T("soft.kind.drip"));
        u32 unbaked = 0;
        if (session.Commit(edit::FinishSoftEffect(session.Document(), modelIndex, st.hold, &unbaked)) && unbaked > 0) {
            soft.status.clear();
            SayUnbaked(unbaked);
        }
        if (strands) {
            edit::SoftDripReport built;
            if (session.Commit(edit::RemakeSoftDrip(session.Document(), modelIndex, session.Profile(), held, &built)) &&
                built.unbaked > unbaked) {
                soft.status.clear();
                SayUnbaked(built.unbaked);
            }
            session.EndGroup();
        }
        return;
    }
    if (BuildClip(session))
        return;

    if (ImGui::CollapsingHeader(Id("soft.show").c_str(), ImGuiTreeNodeFlags_DefaultOpen)) {
        static constexpr struct {
            const char* key;
            u8 bit;
        } kShows[] = {{"soft.show.lumps", WorkshopState::Soft::Lumps},
                      {"soft.show.softness", WorkshopState::Soft::Softness},
                      {"soft.show.lanes", WorkshopState::Soft::Lanes},
                      {"soft.show.inside", WorkshopState::Soft::Inside},
                      {"soft.show.goal", WorkshopState::Soft::Goal}};
        for (usize i = 0; i < std::size(kShows); ++i) {
            if (i > 0)
                Flow((std::string("[] ") + T(kShows[i].key)).c_str());
            bool on = (soft.show & kShows[i].bit) != 0;
            if (ImGui::Checkbox(Id(kShows[i].key).c_str(), &on))
                soft.show = static_cast<u8>(on ? soft.show | kShows[i].bit : soft.show & ~kShows[i].bit);
            Tip((std::string(kShows[i].key) + ".tip").c_str());
        }
        if (soft.lump < body.lumps.size()) {
            const wem::SoftLump& lump = body.lumps[soft.lump];
            const u32 family = lump.family();
            char line[256];
            std::snprintf(line, sizeof line,
                          T(lump.kind == wem::SoftLumpKind::Bone   ? "soft.lump.bone"
                            : lump.kind == wem::SoftLumpKind::Copy ? "soft.lump.copy"
                                                                   : "soft.lump.surface"),
                          soft.lump + 1, family < model.nodes.size() ? model.nodes.nodes[family].name.c_str() : "?");
            Note(line);
        }
    }

    BuildProblems(session);

    // *Make the lumps real bones* (D1): one way, so it asks first.
    ImGui::Spacing();
    ImGui::BeginDisabled(app.Edit().Baking());
    if (ImGui::Button(Id("soft.to_bones").c_str())) {
        // Counted as it is asked: the Clip section counts only while it is open.
        toBake_ = edit::SoftClipsToBake(session.Document(), modelIndex);
        ImGui::OpenPopup("##softtobones");
    }
    ImGui::EndDisabled();
    Tip("soft.to_bones.tip");
    if (ImGui::BeginPopup("##softtobones")) {
        char line[256];
        ImGui::PushTextWrapPos(ImGui::GetFontSize() * 24.0f);
        ImGui::TextUnformatted(T("soft.to_bones.ask"));
        if (!toBake_.empty()) {
            std::snprintf(line, sizeof line, T("soft.to_bones.ask.bake"), static_cast<unsigned>(toBake_.size()));
            ImGui::TextUnformatted(line);
        }
        ImGui::PopTextWrapPos();
        const bool go = ImGui::Button(Id("soft.to_bones.go").c_str());
        ImGui::SameLine();
        if (ImGui::Button(Id("soft.fold.cancel").c_str()))
            ImGui::CloseCurrentPopup();
        if (go) {
            ImGui::CloseCurrentPopup();
            soft.toBones = true;
        }
        ImGui::EndPopup();
    }
    ImGui::SameLine();
    if (ImGui::Button(Id("soft.remove").c_str())) {
        const std::string name = body.name;
        session.Settle();
        overlay_.EndStroke(session, false);
        edit::CancelSoftEffect(session.Document(), modelIndex, st.hold);
        // A Drip's strands are bones and a mesh: they go first, in the one step.
        session.BeginGroup(T("soft.remove"));
        if (const wem::SoftEffect* drip = edit::SoftDripOf(body))
            session.Commit(
                edit::RemoveSoftDrip(session.Document(), modelIndex, session.Profile(), soft.body, drip->id));
        session.Commit(edit::RemoveSoft(session.Document(), modelIndex, soft.body));
        session.EndGroup();
        // Gone with its strands where its own mesh was deleted and it held theirs alone.
        if (session.Document().models[modelIndex].physics.softBody(soft.body) == nullptr) {
            char line[256];
            std::snprintf(line, sizeof line, T("soft.removed"), name.c_str());
            soft.status = line;
            soft.PickBody(0);
        }
        return;
    }
    Tip("soft.remove.tip");
}

bool SoftEditor::Held::operator()(bool wrote) {
    changed = changed || wrote;
    active = active || ImGui::IsItemActive();
    return wrote;
}

void SoftEditor::BuildFollows(edit::EditSession& session) {
    const WorkshopState::Soft& soft = ctx_.app.Edit().Workshop().soft;
    edit::SoftState& st = session.State<edit::SoftState>();
    const wem::Document& document = session.Document();
    const u32 model = session.ModelIndex();
    const wem::SoftBody* body = document.models[model].physics.softBody(soft.body);
    if (body == nullptr || body->effects.empty())
        return;
    // Until its run over the animation lands, the body is drawn without its swing.
    if (st.preview.Solving())
        Note(T("soft.swing.solving"));
    char line[256];
    if (!edit::IsModelClip(document, model, soft.clip)) {
        // At rest there is no animation to measure over: what the view shows.
        const wem::SoftStepResult* shown = st.preview.ResultOf(soft.body);
        if (shown == nullptr || !shown->moved)
            return;
        if (shown->fit.largestMove <= 1e-9f) {
            Note(T("soft.follows.exact"));
            return;
        }
        std::snprintf(line, sizeof line, T("soft.follows"), static_cast<double>(shown->fit.mean() * 100.0f),
                      static_cast<double>(shown->fit.follows() * 100.0f));
        Note(line);
        Tip("soft.follows.tip");
        return;
    }
    const u64 current = edit::SoftPreview::KeyOf(session.Serial(), session.Generation());
    const u64 key = current ^ (static_cast<u64>(soft.clip) << 20) ^ (static_cast<u64>(soft.body) << 44);
    if (st.followsFor != key) {
        st.followsFor = key;
        st.follows = -1.0f;
        st.followsNext = 0;
        st.followsWorst = 0.0f;
        st.followsLargest = 0.0f;
        st.followsMissed = 0.0f;
        st.followsAsked = 0;
        st.followsMoved = false;
    }
    if (st.follows < 0.0f && !st.hold.held() && st.preview.Current(current)) {
        // A sample a frame: the measure never holds the view up.
        const f32 duration = document.clips[soft.clip].duration;
        const u32 clip = soft.clip;
        const wem::SoftPoseAt poseAt = [&](f32 seconds, std::vector<Matrix44f>& skin) {
            const u32 ms = edit::Milliseconds(seconds);
            skin = edit::PoseNodes(document, model, edit::PoseTime{clip, ms, static_cast<i32>(ms)}).skin;
        };
        bool moved = false;
        const wem::SoftFitReport fit = st.preview.FitAt(
            document, soft.body, clip, edit::SoftPreview::FollowsTime(st.followsNext, duration), poseAt, &moved);
        st.followsMoved = st.followsMoved || moved;
        st.followsWorst = std::max(st.followsWorst, fit.worstMiss);
        st.followsLargest = std::max(st.followsLargest, fit.largestMove);
        if (fit.largestMove > 0.0f) {
            st.followsMissed += fit.meanMiss;
            ++st.followsAsked;
        }
        if (++st.followsNext >= edit::SoftPreview::FollowsSamples(duration))
            st.follows = st.followsLargest > 1e-9f && st.followsAsked != 0
                             ? st.followsMissed / static_cast<f32>(st.followsAsked) / st.followsLargest
                             : 0.0f;
    }
    if (st.follows < 0.0f) {
        Note(T("soft.follows.measuring"));
    } else if (st.followsLargest <= 1e-9f) {
        // Said along the bones, an effect is the lumps' own scale, and a swing
        // is the lumps' own motion: nothing to miss.
        const bool swings = st.preview.RunOf(soft.body) != nullptr;
        Note(T(st.followsMoved || swings ? "soft.follows.exact" : "soft.follows.none"));
    } else {
        std::snprintf(line, sizeof line, T("soft.follows"), static_cast<double>(st.follows * 100.0f),
                      static_cast<double>(st.followsWorst / st.followsLargest * 100.0f));
        Note(line);
        Tip("soft.follows.tip");
    }
}

bool SoftEditor::BuildEffects(edit::EditSession& session) {
    WorkshopState::Soft& soft = ctx_.app.Edit().Workshop().soft;
    const u32 modelIndex = session.ModelIndex();
    const wem::Document& document = session.Document();
    const wem::SoftBody& body = *document.models[modelIndex].physics.softBody(soft.body);
    if (soft.effect != 0 && body.effect(soft.effect) == nullptr) {
        soft.effect = 0;
        soft.placing = false;
    }
    char title[96];
    std::snprintf(title, sizeof title, T("soft.effects.title"), static_cast<unsigned>(body.effects.size()));
    // The ribbon's *Add effect* opens its menu here: folded, the header opens for it.
    if (soft.adding)
        ImGui::SetNextItemOpen(true);
    if (!ImGui::CollapsingHeader((std::string(title) + "###softeffects").c_str(), ImGuiTreeNodeFlags_DefaultOpen))
        return false;
    const bool clipped = edit::IsModelClip(document, modelIndex, soft.clip);

    if (ImGui::Button(Id("soft.effect.add").c_str()) || soft.adding)
        ImGui::OpenPopup("##softaddeffect");
    soft.adding = false;
    Tip("soft.effect.add.tip");
    // §8.10: one click for a body's effects and where they act.
    ImGui::SameLine();
    if (ImGui::Button(Id("soft.quick").c_str()))
        ImGui::OpenPopup("##softquick");
    Tip("soft.quick.tip");
    edit::SoftQuickStart quick = edit::SoftQuickStart::Count;
    if (ImGui::BeginPopup("##softquick")) {
        for (u8 q = 0; q < static_cast<u8>(edit::SoftQuickStart::Count); ++q)
            if (ImGui::MenuItem(T(edit::SoftQuickStartKey(static_cast<edit::SoftQuickStart>(q)))))
                quick = static_cast<edit::SoftQuickStart>(q);
        ImGui::EndPopup();
    }
    if (quick != edit::SoftQuickStart::Count) {
        session.Settle();
        edit::CancelSoftEffect(session.Document(), modelIndex, session.State<edit::SoftState>().hold);
        edit::SoftQuickReport report;
        if (session.Commit(edit::SoftQuickStartEdit(session.Document(), modelIndex, session.Profile(), soft.body, quick,
                                                    &report))) {
            char line[256];
            std::snprintf(line, sizeof line, T("soft.quick.done"), T(edit::SoftQuickStartKey(quick)), report.effects,
                          report.clips);
            soft.status = line;
            SayUnbaked(report.unbaked);
            // Where it placed them, played.
            if (const u32 clip = edit::SoftClipToShow(session.Document(), modelIndex, soft.body, soft.clip);
                clip != soft.clip) {
                soft.clip = clip;
                soft.ms = 0;
            }
            Play(session);
        }
        return true;
    }
    wem::SoftEffectKind add = wem::SoftEffectKind::Count;
    if (ImGui::BeginPopup("##softaddeffect")) {
        for (const wem::SoftEffectKind kind : kAddable) {
            // One model for the body: it has one Jiggle. One mesh of strands: one Drip.
            const bool jiggles = kind == wem::SoftEffectKind::Jiggle && edit::SoftJiggleOf(body) != nullptr;
            const bool drips = kind == wem::SoftEffectKind::Drip && edit::SoftDripOf(body) != nullptr;
            if (ImGui::MenuItem(T(edit::SoftEffectKey(kind)), nullptr, false, !jiggles && !drips))
                add = kind;
            if (jiggles || drips)
                Tip(jiggles ? "soft.jiggle.one" : "soft.drip.one");
        }
        ImGui::EndPopup();
    }
    if (add != wem::SoftEffectKind::Count) {
        // Placed over the animation the strip is on, so it shows at once: one
        // undo step with the effect. At rest nothing acts, so the strip goes
        // to an animation first.
        session.Settle();
        if (!clipped)
            soft.clip = edit::SoftClipToShow(document, modelIndex, soft.body, soft.clip);
        const bool placed = edit::IsModelClip(document, modelIndex, soft.clip);
        session.BeginGroup(T("soft.effect.add"));
        u32 made = 0, unbaked = 0;
        edit::SoftDripReport strands;
        // A Drip comes with its strands: bones and a mesh.
        const bool added =
            add == wem::SoftEffectKind::Drip
                ? session.Commit(edit::AddSoftDrip(session.Document(), modelIndex, session.Profile(), soft.body,
                                                   &made, &strands))
                : session.Commit(
                      edit::AddSoftEffect(session.Document(), modelIndex, soft.body, add, &made, {}, &unbaked));
        if (added)
            SayUnbaked(unbaked);
        if (added && add == wem::SoftEffectKind::Drip) {
            char line[160];
            std::snprintf(line, sizeof line, T("soft.drip.count"), strands.strands, strands.bones);
            soft.status = line;
            SayUnbaked(strands.unbaked);
        }
        // A Jiggle is on in every animation as it is added: it needs no span.
        if (added && placed && add != wem::SoftEffectKind::Jiggle) {
            const wem::SoftSpan whole{0.0f, session.Document().clips[soft.clip].duration, 0.0f, 0.0f};
            session.Commit(edit::SetSoftSpansIn(session.Document(), modelIndex, {soft.clip}, soft.body, made,
                                                {&whole, 1}));
        }
        session.EndGroup();
        if (made != 0)
            soft.effect = made;
        if (added)
            Play(session);
        return true;
    }
    if (body.effects.empty()) {
        Note(T("soft.effects.none"));
        return false;
    }

    // The animations that place each: counted when the document moves.
    if (const u64 key = KeyOf(session, body.id); placedFor_ != key || placedIn_.size() != body.effects.size()) {
        placedFor_ = key;
        placedIn_.assign(body.effects.size(), 0);
        const std::vector<u32> clips = edit::SoftClips(document, modelIndex);
        for (usize e = 0; e < body.effects.size(); ++e)
            for (const u32 clip : clips)
                if (!wem::SoftSpansOf(document, modelIndex, clip, body.id, body.effects[e].id).empty())
                    ++placedIn_[e];
    }
    for (usize e = 0; e < body.effects.size(); ++e) {
        const wem::SoftEffect& effect = body.effects[e];
        ImGui::PushID(static_cast<int>(effect.id));
        bool on = effect.enabled;
        const bool toggled = ImGui::Checkbox("##on", &on);
        Tip("soft.effect.on.tip");
        if (toggled) {
            wem::SoftEffect value = effect;
            value.enabled = on;
            ImGui::PopID();
            session.Settle();
            session.Commit(edit::SetSoftEffect(session.Document(), modelIndex, soft.body, value));
            return true;
        }
        ImGui::SameLine();
        // Its name, then where it acts.
        char where[96];
        if (placedIn_[e] > 0)
            std::snprintf(where, sizeof where, T("soft.effect.where.count"), placedIn_[e]);
        else
            std::snprintf(where, sizeof where, "%s",
                          T(effect.everywhere ? "soft.effect.where.every" : "soft.effect.where.none"));
        const f32 right = ImGui::GetContentRegionAvail().x;
        if (ImGui::Selectable(effect.name.c_str(), soft.effect == effect.id, 0,
                              ImVec2(std::max(right - ImGui::CalcTextSize(where).x - ImGui::GetStyle().ItemSpacing.x,
                                              ImGui::GetFontSize() * 4.0f),
                                     0.0f))) {
            soft.effect = soft.effect == effect.id ? 0 : effect.id;
            soft.placing = false;
        }
        ImGui::SameLine();
        ImGui::TextDisabled("%s", where);
        ImGui::PopID();
    }
    const wem::SoftEffect* picked = soft.effect != 0 ? body.effect(soft.effect) : nullptr;
    if (picked == nullptr)
        shownEffect_ = 0;
    return picked != nullptr && BuildEffect(session, body, *picked);
}

bool SoftEditor::BuildEffect(edit::EditSession& session, const wem::SoftBody& body, const wem::SoftEffect& effect) {
    WorkshopState::Soft& soft = ctx_.app.Edit().Workshop().soft;
    edit::SoftState& st = session.State<edit::SoftState>();
    const u32 modelIndex = session.ModelIndex();
    const wem::Document& document = session.Document();
    wem::SoftEffect value = effect;
    Held held;
    ImGui::PushID(static_cast<int>(effect.id));
    ImGui::SeparatorText(T(edit::SoftEffectKey(effect.kind)));
    // Picked or just added, its section is brought up from under the fold.
    if (shownEffect_ != effect.id) {
        shownEffect_ = effect.id;
        ImGui::SetScrollHereY(0.0f);
    }

    // The name follows the document while its field is not held.
    if (effectNameFor_ != effect.id || !effectNameHeld_) {
        effectNameFor_ = effect.id;
        effectName_ = effect.name;
    }
    ImGui::SetNextItemWidth(ImGui::GetContentRegionAvail().x * 0.6f);
    ImGui::InputText(Id("soft.effect.name").c_str(), &effectName_);
    effectNameHeld_ = ImGui::IsItemActive();
    if (ImGui::IsItemDeactivatedAfterEdit()) {
        const bool taken = std::any_of(body.effects.begin(), body.effects.end(), [&](const wem::SoftEffect& other) {
            return other.id != effect.id && other.name == effectName_;
        });
        if (!effectName_.empty() && !taken && effectName_ != effect.name) {
            value.name = effectName_;
            held.changed = true;
        }
    }

    switch (effect.kind) {
    case wem::SoftEffectKind::Inflate:
        if (value.inflate)
            BuildInflate(session, value, held);
        break;
    case wem::SoftEffectKind::Bulge:
        if (value.bulge)
            BuildBulge(session, value, held);
        break;
    case wem::SoftEffectKind::Wobble:
        if (value.wobble)
            BuildWobble(session, value, held);
        break;
    case wem::SoftEffectKind::SquashStretch:
        if (value.squash)
            BuildSquash(session, value, held);
        break;
    case wem::SoftEffectKind::Jiggle:
        if (value.jiggle && BuildJiggle(session, body, value, held)) {
            ImGui::PopID();
            return true;
        }
        break;
    case wem::SoftEffectKind::Blobify:
        if (value.blobify)
            BuildBlobify(session, body, value, held);
        break;
    case wem::SoftEffectKind::Melt:
        if (value.melt)
            BuildMelt(session, value, held);
        break;
    case wem::SoftEffectKind::Ripple:
        if (value.ripple)
            BuildRipple(session, value, held);
        break;
    case wem::SoftEffectKind::Drip:
        if (value.drip && BuildDrip(session, body, value, held)) {
            ImGui::PopID();
            return true;
        }
        break;
    default:
        break;
    }

    // Where it acts with no span placed (§9). One that reads a span as a
    // progress has no everywhere: it is placed.
    if (!edit::SoftReadsProgress(value)) {
        held(ImGui::Checkbox(Id("soft.effect.everywhere").c_str(), &value.everywhere));
        Tip("soft.effect.everywhere.tip");
    }
    const usize index = static_cast<usize>(&effect - body.effects.data());
    if (!value.everywhere && index < placedIn_.size() && placedIn_[index] == 0)
        Note(T("soft.effect.unplaced"));

    // Its place in the order the effects run, and Remove.
    const bool first = index == 0;
    const bool last = index + 1 >= body.effects.size();
    ImGui::BeginDisabled(first);
    const bool earlier = ImGui::ArrowButton("##earlier", ImGuiDir_Up);
    ImGui::EndDisabled();
    Tip("soft.effect.earlier.tip");
    ImGui::SameLine();
    ImGui::BeginDisabled(last);
    const bool later = ImGui::ArrowButton("##later", ImGuiDir_Down);
    ImGui::EndDisabled();
    Tip("soft.effect.later.tip");
    ImGui::SameLine();
    const bool remove = ImGui::Button(Id("soft.effect.remove").c_str());
    Tip("soft.effect.remove.tip");
    ImGui::PopID();

    effectActive_ = held.active;
    const u32 id = effect.id;
    if (earlier || later || remove) {
        session.Settle();
        edit::CancelSoftEffect(session.Document(), modelIndex, st.hold);
        if (remove) {
            // A Drip goes with its strands: their bones and their mesh.
            u32 unbaked = 0;
            const bool removed =
                effect.kind == wem::SoftEffectKind::Drip
                    ? session.Commit(edit::RemoveSoftDrip(session.Document(), modelIndex, session.Profile(), soft.body,
                                                          id, &unbaked))
                    : session.Commit(edit::RemoveSoftEffect(session.Document(), modelIndex, soft.body, id, &unbaked));
            if (removed && unbaked > 0) {
                soft.status.clear();
                SayUnbaked(unbaked);
            }
            soft.effect = 0;
            soft.placing = false;
        } else {
            session.Commit(edit::MoveSoftEffect(session.Document(), modelIndex, soft.body, id,
                                                static_cast<u32>(earlier ? index - 1 : index + 2)));
        }
        return true;
    }
    if (held.changed)
        edit::TrySoftEffect(session.Document(), modelIndex, soft.body, value, st.hold);
    return false;
}

void SoftEditor::BuildPlace(edit::EditSession& session, wem::SoftEffect& value, Held& held) {
    WorkshopState::Soft& soft = ctx_.app.Edit().Workshop().soft;
    overlay_.EnsurePoints(session, soft.body);
    const f32 size = std::max(session.State<edit::SoftState>().points.size, 1e-9f);
    if (Toggle("soft.place.set", soft.placing)) {
        soft.placing = !soft.placing;
        soft.painting = false;
    }
    Tip("soft.place.set.tip");
    if (soft.placing)
        Note(hotkeys::Expand(T("soft.place.arm")).c_str());
    else if (value.place.mesh == wem::kInvalidIndex)
        Note(T("soft.place.none"));
    // A place of no size takes the default where it is read (§8.2).
    f32 radius = (value.place.radius > 0.0f ? value.place.radius : 0.3f * size) / size;
    // The rim's handle in the view drags over the same range.
    if (held(Share("soft.place.radius", radius, kLeastRadius, kMostRadius)))
        value.place.radius = radius * size;
    Tip("soft.place.radius.tip");
}

void SoftEditor::BuildAxisBone(edit::EditSession& session, u32& bone, Held& held) {
    const wem::Model& model = session.Document().models[session.ModelIndex()];
    const std::vector<u32>& selected = session.Selection().Items();
    ImGui::TextUnformatted(bone < model.nodes.size() ? model.nodes.nodes[bone].name.c_str() : T("soft.axis.bone.unset"));
    ImGui::SameLine();
    ImGui::BeginDisabled(selected.empty());
    if (held(ImGui::SmallButton(Id("soft.axis.bone.take").c_str())) && !selected.empty())
        bone = selected.front();
    ImGui::EndDisabled();
    Tip(selected.empty() ? "soft.choose.bone.none" : "soft.axis.bone.take.tip");
}

void SoftEditor::BuildInflate(edit::EditSession& session, wem::SoftEffect& value, Held& held) {
    const WorkshopState::Soft& soft = ctx_.app.Edit().Workshop().soft;
    const edit::SoftState& st = session.State<edit::SoftState>();
    wem::SoftInflate& inflate = *value.inflate;
    held(Share("soft.effect.amount", value.amount, -0.9f, 3.0f));
    Tip("soft.inflate.amount.tip");
    // A flat patch encloses nothing to take a share of (§8.1).
    const u64 current = edit::SoftPreview::KeyOf(session.Serial(), session.Generation());
    if (const wem::SoftStepper* stepper = st.preview.Current(current) ? st.preview.StepperOf(soft.body) : nullptr;
        stepper != nullptr && !stepper->empty() && !stepper->volume().encloses)
        Note(T("soft.inflate.flat"));
    held(Choose("soft.along", inflate.along, kAlong));
    Tip("soft.along.tip");
    held(ImGui::Checkbox(Id("soft.inflate.toward").c_str(), &inflate.towardPlace));
    Tip("soft.inflate.toward.tip");
    if (inflate.towardPlace) {
        BuildPlace(session, value, held);
        held(ImGui::Checkbox(Id("soft.keep_volume").c_str(), &inflate.keepVolume));
        Tip("soft.inflate.keep.tip");
    }
    if (held(Choose("soft.inflate.pulse", inflate.pulse, kPulse))) {
        // Each rhythm at its own pace, until the rate is set by hand.
        if (inflate.pulse == wem::SoftPulse::Breathe)
            inflate.rate = 0.25f;
        else if (inflate.pulse == wem::SoftPulse::Heartbeat)
            inflate.rate = 1.2f;
    }
    Tip("soft.inflate.pulse.tip");
    if (inflate.pulse != wem::SoftPulse::None) {
        held(Number("soft.inflate.rate", inflate.rate, 0.05f, 4.0f, "%.2f /s"));
        held(Share("soft.inflate.depth", inflate.depth, 0.0f, 1.0f));
        Tip("soft.inflate.depth.tip");
    }
    if (inflate.along == wem::SoftAlong::Surface) {
        int smooth = inflate.smooth;
        ImGui::SetNextItemWidth(ImGui::GetContentRegionAvail().x * 0.5f);
        if (held(ImGui::SliderInt(Id("soft.inflate.smooth").c_str(), &smooth, 0, 8, "%d", ImGuiSliderFlags_AlwaysClamp)))
            inflate.smooth = static_cast<u8>(std::clamp(smooth, 0, 8));
        Tip("soft.inflate.smooth.tip");
        held(Share("soft.inflate.round", inflate.round, 0.0f, 1.0f));
        Tip("soft.inflate.round.tip");
    }
}

void SoftEditor::BuildBlobify(edit::EditSession& session, const wem::SoftBody& body, wem::SoftEffect& value,
                              Held& held) {
    const WorkshopState::Soft& soft = ctx_.app.Edit().Workshop().soft;
    const edit::SoftState& st = session.State<edit::SoftState>();
    wem::SoftBlobify& blobify = *value.blobify;
    held(Share("soft.effect.amount", value.amount, 0.0f, 1.0f));
    Tip("soft.blobify.amount.tip");
    held(Share("soft.blobify.roundness", blobify.roundness, 0.0f, 1.0f));
    Tip("soft.blobify.roundness.tip");
    // What fuses (§8.5), read from the blob the view shows at the playhead:
    // an arm sinks into the side only where it hangs there.
    const u64 current = edit::SoftPreview::KeyOf(session.Serial(), session.Generation());
    const wem::SoftStepper* stepper = st.preview.Current(current) ? st.preview.StepperOf(soft.body) : nullptr;
    const wem::SoftStepResult* shown = stepper != nullptr ? st.preview.ResultOf(soft.body) : nullptr;
    for (usize i = 0; shown != nullptr && !stepper->empty() && i < shown->fuses.size(); ++i) {
        if (shown->fuses[i].first != value.id || !(shown->fuses[i].second > 0.0f))
            continue;
        const f32 share = shown->fuses[i].second / std::max(stepper->rig().points().size, 1e-9f);
        if (share >= 1.0f) {
            Note(T("soft.blobify.fuses.all"));
        } else {
            char line[160];
            std::snprintf(line, sizeof line, T("soft.blobify.fuses"), static_cast<double>(share * 100.0f));
            Note(line);
        }
    }
    held(Share("soft.blobify.swell", blobify.swell, 0.0f, 0.3f));
    Tip("soft.blobify.swell.tip");
    held(ImGui::Checkbox(Id("soft.keep_volume").c_str(), &blobify.keepVolume));
    Tip("soft.blobify.keep.tip");
    // A ball a lump: few of them make a lumpy blob (§8.5).
    if (body.lumps.size() < 32)
        Note(T("soft.blobify.detail"));
}

void SoftEditor::BuildMelt(edit::EditSession& session, wem::SoftEffect& value, Held& held) {
    const WorkshopState::Soft& soft = ctx_.app.Edit().Workshop().soft;
    const edit::SoftState& st = session.State<edit::SoftState>();
    wem::SoftMelt& melt = *value.melt;
    Note(T("soft.melt.span"));
    held(Share("soft.effect.amount", value.amount, 0.0f, 1.0f));
    Tip("soft.melt.amount.tip");
    held(Choose("soft.melt.order", melt.order, kMeltOrder));
    Tip("soft.melt.order.tip");
    held(Share("soft.melt.solidity", melt.solidity, 0.0f, 1.0f));
    Tip("soft.melt.solidity.tip");
    held(Number("soft.melt.puddle", melt.puddle, 1.0f, 4.0f, "x%.2f"));
    Tip("soft.melt.puddle.tip");
    // Its depth is read, not set (§8.8): from the body at rest, when the
    // document or the puddle's size moves.
    const u64 current = edit::SoftPreview::KeyOf(session.Serial(), session.Generation());
    const wem::SoftStepper* stepper = st.preview.Current(current) ? st.preview.StepperOf(soft.body) : nullptr;
    u32 sized = 0;
    std::memcpy(&sized, &melt.puddle, sizeof sized);
    if (const u64 key = current ^ (static_cast<u64>(sized) << 20) ^ (static_cast<u64>(value.id) << 52) ^
                        (static_cast<u64>(soft.body) << 36) ^ (melt.onGrid ? 0 : 1);
        stepper != nullptr && !stepper->empty() && (meltFor_ != key || meltDepth_ < 0.0f) && !held.active) {
        meltFor_ = key;
        const wem::SoftRig& rig = stepper->rig();
        const std::vector<Matrix44f> rest(session.Document().models[session.ModelIndex()].nodes.size(),
                                          Matrix44f::identity());
        std::vector<Vector3f> points;
        rig.carry(rest, points);
        const wem::SoftPool pool = wem::SoftMeltPool(rig, stepper->volume(), wem::SoftMeltColumns(rig), points,
                                                     melt.onGrid ? 0.0f : melt.floor, melt);
        meltDepth_ = pool.height > 0.0f ? pool.depth / pool.height : 0.0f;
    }
    if (meltDepth_ >= 0.0f) {
        char line[128];
        std::snprintf(line, sizeof line, T("soft.melt.depth"), static_cast<double>(meltDepth_ * 100.0f));
        Note(line);
    }
    held(ImGui::Checkbox(Id("soft.melt.floor.grid").c_str(), &melt.onGrid));
    Tip("soft.melt.floor.grid.tip");
    if (!melt.onGrid) {
        ImGui::SetNextItemWidth(ImGui::GetContentRegionAvail().x * 0.5f);
        held(ImGui::InputFloat(Id("soft.melt.floor").c_str(), &melt.floor, 0.0f, 0.0f, "%.2f"));
    }
    held(Share("soft.melt.uneven", melt.uneven, 0.0f, 1.0f));
    Tip("soft.melt.uneven.tip");
    if (melt.uneven > 0.0f) {
        int seed = static_cast<int>(value.seed);
        ImGui::SetNextItemWidth(ImGui::GetContentRegionAvail().x * 0.3f);
        if (held(ImGui::InputInt(Id("soft.seed").c_str(), &seed, 0)))
            value.seed = static_cast<u32>(std::max(seed, 1));
        ImGui::SameLine();
        if (held(ImGui::SmallButton(Id("soft.seed.roll").c_str())))
            value.seed = value.seed * 1664525u + 1013904223u;
        Tip("soft.seed.roll.tip");
    }
    held(ImGui::Checkbox(Id("soft.melt.backward").c_str(), &melt.backward));
    Tip("soft.melt.backward.tip");
    held(ImGui::Checkbox(Id("soft.melt.decay").c_str(), &melt.staysInDecay));
    Tip("soft.melt.decay.tip");
}

bool SoftEditor::BuildDrip(edit::EditSession& session, const wem::SoftBody& body, wem::SoftEffect& value,
                           Held& held) {
    WorkshopState::Soft& soft = ctx_.app.Edit().Workshop().soft;
    wem::SoftDrip& drip = *value.drip;
    Note(T("soft.drip.loop"));
    wem::SoftDripPreset preset = drip.preset;
    // A preset is its neck's law, its speed, its thickness and its stagger.
    if (held(Choose("soft.jiggle.preset", preset, kDripPresets)) && preset != wem::SoftDripPreset::Custom)
        drip = wem::SoftDripPresetOf(preset, drip);
    drip.preset = preset;
    Tip("soft.drip.preset.tip");
    held(Share("soft.effect.amount", value.amount, 0.0f, 1.0f));
    Tip("soft.drip.amount.tip");

    // Where the strands hang, and how many: found, unless they are placed by hand.
    ImGui::BeginDisabled(drip.sitesByHand);
    int sites = drip.sites;
    ImGui::SetNextItemWidth(ImGui::GetContentRegionAvail().x * 0.5f);
    if (held(ImGui::SliderInt(Id("soft.drip.sites").c_str(), &sites, 1, 24, "%d", ImGuiSliderFlags_AlwaysClamp)))
        drip.sites = static_cast<u8>(std::clamp(sites, 1, 24));
    Tip("soft.drip.sites.tip");
    ImGui::SetNextItemWidth(ImGui::GetContentRegionAvail().x * 0.5f);
    held(ImGui::SliderAngle(Id("soft.drip.overhang").c_str(), &drip.overhang, 0.0f, 90.0f, "%.0f deg",
                            ImGuiSliderFlags_AlwaysClamp));
    Tip("soft.drip.sites.tip");
    held(Share("soft.drip.spacing", drip.spacing, 0.02f, 0.5f));
    Tip("soft.drip.sites.tip");
    ImGui::EndDisabled();

    // By hand (§8.6): the drops in the view are dragged, added and taken away.
    {
        overlay_.EnsureSites(session, soft.body);
        const std::vector<edit::SoftSite>& placed = session.State<edit::SoftState>().sites;
        const u32 modelIndex = session.ModelIndex();
        bool byHand = drip.sitesByHand;
        const bool toggled = ImGui::Checkbox(Id("soft.drip.by_hand").c_str(), &byHand);
        Tip("soft.drip.by_hand.tip");
        ImGui::SameLine();
        if (Toggle("soft.drip.place", soft.siting)) {
            soft.siting = !soft.siting;
            soft.painting = false;
            soft.placing = false;
        }
        Tip("soft.drip.place.tip");
        if (soft.siting)
            Note(hotkeys::Expand(T("soft.drip.place.arm")).c_str());
        bool removed = false, thickened = false;
        if (soft.site < placed.size()) {
            char picked[96];
            std::snprintf(picked, sizeof picked, T("soft.drip.site"), static_cast<unsigned>(soft.site + 1),
                          static_cast<unsigned>(placed.size()));
            ImGui::TextUnformatted(picked);
            ImGui::SameLine();
            removed = ImGui::SmallButton(Id("soft.drip.site.remove").c_str());
            KeyTip("soft.drip.site.remove.tip", hotkeys::Hotkey::Delete);
            // Its own thickness follows the document while its slider is not held.
            if (!siteHeld_)
                siteThickness_ = placed[soft.site].thickness;
            Share("soft.drip.site.thickness", siteThickness_, 0.0f, 0.15f);
            siteHeld_ = ImGui::IsItemActive();
            thickened = ImGui::IsItemDeactivatedAfterEdit();
            Tip("soft.drip.site.thickness.tip");
        } else {
            siteHeld_ = false;
        }
        if (removed)
            return overlay_.RemoveSite(session, soft.site);
        if (toggled || thickened) {
            // Taken in hand they stay where they were found; let go, it finds its own.
            const bool letGo = toggled && !byHand;
            std::vector<edit::SoftSite> next = letGo ? std::vector<edit::SoftSite>{} : placed;
            if (thickened && soft.site < next.size())
                next[soft.site].thickness = siteThickness_;
            siteHeld_ = false;
            session.Settle();
            edit::CancelSoftEffect(session.Document(), modelIndex, session.State<edit::SoftState>().hold);
            edit::SoftDripReport report;
            if (session.Commit(edit::SetSoftSites(session.Document(), modelIndex, session.Profile(), body.id, next,
                                                  &report))) {
                char built[160];
                std::snprintf(built, sizeof built, T("soft.drip.count"), report.strands, report.bones);
                soft.status = built;
                SayUnbaked(report.unbaked);
            }
            if (letGo) {
                soft.site = ~0u;
                soft.siting = false;
            }
            return true;
        }
    }

    // How far they fall, and how fast.
    held(ImGui::Checkbox(Id("soft.drip.ground").c_str(), &drip.toGround));
    Tip("soft.drip.length.tip");
    if (!drip.toGround) {
        held(Share("soft.drip.length", drip.length, 0.02f, 2.0f));
        Tip("soft.drip.length.tip");
    }
    bool slid = held(Share("soft.wobble.speed", drip.speed, 0.05f, 4.0f));
    Tip("soft.drip.speed.tip");

    // The strand's profile.
    slid = held(Share("soft.drip.thickness", drip.thickness, 0.005f, 0.15f)) || slid;
    Tip("soft.drip.profile.tip");
    held(Share("soft.drip.neck", drip.neckWidth, 0.05f, 1.0f));
    Tip("soft.drip.profile.tip");
    held(Share("soft.drip.tip_width", drip.tip, 0.5f, 3.0f));
    Tip("soft.drip.profile.tip");
    slid = held(Share("soft.drip.stagger", drip.stagger, 0.0f, 1.0f)) || slid;
    Tip("soft.drip.stagger.tip");
    if (slid)
        drip.preset = wem::SoftDripPreset::Custom;
    held(Share("soft.drip.sway", drip.sway, 0.0f, 1.0f));
    Tip("soft.drip.sway.tip");
    held(Share("soft.drip.pull", drip.pull, 0.0f, 1.0f));
    Tip("soft.drip.pull.tip");
    // *Pinch off*: on or off, then how often. Either way its strands are built
    // again when it is let go: a droplet is a bone and a ball of its own.
    bool pinches = drip.pinchEvery > 0.0f;
    if (held(ImGui::Checkbox(Id("soft.drip.pinch").c_str(), &pinches))) {
        drip.pinchEvery = pinches ? 2.0f : 0.0f;
        drip.preset = wem::SoftDripPreset::Custom;
    }
    Tip("soft.drip.pinch.tip");
    if (pinches) {
        if (held(Number("soft.drip.pinch.every", drip.pinchEvery, 0.2f, 10.0f, "%.1f s")))
            drip.preset = wem::SoftDripPreset::Custom;
        Tip("soft.drip.pinch.tip");
        if (drip.neck == wem::SoftNeckLaw::Sets)
            Note(T("soft.drip.pinch.sets"));
    }

    // What is built, and built again by hand when the body under it changed.
    char line[160];
    std::snprintf(line, sizeof line, T("soft.drip.count"), static_cast<unsigned>(drip.strandAt.size()),
                  static_cast<unsigned>(drip.strandNodes.size() + drip.dropNodes.size()));
    ImGui::TextUnformatted(line);
    ImGui::SameLine();
    const bool remake = ImGui::SmallButton(Id("soft.drip.remake").c_str());
    Tip("soft.drip.remake.tip");
    if (!remake)
        return false;
    const u32 modelIndex = session.ModelIndex();
    session.Settle();
    edit::CancelSoftEffect(session.Document(), modelIndex, session.State<edit::SoftState>().hold);
    edit::SoftDripReport report;
    if (session.Commit(edit::RemakeSoftDrip(session.Document(), modelIndex, session.Profile(), body.id, &report))) {
        std::snprintf(line, sizeof line, T("soft.drip.count"), report.strands, report.bones);
        soft.status = line;
        SayUnbaked(report.unbaked);
    }
    return true;
}

void SoftEditor::BuildRipple(edit::EditSession& session, wem::SoftEffect& value, Held& held) {
    wem::SoftRipple& ripple = *value.ripple;
    Note(T("soft.ripple.weak"));
    BuildPlace(session, value, held);
    held(Share("soft.bulge.height", value.amount, 0.0f, 0.15f));
    Tip("soft.ripple.amount.tip");
    held(Choose("soft.along", ripple.along, kAlong));
    Tip("soft.along.tip");
    held(Choose("soft.ripple.plays", ripple.plays, kRipplePlays));
    Tip("soft.ripple.plays.tip");
    if (ripple.plays == wem::SoftRipplePlays::Once) {
        // A swell from each span's start, or at the animation's events of a name.
        static constexpr Option kStarts[] = {{static_cast<int>(wem::SoftComesFrom::Spans), "soft.from.spans"},
                                             {static_cast<int>(wem::SoftComesFrom::Times), "soft.from.times"},
                                             {static_cast<int>(wem::SoftComesFrom::Events), "soft.from.events"}};
        held(Choose("soft.bulge.from", ripple.from, kStarts));
        if (ripple.from == wem::SoftComesFrom::Events) {
            ImGui::SetNextItemWidth(ImGui::GetContentRegionAvail().x * 0.5f);
            held(ImGui::InputText(Id("soft.bulge.event").c_str(), &ripple.event));
            Tip("soft.bulge.event.tip");
        }
    }
    held(Number("soft.ripple.wavelength", ripple.wavelength, 0.5f, 2.0f, "x%.2f"));
    Tip("soft.ripple.wavelength.tip");
    held(Number("soft.ripple.speed", ripple.speed, 0.2f, 5.0f, "%.2f /s"));
    Tip("soft.ripple.speed.tip");
    held(Choose("soft.ripple.through", ripple.through, kThrough));
    Tip("soft.ripple.through.tip");
    if (ripple.plays == wem::SoftRipplePlays::Once) {
        held(ImGui::Checkbox(Id("soft.ripple.water").c_str(), &ripple.water));
        Tip("soft.ripple.water.tip");
        if (ripple.water) {
            held(Number("soft.ripple.envelope", ripple.envelope, 0.25f, 2.0f, "x%.2f"));
            Tip("soft.ripple.envelope.tip");
        }
        held(Number("soft.ripple.fade_time", ripple.fadeTime, 0.0f, 3.0f, "%.2f s"));
        Tip("soft.ripple.fade.tip");
    }
    held(Share("soft.ripple.fade_distance", ripple.fadeDistance, 0.0f, 1.0f));
    Tip("soft.ripple.fade.tip");
}

void SoftEditor::BuildBulge(edit::EditSession& session, wem::SoftEffect& value, Held& held) {
    wem::SoftBulge& bulge = *value.bulge;
    held(Share("soft.bulge.height", value.amount, -1.0f, 1.0f));
    Tip("soft.bulge.height.tip");
    BuildPlace(session, value, held);
    held(Choose("soft.along", bulge.along, kAlong));
    Tip("soft.along.tip");
    held(Choose("soft.bulge.shape", bulge.shape, kShape));
    Tip("soft.bulge.shape.tip");
    held(ImGui::Checkbox(Id("soft.keep_volume").c_str(), &bulge.keepVolume));
    Tip("soft.bulge.keep.tip");
    held(Choose("soft.bulge.from", bulge.from, kFrom));
    Tip("soft.bulge.from.tip");
    if (bulge.from == wem::SoftComesFrom::Contact)
        Note(T("soft.bulge.contact.note"));
    if (bulge.from == wem::SoftComesFrom::Events) {
        ImGui::SetNextItemWidth(ImGui::GetContentRegionAvail().x * 0.5f);
        held(ImGui::InputText(Id("soft.bulge.event").c_str(), &bulge.event));
        Tip("soft.bulge.event.tip");
    }
    if (bulge.from == wem::SoftComesFrom::Times || bulge.from == wem::SoftComesFrom::Events) {
        held(Number("soft.bulge.rise", bulge.rise, 0.01f, 0.5f, "%.2f s"));
        held(Number("soft.bulge.fall", bulge.fall, 0.02f, 2.0f, "%.2f s"));
        Tip("soft.bulge.rise.tip");
    }
    held(ImGui::Checkbox(Id("soft.bulge.travels").c_str(), &bulge.travels));
    Tip("soft.bulge.travels.tip");
    WorkshopState::Soft& soft = ctx_.app.Edit().Workshop().soft;
    if (bulge.travels) {
        // Along a chain of bones (the ones selected in Nodes, in order), or
        // along a line drawn over the surface: the one set last.
        const std::vector<u32>& selected = session.Selection().Items();
        char line[128];
        if (bulge.chain.size() >= 2)
            std::snprintf(line, sizeof line, T("soft.bulge.chain.count"), static_cast<unsigned>(bulge.chain.size()));
        else if (bulge.line.size() >= 2)
            std::snprintf(line, sizeof line, T("soft.bulge.line.count"), static_cast<unsigned>(bulge.line.size()));
        else
            std::snprintf(line, sizeof line, "%s", T("soft.bulge.path.none"));
        ImGui::TextUnformatted(line);
        ImGui::BeginDisabled(selected.size() < 2);
        if (held(ImGui::SmallButton(Id("soft.bulge.chain").c_str())) && selected.size() >= 2) {
            bulge.chain = selected;
            bulge.line.clear();
            soft.lining = false;
        }
        ImGui::EndDisabled();
        Tip(selected.size() < 2 ? "soft.bulge.chain.need" : "soft.bulge.chain.tip");
        if (Toggle("soft.bulge.line.draw", soft.lining)) {
            soft.lining = !soft.lining;
            soft.placing = false;
            soft.painting = false;
        }
        if (ImGui::IsItemHovered(ImGuiHoveredFlags_AllowWhenDisabled))
            ImGui::SetTooltip("%s", hotkeys::Expand(T("soft.bulge.line.draw.tip")).c_str());
        ImGui::SameLine();
        ImGui::BeginDisabled(bulge.line.empty());
        if (held(ImGui::SmallButton(Id("soft.bulge.line.clear").c_str())))
            bulge.line.clear();
        ImGui::EndDisabled();
        Tip("soft.bulge.line.clear.tip");
        if (soft.lining)
            Note(hotkeys::Expand(T("soft.bulge.line.arm")).c_str());
    } else {
        soft.lining = false;
    }
}

void SoftEditor::BuildWobble(edit::EditSession& session, wem::SoftEffect& value, Held& held) {
    wem::SoftWobble& wobble = *value.wobble;
    held(Choose("soft.wobble.pattern", wobble.pattern, kPattern));
    Tip("soft.wobble.pattern.tip");
    held(Share("soft.effect.amount", value.amount, 0.0f, 0.3f));
    Tip("soft.wobble.amount.tip");
    held(Number("soft.wobble.speed", wobble.speed, 0.2f, 4.0f, "%.2f /s"));
    Tip("soft.wobble.speed.tip");
    if (wobble.pattern == wem::SoftWobblePattern::Roll) {
        held(Number("soft.wobble.size", wobble.size, 0.5f, 4.0f, "%.2f"));
        Tip("soft.wobble.size.tip");
    }
    held(Number("soft.wobble.overlap", wobble.overlap, 0.0f, 1.0f, "%.2f"));
    Tip("soft.wobble.overlap.tip");
    static constexpr Option kAxes[] = {{static_cast<int>(wem::SoftAxis::Auto), "soft.axis.auto"},
                                       {static_cast<int>(wem::SoftAxis::Up), "soft.axis.up"},
                                       {static_cast<int>(wem::SoftAxis::X), "soft.axis.x"},
                                       {static_cast<int>(wem::SoftAxis::Y), "soft.axis.y"},
                                       {static_cast<int>(wem::SoftAxis::Z), "soft.axis.z"},
                                       {static_cast<int>(wem::SoftAxis::Bone), "soft.axis.bone"}};
    held(Choose("soft.axis", wobble.axis, kAxes));
    Tip("soft.axis.tip");
    if (wobble.axis == wem::SoftAxis::Bone)
        BuildAxisBone(session, wobble.axisBone, held);
    held(ImGui::Checkbox(Id("soft.keep_volume").c_str(), &wobble.keepVolume));
    Tip("soft.wobble.keep.tip");
    // The seed turns which way a Sway leans.
    int seed = static_cast<int>(value.seed);
    ImGui::SetNextItemWidth(ImGui::GetContentRegionAvail().x * 0.3f);
    if (held(ImGui::InputInt(Id("soft.seed").c_str(), &seed, 0)))
        value.seed = static_cast<u32>(std::max(seed, 1));
    ImGui::SameLine();
    if (held(ImGui::SmallButton(Id("soft.seed.roll").c_str())))
        value.seed = value.seed * 1664525u + 1013904223u;
    Tip("soft.seed.roll.tip");
}

bool SoftEditor::BuildJiggle(edit::EditSession& session, const wem::SoftBody& body, wem::SoftEffect& value,
                             Held& held) {
    const WorkshopState::Soft& soft = ctx_.app.Edit().Workshop().soft;
    edit::SoftState& st = session.State<edit::SoftState>();
    wem::SoftJiggle& jiggle = *value.jiggle;
    wem::SoftJigglePreset preset = jiggle.preset;
    if (held(Choose("soft.jiggle.preset", preset, kPresets)) && preset != wem::SoftJigglePreset::Custom) {
        // A preset is its five sliders: the rest stay as they stand.
        const wem::SoftJiggle from = wem::SoftJigglePresetOf(preset);
        jiggle.looseness = from.looseness;
        jiggle.bounce = from.bounce;
        jiggle.weight = from.weight;
        jiggle.holdShape = from.holdShape;
        jiggle.keepVolume = from.keepVolume;
    }
    jiggle.preset = preset;
    if (ImGui::IsItemHovered(ImGuiHoveredFlags_AllowWhenDisabled)) {
        // Its five sliders by name: Amount and Limit are below it too, and are not its.
        char tip[640];
        std::snprintf(tip, sizeof tip, T("soft.jiggle.preset.tip"), T("soft.jiggle.looseness"), T("soft.jiggle.bounce"),
                      T("soft.jiggle.weight"), T("soft.jiggle.hold"), T("soft.keep_volume"));
        ImGui::SetTooltip("%s", tip);
    }
    held(Share("soft.effect.amount", value.amount, 0.0f, 2.0f));
    Tip("soft.jiggle.amount.tip");
    bool slid = held(Number("soft.jiggle.looseness", jiggle.looseness, 0.3f, 8.0f, "%.2f /s"));
    Tip("soft.jiggle.looseness.tip");
    slid = held(Share("soft.jiggle.bounce", jiggle.bounce, 0.0f, 1.0f)) || slid;
    Tip("soft.jiggle.bounce.tip");
    slid = held(Share("soft.jiggle.weight", jiggle.weight, 0.0f, 2.0f)) || slid;
    Tip("soft.jiggle.weight.tip");
    // These two are in the body's ways of swinging, which take a moment to find.
    slid = held(Share("soft.jiggle.hold", jiggle.holdShape, 0.0f, 1.0f)) || slid;
    bool finding = ImGui::IsItemActive();
    Tip("soft.jiggle.hold.tip");
    slid = held(Share("soft.keep_volume", jiggle.keepVolume, 0.0f, 1.0f)) || slid;
    finding = finding || ImGui::IsItemActive();
    Tip("soft.jiggle.volume.tip");
    if (slid)
        jiggle.preset = wem::SoftJigglePreset::Custom;
    held(Share("soft.jiggle.limit", jiggle.limit, 0.02f, 1.0f));
    Tip("soft.jiggle.limit.tip");
    held(ImGui::Checkbox(Id("soft.jiggle.in_place").c_str(), &jiggle.keepInPlace));
    Tip("soft.jiggle.in_place.tip");
    held(ImGui::Checkbox(Id("soft.jiggle.floor").c_str(), &jiggle.meetsFloor));
    Tip("soft.jiggle.floor.tip");
    ImGui::SameLine();
    held(ImGui::Checkbox(Id("soft.jiggle.world").c_str(), &jiggle.worldForces));
    Tip("soft.jiggle.world.tip");
    if (finding)
        Note(T("soft.jiggle.modes.held"));

    // What the sliders come to, and what the animation shown makes of them.
    char line[256];
    const f32 looseness = std::max(jiggle.looseness, 0.05f);
    std::snprintf(line, sizeof line, T("soft.jiggle.rate"), static_cast<double>(looseness),
                  static_cast<double>(std::log(100.0f) / (wem::SoftDampingOf(jiggle.bounce) * 6.2831853f * looseness)));
    Note(line);
    if (const wem::SoftRun* run = st.preview.RunOf(body.id)) {
        // How far, in the animation shown: one that moves slowly throws it
        // too little to see, and nothing else here says so.
        const f32 reach = edit::SoftSwingReach(value, run->swing.over);
        std::snprintf(line, sizeof line, T("soft.jiggle.reach"), static_cast<double>(reach * 100.0f));
        Note(line);
        if (reach < edit::kSoftSwingSeen)
            Note(T("soft.jiggle.quiet"));
        if (run->swing.over > 1.0f)
            Note(T("soft.jiggle.limited"));
        if (run->swing.atEnd > 0.1f)
            Note(T("soft.jiggle.at_end"));
    }

    if (BuildKicks(session, body))
        return true;

    // *Swings*: the bones used as they are, each on or off.
    u32 bones = 0, swinging = 0;
    edit::SoftSwingCount(body, bones, swinging);
    if (bones == 0)
        return false;
    std::snprintf(line, sizeof line, T("soft.jiggle.swings"), swinging, bones);
    ImGui::TextUnformatted(line);
    Tip("soft.jiggle.swings.tip");
    const std::vector<u32> selected = session.Selection().Items();
    ImGui::BeginDisabled(selected.empty());
    const bool on = ImGui::SmallButton(Id("soft.jiggle.swings.on").c_str());
    Tip(selected.empty() ? "soft.jiggle.swings.pick.tip" : "soft.jiggle.swings.tip");
    ImGui::SameLine();
    const bool off = ImGui::SmallButton(Id("soft.jiggle.swings.off").c_str());
    Tip(selected.empty() ? "soft.jiggle.swings.pick.tip" : "soft.jiggle.swings.tip");
    ImGui::EndDisabled();
    ImGui::SameLine();
    const bool reset = ImGui::SmallButton(Id("soft.jiggle.swings.reset").c_str());
    Tip("soft.jiggle.swings.tip");
    if (!on && !off && !reset)
        return false;
    const u32 modelIndex = session.ModelIndex();
    session.Settle();
    edit::CancelSoftEffect(session.Document(), modelIndex, st.hold);
    session.Commit(reset ? edit::ResetSoftSwings(session.Document(), modelIndex, soft.body)
                         : edit::SetSoftSwings(session.Document(), modelIndex, soft.body, selected, on));
    return true;
}

bool SoftEditor::BuildKicks(edit::EditSession& session, const wem::SoftBody& body) {
    WorkshopState::Soft& soft = ctx_.app.Edit().Workshop().soft;
    edit::SoftState& st = session.State<edit::SoftState>();
    const u32 modelIndex = session.ModelIndex();
    const u32 id = body.id;
    const std::vector<edit::SoftKick> kicks = edit::SoftKicksOf(body);
    if (!edit::SoftIsKick(body, soft.kick)) {
        soft.kick = 0;
        soft.kicking = false;
    }
    ImGui::TextUnformatted(T("soft.kicks"));
    Tip("soft.kicks.tip");
    ImGui::SameLine();
    const bool add = ImGui::SmallButton(Id("soft.kick.add").c_str());
    Tip("soft.kicks.tip");
    // A setting of the Jiggle in the hand is put back first: one edit at a time.
    const auto settle = [&] {
        session.Settle();
        edit::CancelSoftEffect(session.Document(), modelIndex, st.hold);
    };
    if (add) {
        // It lands at once, as an effect added shows at once: on the body's
        // front, at the playhead of the animation the strip is on, one undo
        // step. The next click on the body moves it.
        settle();
        if (!edit::IsModelClip(session.Document(), modelIndex, soft.clip))
            soft.clip = edit::SoftClipToShow(session.Document(), modelIndex, id, soft.clip);
        const bool shown = edit::IsModelClip(session.Document(), modelIndex, soft.clip);
        u32 made = 0;
        session.BeginGroup(T("soft.kick.add"));
        const bool added = session.Commit(edit::AddSoftKick(session.Document(), modelIndex, id, edit::SoftKick{}, &made));
        if (added && shown) {
            const f32 mark[] = {static_cast<f32>(soft.ms) / 1000.0f};
            session.Commit(edit::SetSoftKickMarks(session.Document(), modelIndex, soft.clip, id, made, mark));
        }
        session.EndGroup();
        if (added) {
            soft.kick = made;
            soft.kicking = true;
            soft.placing = false;
            soft.painting = false;
            Play(session);
        }
        return true;
    }
    static constexpr struct {
        const char* key;
        Vector3f way;
    } kWays[] = {{"soft.kick.into", {0, 0, 0}}, {"soft.axis.up", {0, 0, 1}}, {"soft.kick.down", {0, 0, -1}},
                 {"+X", {1, 0, 0}},             {"-X", {-1, 0, 0}},          {"+Y", {0, 1, 0}},
                 {"-Y", {0, -1, 0}}};
    const auto wayName = [](const char* key) { return key[0] == '+' || key[0] == '-' ? key : T(key); };
    for (usize k = 0; k < kicks.size(); ++k) {
        edit::SoftKick kick = kicks[k];
        ImGui::PushID(static_cast<int>(kick.id));
        char name[64];
        std::snprintf(name, sizeof name, T("soft.kick.name"), static_cast<unsigned>(k + 1));
        if (ImGui::Selectable(name, soft.kick == kick.id)) {
            soft.kick = soft.kick == kick.id ? 0 : kick.id;
            soft.kicking = false;
        }
        if (soft.kick != kick.id) {
            ImGui::PopID();
            continue;
        }
        ImGui::Indent();
        bool changed = false;
        // Its strength is written when the slider is let go.
        f32 strength = kickHeld_ == kick.id ? kickStrength_ : kick.strength;
        ImGui::SetNextItemWidth(ImGui::GetContentRegionAvail().x * 0.5f);
        if (ImGui::SliderFloat(Id("soft.kick.strength").c_str(), &strength, 0.5f, 50.0f, "%.1f g",
                               ImGuiSliderFlags_AlwaysClamp)) {
            kickHeld_ = kick.id;
            kickStrength_ = strength;
        }
        if (ImGui::IsItemDeactivated() && kickHeld_ == kick.id) {
            kick.strength = kickStrength_;
            kickHeld_ = 0;
            changed = true;
        }
        Tip("soft.kick.strength.tip");
        const char* shown = "";
        for (const auto& way : kWays)
            if ((way.way - kick.direction).length() < 1e-4f)
                shown = wayName(way.key);
        ImGui::SetNextItemWidth(ImGui::GetContentRegionAvail().x * 0.5f);
        if (ImGui::BeginCombo(Id("soft.kick.direction").c_str(), shown)) {
            for (const auto& way : kWays) {
                const bool current = (way.way - kick.direction).length() < 1e-4f;
                if (ImGui::Selectable(wayName(way.key), current) && !current) {
                    kick.direction = way.way;
                    changed = true;
                }
            }
            ImGui::EndCombo();
        }
        Tip("soft.kick.direction.tip");
        if (Toggle("soft.place.set", soft.kicking)) {
            soft.kicking = !soft.kicking;
            soft.placing = false;
            soft.painting = false;
        }
        Tip("soft.kick.place.tip");
        const bool clipped = edit::IsModelClip(session.Document(), modelIndex, soft.clip);
        ImGui::SameLine();
        ImGui::BeginDisabled(!clipped);
        const bool here = ImGui::SmallButton(Id("soft.kick.here").c_str());
        ImGui::EndDisabled();
        Tip("soft.kick.here.tip");
        ImGui::SameLine();
        const bool remove = ImGui::SmallButton(Id("soft.kick.remove").c_str());
        if (soft.kicking)
            Note(hotkeys::Expand(T("soft.place.arm")).c_str());
        else if (kick.place.mesh == wem::kInvalidIndex)
            Note(T("soft.kick.unplaced"));
        else if (clipped && edit::SoftKickMarks(session.Document(), modelIndex, soft.clip, id, kick.id).empty())
            Note(T("soft.kick.unmarked"));
        ImGui::Unindent();
        ImGui::PopID();
        if (!changed && !here && !remove)
            continue;
        settle();
        if (remove) {
            session.Commit(edit::RemoveSoftKick(session.Document(), modelIndex, id, kick.id));
            soft.kick = 0;
            soft.kicking = false;
        } else if (here) {
            std::vector<f32> marks = edit::SoftKickMarks(session.Document(), modelIndex, soft.clip, id, kick.id);
            marks.push_back(static_cast<f32>(soft.ms) / 1000.0f);
            session.Commit(edit::SetSoftKickMarks(session.Document(), modelIndex, soft.clip, id, kick.id, marks));
        } else {
            session.Commit(edit::SetSoftKick(session.Document(), modelIndex, id, kick));
        }
        return true;
    }
    return false;
}

bool SoftEditor::BuildMeets(edit::EditSession& session) {
    const WorkshopState::Soft& soft = ctx_.app.Edit().Workshop().soft;
    const u32 modelIndex = session.ModelIndex();
    const wem::Model& model = session.Document().models[modelIndex];
    const wem::SoftBody& body = *model.physics.softBody(soft.body);
    // A model with no collider has nothing to list: Physics makes them.
    if (model.physics.colliders.empty())
        return false;
    char title[96];
    std::snprintf(title, sizeof title, "%s (%u)###softmeets", T("soft.meets"),
                  static_cast<unsigned>(body.colliders.size()));
    const bool open = ImGui::TreeNodeEx(title, ImGuiTreeNodeFlags_SpanAvailWidth);
    Tip("soft.meets.tip");
    if (!open)
        return false;
    bool committed = false;
    for (const wem::ClothCollider& collider : model.physics.colliders) {
        bool met = std::find(body.colliders.begin(), body.colliders.end(), collider.id) != body.colliders.end();
        const std::string label =
            std::string(collider.node < model.nodes.size() ? model.nodes.nodes[collider.node].name.c_str()
                                                           : T("physics.collider.root")) +
            ", " + T(collider.kind == wem::ClothColliderKind::Plane ? "physics.collider.plane" : "physics.collider.capsule");
        ImGui::PushID(static_cast<int>(collider.id));
        const bool pressed = ImGui::Checkbox(label.c_str(), &met);
        ImGui::PopID();
        if (!pressed)
            continue;
        std::vector<u32> wanted = body.colliders;
        if (met)
            wanted.push_back(collider.id);
        else
            std::erase(wanted, collider.id);
        session.Settle();
        session.Commit(edit::SetSoftColliders(session.Document(), modelIndex, soft.body, std::move(wanted)));
        committed = true;
        break;
    }
    ImGui::TreePop();
    return committed;
}

void SoftEditor::BuildSquash(edit::EditSession& session, wem::SoftEffect& value, Held& held) {
    wem::SoftSquash& squash = *value.squash;
    const bool wasAuto = squash.mode == wem::SoftSquashMode::Auto;
    if (held(Choose("soft.squash.mode", squash.mode, kMode))) {
        // Keyed has no motion to read an axis from.
        if (wasAuto && squash.axis == wem::SoftAxis::Motion)
            squash.axis = wem::SoftAxis::Up;
    }
    Tip("soft.squash.mode.tip");
    const bool automatic = squash.mode == wem::SoftSquashMode::Auto;
    if (automatic) {
        held(Share("soft.effect.amount", value.amount, 0.0f, 2.0f));
        Tip("soft.squash.amount.auto.tip");
    } else {
        held(Share("soft.effect.amount", value.amount, -1.0f, 1.0f));
        Tip("soft.squash.amount.keyed.tip");
    }
    const Option axes[] = {{static_cast<int>(wem::SoftAxis::Motion), "soft.axis.motion", automatic},
                           {static_cast<int>(wem::SoftAxis::Up), "soft.axis.up"},
                           {static_cast<int>(wem::SoftAxis::Bone), "soft.axis.bone"},
                           {static_cast<int>(wem::SoftAxis::X), "soft.axis.x", false},
                           {static_cast<int>(wem::SoftAxis::Y), "soft.axis.y", false},
                           {static_cast<int>(wem::SoftAxis::Z), "soft.axis.z", false},
                           {static_cast<int>(wem::SoftAxis::Auto), "soft.axis.auto", false}};
    held(Choose("soft.axis", squash.axis, axes));
    Tip("soft.axis.tip");
    if (squash.axis == wem::SoftAxis::Bone)
        BuildAxisBone(session, squash.axisBone, held);
    if (automatic) {
        held(Share("soft.squash.stretch", squash.stretch, 0.0f, 1.0f));
        Tip("soft.squash.stretch.tip");
        held(Share("soft.squash.squash", squash.squash, 0.0f, 1.0f));
        Tip("soft.squash.squash.tip");
        held(Share("soft.squash.turning", squash.turning, 0.0f, 1.0f));
        Tip("soft.squash.turning.tip");
        held(Number("soft.squash.drag", squash.drag, 0.0f, 1.0f, "%.2f"));
        Tip("soft.squash.drag.tip");
        held(Number("soft.squash.windup", squash.windUp, 0.0f, 1.0f, "%.2f"));
        Tip("soft.squash.windup.tip");
        held(Number("soft.squash.smoothing", squash.smoothing, 0.02f, 0.3f, "%.2f s"));
        Tip("soft.squash.smoothing.tip");
    }
    held(Choose("soft.squash.anchor", squash.anchor, kAnchor));
    Tip("soft.squash.anchor.tip");
}

bool SoftEditor::BuildClip(edit::EditSession& session) {
    ViewerApp& app = ctx_.app;
    const WorkshopState::Soft& soft = app.Edit().Workshop().soft;
    const edit::SoftState& st = session.State<edit::SoftState>();
    const wem::Document& document = session.Document();
    const u32 model = session.ModelIndex();
    const wem::SoftBody& body = *document.models[model].physics.softBody(soft.body);
    if (body.effects.empty())
        return false;
    if (!ImGui::CollapsingHeader(Id("soft.clip").c_str(), ImGuiTreeNodeFlags_DefaultOpen))
        return false;
    const bool clipped = edit::IsModelClip(document, model, soft.clip);
    const bool baking = app.Edit().BakingIn(session.Serial());
    if (const u64 key = KeyOf(session, soft.clip); bakeFor_ != key && !st.hold.held() && !baking) {
        bakeFor_ = key;
        clipState_ = clipped ? edit::SoftBakeStateOf(document, model, soft.clip) : edit::SoftBakeState::None;
        toBake_ = edit::SoftClipsToBake(document, model);
    }
    const ImVec4 amber(0.95f, 0.72f, 0.35f, 1.0f);
    char line[320];
    if (!clipped) {
        Note(T("soft.clip.rest"));
    } else {
        const wem::Clip& clip = document.clips[soft.clip];
        const wem::PhysicsBake* record = clip.physics && clip.physics->baked ? &*clip.physics->baked : nullptr;
        if (clipState_ == edit::SoftBakeState::None) {
            Note(T("soft.clip.none"));
        } else if (clipState_ == edit::SoftBakeState::Unbaked) {
            ImGui::PushStyleColor(ImGuiCol_Text, amber);
            ImGui::TextWrapped("%s", T("soft.clip.unbaked"));
            ImGui::PopStyleColor();
        } else if (record != nullptr) {
            // This body's line of the bake's record.
            for (std::size_t i = 0; i < record->softIds.size() && i < record->softKeys.size() &&
                                    i < record->softLumps.size() && i < record->softWithin.size() &&
                                    i < record->softFollows.size();
                 ++i)
                if (record->softIds[i] == body.id) {
                    std::snprintf(line, sizeof line, T("soft.clip.baked"), record->softLumps[i], record->softKeys[i],
                                  static_cast<double>(record->softWithin[i]),
                                  static_cast<double>(record->softFollows[i] * 100.0f));
                    ImGui::TextWrapped("%s", line);
                }
            if (clipState_ == edit::SoftBakeState::OutOfDate) {
                ImGui::PushStyleColor(ImGuiCol_Text, amber);
                ImGui::TextWrapped("%s", T("soft.clip.stale"));
                ImGui::PopStyleColor();
            }
        }
        ImGui::BeginDisabled(baking || clipState_ == edit::SoftBakeState::None);
        if (ImGui::Button(record != nullptr ? Id("soft.clip.rebake").c_str() : Id("soft.bake").c_str()))
            app.Edit().StartBake({soft.clip});
        ImGui::EndDisabled();
        Tip("soft.bake.tip");
        ImGui::SameLine();
        ImGui::BeginDisabled(baking || record == nullptr);
        const bool unbake = ImGui::Button(Id("soft.clip.unbake").c_str());
        ImGui::EndDisabled();
        Tip("soft.clip.unbake.tip");
        if (unbake) {
            session.Settle();
            session.Commit(edit::UnbakeEdit(session.Document(), model, soft.clip));
            return true;
        }
    }
    // Every clip that needs it, at once (§11.4).
    if (!toBake_.empty()) {
        std::snprintf(line, sizeof line, T("soft.clip.bake_all"), static_cast<unsigned>(toBake_.size()));
        ImGui::BeginDisabled(baking);
        if (ImGui::Button((std::string(line) + "###softbakeall").c_str()))
            app.Edit().StartBake(toBake_);
        ImGui::EndDisabled();
        Tip("soft.clip.bake_all.tip");
    }
    if (baking) {
        ImGui::ProgressBar(app.Edit().BakeShareDone(), ImVec2(ImGui::GetContentRegionAvail().x * 0.6f, 0.0f));
        ImGui::SameLine();
        if (ImGui::SmallButton(Id("soft.clip.cancel").c_str()))
            app.Edit().CancelBake();
    }
    // What the last bake did, or why it did not.
    const EditService::BakeStatus& last = app.Edit().LastBake();
    if (last.session == session.Serial() && !baking) {
        if (last.refused != nullptr) {
            ImGui::PushStyleColor(ImGuiCol_Text, ui::ChromeInk(ImVec4(0.95f, 0.42f, 0.38f, 1.0f)));
            ImGui::TextWrapped("%s %s", T(last.refused), last.error.c_str());
            ImGui::PopStyleColor();
        } else {
            for (const wem::BakeReport::SoftLine& done : last.soft)
                if (done.body == body.id) {
                    std::snprintf(line, sizeof line, T("soft.clip.result"), last.clips, done.lumps, done.keys,
                                  static_cast<double>(done.within), static_cast<double>(done.follows * 100.0f));
                    Note(line);
                }
        }
    }
    // Said before a bake does it: a bone used as it is gets keys of its own.
    if (const usize bones = edit::SoftBonesKeyedInPlace(document, model, body.id).size(); bones > 0) {
        std::snprintf(line, sizeof line, T("soft.clip.in_place"), static_cast<unsigned>(bones));
        Note(line);
    }
    return false;
}

void SoftEditor::BuildBrush(edit::EditSession& session) {
    edit::SoftState& st = session.State<edit::SoftState>();
    static constexpr struct {
        const char* key;
        edit::SoftBrushMode mode;
    } kModes[] = {{"soft.brush.add", edit::SoftBrushMode::Add},
                  {"soft.brush.subtract", edit::SoftBrushMode::Subtract},
                  {"soft.brush.set", edit::SoftBrushMode::Set},
                  {"soft.brush.smooth", edit::SoftBrushMode::Smooth}};
    for (usize i = 0; i < std::size(kModes); ++i) {
        if (i > 0)
            ImGui::SameLine(0.0f, ImGui::GetStyle().ItemInnerSpacing.x);
        if (Toggle(kModes[i].key, st.brushMode == kModes[i].mode))
            st.brushMode = kModes[i].mode;
    }
    Tip("soft.brush.tip");
    const f32 width = ImGui::GetContentRegionAvail().x * 0.5f;
    ImGui::SetNextItemWidth(width);
    ImGui::SliderFloat(Id("soft.brush.radius").c_str(), &st.brushPixels, 4.0f, 200.0f, "%.0f px");
    f32 strength = st.brushStrength * 100.0f;
    ImGui::SetNextItemWidth(width);
    if (ImGui::SliderFloat(Id("soft.brush.strength").c_str(), &strength, 1.0f, 100.0f, "%.0f %%"))
        st.brushStrength = std::clamp(strength / 100.0f, 0.01f, 1.0f);
    if (st.brushMode == edit::SoftBrushMode::Set) {
        f32 value = st.brushValue * 100.0f;
        ImGui::SetNextItemWidth(width);
        if (ImGui::SliderFloat(Id("soft.brush.value").c_str(), &value, 0.0f, 100.0f, "%.0f %%"))
            st.brushValue = std::clamp(value / 100.0f, 0.0f, 1.0f);
    }
}

void SoftEditor::BuildInside(edit::EditSession& session) {
    WorkshopState::Soft& soft = ctx_.app.Edit().Workshop().soft;
    overlay_.EnsurePoints(session, soft.body);
    const edit::SoftState& st = session.State<edit::SoftState>();
    const u32 modelIndex = session.ModelIndex();
    const wem::Model& model = session.Document().models[modelIndex];
    const wem::SoftBody& body = *model.physics.softBody(soft.body);
    const auto labelOf = [&](const wem::SoftPart& part, u32 points, char* label, usize size) {
        std::string scratch;
        const char* mesh = NameOf(model.meshes[part.mesh], part.mesh, scratch);
        if (part.material < model.materialSlots.size())
            std::snprintf(label, size, T("soft.inside.part_material"), mesh, model.materialSlots[part.material].c_str(),
                          points);
        else
            std::snprintf(label, size, T("soft.inside.part"), mesh, points);
    };
    if (!st.inside.empty()) {
        ImGui::TextUnformatted(T("soft.inside"));
        Tip("soft.inside.tip");
    }
    for (usize i = 0; i < st.inside.size(); ++i) {
        const wem::SoftInside& found = st.inside[i];
        if (found.part.mesh >= model.meshes.size())
            continue;
        const auto same = [&](const wem::SoftPart& part) {
            return part.mesh == found.part.mesh && part.material == found.part.material;
        };
        bool kept = std::any_of(body.inside.begin(), body.inside.end(), same);
        char label[224];
        labelOf(found.part, found.points, label, sizeof label);
        ImGui::PushID(static_cast<int>(i));
        const bool changed = ImGui::Checkbox(label, &kept);
        // A part beside the body may ride it instead (§5.4): it joins the body.
        ImGui::SameLine();
        const bool ride = ImGui::SmallButton(Id("soft.riders.take").c_str());
        Tip("soft.riders.take.tip");
        ImGui::PopID();
        if (!changed && !ride)
            continue;
        wem::SoftBody settings = body;
        if (ride)
            settings.riders.push_back(found.part);
        else if (kept)
            settings.inside.push_back(found.part);
        else
            std::erase_if(settings.inside, same);
        session.Settle();
        u32 unbaked = 0;
        const bool done = session.Commit(
            edit::RemakeSoft(session.Document(), modelIndex, session.Profile(), settings, nullptr, &unbaked));
        if (ride) {
            const wem::SoftBody* now = session.Document().models[modelIndex].physics.softBody(soft.body);
            const bool rides = done && now != nullptr && std::any_of(now->riders.begin(), now->riders.end(), same);
            soft.status = T(rides ? "soft.riders.taken" : "soft.riders.refused");
            soft.lump = ~0u;
        } else if (done && unbaked > 0) {
            soft.status.clear();
        }
        if (done)
            SayUnbaked(unbaked);
        return;
    }

    // The body's own parts, and which of them ride it rigidly. One part that
    // does not ride is the body itself: nothing to choose.
    const u64 key = KeyOf(session, body.id);
    if (partsFor_ != key) {
        partsFor_ = key;
        parts_ = edit::SoftPartsOfBody(model, body.id);
    }
    const bool any =
        std::any_of(parts_.begin(), parts_.end(), [](const edit::SoftOwnPart& part) { return part.rides; });
    if (parts_.size() < 2 && !any)
        return;
    // Folded until a part rides: a body's own layers are listed here too, and
    // are seldom what is meant to ride.
    const bool open = any || ImGui::TreeNodeEx(Id("soft.riders").c_str(), ImGuiTreeNodeFlags_SpanAvailWidth);
    if (any)
        ImGui::TextUnformatted(T("soft.riders"));
    Tip("soft.riders.tip");
    if (!open)
        return;
    const struct Pop {
        bool tree;
        ~Pop() {
            if (tree)
                ImGui::TreePop();
        }
    } pop{!any};
    for (usize i = 0; i < parts_.size(); ++i) {
        const edit::SoftOwnPart& own = parts_[i];
        if (own.part.mesh >= model.meshes.size())
            continue;
        bool rides = own.rides;
        char label[224];
        labelOf(own.part, own.points, label, sizeof label);
        ImGui::PushID(static_cast<int>(1000 + i));
        const bool changed = ImGui::Checkbox(label, &rides);
        ImGui::PopID();
        if (!changed)
            continue;
        wem::SoftBody settings = body;
        if (rides)
            settings.riders.push_back(own.part);
        else
            std::erase_if(settings.riders, [&](const wem::SoftPart& rider) {
                return rider.mesh == own.part.mesh &&
                       (rider.material == wem::kInvalidIndex || own.part.material == wem::kInvalidIndex ||
                        rider.material == own.part.material);
            });
        session.Settle();
        u32 unbaked = 0;
        if (session.Commit(
                edit::RemakeSoft(session.Document(), modelIndex, session.Profile(), settings, nullptr, &unbaked))) {
            soft.status = T(rides ? "soft.riders.taken" : "soft.riders.let_go");
            SayUnbaked(unbaked);
            soft.lump = ~0u;
        }
        return;
    }
}

void SoftEditor::BuildProblems(edit::EditSession& session) {
    const WorkshopState::Soft& soft = ctx_.app.Edit().Workshop().soft;
    // Found when the document moves, and not while a setting is in the hand.
    const u64 key = KeyOf(session, soft.body) ^ (static_cast<u64>(session.Profile()) << 56);
    if (problemsFor_ != key && !session.State<edit::SoftState>().hold.held()) {
        problemsFor_ = key;
        problems_.clear();
        for (edit::PhysicsProblem& row :
             edit::FindSoftProblems(session.Document(), session.ModelIndex(), session.Profile()))
            if (row.soft == soft.body)
                problems_.push_back(std::move(row));
    }
    const std::vector<edit::PhysicsProblem>& rows = problems_;
    if (rows.empty())
        return;
    char title[96];
    std::snprintf(title, sizeof title, T("physics.problems.title"), static_cast<int>(rows.size()));
    if (!ImGui::CollapsingHeader((std::string(title) + "###softproblems").c_str(), ImGuiTreeNodeFlags_DefaultOpen))
        return;
    for (usize i = 0; i < rows.size(); ++i) {
        const edit::PhysicsProblem& row = rows[i];
        char text[512];
        std::snprintf(text, sizeof text, T(row.key.c_str()), row.subject.c_str());
        const ImVec4 ink = row.severity == wem::Severity::Error     ? ui::ChromeInk(ImVec4(0.95f, 0.42f, 0.38f, 1.0f))
                           : row.severity == wem::Severity::Warning ? ui::ChromeInk(ImVec4(0.95f, 0.72f, 0.35f, 1.0f))
                                                                    : ImGui::GetStyleColorVec4(ImGuiCol_TextDisabled);
        ImGui::PushStyleColor(ImGuiCol_Text, ink);
        ImGui::TextWrapped("%s", text);
        ImGui::PopStyleColor();
        if (row.fix == edit::ProblemFix::None)
            continue;
        ImGui::PushID(static_cast<int>(i));
        char fix[160];
        if (row.fix == edit::ProblemFix::SoftDetail)
            std::snprintf(fix, sizeof fix, T("soft.fix.detail"), row.detail);
        else if (row.fix == edit::ProblemFix::SoftRadius)
            std::snprintf(fix, sizeof fix, "%s", T("soft.fix.radius"));
        else if (row.fix == edit::ProblemFix::SoftCopyAll)
            std::snprintf(fix, sizeof fix, "%s", T("soft.copy_all"));
        else if (row.fix == edit::ProblemFix::SoftLink)
            std::snprintf(fix, sizeof fix, "%s", T("soft.fix.link"));
        else if (row.fix == edit::ProblemFix::SoftSplit)
            std::snprintf(fix, sizeof fix, "%s", T("soft.fix.split"));
        else
            std::snprintf(fix, sizeof fix, "%s", T("soft.remake"));
        const bool pressed = ImGui::SmallButton(fix);
        if (row.fix == edit::ProblemFix::SoftLink)
            Tip("soft.fix.link.tip");
        else if (row.fix == edit::ProblemFix::SoftSplit)
            Tip("soft.fix.split.tip");
        ImGui::PopID();
        if (pressed) {
            const edit::PhysicsProblem taken = row;
            session.Settle();
            if (edit::StageFix(taken.fix)) {
                // The offer of §6.2: Link stages, and what they are until one is turned on.
                const usize before = session.Document().models[session.ModelIndex()].poseStages.size();
                if (session.Commit(edit::FixStageProblem(session.Document(), session.ModelIndex(), taken,
                                                         T("edit.constraints.kind.link")))) {
                    char line[320];
                    std::snprintf(line, sizeof line, T("soft.linked"),
                                  static_cast<unsigned>(
                                      session.Document().models[session.ModelIndex()].poseStages.size() - before));
                    ctx_.app.Edit().Workshop().soft.status = line;
                }
                return;
            }
            // A remake from a row says what the panel's own does: what was
            // made, and how many animations lost their bake to it.
            const wem::SoftBody* body = session.Document().models[session.ModelIndex()].physics.softBody(taken.soft);
            const bool remakes = taken.fix == edit::ProblemFix::SoftDetail || taken.fix == edit::ProblemFix::SoftRemake ||
                                 taken.fix == edit::ProblemFix::SoftCopyAll;
            if (remakes && body != nullptr) {
                wem::SoftBody settings = *body;
                if (taken.fix == edit::ProblemFix::SoftDetail)
                    settings.detail = taken.detail;
                if (taken.fix == edit::ProblemFix::SoftCopyAll)
                    settings.copyAll = true;
                RemakeAs(session, settings);
                return;
            }
            session.Commit(edit::FixProblem(session.Document(), session.ModelIndex(), taken));
            return;
        }
    }
}

void SoftEditor::BuildFold(edit::EditSession& session) {
    WorkshopState::Soft& soft = ctx_.app.Edit().Workshop().soft;
    if (!soft.folding)
        return;
    // Opened from inside a header: begun here, under the panel's own id stack.
    if (!ImGui::IsPopupOpen("###softfold"))
        ImGui::OpenPopup("###softfold");
    const std::string title = std::string(T("soft.fold.title")) + "###softfold";
    bool open = true;
    if (!ImGui::BeginPopupModal(title.c_str(), &open, ImGuiWindowFlags_AlwaysAutoResize)) {
        soft.folding = false;
        return;
    }
    edit::SoftState& st = session.State<edit::SoftState>();
    const u32 modelIndex = session.ModelIndex();
    const wem::Model& model = session.Document().models[modelIndex];
    if (soft.body == 0 || model.physics.softBody(soft.body) == nullptr || !open) {
        soft.folding = false;
        ImGui::CloseCurrentPopup();
        ImGui::EndPopup();
        return;
    }
    ImGui::PushTextWrapPos(ImGui::GetFontSize() * 26.0f);
    ImGui::TextUnformatted(T("soft.fold.intro"));
    ImGui::PopTextWrapPos();
    f32 under = st.foldUnder * 100.0f;
    ImGui::SetNextItemWidth(ImGui::GetFontSize() * 12.0f);
    if (ImGui::SliderFloat(Id("soft.fold.under").c_str(), &under, 1.0f, 40.0f, "%.0f %%"))
        st.foldUnder = std::clamp(under / 100.0f, 0.01f, 0.4f);
    // The cost, before it is taken: counted when the threshold is let go.
    const u64 key = KeyOf(session, soft.body) ^ (static_cast<u64>(st.foldUnder * 1000.0f) << 1);
    if (st.foldFor != key && !ImGui::IsItemActive()) {
        st.foldFor = key;
        st.foldPlan = wem::PlanSoftFold(model, edit::SoftRegionOfBody(model, soft.body), st.foldUnder,
                                        edit::SoftTargetOf(session.Profile()).cap);
        st.foldShift = edit::SoftFoldLargestShift(session.Document(), modelIndex, st.foldPlan);
    }
    const wem::SoftFoldPlan& plan = st.foldPlan;
    char line[256];
    std::snprintf(line, sizeof line, T("soft.fold.changes"), static_cast<unsigned>(plan.changes.size()),
                  static_cast<double>(st.foldShift));
    ImGui::TextUnformatted(line);
    std::snprintf(line, sizeof line, T("soft.fold.before"), plan.before[0], plan.before[1], plan.before[2],
                  plan.before[3]);
    Note(line);
    std::snprintf(line, sizeof line, T("soft.fold.after"), plan.after[0], plan.after[1], plan.after[2],
                  plan.after[3]);
    Note(line);
    ImGui::BeginDisabled(plan.changes.empty() || st.foldFor != key);
    const bool fold = ImGui::Button(Id("soft.fold.apply").c_str());
    ImGui::EndDisabled();
    ImGui::SameLine();
    const bool cancel = ImGui::Button(Id("soft.fold.cancel").c_str());
    if (fold) {
        session.Settle();
        wem::SoftFoldPlan done;
        u32 unbaked = 0;
        if (session.Commit(edit::FoldSoftWeights(session.Document(), modelIndex, session.Profile(), soft.body,
                                                 st.foldUnder, &done, &unbaked))) {
            std::snprintf(line, sizeof line, T("soft.folded"), static_cast<unsigned>(done.changes.size()));
            soft.status = line;
            SayUnbaked(unbaked);
            soft.lump = ~0u;
        }
    }
    if (fold || cancel) {
        soft.folding = false;
        ImGui::CloseCurrentPopup();
    }
    ImGui::EndPopup();
}

} // namespace whiteout::flakes

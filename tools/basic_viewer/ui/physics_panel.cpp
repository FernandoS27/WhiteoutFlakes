#include "ui/physics_panel.h"

#include "app/viewer_app.h"
#include "documents/document_manager.h"
#include "edit/anim_curves.h"
#include "edit/bake_status.h"
#include "edit/edit_document.h"
#include "edit/edit_session.h"
#include "edit/element_selection.h"
#include "edit/element_view.h"
#include "edit/physics_create.h"
#include "edit/node_edits.h"
#include "edit/physics_cloth.h"
#include "edit/physics_edits.h"
#include "edit/physics_forces.h"
#include "edit/anim_edits.h"
#include "edit/physics_list.h"
#include "edit/physics_simulate.h"
#include "edit/physics_wheel_commands.h"
#include "edit/pose_stage_edits.h"
#include "edit/timeline_state.h"
#include "imgui_palette.h"
#include "imgui_ribbon.h"
#include "localization.h"
#include "ui/hotkeys.h"
#include "ui/physics_create_tool.h"
#include "ui/physics_list_window.h"
#include "ui/physics_overlay.h"
#include "ui/physics_ribbon.h"
#include "ui/select_glyphs.h"
#include "ui/ui_context.h"
#include "ui/ui_layout.h"
#include "ui/ui_metrics.h"
#include "ui/workspace_layout.h"
#include "ui/widgets.h"

#include <imgui.h>
#include <imgui_stdlib.h>
#include <whiteout/models/wem/physics/materials.h>
#include <whiteout/models/wem/reflect_bytes.h>
#include <whiteout/models/wem/skinning/mirror.h>

#include <algorithm>
#include <cctype>
#include <cmath>
#include <cstdio>
#include <string>
#include <vector>

namespace whiteout::flakes {

namespace {

namespace wem = ::whiteout::models::wem;
namespace geom = wem::geom;
namespace fit = edit::fit;

constexpr f32 kDegrees = 180.0f / 3.14159265f;

const char* T(const char* key) {
    return i18n::tr(key);
}

/// @p key's text with the key as its ImGui id: two keys that read the same in
/// some language stay two items.
std::string Id(const char* key) {
    return std::string(T(key)) + "###" + key;
}

void Note(const char* key) {
    ImGui::PushStyleColor(ImGuiCol_Text, ImGui::GetStyleColorVec4(ImGuiCol_TextDisabled));
    ImGui::TextWrapped("%s", T(key));
    ImGui::PopStyleColor();
}

const char* MotionKey(wem::BodyMotion motion) {
    switch (motion) {
    case wem::BodyMotion::Dynamic:
        return "physics.motion.dynamic";
    case wem::BodyMotion::Static:
        return "physics.motion.static";
    default:
        return "physics.motion.kinematic";
    }
}

const char* JointKey(wem::JointKind kind) {
    switch (kind) {
    case wem::JointKind::Spherical:
        return "physics.joint.spherical";
    case wem::JointKind::Revolute:
        return "physics.joint.revolute";
    case wem::JointKind::ConeTwist:
        return "physics.joint.cone_twist";
    case wem::JointKind::Weld:
        return "physics.joint.weld";
    case wem::JointKind::Prismatic:
        return "physics.joint.prismatic";
    default:
        return "physics.joint.distance";
    }
}

const char* FrictionKey(wem::JointFriction friction) {
    switch (friction) {
    case wem::JointFriction::Torque:
        return "physics.friction.torque";
    case wem::JointFriction::GravityHold:
        return "physics.friction.gravity_hold";
    default:
        return "physics.friction.none";
    }
}

const char* MotorKey(wem::JointMotorMode mode) {
    switch (mode) {
    case wem::JointMotorMode::Position:
        return "physics.motor.position";
    case wem::JointMotorMode::Velocity:
        return "physics.motor.velocity";
    default:
        return "physics.motor.off";
    }
}

const char* StartKey(wem::RigStart start) {
    switch (start) {
    case wem::RigStart::OnDeath:
        return "physics.start.on_death";
    case wem::RigStart::Always:
        return "physics.start.always";
    case wem::RigStart::Never:
        return "physics.start.never";
    default:
        return "physics.start.animated";
    }
}

const char* ShapeKey(wem::PhysicsShapeKind kind) {
    switch (kind) {
    case wem::PhysicsShapeKind::Box:
        return "physics.shape.box";
    case wem::PhysicsShapeKind::Sphere:
        return "physics.shape.sphere";
    case wem::PhysicsShapeKind::Capsule:
        return "physics.shape.capsule";
    case wem::PhysicsShapeKind::Cylinder:
        return "physics.shape.cylinder";
    case wem::PhysicsShapeKind::ConvexHull:
        return "physics.shape.hull";
    default:
        return "physics.shape.mesh";
    }
}

const char* ColliderKey(wem::ClothColliderKind kind) {
    return kind == wem::ClothColliderKind::Plane ? "physics.collider.plane" : "physics.collider.capsule";
}

/// A combo over @p count values of @p E, each named by @p key. True on a pick.
template <class E>
bool EnumCombo(const char* label, E& value, u32 count, const char* (*key)(E)) {
    bool picked = false;
    if (ImGui::BeginCombo(label, T(key(value)))) {
        for (u32 k = 0; k < count; ++k) {
            const E option = static_cast<E>(k);
            if (ImGui::Selectable(Id(key(option)).c_str(), option == value) && option != value) {
                value = option;
                picked = true;
            }
        }
        ImGui::EndCombo();
    }
    return picked;
}

std::string NodeName(const wem::NodeTree& tree, u32 node) {
    return node < tree.size() ? tree.nodes[node].name : std::string(T("physics.root"));
}

std::string SectionName(u32 mesh, u32 section) {
    char text[96];
    std::snprintf(text, sizeof text, T("physics.section_name"), static_cast<int>(mesh), static_cast<int>(section));
    return text;
}

using Kind = edit::PhysicsPick::Kind;
using Shape = wem::PhysicsShapeKind;

bool Contains(const std::vector<u32>& ids, u32 id) {
    return std::find(ids.begin(), ids.end(), id) != ids.end();
}

constexpr f32 kLabelWidth = 96.0f;

// ---- The Create tab's buttons (§7.2, §7.4, §7.6) ----------------------------

constexpr const char* kCategoryKeys[] = {"physics.create.bodies", "physics.create.joints", "physics.create.setups",
                                         "physics.create.forces", "physics.create.cloth"};
constexpr ui::Icon kCategoryIcons[] = {ui::Icon::Capsule, ui::Icon::ConeTwist, ui::Icon::Ragdoll, ui::Icon::ForceField,
                                       ui::Icon::Cloth};
constexpr u8 kForcesCategory = 3;
constexpr u8 kClothCategory = 4;

const char* CageKindKey(wem::ClothCageKind kind) {
    switch (kind) {
    case wem::ClothCageKind::Auto:
        return "physics.cloth.cage.auto";
    case wem::ClothCageKind::AsModelled:
        return "physics.cloth.cage.as_modelled";
    case wem::ClothCageKind::Grid:
        return "physics.cloth.cage.grid";
    case wem::ClothCageKind::Strip:
        return "physics.cloth.cage.strip";
    case wem::ClothCageKind::Reduced:
        return "physics.cloth.cage.reduced";
    case wem::ClothCageKind::FromFaces:
        return "physics.cloth.cage.from_faces";
    case wem::ClothCageKind::Count:
        break;
    }
    return "physics.cloth.cage.auto";
}

const char* BakeIntoKey(wem::ClothBakeInto into) {
    return into == wem::ClothBakeInto::FullDetail ? "physics.cloth.bake_into.full" : "physics.cloth.bake_into.bones";
}

/// @p bones' names, comma-separated, or @p none's text.
std::string BoneNames(const wem::NodeTree& tree, const std::vector<u32>& bones, const char* none) {
    std::string names;
    for (const u32 bone : bones) {
        if (bone >= tree.size())
            continue;
        names += names.empty() ? "" : ", ";
        names += tree.nodes[bone].name;
    }
    return names.empty() ? std::string(T(none)) : names;
}

/// The cloth bones as a line of names and a ▾ that ticks bones in and out,
/// filtered as typed (Blizzard's *Add Skin Bones*, *Remove Skin Bones*).
/// True when @p bones changed.
bool BoneChecklist(const char* key, const wem::NodeTree& tree, std::vector<u32>& bones, const char* none) {
    bool changed = false;
    ImGui::PushID(key);
    ImGui::TextWrapped("%s", BoneNames(tree, bones, none).c_str());
    if (ImGui::Button(Id(key).c_str()))
        ImGui::OpenPopup("##bones");
    if (ImGui::IsItemHovered())
        ui::Tooltip(T((std::string(key) + ".tip").c_str()));
    if (ImGui::BeginPopup("##bones")) {
        static char filter[64] = "";
        ImGui::SetNextItemWidth(ImGui::GetFontSize() * 14.0f);
        ImGui::InputTextWithHint("##filter", T("physics.cloth.bones.filter"), filter, sizeof filter);
        ImGui::BeginChild("##list", ImVec2(ImGui::GetFontSize() * 16.0f, ImGui::GetFontSize() * 18.0f));
        for (u32 n = 0; n < tree.size(); ++n) {
            const wem::Node& node = tree.nodes[n];
            if (node.removed || node.kind != wem::NodeKind::Bone)
                continue;
            if (filter[0] != 0) {
                std::string a = node.name, b = filter;
                for (char& c : a)
                    c = static_cast<char>(std::tolower(static_cast<unsigned char>(c)));
                for (char& c : b)
                    c = static_cast<char>(std::tolower(static_cast<unsigned char>(c)));
                if (a.find(b) == std::string::npos)
                    continue;
            }
            bool in = Contains(bones, n);
            ImGui::PushID(static_cast<int>(n));
            if (ImGui::Checkbox(node.name.c_str(), &in)) {
                if (in)
                    bones.insert(std::upper_bound(bones.begin(), bones.end(), n), n);
                else
                    std::erase(bones, n);
                changed = true;
            }
            ImGui::PopID();
        }
        ImGui::EndChild();
        ImGui::EndPopup();
    }
    ImGui::PopID();
    return changed;
}

/// What each target makes of a body kind (§7.2).
const char* BodyTip(Shape kind) {
    switch (kind) {
    case Shape::Sphere:
        return "physics.create.sphere.tip";
    case Shape::Box:
        return "physics.create.box.tip";
    case Shape::Cylinder:
        return "physics.create.cylinder.tip";
    case Shape::ConvexHull:
        return "physics.create.hull.tip";
    case Shape::TriangleMesh:
        return "physics.create.mesh.tip";
    default:
        return "physics.create.capsule.tip";
    }
}

/// What each joint kind is for, and which targets keep it (§7.4).
const char* JointTip(wem::JointKind kind) {
    switch (kind) {
    case wem::JointKind::Revolute:
        return "physics.create.hinge.tip";
    case wem::JointKind::Spherical:
        return "physics.create.ball.tip";
    case wem::JointKind::Weld:
        return "physics.create.weld.tip";
    case wem::JointKind::Prismatic:
        return "physics.create.slider.tip";
    case wem::JointKind::Distance:
        return "physics.create.distance.tip";
    default:
        return "physics.create.cone_twist.tip";
    }
}

constexpr const char* kRangeKeys[] = {"physics.range.stiff", "physics.range.normal", "physics.range.loose",
                                      "physics.range.free", "physics.range.by_role"};
static_assert(std::size(kRangeKeys) == static_cast<usize>(edit::RangePreset::Count));
constexpr const char* kPivotKeys[] = {"physics.pivot.child", "physics.pivot.parent", "physics.pivot.contact"};
static_assert(std::size(kPivotKeys) == static_cast<usize>(edit::JoinPivot::Count));

const char* RangeKey(edit::RangePreset preset) {
    return kRangeKeys[static_cast<usize>(preset)];
}

const char* PivotKey(edit::JoinPivot pivot) {
    return kPivotKeys[static_cast<usize>(pivot)];
}

/// A button drawn lit while what it names is on.
bool LitButton(const char* label, bool lit, ImVec2 size) {
    if (lit)
        ImGui::PushStyleColor(ImGuiCol_Button, ImGui::GetStyleColorVec4(ImGuiCol_ButtonActive));
    const bool pressed = ImGui::Button(label, size);
    if (lit)
        ImGui::PopStyleColor();
    return pressed;
}

/// A lit button with @p icon before its word.
bool GlyphButton(const char* label, ui::Icon icon, bool lit, ImVec2 size) {
    const ImGuiStyle& style = ImGui::GetStyle();
    const f32 glyph = ImGui::GetFontSize();
    ImGui::PushStyleVar(ImGuiStyleVar_ButtonTextAlign, ImVec2(0.0f, 0.5f));
    ImGui::PushStyleVar(ImGuiStyleVar_FramePadding,
                        ImVec2(style.FramePadding.x * 2.0f + glyph, style.FramePadding.y));
    const bool pressed = LitButton(label, lit, size);
    ImGui::PopStyleVar(2);
    const ImVec2 lo = ImGui::GetItemRectMin();
    const ImVec2 hi = ImGui::GetItemRectMax();
    ui::DrawIcon(ImGui::GetWindowDrawList(), icon,
                 ImVec2(lo.x + style.FramePadding.x + glyph * 0.5f, (lo.y + hi.y) * 0.5f), glyph,
                 ImGui::GetColorU32(ImGuiCol_Text));
    return pressed;
}

/// The force channels of @p mask as toggles (R§25.2): Local 1-16 four to a
/// row, the World ones by name two to a row. A channel in @p mixed, which the
/// picks disagree on, is marked and unlit. The bit clicked, or -1.
i32 ChannelGrid(u32 mask, u32 mixed) {
    i32 clicked = -1;
    const f32 spacing = ImGui::GetStyle().ItemSpacing.x;
    const f32 avail = ImGui::GetContentRegionAvail().x;
    const auto cell = [&](u32 bit, const std::string& label, f32 width, const char* tip) {
        const bool on = (mask >> bit & 1u) != 0, differs = (mixed >> bit & 1u) != 0;
        ImGui::PushID(static_cast<i32>(bit));
        if (LitButton((differs ? "\xE2\x80\x94 " + label : label).c_str(), on && !differs, ImVec2(width, 0.0f)))
            clicked = static_cast<i32>(bit);
        if (tip != nullptr && ImGui::IsItemHovered())
            ui::Tooltip(tip);
        ImGui::PopID();
    };
    ImGui::TextUnformatted(T("physics.channels.local"));
    const f32 quarter = (avail - spacing * 3.0f) / 4.0f;
    char tip[64];
    for (u32 i = 0; i < edit::kLocalChannels; ++i) {
        if (i % 4 != 0)
            ImGui::SameLine();
        std::snprintf(tip, sizeof tip, T("physics.channels.local_n"), static_cast<int>(i + 1));
        cell(i, std::to_string(i + 1), quarter, tip);
    }
    ImGui::TextUnformatted(T("physics.channels.world"));
    const f32 half = (avail - spacing) * 0.5f;
    for (u32 i = 0; i < edit::kWorldChannels; ++i) {
        if (i % 2 != 0)
            ImGui::SameLine();
        cell(edit::kFirstWorldChannel + i, T(edit::WorldChannelKey(i)), half, nullptr);
    }
    return clicked;
}

/// Commits @p edit and picks the bodies it made.
void CommitMade(edit::EditSession& session, edit::PhysicsEdit edit, const std::vector<u32>& made) {
    if (session.Commit(std::move(edit)))
        session.PhysicsPicks().SetAll(
            edit::PicksOfMade(session.Document().models[session.ModelIndex()].physics, made, Kind::Body));
}

/// The tooltip of the item just drawn: @p refusal when it cannot run, else @p tip.
void TipOrRefusal(const char* tip, const char* refusal) {
    if (ImGui::IsItemHovered(ImGuiHoveredFlags_AllowWhenDisabled))
        ui::Tooltip(T(refusal != nullptr ? refusal : tip));
}

/// What a Problem's Fix runs, said in its tooltip.
const char* FixKey(edit::ProblemFix fix) {
    switch (fix) {
    case edit::ProblemFix::Snap:
        return "physics.inspector.snap_holder";
    case edit::ProblemFix::PivotOnChild:
        return "physics.pivot.child.tip";
    case edit::ProblemFix::Balance:
        return "physics.wheel.balance.tip";
    case edit::ProblemFix::ClearOverlaps:
        return "physics.wheel.clear_overlaps.tip";
    case edit::ProblemFix::Join:
        return "physics.create.join.tip";
    case edit::ProblemFix::LimitsFromAnimation:
        return "physics.inspector.from_animation.tip";
    case edit::ProblemFix::Fit:
        return "physics.fit.tip";
    case edit::ProblemFix::RangeNormal:
        return "physics.range.normal";
    case edit::ProblemFix::Bake:
        return "physics.bake.bake.tip";
    case edit::ProblemFix::Rebake:
        return "physics.bake.rebake.tip";
    case edit::ProblemFix::ClearClipKeys:
        return "physics.sim.menu.clear";
    case edit::ProblemFix::PreheatUp:
        return "physics.problems.fix_preheat";
    case edit::ProblemFix::PinTopRow:
        return "physics.problems.fix_pin_top";
    case edit::ProblemFix::RaiseReach:
        return "physics.problems.fix_reach";
    case edit::ProblemFix::RemakeAt256:
        return "physics.problems.fix_256";
    case edit::ProblemFix::RemakeFewer:
        return "physics.problems.fix_fewer";
    case edit::ProblemFix::FullDetail:
        return "physics.problems.fix_full_detail";
    case edit::ProblemFix::SoftRemake:
        return "soft.remake.tip";
    case edit::ProblemFix::SoftDetail:
        return "physics.problems.fix_soft_detail";
    case edit::ProblemFix::SoftRadius:
        return "physics.problems.fix_soft_radius";
    case edit::ProblemFix::SoftCopyAll:
        return "physics.problems.fix_soft_copy_all";
    case edit::ProblemFix::SoftLink:
        return "soft.fix.link.tip";
    case edit::ProblemFix::SoftSplit:
        return "soft.fix.split.tip";
    case edit::ProblemFix::RemoveClothBone:
        return "physics.problems.fix_remove_bone";
    default:
        return "physics.problems.fix_material";
    }
}

/// What each State means (§11.2).
/// @p id's name: its preset's, or "Material {id}" for an id no preset has,
/// which shipped bodies carry (the client's default for an upgraded body, 24).
std::string MaterialName(u32 id) {
    for (const wem::PhysicsMaterialPreset& preset : wem::Sc2PhysicsMaterials())
        if (preset.id == id)
            return T(edit::MaterialKey(id).c_str());
    char text[128];
    std::snprintf(text, sizeof text, T("physics.material.other"), id);
    return text;
}

const char* StateTip(edit::BodyState state) {
    switch (state) {
    case edit::BodyState::Dynamic:
        return "physics.state.dynamic.tip";
    case edit::BodyState::Follows:
        return "physics.state.follows.tip";
    case edit::BodyState::Static:
        return "physics.state.static.tip";
    default:
        return "physics.state.inherit.tip";
    }
}

/// What each Pivot & axes button does (§13.6).
const char* ReframeTip(edit::JointFrameOp op) {
    switch (op) {
    case edit::JointFrameOp::PivotOnChild:
        return "physics.pivot.child.tip";
    case edit::JointFrameOp::PivotOnParent:
        return "physics.pivot.parent.tip";
    case edit::JointFrameOp::PivotAtContact:
        return "physics.pivot.contact.tip";
    case edit::JointFrameOp::AxisAlongBone:
        return "physics.axis.along.tip";
    case edit::JointFrameOp::AxisAcrossBend:
        return "physics.axis.across.tip";
    case edit::JointFrameOp::AxisOfHolder:
        return "physics.axis.holder.tip";
    case edit::JointFrameOp::AxisOfHeld:
        return "physics.axis.held.tip";
    case edit::JointFrameOp::TurnAboutBone:
        return "physics.axis.turn_bone.tip";
    case edit::JointFrameOp::TurnAboutUp:
        return "physics.axis.turn_up.tip";
    case edit::JointFrameOp::Flip:
        return "physics.axis.flip.tip";
    default:
        return "physics.axis.reset.tip";
    }
}

} // namespace

PhysicsPanel::PhysicsPanel(UiContext& ctx, PhysicsListWindow& list, PhysicsOverlay& overlay, PhysicsRibbon& ribbon)
    : ctx_(ctx), list_(list), overlay_(overlay), ribbon_(ribbon) {}

void PhysicsPanel::Build() {
    ViewerApp& app = ctx_.app;
    const DocumentState& state = app.Documents().ActiveState();
    edit::EditSession* session = app.Edit().Session();
    if (state.mode != ViewerMode::Edit || state.workspace != Workspace::Physics || !session ||
        session->ModelIndex() >= session->Document().models.size())
        return;
    bool creating = false;
    // Arming *Choose faces*, however it was armed, brings Create ▸ Cloth up.
    edit::PhysicsViewOptions& view = session->PhysicsView();
    if (view.chooseFaces && !choosingSeen_) {
        wanted_ = Tab::Create;
        category_ = kClothCategory;
    }
    choosingSeen_ = view.chooseFaces;
    // The Nodes inspector's frame: the panels are never up together.
    if (ui::BeginSidePanel(app, Workspace::Physics, T("ribbon.mode.physics"))) {
        if (app.Edit().PhysicsSimulating()) {
            BuildSimulateTabs(*session);
        } else if (ImGui::BeginTabBar("##physicstabs")) {
            const auto flags = [&](Tab tab) {
                return wanted_ == tab ? ImGuiTabItemFlags_SetSelected : ImGuiTabItemFlags_None;
            };
            std::optional<Tab> showing;
            if (ImGui::BeginTabItem(Id("physics.tab.create").c_str(), nullptr, flags(Tab::Create))) {
                showing = Tab::Create;
                creating = true;
                BuildCreateTab(*session);
                ImGui::EndTabItem();
            }
            if (ImGui::BeginTabItem(Id("physics.tab.ragdoll").c_str(), nullptr, flags(Tab::Ragdoll))) {
                showing = Tab::Ragdoll;
                BuildRagdollTab(*session);
                ImGui::EndTabItem();
            }
            // The plan is drawn only while its tab shows.
            if (ragdollShowing_ && showing != Tab::Ragdoll)
                overlay_.SetGhosts({});
            ragdollShowing_ = showing == Tab::Ragdoll;
            if (ImGui::BeginTabItem(Id("physics.tab.edit").c_str(), nullptr, flags(Tab::Edit))) {
                showing = Tab::Edit;
                BuildInspector(*session);
                BuildProblems(*session);
                ImGui::EndTabItem();
            }
            ImGui::EndTabBar();
            if (showing == wanted_)
                wanted_.reset();
        }
    }
    ImGui::End();
    // A click in the view makes a body only while the form that says so is up,
    // or on its way up: a tab asked for comes up the frame after.
    if (!creating && wanted_ != Tab::Create) {
        overlay_.Create().Disarm();
        if (view.chooseFaces) {
            view.chooseFaces = false;
            overlay_.Faces().Cancel();
        }
    }
}

// ---- Simulate ----------------------------------------------------------------

void PhysicsPanel::BuildSimulateTabs(edit::EditSession& session) {
    if (ragdollShowing_)
        overlay_.SetGhosts({});
    ragdollShowing_ = false;
    if (!ImGui::BeginTabBar("##simulatetabs"))
        return;
    const auto flags = [&](Tab tab) { return wanted_ == tab ? ImGuiTabItemFlags_SetSelected : ImGuiTabItemFlags_None; };
    std::optional<Tab> showing;
    if (ImGui::BeginTabItem(Id("physics.tab.clip").c_str(), nullptr, flags(Tab::Clip))) {
        showing = Tab::Clip;
        BuildClipTab(session);
        ImGui::EndTabItem();
    }
    if (ImGui::BeginTabItem(Id("physics.tab.edit").c_str(), nullptr, flags(Tab::Edit))) {
        showing = Tab::Edit;
        BuildAtPlayhead(session);
        BuildInspector(session);
        BuildProblems(session);
        ImGui::EndTabItem();
    }
    ImGui::EndTabBar();
    if (showing == wanted_)
        wanted_.reset();
}

void PhysicsPanel::BuildClipCloths(edit::EditSession& session) {
    EditService& editor = ctx_.app.Edit();
    wem::Document& document = session.Document();
    const u32 model = session.ModelIndex();
    const std::vector<wem::Cloth>& cloths = document.models[model].physics.cloths;
    if (cloths.empty())
        return;
    ImGui::SeparatorText(T("physics.list.cloths"));
    // The recording, when it is of the document as it stands.
    const wem::BakeRun* run = editor.SimulateRecording();
    if (run != nullptr && run->inputs != wem::BakeInputs(document, session.Timeline().clip))
        run = nullptr;
    for (u32 i = 0; i < cloths.size(); ++i) {
        const wem::Cloth& cloth = cloths[i];
        ImGui::PushID(static_cast<i32>(cloth.id));
        if (!cloth.recipe) {
            // One read from a file plays live where it came from.
            Note("physics.clip.cloth.live");
            ImGui::PopID();
            continue;
        }
        wem::ClothBakeInto into = cloth.recipe->bakeInto;
        ImGui::SetNextItemWidth(-kLabelWidth);
        if (EnumCombo((cloth.recipe->name + "###bakeinto").c_str(), into, static_cast<u32>(wem::ClothBakeInto::Count),
                      &BakeIntoKey)) {
            wem::Cloth changed = cloth;
            changed.recipe->bakeInto = into;
            session.Commit(edit::SetCloth(document, model, changed));
        }
        if (ImGui::IsItemHovered())
            ui::Tooltip(T("physics.cloth.bake_into.tip"));
        if (into != wem::ClothBakeInto::Bones) {
            ImGui::PopID();
            continue;
        }
        // The prediction (§10.2): the bones fitted to the recording, nothing
        // written; over 2% of the cloth it turns amber and offers Full detail.
        u32 at = run != nullptr ? 0 : wem::kInvalidIndex;
        while (run != nullptr && at < run->cloths.size() && run->cloths[at] != cloth.id)
            ++at;
        if (run == nullptr || at >= run->cloths.size() || at >= run->clothBones.size()) {
            Note("physics.clip.cloth.no_run");
        } else if (run->clothBones[at].empty()) {
            ui::Warn(ui::kWarnAmber, T("physics.clip.cloth.no_bones"));
        } else {
            const f32 share = run->clothSize[at] > 0.0f ? run->clothFit[at] / run->clothSize[at] : 0.0f;
            char text[160];
            std::snprintf(text, sizeof(text), T("physics.clip.cloth.predict"), static_cast<double>(run->clothFit[at]),
                          static_cast<double>(share * 100.0f));
            if (share <= 0.02f) {
                ImGui::PushStyleColor(ImGuiCol_Text, ImGui::GetStyleColorVec4(ImGuiCol_TextDisabled));
                ImGui::TextWrapped("%s", text);
                ImGui::PopStyleColor();
                ImGui::PopID();
                continue;
            }
            ui::Warn(ui::kWarnAmber, text);
        }
        if (run != nullptr && at < run->cloths.size()) {
            if (ImGui::SmallButton(Id("physics.clip.cloth.use_full").c_str())) {
                wem::Cloth changed = cloth;
                changed.recipe->bakeInto = wem::ClothBakeInto::FullDetail;
                session.Commit(edit::SetCloth(document, model, changed));
            }
            if (ImGui::IsItemHovered())
                ui::Tooltip(T("physics.clip.cloth.use_full.tip"));
        }
        ImGui::PopID();
    }
}

void PhysicsPanel::BuildClipTab(edit::EditSession& session) {
    EditService& editor = ctx_.app.Edit();
    wem::Document& document = session.Document();
    const u32 model = session.ModelIndex();
    const u32 c = session.Timeline().clip;
    if (!edit::IsModelClip(document, model, c)) {
        ImGui::TextDisabled("%s", T("timeline.no_animation"));
        return;
    }
    const wem::Clip& clip = document.clips[c];
    if (clipDraftFor_ != c || !clipEditing_)
        clip_ = clip.physics.value_or(wem::ClipPhysics{});
    clipDraftFor_ = c;
    bool editing = false;
    const auto commit = [&] { session.Commit(edit::SetClipPhysics(document, model, c, clip_)); };
    const auto settled = [&] {
        editing |= ImGui::IsItemActive();
        return ImGui::IsItemDeactivatedAfterEdit();
    };
    const auto name = [&](u32 of) { return of < document.clips.size() ? document.clips[of].name : std::string("?"); };
    const bool baked = clip.physics && clip.physics->baked;
    const bool outOfDate = baked && !wem::BakeInDate(document, c);

    // ---- The clip, its state and the Bake ▾ menu (§8.1) ----
    char title[160];
    std::snprintf(title, sizeof(title), "%s  %.2f s", clip.name.c_str(), static_cast<double>(clip.duration));
    ImGui::SeparatorText(title);
    if (editor.BakingIn(session.Serial())) {
        char text[64];
        std::snprintf(text, sizeof(text), T("physics.clip.state.baking"),
                      static_cast<int>(editor.BakeShareDone() * 100.0f));
        ImGui::ProgressBar(editor.BakeShareDone(), ImVec2(-ImGui::CalcTextSize(T("physics.bake.cancel")).x -
                                                              ImGui::GetStyle().FramePadding.x * 4.0f, 0.0f),
                           text);
        ImGui::SameLine();
        if (ImGui::Button(Id("physics.bake.cancel").c_str()))
            editor.CancelBake();
    } else {
        // Another document's bake holds the one worker.
        ImGui::BeginDisabled(editor.Baking());
        if (ImGui::Button(Id(baked ? "physics.bake.rebake" : "physics.bake.bake").c_str()))
            editor.StartBake({c});
        ImGui::EndDisabled();
        if (ImGui::IsItemHovered(ImGuiHoveredFlags_AllowWhenDisabled))
            ui::Tooltip(T(editor.Baking() ? "physics.bake.refused.busy"
                                          : baked ? "physics.bake.rebake.tip" : "physics.bake.bake.tip"));
        ImGui::SameLine();
        if (ImGui::ArrowButton("##bakemenu", ImGuiDir_Down))
            ImGui::OpenPopup("##bakemenupopup");
        ImGui::SameLine();
        ImGui::AlignTextToFramePadding();
        if (outOfDate)
            ImGui::TextColored(ui::ErrorInk(), "%s",
                               T("physics.clip.state.out_of_date"));
        else
            ImGui::TextDisabled("%s", T(baked ? "physics.clip.state.baked" : "physics.clip.state.not_baked"));
    }
    if (ImGui::BeginPopup("##bakemenupopup")) {
        const std::vector<u32> setUp = edit::SetUpClips(document, model);
        char all[96];
        std::snprintf(all, sizeof(all), T("physics.bake.all"), static_cast<unsigned>(setUp.size()));
        if (ImGui::MenuItem(all, nullptr, false, !setUp.empty()))
            editor.StartBake(setUp);
        if (ImGui::BeginMenu(T("physics.bake.apply_to"), clip.physics.has_value())) {
            for (const u32 other : edit::ListTimelineClips(document, model).animations) {
                if (other == c)
                    continue;
                bool ticked = std::find(applyTo_.begin(), applyTo_.end(), other) != applyTo_.end();
                if (ImGui::Checkbox((name(other) + "##apply" + std::to_string(other)).c_str(), &ticked)) {
                    if (ticked)
                        applyTo_.push_back(other);
                    else
                        std::erase(applyTo_, other);
                }
            }
            ImGui::Separator();
            if (ImGui::MenuItem(T("physics.bake.apply"), nullptr, false, !applyTo_.empty())) {
                session.Commit(edit::ApplyClipPhysics(document, model, c, applyTo_));
                applyTo_.clear();
            }
            ImGui::EndMenu();
        }
        if (ImGui::MenuItem(T("physics.bake.unbake"), nullptr, false, baked))
            session.Commit(edit::UnbakeEdit(document, model, c));
        ImGui::EndPopup();
    } else {
        applyTo_.clear();
    }
    // What the last bake of this session did, or why it did not.
    const EditService::BakeStatus& last = editor.LastBake();
    const bool ours = last.session == session.Serial();
    if (ours && last.refused != nullptr) {
        ImGui::PushStyleColor(ImGuiCol_Text, ui::ErrorInk());
        ImGui::TextWrapped("%s %s", T(last.refused), last.error.c_str());
        ImGui::PopStyleColor();
    } else if (ours && last.clips > 0) {
        // Wrapped: a longer catalog's line runs past the panel.
        ImGui::PushStyleColor(ImGuiCol_Text, ImGui::GetStyleColorVec4(ImGuiCol_TextDisabled));
        char text[192];
        std::snprintf(text, sizeof(text), T("physics.bake.done"), last.clips, last.nodes, last.keys,
                      static_cast<double>(last.maxError));
        ImGui::TextWrapped("%s", text);
        if (last.globalLoops > 0) {
            std::snprintf(text, sizeof(text), T("physics.bake.global_loops"), last.globalLoops);
            ImGui::TextWrapped("%s", text);
        }
        // Each cloth baked into its bones, and how near its bones came (§10.2).
        const wem::PhysicsSet& physics = document.models[model].physics;
        for (const wem::BakeReport::ClothLine& line : last.cloths) {
            const wem::Cloth* cloth = physics.cloth(line.cloth);
            std::snprintf(text, sizeof(text), T("physics.bake.cloth_line"),
                          cloth && cloth->recipe ? cloth->recipe->name.c_str() : "?", line.bones,
                          static_cast<double>(line.fit),
                          static_cast<double>(line.size > 0.0f ? line.fit / line.size * 100.0f : 0.0f));
            ImGui::TextWrapped("%s", text);
        }
        ImGui::PopStyleColor();
    }
    BuildClipCloths(session);

    ImGui::PushItemWidth(-kLabelWidth);
    // ---- Plays (§7.1, §7.2, §7.4) ----
    ImGui::SeparatorText(T("physics.clip.plays"));
    const auto radio = [&](const char* key, bool on) {
        const bool pressed = ImGui::RadioButton(Id(key).c_str(), on);
        ImGui::SameLine();
        return pressed && !on;
    };
    using Plays = wem::BakePlays;
    if (radio("physics.clip.plays.from_clip", clip_.plays == Plays::FromClip)) {
        clip_.plays = Plays::FromClip;
        commit();
    }
    if (radio("physics.clip.plays.loops", clip_.plays == Plays::Loops)) {
        clip_.plays = Plays::Loops;
        commit();
    }
    if (radio("physics.clip.plays.once", clip_.plays == Plays::Once)) {
        clip_.plays = Plays::Once;
        commit();
    }
    ImGui::NewLine();
    const bool loops = wem::BakeLoops(clip);
    if (clip_.plays == Plays::FromClip)
        ImGui::TextDisabled("%s", T(loops ? "physics.clip.plays.resolved_loops" : "physics.clip.plays.resolved_once"));
    // Comes from: what runs before frame 0, as it resolves now.
    const wem::BakeLeadIn from = wem::BakeComesFrom(document, c);
    std::string lead;
    if (from.kind == wem::BakeFrom::Itself) {
        lead = T("physics.clip.from.itself");
    } else if (from.kind == wem::BakeFrom::FirstFrame) {
        lead = T("physics.clip.first_frame");
    } else {
        bool cycle = false;
        for (const u32 link : wem::BakeChain(document, c, &cycle))
            lead += (lead.empty() ? "" : " \xE2\x86\x92 ") + name(link);
        if (cycle)
            lead += std::string(" ") + T("physics.clip.cycle");
    }
    const std::string fromLabel = clip_.comesFrom == wem::BakeFrom::Auto
                                      ? std::string(T("physics.clip.auto")) + " (" + lead + ")"
                                  : clip_.comesFrom == wem::BakeFrom::Itself     ? std::string(T("physics.clip.from.itself"))
                                  : clip_.comesFrom == wem::BakeFrom::FirstFrame ? std::string(T("physics.clip.first_frame"))
                                                                                  : clip_.comesFromClip;
    if (ImGui::BeginCombo(Id("physics.clip.comes_from").c_str(), fromLabel.c_str())) {
        if (ImGui::Selectable(T("physics.clip.auto"), clip_.comesFrom == wem::BakeFrom::Auto)) {
            clip_.comesFrom = wem::BakeFrom::Auto;
            commit();
        }
        if (ImGui::Selectable(T("physics.clip.from.itself"), clip_.comesFrom == wem::BakeFrom::Itself)) {
            clip_.comesFrom = wem::BakeFrom::Itself;
            commit();
        }
        if (ImGui::Selectable(T("physics.clip.first_frame"), clip_.comesFrom == wem::BakeFrom::FirstFrame)) {
            clip_.comesFrom = wem::BakeFrom::FirstFrame;
            commit();
        }
        ImGui::Separator();
        for (const u32 other : edit::ListTimelineClips(document, model).animations)
            if (other != c && ImGui::Selectable((name(other) + "##from" + std::to_string(other)).c_str(),
                                                clip_.comesFrom == wem::BakeFrom::Clip && clip_.comesFromClip == name(other))) {
                clip_.comesFrom = wem::BakeFrom::Clip;
                clip_.comesFromClip = name(other);
                commit();
            }
        ImGui::EndCombo();
    }
    i32 preheat = clip_.preheat;
    if (ImGui::SliderInt(Id("physics.clip.preheat").c_str(), &preheat, 0, 20)) {
        clip_.preheat = static_cast<u8>(preheat);
    }
    if (settled())
        commit();
    if (ImGui::IsItemHovered())
        ui::Tooltip(T("physics.clip.preheat.tip"));
    if (!loops) {
        const u32 to = wem::BakeGoesTo(document, c);
        const std::string toLabel =
            clip_.goesTo == wem::BakeTo::Auto
                ? std::string(T("physics.clip.auto")) + " (" +
                      (to != wem::kInvalidIndex ? name(to) : std::string(T("physics.clip.to.nothing"))) + ")"
            : clip_.goesTo == wem::BakeTo::Nothing ? std::string(T("physics.clip.to.nothing"))
                                                   : clip_.goesToClip;
        if (ImGui::BeginCombo(Id("physics.clip.goes_to").c_str(), toLabel.c_str())) {
            if (ImGui::Selectable(T("physics.clip.auto"), clip_.goesTo == wem::BakeTo::Auto)) {
                clip_.goesTo = wem::BakeTo::Auto;
                commit();
            }
            if (ImGui::Selectable(T("physics.clip.to.nothing"), clip_.goesTo == wem::BakeTo::Nothing)) {
                clip_.goesTo = wem::BakeTo::Nothing;
                commit();
            }
            ImGui::Separator();
            for (const u32 other : edit::ListTimelineClips(document, model).animations)
                if (other != c && ImGui::Selectable((name(other) + "##to" + std::to_string(other)).c_str(),
                                                    clip_.goesTo == wem::BakeTo::Clip && clip_.goesToClip == name(other))) {
                    clip_.goesTo = wem::BakeTo::Clip;
                    clip_.goesToClip = name(other);
                    commit();
                }
            ImGui::EndCombo();
        }
    }

    // ---- Match (§7.3): a loop's seam, or a once-played clip's end ----
    ImGui::SeparatorText(T("physics.clip.match"));
    const std::pair<wem::LoopMatch, const char*> kMatches[] = {{wem::LoopMatch::Crossfade, "physics.clip.match.crossfade"},
                                                                {wem::LoopMatch::Offset, "physics.clip.match.offset"},
                                                                {wem::LoopMatch::Off, "physics.clip.match.off"}};
    for (const auto& [match, key] : kMatches)
        if (radio(key, clip_.match == match)) {
            clip_.match = match;
            commit();
        }
    ImGui::NewLine();
    if (clip_.match != wem::LoopMatch::Off) {
        if (loops) {
            const std::pair<wem::MatchWhere, const char*> kWheres[] = {{wem::MatchWhere::End, "physics.clip.where.end"},
                                                                        {wem::MatchWhere::Start, "physics.clip.where.start"},
                                                                        {wem::MatchWhere::Both, "physics.clip.where.both"}};
            for (const auto& [where, key] : kWheres)
                if (radio(key, clip_.where == where)) {
                    clip_.where = where;
                    commit();
                }
            ImGui::NewLine();
        }
        f32 window = clip_.window * 100.0f;
        char format[48];
        std::snprintf(format, sizeof(format), "%%.0f %%%%  (%.2f s)", static_cast<double>(clip_.window * clip.duration));
        if (ImGui::SliderFloat(Id("physics.clip.window").c_str(), &window, 5.0f, 50.0f, format))
            clip_.window = window / 100.0f;
        if (settled())
            commit();
        const std::pair<wem::MatchEase, const char*> kEases[] = {{wem::MatchEase::Smooth, "physics.clip.ease.smooth"},
                                                                  {wem::MatchEase::Linear, "physics.clip.ease.linear"},
                                                                  {wem::MatchEase::EaseIn, "physics.clip.ease.in"},
                                                                  {wem::MatchEase::EaseOut, "physics.clip.ease.out"}};
        const char* easeKey = "physics.clip.ease.custom";
        for (const auto& [ease, key] : kEases)
            if (clip_.ease == ease)
                easeKey = key;
        if (ImGui::BeginCombo(Id("physics.clip.ease").c_str(), T(easeKey))) {
            for (const auto& [ease, key] : kEases)
                if (ImGui::Selectable(T(key), clip_.ease == ease)) {
                    clip_.ease = ease;
                    commit();
                }
            ImGui::EndCombo();
        }
    }

    // ---- Accuracy (§8.3) ----
    ImGui::SeparatorText(T("physics.clip.accuracy"));
    const std::pair<f32, const char*> kAccuracies[] = {{0.005f, "physics.clip.accuracy.draft"},
                                                        {0.001f, "physics.clip.accuracy.normal"},
                                                        {0.0002f, "physics.clip.accuracy.high"},
                                                        {0.0f, "physics.clip.accuracy.every"}};
    for (const auto& [tolerance, key] : kAccuracies)
        if (radio(key, std::abs(clip_.tolerance - tolerance) < 1e-7f)) {
            clip_.tolerance = tolerance;
            commit();
        }
    ImGui::NewLine();
    if (clip_.tolerance > 0.0f) {
        char text[96];
        std::snprintf(text, sizeof(text), T("physics.clip.accuracy.share"), static_cast<double>(clip_.tolerance * 100.0f));
        ImGui::TextDisabled("%s", text);
    }

    // ---- World (§4.7, §4.8) ----
    ImGui::SeparatorText(T("physics.sim.world"));
    const std::pair<wem::BakeFloor, const char*> kFloors[] = {{wem::BakeFloor::Grid, "physics.clip.floor.grid"},
                                                               {wem::BakeFloor::Off, "physics.clip.floor.off"},
                                                               {wem::BakeFloor::FollowsRoot, "physics.clip.floor.follows"}};
    for (const auto& [floor, key] : kFloors)
        if (radio(key, clip_.floor == floor)) {
            clip_.floor = floor;
            commit();
        }
    ImGui::NewLine();
    char travel[96];
    std::snprintf(travel, sizeof(travel), T("physics.clip.travel"), static_cast<double>(wem::ClipMoveSpeed(clip)));
    if (ImGui::Checkbox((std::string(travel) + "###physics.clip.travel").c_str(), &clip_.travel))
        commit();
    if (ImGui::IsItemHovered())
        ui::Tooltip(T("physics.clip.travel.tip"));
    std::optional<usize> removed;
    for (usize w = 0; w < clip_.world.size(); ++w) {
        wem::BakeWorldForce& force = clip_.world[w];
        const bool wind = force.kind == wem::BakeWorldForce::Kind::Wind;
        ImGui::PushID(static_cast<int>(w));
        char heading[64];
        std::snprintf(heading, sizeof(heading), "%s %u", T(wind ? "physics.test.wind" : "physics.test.blast"),
                      static_cast<unsigned>(w + 1));
        ImGui::AlignTextToFramePadding();
        ImGui::TextUnformatted(heading);
        ImGui::SameLine();
        if (ImGui::SmallButton("x"))
            removed = w;
        const auto seconds = [&](const char* key, f32& value) {
            ImGui::DragFloat(Id(key).c_str(), &value, 0.01f, 0.0f, clip.duration, "%.2f s");
            if (settled())
                commit();
        };
        seconds("physics.clip.force.start", force.start);
        if (wind) {
            seconds("physics.clip.force.end", force.end);
            seconds("physics.clip.force.ramp_in", force.rampIn);
            seconds("physics.clip.force.ramp_out", force.rampOut);
        }
        ImGui::DragFloat(Id(wind ? "physics.test.wind_strength" : "physics.test.blast_strength").c_str(),
                         &force.strength, 0.01f, 0.0f, 100.0f, "%.2f g");
        if (settled())
            commit();
        if (wind) {
            ImGui::DragFloat(Id("physics.test.wind_heading").c_str(), &force.heading, 1.0f, -360.0f, 360.0f, "%.0f\xC2\xB0");
            if (settled())
                commit();
            ImGui::DragFloat(Id("physics.test.wind_rise").c_str(), &force.rise, 1.0f, -90.0f, 90.0f, "%.0f\xC2\xB0");
            if (settled())
                commit();
            ImGui::DragFloat(Id("physics.test.gusts").c_str(), &force.gusts, 0.01f, 0.0f, 1.0f, "%.2f");
            if (settled())
                commit();
            ImGui::DragFloat(Id("physics.test.gust_speed").c_str(), &force.gustSpeed, 0.05f, 0.0f, 10.0f, "%.2f");
            if (settled())
                commit();
        } else {
            ImGui::DragFloat(Id("physics.test.blast_radius").c_str(), &force.radius, 0.01f, 0.01f, 20.0f, "%.2f");
            if (settled())
                commit();
            ImGui::DragFloat(Id("physics.test.blast_height").c_str(), &force.height, 0.01f, 0.0f, 2.0f, "%.2f");
            if (settled())
                commit();
        }
        // The World channel it pushes on, never none.
        u32 world = 0;
        while (world + 1 < edit::kWorldChannels && (force.channels & (1u << (edit::kFirstWorldChannel + world))) == 0)
            ++world;
        if (ImGui::BeginCombo(Id(wind ? "physics.test.wind_channel" : "physics.test.blast_channel").c_str(),
                              T(edit::WorldChannelKey(world)))) {
            for (u32 index = 0; index < edit::kWorldChannels; ++index)
                if (ImGui::Selectable(Id(edit::WorldChannelKey(index)).c_str(), index == world)) {
                    force.channels = 1u << (edit::kFirstWorldChannel + index);
                    commit();
                }
            ImGui::EndCombo();
        }
        ImGui::PopID();
    }
    if (removed) {
        clip_.world.erase(clip_.world.begin() + static_cast<std::ptrdiff_t>(*removed));
        commit();
    }
    const u32 playhead = static_cast<u32>(std::max(session.PhysicsView().sim.ms, 0));
    if (ImGui::Button(Id("physics.sim.menu.add_wind").c_str()))
        session.Commit(edit::SpanEdit(document, model, {c}, [&] {
            edit::AddWorldForce(document, c, wem::BakeWorldForce::Kind::Wind, playhead);
        }, false));
    ImGui::SameLine();
    if (ImGui::Button(Id("physics.sim.menu.add_blast").c_str()))
        session.Commit(edit::SpanEdit(document, model, {c}, [&] {
            edit::AddWorldForce(document, c, wem::BakeWorldForce::Kind::Blast, playhead);
        }, false));

    // ---- More: the rates and the measure (§8.3) ----
    if (ImGui::TreeNode(T("physics.clip.more"))) {
        const auto rate = [&](const char* key, u8& value, std::initializer_list<u8> choices) {
            if (ImGui::BeginCombo(Id(key).c_str(), std::to_string(value).c_str())) {
                for (const u8 choice : choices)
                    if (ImGui::Selectable(std::to_string(choice).c_str(), choice == value) && choice != value) {
                        value = choice;
                        commit();
                    }
                ImGui::EndCombo();
            }
        };
        rate("physics.clip.step_rate", clip_.stepRate, {60, 120, 240});
        if (ImGui::IsItemHovered())
            ui::Tooltip(T("physics.clip.step_rate.tip"));
        rate("physics.clip.key_rate", clip_.keyRate, {60, 30, 15});
        if (ImGui::Checkbox(Id("physics.clip.mesh_measure").c_str(), &clip_.meshMeasure))
            commit();
        if (ImGui::IsItemHovered())
            ui::Tooltip(T("physics.clip.mesh_measure.tip"));
        ImGui::TreePop();
    }
    ImGui::PopItemWidth();

    // ---- Result (§7.5, §8.3) ----
    // Asked again: Unbake above may have taken the record this frame.
    if (clip.physics && clip.physics->baked) {
        const wem::PhysicsBake& record = *clip.physics->baked;
        ImGui::SeparatorText(T("physics.clip.result"));
        if (!record.settling.empty()) {
            std::string settling;
            for (const f32 turn : record.settling) {
                char part[24];
                std::snprintf(part, sizeof(part), "%.1f\xC2\xB0", static_cast<double>(turn));
                settling += (settling.empty() ? "" : " \xC2\xB7 ") + std::string(part);
            }
            ImGui::TextDisabled("%s  %s", T("physics.clip.settling"), settling.c_str());
        }
        char text[160];
        std::snprintf(text, sizeof(text), T("physics.clip.seam_change"), static_cast<double>(record.seamBefore),
                      static_cast<double>(record.seamAfter));
        ImGui::TextDisabled("%s", text);
        std::snprintf(text, sizeof(text), T("physics.clip.written"), record.nodes, record.keys,
                      static_cast<double>(record.maxError));
        ImGui::TextDisabled("%s", text);
    }
    clipEditing_ = editing;
}

void PhysicsPanel::BuildAtPlayhead(edit::EditSession& session) {
    const edit::PhysicsPick* primary = session.PhysicsPicks().Primary();
    const wem::Document& document = session.Document();
    const u32 m = session.ModelIndex();
    const wem::Model& model = document.models[m];
    const u32 clip = session.Timeline().clip;
    if (primary == nullptr || !edit::IsModelClip(document, m, clip))
        return;
    EditService& editor = ctx_.app.Edit();
    edit::SwitchRow row;
    if (primary->kind == edit::PhysicsPick::Kind::Body) {
        const auto body = std::find_if(model.physics.bodies.begin(), model.physics.bodies.end(),
                                       [&](const wem::PhysicsBody& b) { return b.id == primary->id; });
        const std::span<const wem::BodySwitch> states = editor.SimulateSwitches();
        const usize index = static_cast<usize>(body - model.physics.bodies.begin());
        if (body == model.physics.bodies.end() || index >= states.size())
            return;
        // Dynamic: its ragdoll is dropped here; Follows: its State (§5.6).
        ImGui::SeparatorText(T("physics.sim.at_playhead"));
        ImGui::TextWrapped("%s", T(edit::SwitchWhyKey(states[index])));
        if (states[index].returning()) {
            char text[96];
            std::snprintf(text, sizeof(text), T("physics.sim.returning"),
                          static_cast<int>(std::lround(states[index].blend * 100.0f)));
            ImGui::TextDisabled("%s", text);
        }
        row = {edit::SwitchRow::Kind::Body, primary->id};
    } else if (primary->kind == edit::PhysicsPick::Kind::Rig) {
        u32 index = 0;
        while (index < model.physics.rigs.size() && model.physics.rigs[index].id != primary->id)
            ++index;
        if (index >= model.physics.rigs.size())
            return;
        const wem::SwitchReader reader(document, m, clip, wem::SwitchScope::Simulate);
        const f32 at = static_cast<f32>(std::max(session.PhysicsView().sim.ms, 0)) / 1000.0f;
        ImGui::SeparatorText(T("physics.sim.at_playhead"));
        ImGui::TextWrapped("%s", reader.dropped(index, at) ? T(edit::RigWhyKey(reader.keysRig(index)))
                                                          : T("physics.sim.why.rig_held"));
        row = {edit::SwitchRow::Kind::Rig, primary->id};
    } else {
        return;
    }
    // This clip's switches, as times: a click takes the playhead there.
    bool keyed = false;
    const std::vector<edit::KeyedSpan> spans = edit::KeyedSpans(document, m, clip, row, &keyed);
    if (!keyed)
        return;
    ImGui::TextDisabled("%s", T("physics.sim.keys"));
    for (const edit::KeyedSpan& span : spans) {
        char label[64];
        std::snprintf(label, sizeof(label), "%.3f - %.3f s##span%u", span.startMs / 1000.0, span.endMs / 1000.0,
                      span.startMs);
        if (ImGui::Selectable(label))
            editor.SeekSimulate(static_cast<i32>(span.startMs));
    }
}

// ---- Create -----------------------------------------------------------------

void PhysicsPanel::ShowSetups() {
    overlay_.Create().Disarm();
    wanted_ = Tab::Create;
    category_ = 2;
}

void PhysicsPanel::BuildCreateTab(edit::EditSession& session) {
    PhysicsCreateTool& create = overlay_.Create();
    create.SyncForm(session);
    // The armed kind's category is the one showing, however it was armed.
    if (session.PhysicsView().chooseFaces)
        category_ = kClothCategory;
    else if (create.Armed())
        category_ = create.ArmedMode() == PhysicsCreateTool::Mode::Body    ? 0
                    : create.ArmedMode() == PhysicsCreateTool::Mode::Force ? kForcesCategory
                                                                           : 1;

    // The categories as Nodes' Create tab has them: a row of icons, the one
    // chosen named under it.
    ImGui::Spacing();
    const ImGuiStyle& style = ImGui::GetStyle();
    constexpr i32 kCategories = static_cast<i32>(std::size(kCategoryKeys));
    const ImVec2 cell((ImGui::GetContentRegionAvail().x - style.ItemSpacing.x * (kCategories - 1)) / kCategories,
                      ImGui::GetFrameHeight() * 1.6f);
    for (i32 c = 0; c < kCategories; ++c) {
        if (c > 0)
            ImGui::SameLine();
        ImGui::PushID(c);
        if (LitButton("##category", category_ == c, cell) && category_ != c) {
            category_ = static_cast<u8>(c);
            create.Disarm();
            session.PhysicsView().chooseFaces = false;
            overlay_.Faces().Cancel();
        }
        const ImVec2 lo = ImGui::GetItemRectMin();
        const ImVec2 hi = ImGui::GetItemRectMax();
        ui::DrawIcon(ImGui::GetWindowDrawList(), kCategoryIcons[c], ImVec2((lo.x + hi.x) * 0.5f, (lo.y + hi.y) * 0.5f),
                     std::min(cell.x, cell.y) * 0.7f, ImGui::GetColorU32(ImGuiCol_Text));
        if (ImGui::IsItemHovered())
            ui::Tooltip(T(kCategoryKeys[c]));
        ImGui::PopID();
    }
    ImGui::SeparatorText(T(kCategoryKeys[category_]));
    if (category_ == 0)
        BuildBodyForm(session);
    else if (category_ == 1)
        BuildJointForm(session);
    else if (category_ == kForcesCategory)
        BuildForceForm(session);
    else if (category_ == kClothCategory)
        BuildClothForm(session);
    else
        BuildSetups(session);
}

void PhysicsPanel::BuildClothForm(edit::EditSession& session) {
    edit::PhysicsViewOptions& view = session.PhysicsView();
    ClothFaceTool& faces = overlay_.Faces();
    const wem::Model& model = session.Document().models[session.ModelIndex()];
    const ImGuiStyle& style = ImGui::GetStyle();
    const f32 full = ImGui::GetContentRegionAvail().x;
    const f32 half = (full - style.ItemSpacing.x) * 0.5f;
    const auto tip = [](const char* key) {
        if (ImGui::IsItemHovered(ImGuiHoveredFlags_AllowWhenDisabled))
            ui::Tooltip(hotkeys::Expand(T(key)).c_str());
    };
    const auto arm = [&] {
        if (!view.chooseFaces)
            ribbon_.ChooseFaces();
    };

    if (GlyphButton(Id(view.clothFaces != 0 ? "physics.cloth.choose_for" : "physics.cloth.choose").c_str(),
                    ui::Icon::PickFace, view.chooseFaces, ImVec2(full, 0.0f)))
        ribbon_.ChooseFaces();
    tip("physics.cloth.choose.tip");
    // The ways to choose (§4.2): the Mesh workspace's, and the bones'.
    const std::vector<u32> bones = edit::Resolve(model, session.PhysicsPicks(), edit::PhysicsNeed::Bones).ids;
    const f32 third = (full - style.ItemSpacing.x * 2.0f) / 3.0f;
    ImGui::BeginDisabled(bones.empty());
    if (GlyphButton(Id("physics.cloth.by_bone").c_str(), ui::Icon::ByBone, false, ImVec2(third, 0.0f))) {
        arm();
        faces.ByBone(session, bones, ImGui::GetIO().KeyShift);
    }
    ImGui::EndDisabled();
    tip(bones.empty() ? "physics.cloth.why.no_bones" : "physics.cloth.by_bone.tip");
    ImGui::SameLine();
    if (GlyphButton(Id("physics.cloth.brush").c_str(), ui::Icon::RegionBrush, view.faceBrush, ImVec2(third, 0.0f))) {
        arm();
        view.faceBrush = !view.faceBrush;
    }
    tip("physics.cloth.brush.tip");
    // The selection's own glyphs (select_glyphs.h), the Through the Mesh
    // workspace's levels share; no key runs them here.
    using V = ui::SelectVerb;
    constexpr hotkeys::Hotkey kNoKeys = hotkeys::Hotkey::Count;
    ImGui::SameLine();
    bool& through = session.ElementToolState().through;
    if (ui::SelectButton(V::Through, {.keys = kNoKeys, .size = ImVec2(third, 0.0f), .active = through}))
        through = !through;
    struct Command {
        V verb;
        const char* key;
        edit::ElementCommand command;
    };
    static constexpr Command kCommands[] = {
        {V::Grow, "physics.cloth.grow", edit::ElementCommand::Grow},
        {V::Shrink, "physics.cloth.shrink", edit::ElementCommand::Shrink},
        {V::None, "physics.cloth.clear", edit::ElementCommand::None},
    };
    for (usize i = 0; i < std::size(kCommands); ++i) {
        if (i != 0)
            ImGui::SameLine();
        if (ui::SelectButton(kCommands[i].verb,
                             {.label = T(kCommands[i].key), .keys = kNoKeys, .size = ImVec2(third, 0.0f)}))
            faces.Command(session, kCommands[i].command);
    }
    Note("physics.cloth.choose.note");

    // The readout: what the faces would make (§4.2).
    const edit::ChosenFaces& chosen = faces.Chosen(session);
    if (chosen.split) {
        ImGui::TextColored(ui::ChromeInk(ImVec4(0.95f, 0.6f, 0.35f, 1.0f)), "%s", T("physics.cloth.why.meshes"));
    } else if (!chosen.empty()) {
        const wem::ClothPreview& preview = faces.Preview(session);
        char line[256];
        std::snprintf(line, sizeof line, T("physics.cloth.readout"), static_cast<int>(preview.faces),
                      static_cast<int>(preview.points), static_cast<int>(preview.pinned),
                      static_cast<int>(preview.particles));
        ImGui::TextWrapped("%s", line);
        ImGui::TextWrapped("%s %s", T("physics.cloth.made_as"), T(CageKindKey(preview.kind)));
    } else {
        Note("physics.cloth.none_chosen");
    }

    ImGui::SeparatorText(T("physics.cloth.options"));
    wem::ClothRecipe& form = view.clothForm;
    ImGui::SetNextItemWidth(full * 0.6f);
    EnumCombo(Id("physics.cloth.cage").c_str(), form.cage, static_cast<u32>(wem::ClothCageKind::Count), &CageKindKey);
    tip("physics.cloth.cage.tip");
    if (form.cage == wem::ClothCageKind::FromFaces) {
        // The cage modelled by hand: chosen first, kept, then the faces that draw.
        char kept[96];
        std::snprintf(kept, sizeof kept, T("physics.cloth.own_cage"), static_cast<int>(view.clothCageFaces.size()));
        ImGui::TextUnformatted(kept);
        ImGui::SameLine();
        ImGui::BeginDisabled(chosen.empty() || chosen.split);
        if (ImGui::SmallButton(Id("physics.cloth.own_cage.use").c_str())) {
            view.clothCageFaces = chosen.faces;
            view.clothCageMesh = chosen.mesh;
            faces.Command(session, edit::ElementCommand::None);
        }
        ImGui::EndDisabled();
        tip("physics.cloth.own_cage.use.tip");
        if (view.clothCageFaces.empty())
            Note("physics.cloth.own_cage.none");
    }
    int particles = static_cast<int>(form.particles);
    ImGui::SetNextItemWidth(full * 0.6f);
    if (ImGui::SliderInt(Id("physics.cloth.particles").c_str(), &particles, 12, 256))
        form.particles = static_cast<u32>(particles);
    tip("physics.cloth.particles.tip");
    ImGui::SetNextItemWidth(full * 0.6f);
    ImGui::SliderFloat(Id("physics.cloth.threshold").c_str(), &form.threshold, 0.01f, 1.0f, "%.2f");
    tip("physics.cloth.threshold.tip");
    f32 reach = form.reach * 100.0f;
    ImGui::SetNextItemWidth(full * 0.6f);
    if (ImGui::SliderFloat(Id("physics.cloth.reach").c_str(), &reach, 0.5f, 50.0f, "%.1f%%"))
        form.reach = reach / 100.0f;
    tip("physics.cloth.reach.tip");
    // The cloth bones: the proposal until ticked by hand.
    ImGui::SeparatorText(T("physics.cloth.bones"));
    std::vector<u32> shown = form.bones;
    if (shown.empty() && !chosen.empty() && !chosen.split)
        shown = faces.Preview(session).bones;
    if (BoneChecklist("physics.cloth.bones.edit", model.nodes, shown, "physics.cloth.bones.none"))
        form.bones = shown;
    if (!form.bones.empty()) {
        ImGui::SameLine();
        if (ImGui::Button(Id("physics.cloth.bones.propose").c_str()))
            form.bones.clear();
        tip("physics.cloth.bones.propose.tip");
    } else {
        Note("physics.cloth.bones.proposed");
    }

    ImGui::Spacing();
    const char* why = ribbon_.CanMakeCloth();
    ImGui::BeginDisabled(why != nullptr);
    if (GlyphButton(Id(view.clothFaces != 0 ? "physics.cloth.update" : "physics.make_cloth").c_str(), ui::Icon::Cloth,
                    false, ImVec2(full, 0.0f)))
        ribbon_.MakeCloth();
    ImGui::EndDisabled();
    if (ImGui::IsItemHovered(ImGuiHoveredFlags_AllowWhenDisabled))
        ui::Tooltip(why ? T(why)
                        : hotkeys::WithKeys(T("physics.make_cloth.tip"), hotkeys::Hotkey::Apply).c_str());

    // Colliders drawn by hand (§7), on the bone under the first click.
    ImGui::SeparatorText(T("physics.create.colliders"));
    PhysicsCreateTool& create = overlay_.Create();
    static constexpr edit::ColliderShape kShapes[] = {edit::ColliderShape::Capsule, edit::ColliderShape::Sphere,
                                                      edit::ColliderShape::Plane};
    static constexpr ui::Icon kIcons[] = {ui::Icon::Capsule, ui::Icon::Sphere, ui::Icon::MakePlanar};
    const bool drawing = create.ArmedMode() == PhysicsCreateTool::Mode::Collider;
    const bool planes = edit::OffersFor(session.Profile()).planeColliders;
    for (u32 i = 0; i < 3; ++i) {
        if (kShapes[i] == edit::ColliderShape::Plane && !planes)
            continue;
        if (i != 0)
            ImGui::SameLine();
        ImGui::PushID(200 + static_cast<i32>(i));
        const bool lit = drawing && create.ColliderKind() == kShapes[i];
        if (GlyphButton(Id(edit::ColliderShapeKey(kShapes[i])).c_str(), kIcons[i], lit, ImVec2(third, 0.0f))) {
            if (lit) {
                create.Disarm();
            } else {
                view.chooseFaces = false;
                create.ArmCollider(kShapes[i]);
            }
        }
        tip(i == 2 ? "physics.cloth.collider_plane.tip" : "physics.cloth.collider_draw.tip");
        ImGui::PopID();
    }
    Note(drawing ? "physics.create.note.collider" : "physics.cloth.colliders.note");
}

void PhysicsPanel::BuildForceForm(edit::EditSession& session) {
    PhysicsCreateTool& create = overlay_.Create();
    edit::PhysicsViewOptions& view = session.PhysicsView();
    const bool armed = create.ArmedMode() == PhysicsCreateTool::Mode::Force;
    const f32 half = (ImGui::GetContentRegionAvail().x - ImGui::GetStyle().ItemSpacing.x) * 0.5f;
    // The four kinds: a click arms the tool in the volume chosen below.
    for (u32 i = 0; i < edit::kCreateForceKinds.size(); ++i) {
        const wem::ForceKind kind = edit::kCreateForceKinds[i];
        if (i % 2 != 0)
            ImGui::SameLine();
        ImGui::PushID(static_cast<i32>(i));
        const bool lit = armed && create.ForceKind() == kind;
        if (GlyphButton(Id(edit::ForceKindKey(kind)).c_str(), edit::ForceKindIcon(kind), lit, ImVec2(half, 0.0f))) {
            if (lit)
                create.Disarm();
            else
                create.ArmForce(kind, view.forceVolume, view);
        }
        if (ImGui::IsItemHovered())
            ui::Tooltip(T((std::string(edit::ForceKindKey(kind)) + ".tip").c_str()));
        ImGui::PopID();
    }
    ImGui::SeparatorText(T("physics.force.volume"));
    for (u32 i = 0; i < edit::kCreateForceVolumes.size(); ++i) {
        const wem::ForceVolume volume = edit::kCreateForceVolumes[i];
        if (i % 2 != 0)
            ImGui::SameLine();
        ImGui::PushID(100 + static_cast<i32>(i));
        if (GlyphButton(Id(edit::ForceVolumeKey(volume)).c_str(), edit::ForceVolumeIcon(volume),
                        view.forceVolume == volume, ImVec2(half, 0.0f))) {
            view.forceVolume = volume;
            if (armed)
                create.ArmForce(create.ForceKind(), volume, view);
        }
        ImGui::PopID();
    }
    ImGui::Spacing();
    Note(armed ? "physics.create.note.force" : "physics.create.note.pick_force");
    Note("physics.create.note.channels");
}

void PhysicsPanel::BuildBodyForm(edit::EditSession& session) {
    PhysicsCreateTool& create = overlay_.Create();
    edit::PhysicsCreateForm& form = create.Form();
    edit::PhysicsViewOptions& view = session.PhysicsView();
    wem::Document& document = session.Document();
    const u32 model = session.ModelIndex();
    const wem::NodeTree& tree = document.models[model].nodes;
    const bool bodyArmed = create.ArmedMode() == PhysicsCreateTool::Mode::Body;

    // The six kinds, two to a row, lit while the view is waiting to place one.
    const f32 half = (ImGui::GetContentRegionAvail().x - ImGui::GetStyle().ItemSpacing.x) * 0.5f;
    for (u32 i = 0; i < edit::kCreateBodyKinds.size(); ++i) {
        const Shape kind = edit::kCreateBodyKinds[i];
        if (i % 2 != 0)
            ImGui::SameLine();
        ImGui::PushID(static_cast<i32>(i));
        const bool armed = bodyArmed && create.BodyKind() == kind;
        if (GlyphButton(Id(edit::ShapeKindKey(kind)).c_str(), edit::ShapeKindIcon(kind), armed, ImVec2(half, 0.0f))) {
            if (armed)
                create.Disarm();
            else
                create.ArmBody(kind, view);
        }
        if (ImGui::IsItemHovered())
            ui::Tooltip(T(BodyTip(kind)));
        ImGui::PopID();
    }

    ImGui::SeparatorText(T("physics.create.placing"));
    // How a click in the view makes one: its size drawn step by step, or
    // fitted to the bone's skin.
    for (const bool draw : {true, false}) {
        if (!draw)
            ImGui::SameLine();
        if (GlyphButton(Id(draw ? "physics.create.draw" : "physics.create.fit_skin").c_str(),
                        draw ? ui::Icon::Paint : ui::Icon::Auto, view.drawByHand == draw, ImVec2(half, 0.0f)))
            view.drawByHand = draw;
        if (ImGui::IsItemHovered())
            ui::Tooltip(T(draw ? "physics.create.draw.tip" : "physics.create.fit_skin.tip"));
    }
    ImGui::PushItemWidth(-kLabelWidth);
    const std::string bone = fit::Live(tree, form.bone) ? NodeName(tree, form.bone) : T("physics.create.no_bone");
    if (ImGui::BeginCombo(Id("physics.create.on_bone").c_str(), bone.c_str())) {
        for (u32 i = 0; i < tree.size(); ++i) {
            if (!fit::Live(tree, i))
                continue;
            ImGui::PushID(static_cast<i32>(i));
            if (ImGui::Selectable(NodeName(tree, i).c_str(), form.bone == i))
                form.bone = i;
            ImGui::PopID();
        }
        ImGui::EndCombo();
    }
    if (ImGui::IsItemHovered())
        ui::Tooltip(T("physics.create.on_bone.tip"));
    if (ImGui::BeginCombo(Id("physics.create.material").c_str(), T(edit::MaterialKey(form.material).c_str()))) {
        for (const wem::PhysicsMaterialPreset& preset : wem::Sc2PhysicsMaterials())
            if (ImGui::Selectable(Id(edit::MaterialKey(preset.id).c_str()).c_str(), form.material == preset.id))
                form.material = preset.id;
        ImGui::EndCombo();
    }
    if (ImGui::BeginCombo(Id("physics.create.state").c_str(), T(edit::BodyStateKey(form.state)))) {
        for (const auto state : {edit::BodyState::Dynamic, edit::BodyState::Follows, edit::BodyState::Static,
                                 edit::BodyState::Inherit})
            if (ImGui::Selectable(Id(edit::BodyStateKey(state)).c_str(), form.state == state))
                form.state = state;
        ImGui::EndCombo();
    }
    ImGui::Checkbox(Id("physics.create.join").c_str(), &form.join);
    if (ImGui::IsItemHovered())
        ui::Tooltip(T("physics.create.join.tip"));
    ImGui::BeginDisabled(!form.join);
    const auto kindKey = [](wem::JointKind kind) {
        return kind < wem::JointKind::Count ? edit::JointKindKey(kind) : "physics.create.by_role";
    };
    const edit::PhysicsOffers offers = edit::OffersFor(session.Profile());
    // A kind left from another profile's session is By role here.
    if (view.jointKind < wem::JointKind::Count && !offers.Joint(view.jointKind))
        view.jointKind = wem::JointKind::Count;
    if (ImGui::BeginCombo(Id("physics.create.kind").c_str(), T(kindKey(view.jointKind)))) {
        for (u32 k = 0; k <= static_cast<u32>(wem::JointKind::Count); ++k) {
            const auto kind = static_cast<wem::JointKind>(k);
            if (kind < wem::JointKind::Count && !offers.Joint(kind))
                continue;
            if (ImGui::Selectable(Id(kindKey(kind)).c_str(), view.jointKind == kind))
                view.jointKind = kind;
        }
        ImGui::EndCombo();
    }
    if (ImGui::IsItemHovered(ImGuiHoveredFlags_AllowWhenDisabled))
        ui::Tooltip(T("physics.create.kind.tip"));
    ImGui::EndDisabled();
    i32 hullPoints = static_cast<i32>(form.hullPoints);
    if (ImGui::SliderInt(Id("physics.create.hull_points").c_str(), &hullPoints, 4, 64))
        form.hullPoints = static_cast<u32>(hullPoints);
    if (ImGui::IsItemHovered())
        ui::Tooltip(T("physics.create.hull_points.tip"));
    ImGui::PopItemWidth();

    // Blizzard's *Pick Mesh* and *Add Mesh*, for the kinds made of points.
    if (view.bodyKind == Shape::ConvexHull || view.bodyKind == Shape::TriangleMesh) {
        const std::vector<Vector3f> points = MeshPickPoints(session);
        const char* from = points.empty()                  ? "physics.refused.no_mesh_picks"
                           : !fit::Live(tree, form.bone)   ? "physics.create.hint.nobone"
                                                           : nullptr;
        ImGui::Spacing();
        ImGui::BeginDisabled(from != nullptr);
        if (ImGui::Button(Id("physics.create.from_mesh").c_str(), ImVec2(half, 0.0f))) {
            std::vector<u32> made;
            CommitMade(session,
                       edit::BodyFromMesh(document, model, form.bone, view.bodyKind, points, form,
                                          ImGui::GetIO().KeyShift, &made),
                       made);
        }
        ImGui::EndDisabled();
        TipOrRefusal("physics.create.from_mesh.tip", from);
        ImGui::SameLine();
        // Into the primary body's active shape, when that is a hull or a mesh.
        const edit::PhysicsSelection& picks = session.PhysicsPicks();
        const edit::PhysicsPick* primary = picks.Primary();
        const wem::PhysicsBody* body = primary != nullptr && primary->kind == Kind::Body
                                           ? document.models[model].physics.body(primary->id)
                                           : nullptr;
        const bool pointed = body != nullptr && picks.shape < body->shapes.size() &&
                             (body->shapes[picks.shape].kind == Shape::ConvexHull ||
                              body->shapes[picks.shape].kind == Shape::TriangleMesh);
        const char* add = points.empty() ? "physics.refused.no_mesh_picks"
                          : !pointed     ? "physics.refused.no_hull"
                                         : nullptr;
        ImGui::BeginDisabled(add != nullptr);
        if (ImGui::Button(Id("physics.create.add_mesh").c_str(), ImVec2(-FLT_MIN, 0.0f)))
            session.Commit(edit::AddMeshPoints(document, model, body->id, picks.shape, points, form.hullPoints));
        ImGui::EndDisabled();
        TipOrRefusal("physics.create.add_mesh.tip", add);
    }

    ImGui::Spacing();
    ImGui::Separator();
    if (!bodyArmed) {
        ImGui::TextWrapped("%s", T("physics.create.note.pick_body"));
        return;
    }
    const bool drawn = !edit::StepsOf(create.BodyKind()).empty();
    const std::string kind = T(edit::ShapeKindKey(create.BodyKind()));
    char note[512];
    std::snprintf(note, sizeof note,
                  T(!drawn                ? "physics.create.note.points"
                    : view.drawByHand     ? "physics.create.note.draw"
                                          : "physics.create.note.body"),
                  kind.c_str());
    ImGui::TextWrapped("%s", note);
    // Building a ragdoll by hand is clicking down the bones (§7.3, §7.5).
    if (form.join)
        Note("physics.create.note.chain");
}

void PhysicsPanel::BuildJointForm(edit::EditSession& session) {
    PhysicsCreateTool& create = overlay_.Create();
    edit::PhysicsCreateForm& form = create.Form();
    edit::PhysicsViewOptions& view = session.PhysicsView();
    const bool joinArmed = create.ArmedMode() == PhysicsCreateTool::Mode::Join;

    const f32 half = (ImGui::GetContentRegionAvail().x - ImGui::GetStyle().ItemSpacing.x) * 0.5f;
    const edit::PhysicsOffers offers = edit::OffersFor(session.Profile());
    u32 drawn = 0;
    for (u32 i = 0; i < edit::kCreateJointKinds.size(); ++i) {
        const wem::JointKind kind = edit::kCreateJointKinds[i];
        if (!offers.Joint(kind))
            continue;
        if (drawn++ % 2 != 0)
            ImGui::SameLine();
        ImGui::PushID(static_cast<i32>(i));
        const bool armed = joinArmed && view.jointKind == kind;
        if (GlyphButton(Id(edit::JointKindKey(kind)).c_str(), edit::JointKindIcon(kind), armed, ImVec2(half, 0.0f))) {
            if (armed)
                create.Disarm();
            else
                create.ArmJoin(kind, view);
        }
        if (ImGui::IsItemHovered())
            ui::Tooltip(T(JointTip(kind)));
        ImGui::PopID();
    }

    ImGui::SeparatorText(T("physics.create.setting_up"));
    ImGui::PushItemWidth(-kLabelWidth);
    if (ImGui::BeginCombo(Id("physics.create.range").c_str(), T(RangeKey(form.range)))) {
        for (u32 r = 0; r < static_cast<u32>(edit::RangePreset::Count); ++r) {
            const auto preset = static_cast<edit::RangePreset>(r);
            if (ImGui::Selectable(Id(RangeKey(preset)).c_str(), form.range == preset))
                form.range = preset;
        }
        ImGui::EndCombo();
    }
    if (ImGui::IsItemHovered())
        ui::Tooltip(T("physics.create.range.tip"));
    if (ImGui::BeginCombo(Id("physics.create.pivot").c_str(), T(PivotKey(form.pivot)))) {
        for (u32 p = 0; p < static_cast<u32>(edit::JoinPivot::Count); ++p) {
            const auto pivot = static_cast<edit::JoinPivot>(p);
            if (ImGui::Selectable(Id(PivotKey(pivot)).c_str(), form.pivot == pivot))
                form.pivot = pivot;
        }
        ImGui::EndCombo();
    }
    ImGui::PopItemWidth();
    ImGui::Checkbox(Id("physics.create.collide").c_str(), &form.collide);
    if (ImGui::IsItemHovered())
        ui::Tooltip(T("physics.create.collide.tip"));

    // SC2's *Add Cone Joint To Selected*, in the kind last armed.
    const edit::PhysicsSelection& picks = session.PhysicsPicks();
    const u32 joinable = edit::JoinableCount(picks.items);
    char label[128];
    std::snprintf(label, sizeof label, T("physics.create.join_selected"), static_cast<int>(joinable));
    ImGui::Spacing();
    ImGui::BeginDisabled(joinable == 0);
    if (ImGui::Button(label, ImVec2(-FLT_MIN, 0.0f)))
        ribbon_.Connect();
    ImGui::EndDisabled();
    if (ImGui::IsItemHovered(ImGuiHoveredFlags_AllowWhenDisabled))
        ui::Tooltip(joinable == 0 ? T("physics.refused.no_nodes")
                                  : hotkeys::WithKeys(T("physics.create.join_selected.tip"),
                                                      hotkeys::Hotkey::PhysicsConnect)
                                        .c_str());

    ImGui::Spacing();
    ImGui::Separator();
    ImGui::TextWrapped("%s", T(joinArmed ? "physics.create.note.join" : "physics.create.note.pick_joint"));
}

void PhysicsPanel::BuildSetups(edit::EditSession& session) {
    const wem::Document& document = session.Document();
    const u32 model = session.ModelIndex();
    const bool bones =
        !edit::Resolve(document.models[model], session.PhysicsPicks(), edit::PhysicsNeed::Bones).ids.empty();
    const char* refusal = bones ? nullptr : "physics.refused.no_nodes";
    for (u32 k = 0; k < static_cast<u32>(edit::SetupKind::Count); ++k) {
        const auto kind = static_cast<edit::SetupKind>(k);
        ImGui::PushID(static_cast<i32>(k));
        ImGui::BeginDisabled(refusal != nullptr);
        if (GlyphButton(Id(edit::SetupKindKey(kind)).c_str(), edit::SetupKindIcon(kind), false, ImVec2(-FLT_MIN, 0.0f)))
            ribbon_.Setup(kind);
        ImGui::EndDisabled();
        const std::string tip = std::string(edit::SetupKindKey(kind)) + ".tip";
        TipOrRefusal(tip.c_str(), refusal);
        ImGui::PopID();
    }
    ImGui::Spacing();
    ImGui::Separator();
    ImGui::TextWrapped("%s", T("physics.create.note.setups"));
    // StarCraft II keeps the On-death rig alone when there is one (W§8.3).
    const auto& rigs = document.models[model].physics.rigs;
    if (std::any_of(rigs.begin(), rigs.end(), [](const wem::PhysicsRig& rig) {
            return rig.start == wem::RigStart::OnDeath;
        }))
        Note("physics.create.note.sc2_rigs");
}

// ---- Ragdoll ----------------------------------------------------------------

void PhysicsPanel::BuildRagdollTab(edit::EditSession& session) {
    wem::Document& document = session.Document();
    const u32 m = session.ModelIndex();
    const wem::Model& model = document.models[m];
    edit::PhysicsViewOptions& view = session.PhysicsView();
    edit::PhysicsSelection& picks = session.PhysicsPicks();
    // The points are bones while the tab shows (§8.1).
    overlay_.PickPoints();
    u32 rig = edit::ChosenRagdoll(model.physics, view.ragdoll);
    // Opening the tab, or choosing a ragdoll, makes its bones the points and
    // its recipe the form. *New* leaves the points as they are.
    const auto choose = [&](u32 id) {
        view.ragdoll = id;
        rig = id;
        if (model.physics.rig(id) != nullptr)
            picks.SetAll(edit::PointPicks(edit::RagdollBones(model, id)));
        recipeRig_ = ~0u;
        planKey_ = {};
    };
    if (!ragdollShowing_)
        choose(rig);
    if (recipeRig_ != rig) {
        const wem::PhysicsRig* found = model.physics.rig(rig);
        recipe_ = found && found->recipe ? *found->recipe : wem::RagdollRecipe{};
        start_ = found ? found->start : wem::RigStart::OnDeath;
        recipeRig_ = rig;
    }
    const auto rigLabel = [&](const wem::PhysicsRig& each) {
        return each.name + " (" + T(StartKey(each.start)) + ")##rig" + std::to_string(each.id);
    };

    ImGui::Spacing();
    ImGui::PushItemWidth(-kLabelWidth);
    const wem::PhysicsRig* current = model.physics.rig(rig);
    if (ImGui::BeginCombo(Id("physics.ragdoll.rig").c_str(),
                          current ? rigLabel(*current).c_str() : T("physics.ragdoll.new_rig"))) {
        for (const wem::PhysicsRig& each : model.physics.rigs)
            if (ImGui::Selectable(rigLabel(each).c_str(), each.id == rig))
                choose(each.id);
        if (ImGui::Selectable(Id("physics.ragdoll.new_rig").c_str(), rig == 0))
            choose(0);
        ImGui::EndCombo();
    }
    ImGui::PopItemWidth();

    // The points: the bones picked, and under Symmetric each one's mirror
    // too: a dot toggled on one side toggles the other (§13.9).
    std::vector<u32> bones = edit::Resolve(model, picks, edit::PhysicsNeed::Bones).ids;
    if (view.symmetric && bones != pointsSeen_) {
        const std::vector<wem::skinning::BoneMirror> mirror = wem::skinning::BuildBoneMirror(model.nodes);
        const auto partner = [&](u32 node) {
            return node < mirror.size() && mirror[node].source != wem::skinning::MirrorSource::None ? mirror[node].node
                                                                                                    : wem::kInvalidNode;
        };
        const auto has = [](const std::vector<u32>& list, u32 node) {
            return std::find(list.begin(), list.end(), node) != list.end();
        };
        std::vector<u32> next = bones;
        for (const u32 node : bones)
            if (!has(pointsSeen_, node) && partner(node) < model.nodes.size() && !has(next, partner(node)))
                next.push_back(partner(node));
        for (const u32 node : pointsSeen_)
            if (!has(bones, node))
                std::erase(next, partner(node));
        if (next != bones) {
            picks.SetAll(edit::PointPicks(next));
            bones = std::move(next);
        }
    }
    pointsSeen_ = bones;
    ImGui::SeparatorText(T("physics.ragdoll.points"));
    char count[96];
    std::snprintf(count, sizeof count, T("physics.ragdoll.points_count"), static_cast<int>(bones.size()));
    ImGui::TextUnformatted(count);
    ImGui::SameLine();
    if (ImGui::SmallButton(Id("physics.ragdoll.select_figure").c_str()))
        picks.SetAll(edit::PointPicks(edit::SelectFigure(model, recipe_)));
    if (ImGui::IsItemHovered())
        ui::Tooltip(T("physics.ragdoll.select_figure.tip"));
    ImGui::SameLine();
    if (ImGui::SmallButton(Id("physics.ragdoll.clear").c_str()))
        picks.Clear();
    Note("physics.ragdoll.points_note");

    // What Apply will do, and its shapes drawn dim.
    PlanKey key{session.Serial(), session.Generation(), rig, bones, wem::ReflectBytes(recipe_)};
    if (!(key == planKey_)) {
        plan_ = edit::PlanRagdoll(document, m, rig, bones, recipe_);
        planKey_ = std::move(key);
        std::vector<GhostShape> ghosts;
        for (const edit::PlannedShape& shape : plan_.shapes)
            ghosts.push_back({shape.shape, shape.node, shape.removal});
        overlay_.SetGhosts(std::move(ghosts));
    }
    ImGui::SeparatorText(T("physics.ragdoll.planned"));
    std::string planned;
    const auto part = [&](const char* key, u32 value) {
        if (value == 0)
            return;
        char text[160];
        std::snprintf(text, sizeof text, T(key), static_cast<int>(value));
        planned += planned.empty() ? "" : "   ";
        planned += text;
    };
    part("physics.ragdoll.planned.added", plan_.added);
    part("physics.ragdoll.planned.removed", plan_.removed);
    part("physics.ragdoll.planned.refitted", plan_.refitted);
    part("physics.ragdoll.planned.rejoined", plan_.rejoined);
    part("physics.ragdoll.planned.locked", plan_.lockedKept);
    part("physics.ragdoll.planned.rebuilt", plan_.lockedRebuilt);
    part("physics.ragdoll.planned.props", plan_.propsLeftOut);
    ImGui::TextWrapped("%s", planned.empty() ? T(bones.empty() ? "physics.refused.no_nodes"
                                                               : "physics.ragdoll.planned.nothing")
                                             : planned.c_str());

    // The recipe (§8.3, §8.8).
    ImGui::PushItemWidth(-kLabelWidth);
    ImGui::SeparatorText(T("physics.ragdoll.shapes"));
    const auto shapeCombo = [&](const char* key, wem::PhysicsShapeKind& kind) {
        if (ImGui::BeginCombo(Id(key).c_str(), T(edit::ShapeKindKey(kind)))) {
            for (const wem::PhysicsShapeKind option : edit::kCreateBodyKinds)
                if (ImGui::Selectable(Id(edit::ShapeKindKey(option)).c_str(), option == kind))
                    kind = option;
            ImGui::EndCombo();
        }
    };
    shapeCombo("physics.ragdoll.torso", recipe_.torso);
    shapeCombo("physics.ragdoll.head", recipe_.head);
    shapeCombo("physics.ragdoll.limbs", recipe_.limbs);
    shapeCombo("physics.ragdoll.props", recipe_.props);
    i32 hullPoints = recipe_.hullPoints;
    if (ImGui::SliderInt(Id("physics.create.hull_points").c_str(), &hullPoints, 4, 64))
        recipe_.hullPoints = static_cast<u8>(hullPoints);
    f32 tightness = recipe_.tightness * 100.0f;
    if (ImGui::SliderFloat(Id("physics.ragdoll.tightness").c_str(), &tightness, 10.0f, 100.0f, "%.0f %%"))
        recipe_.tightness = tightness / 100.0f;
    if (ImGui::IsItemHovered())
        ui::Tooltip(T("physics.ragdoll.tightness.tip"));
    f32 thickness = recipe_.thickness * 100.0f;
    if (ImGui::SliderFloat(Id("physics.ragdoll.thickness").c_str(), &thickness, 10.0f, 300.0f, "%.0f %%"))
        recipe_.thickness = thickness / 100.0f;
    if (ImGui::IsItemHovered())
        ui::Tooltip(T("physics.ragdoll.thickness.tip"));

    ImGui::SeparatorText(T("physics.ragdoll.joints"));
    if (ImGui::BeginCombo(Id("physics.create.range").c_str(), T(kRangeKeys[std::min<u32>(recipe_.range, 2)]))) {
        for (u8 r = 0; r < 3; ++r)
            if (ImGui::Selectable(Id(kRangeKeys[r]).c_str(), recipe_.range == r))
                recipe_.range = r;
        ImGui::EndCombo();
    }
    ImGui::Checkbox(Id("physics.ragdoll.hinges").c_str(), &recipe_.hinges);
    if (ImGui::IsItemHovered())
        ui::Tooltip(T("physics.ragdoll.hinges.tip"));
    ImGui::Checkbox(Id("physics.create.collide").c_str(), &recipe_.collideConnected);

    ImGui::SeparatorText(T("physics.ragdoll.mass"));
    if (ImGui::BeginCombo(Id("physics.create.material").c_str(), T(edit::MaterialKey(recipe_.material).c_str()))) {
        for (const wem::PhysicsMaterialPreset& preset : wem::Sc2PhysicsMaterials())
            if (ImGui::Selectable(Id(edit::MaterialKey(preset.id).c_str()).c_str(), recipe_.material == preset.id))
                recipe_.material = preset.id;
        ImGui::EndCombo();
    }
    ImGui::DragFloat(Id("physics.body.linear_damping").c_str(), &recipe_.linearDamping, 0.01f, 0.0f, 100.0f, "%.2f");
    ImGui::DragFloat(Id("physics.body.angular_damping").c_str(), &recipe_.angularDamping, 0.01f, 0.0f, 100.0f, "%.2f");

    ImGui::SeparatorText(T("physics.ragdoll.select_figure"));
    ImGui::Checkbox(Id("physics.ragdoll.weld_props").c_str(), &recipe_.weldProps);
    if (ImGui::IsItemHovered())
        ui::Tooltip(T("physics.ragdoll.weld_props.tip"));
    ImGui::Checkbox(Id("physics.ragdoll.fold").c_str(), &recipe_.foldShortLinks);
    if (ImGui::IsItemHovered())
        ui::Tooltip(T("physics.ragdoll.fold.tip"));

    // When it starts: the chosen ragdoll's, at once; a new one's, on Apply.
    ImGui::SeparatorText(T("physics.ragdoll.starts"));
    wem::RigStart start = current ? current->start : start_;
    if (EnumCombo(Id("physics.rig.start").c_str(), start, static_cast<u32>(wem::RigStart::Count), &StartKey)) {
        start_ = start;
        if (current != nullptr) {
            wem::PhysicsRig changed = *current;
            changed.start = start;
            session.Commit(edit::SetRig(document, m, changed));
        }
    }
    ImGui::PopItemWidth();
    Note(start == wem::RigStart::OnDeath ? "physics.start.on_death.tip"
         : start == wem::RigStart::Always ? "physics.start.always.tip"
         : start == wem::RigStart::Never  ? "physics.start.never.tip"
                                          : "physics.start.animated.tip");

    ImGui::Spacing();
    ImGui::Separator();
    ImGui::BeginDisabled(bones.empty());
    if (GlyphButton(Id("physics.ragdoll.apply").c_str(), ui::Icon::Ragdoll, false,
                    ImVec2(ImGui::GetContentRegionAvail().x * 0.5f, 0.0f)))
        ApplyRagdoll();
    ImGui::EndDisabled();
    if (ImGui::IsItemHovered(ImGuiHoveredFlags_AllowWhenDisabled))
        ui::Tooltip(bones.empty() ? T("physics.refused.no_nodes")
                                  : hotkeys::WithKeys(T("physics.ragdoll.apply.tip"), hotkeys::Hotkey::Apply).c_str());
    ImGui::SameLine();
    ImGui::Checkbox(Id("physics.ragdoll.as_i_click").c_str(), &applyAsClick_);
    if (ImGui::IsItemHovered())
        ui::Tooltip(T("physics.ragdoll.as_i_click.tip"));
    // Each change of the points its own entry, on a ragdoll that exists.
    if (applyAsClick_ && rig != 0 && bones != applied_ && !bones.empty())
        ApplyRagdoll();
    applied_ = bones;
}

void PhysicsPanel::ApplyRagdoll() {
    edit::EditSession* session = ctx_.app.Edit().Session();
    if (!session || session->ModelIndex() >= session->Document().models.size())
        return;
    wem::Document& document = session->Document();
    const u32 m = session->ModelIndex();
    edit::PhysicsViewOptions& view = session->PhysicsView();
    const u32 rig = edit::ChosenRagdoll(document.models[m].physics, view.ragdoll);
    const std::vector<u32> bones =
        edit::Resolve(document.models[m], session->PhysicsPicks(), edit::PhysicsNeed::Bones).ids;
    if (bones.empty())
        return;
    if (rig != 0) {
        session->Commit(edit::UpdateRagdoll(document, m, rig, bones, recipe_));
        return;
    }
    std::vector<u32> made;
    if (session->Commit(edit::BuildRagdoll(document, m, bones, recipe_, start_, T("physics.rig.ragdoll"), &made)) &&
        !made.empty()) {
        // The new one is the chosen one, its form the one it was made with.
        view.ragdoll = made.back();
        recipeRig_ = view.ragdoll;
    }
}

void PhysicsPanel::BuildInspector(edit::EditSession& session) {
    const wem::PhysicsSet& physics = session.Document().models[session.ModelIndex()].physics;
    const edit::PhysicsPick* primary = session.PhysicsPicks().Primary();
    ImGui::Spacing();
    if (primary == nullptr) {
        Note("physics.inspector.none");
        draftEditing_ = false;
        return;
    }
    if (primary->kind == Kind::Force) {
        BuildForce(session, primary->id);
        draftEditing_ = false;
        return;
    }
    forceEditing_ = false;
    // A bone shows its first body; one with none, what can be made on it
    // (§11.5).
    u32 id = primary->kind != Kind::Bone ? primary->id : 0;
    if (primary->kind == Kind::Bone) {
        const wem::PhysicsBody* body = physics.firstBodyOn(primary->id);
        if (body == nullptr) {
            BuildBone(session, primary->id);
            draftEditing_ = false;
            return;
        }
        id = body->id;
    }
    if (!physics.hasId(id)) {
        Note("physics.inspector.none");
        draftEditing_ = false;
        return;
    }
    if (draftId_ != id || !draftEditing_) {
        if (const wem::PhysicsBody* body = physics.body(id))
            body_ = *body;
        if (const wem::PhysicsJoint* joint = physics.joint(id))
            joint_ = *joint;
        if (const wem::ClothCollider* collider = physics.collider(id))
            collider_ = *collider;
        if (const wem::Cloth* cloth = physics.cloth(id))
            cloth_ = *cloth;
        if (const wem::PhysicsRig* rig = physics.rig(id))
            rig_ = *rig;
    }
    draftId_ = id;
    bool editing = false;
    ImGui::PushID("physics.inspector");
    BuildHeader(session, id);
    ImGui::PushItemWidth(-kLabelWidth);
    if (physics.body(id))
        BuildBody(session, editing);
    else if (physics.joint(id))
        BuildJoint(session, editing);
    else if (physics.collider(id))
        BuildCollider(session, editing);
    else if (physics.cloth(id))
        BuildCloth(session, editing);
    else if (physics.rig(id))
        BuildRig(session, editing);
    ImGui::PopItemWidth();
    ImGui::Spacing();
    if (ImGui::Button(Id("physics.delete").c_str())) {
        const std::vector<u32> ids{id};
        if (session.Commit(edit::RemoveRecords(session.Document(), session.ModelIndex(), ids)))
            session.PhysicsPicks().Clear();
    }
    ImGui::PopID();
    draftEditing_ = editing;
}

void PhysicsPanel::BuildHeader(edit::EditSession& session, u32 id) {
    const wem::Model& model = session.Document().models[session.ModelIndex()];
    const wem::PhysicsSet& physics = model.physics;
    edit::PhysicsSelection& picks = session.PhysicsPicks();
    // Each name a link that picks what it names (§11.1).
    const auto link = [&](const std::string& name, const edit::PhysicsPick& pick, int which) {
        ImGui::PushID(which);
        if (ImGui::SmallButton(name.c_str()))
            picks.Set(pick);
        ImGui::PopID();
        ImGui::SameLine();
    };
    const auto bodyName = [&](u32 body) {
        const wem::PhysicsBody* found = physics.body(body);
        return NodeName(model.nodes, found ? found->node : wem::kInvalidNode);
    };
    const char* kind = "physics.inspector.body";
    if (const wem::PhysicsBody* body = physics.body(id)) {
        link(NodeName(model.nodes, body->node), {Kind::Bone, body->node}, 0);
        // And the bone itself, where the rig is edited.
        ui::GoToButton(ctx_, "##gotobone", UiContext::GoToRequest::Kind::Node, body->node,
                       body->node < model.nodes.size());
        ImGui::SameLine();
    } else if (const wem::PhysicsJoint* joint = physics.joint(id)) {
        // The held body first, then what holds it, as Blizzard names a joint.
        link(bodyName(joint->bodyB), {Kind::Body, joint->bodyB}, 1);
        ImGui::TextUnformatted(T("physics.inspector.held_by"));
        ImGui::SameLine();
        link(bodyName(joint->bodyA), {Kind::Body, joint->bodyA}, 2);
        kind = "physics.inspector.joint";
    } else if (const wem::PhysicsRig* rig = physics.rig(id)) {
        ImGui::TextUnformatted(rig->name.c_str());
        ImGui::SameLine();
        kind = "physics.inspector.ragdoll";
    } else {
        kind = physics.cloth(id) ? "physics.inspector.cloth" : "physics.inspector.collider";
    }
    // How many of that kind the edits reach (§11.6).
    const std::vector<u32> records = edit::Resolve(model, picks, edit::PhysicsNeed::Records).ids;
    const u32 same = static_cast<u32>(std::count_if(records.begin(), records.end(), [&](u32 record) {
        return (physics.body(id) != nullptr) == (physics.body(record) != nullptr) &&
               (physics.joint(id) != nullptr) == (physics.joint(record) != nullptr);
    }));
    std::string label = std::string("\xC2\xB7 ") + T(kind);
    if (same > 1) {
        char count[64];
        std::snprintf(count, sizeof count, T("physics.inspector.of_many"), static_cast<int>(same));
        label += count;
    }
    ImGui::TextUnformatted(label.c_str());
    // The lock, for a body or a joint: every one picked locked, else none.
    if (physics.body(id) == nullptr && physics.joint(id) == nullptr)
        return;
    const bool locked = edit::AllLocked(physics, records);
    const f32 side = ImGui::GetFrameHeight();
    ImGui::SameLine(ImGui::GetContentRegionMax().x - side);
    if (GlyphButton("##lock", ui::Icon::Padlock, locked, ImVec2(side, side)))
        session.Commit(edit::SetLocked(session.Document(), session.ModelIndex(), records, !locked));
    if (ImGui::IsItemHovered())
        ui::Tooltip(hotkeys::WithKeys(T(locked ? "physics.list.unlock.tip" : "physics.list.lock.tip"),
                                      hotkeys::Hotkey::PhysicsLock)
                        .c_str());
}

void PhysicsPanel::BuildBody(edit::EditSession& session, bool& editing) {
    wem::Document& document = session.Document();
    const u32 m = session.ModelIndex();
    const wem::Model& model = document.models[m];
    const wem::PhysicsSet& physics = model.physics;
    wem::PhysicsBody& body = body_;
    const std::vector<u32> ids = edit::Resolve(model, session.PhysicsPicks(), edit::PhysicsNeed::Bodies).ids;
    const auto settled = [&] {
        editing |= ImGui::IsItemActive();
        return ImGui::IsItemDeactivatedAfterEdit();
    };
    // Whether the picked bodies disagree on what @p get reads: shown as —.
    const auto differ = [&](auto get) {
        return std::any_of(ids.begin(), ids.end(), [&](u32 other) {
            const wem::PhysicsBody* found = physics.body(other);
            return found != nullptr && get(*found) != get(body);
        });
    };
    // @p change on every picked body, one entry (§11.6).
    const auto changeAll = [&](auto change) {
        std::vector<wem::PhysicsBody> changed;
        for (const u32 other : ids)
            if (const wem::PhysicsBody* found = physics.body(other)) {
                changed.push_back(*found);
                change(changed.back());
            }
        session.Commit(edit::SetRecords(document, m, changed, {}));
    };
    const auto number = [&](const char* key, f32& value, f32 speed, f32 low, f32 high, const char* format, auto get,
                            auto set) {
        ImGui::DragFloat(Id(key).c_str(), &value, speed, low, high,
                         differ(get) && !draftEditing_ ? "\xE2\x80\x94" : format);
        if (settled()) {
            const f32 now = value;
            changeAll([&](wem::PhysicsBody& each) { set(each, now); });
        }
    };

    // State (§11.2): one control, the four fields together.
    if (ImGui::CollapsingHeader(Id("physics.inspector.state").c_str(), ImGuiTreeNodeFlags_DefaultOpen)) {
        const wem::Game game = wem::GameOf(document.defaultProfile);
        const edit::BodyState state = edit::BodyStateOf(physics, body, game);
        const bool mixed = differ([&](const wem::PhysicsBody& b) { return edit::BodyStateOf(physics, b, game); });
        const f32 half = (ImGui::GetContentRegionAvail().x - ImGui::GetStyle().ItemSpacing.x) * 0.5f;
        const edit::BodyState states[] = {edit::BodyState::Dynamic, edit::BodyState::Follows, edit::BodyState::Static,
                                          edit::BodyState::Inherit};
        for (u32 s = 0; s < std::size(states); ++s) {
            if (s % 2 != 0)
                ImGui::SameLine();
            ImGui::PushID(static_cast<i32>(s));
            if (LitButton(Id(edit::BodyStateKey(states[s])).c_str(), !mixed && state == states[s], ImVec2(half, 0.0f)))
                session.Commit(edit::SetBodiesState(document, m, ids, states[s]));
            if (ImGui::IsItemHovered())
                ui::Tooltip(T(StateTip(states[s])));
            ImGui::PopID();
        }
        if (!mixed && state == edit::BodyState::Custom)
            Note("physics.state.custom.note");
        if (edit::SwitchesItself(physics, body, game))
            Note("physics.state.own_switch.note");
        bool exempt = body.exemptFromRagdoll;
        if (ImGui::Checkbox(Id("physics.body.exempt").c_str(), &exempt))
            changeAll([exempt](wem::PhysicsBody& each) { each.exemptFromRagdoll = exempt; });
    }

    // Material: a preset, its values, and the mass against the holder's.
    if (ImGui::CollapsingHeader(Id("physics.inspector.material").c_str(), ImGuiTreeNodeFlags_DefaultOpen)) {
        const bool mixedShapes = std::any_of(body.shapes.begin(), body.shapes.end(), [&](const wem::PhysicsShape& s) {
            return wem::ReflectBytes(s.material) != wem::ReflectBytes(body.shapes.front().material);
        });
        const std::optional<u32> preset = wem::MatchSc2Preset(body);
        std::string current;
        if (mixedShapes)
            current = T("physics.material.mixed");
        else if (preset)
            current = T(edit::MaterialKey(*preset).c_str());
        else if (body.sc2)
            current = MaterialName(body.sc2->physicsMaterial) + T("physics.material.customised");
        else
            current = T("physics.material.custom");
        if (ImGui::BeginCombo(Id("physics.create.material").c_str(), current.c_str())) {
            for (const wem::PhysicsMaterialPreset& each : wem::Sc2PhysicsMaterials())
                if (ImGui::Selectable(Id(edit::MaterialKey(each.id).c_str()).c_str(), preset == each.id))
                    session.Commit(edit::SetBodiesMaterial(document, m, ids, each.id));
            ImGui::EndCombo();
        }
        ImGui::Checkbox(Id("physics.material.custom_values").c_str(), &customMaterial_);
        ImGui::BeginDisabled(!customMaterial_ && !mixedShapes && preset.has_value());
        if (!body.shapes.empty() && !mixedShapes) {
            wem::PhysicsMaterial& material = body.shapes.front().material;
            const auto shaped = [](auto field) {
                return [field](const wem::PhysicsBody& b) { return b.shapes.empty() ? 0.0f : b.shapes.front().material.*field; };
            };
            const auto setShapes = [](auto field) {
                return [field](wem::PhysicsBody& b, f32 v) {
                    for (wem::PhysicsShape& shape : b.shapes)
                        shape.material.*field = v;
                };
            };
            number("physics.shape.density", material.density, 1.0f, 0.0f, 1.0e6f, "%.2f",
                   shaped(&wem::PhysicsMaterial::density), setShapes(&wem::PhysicsMaterial::density));
            number("physics.shape.friction", material.friction, 0.01f, 0.0f, 10.0f, "%.2f",
                   shaped(&wem::PhysicsMaterial::friction), setShapes(&wem::PhysicsMaterial::friction));
            number("physics.shape.restitution", material.restitution, 0.01f, 0.0f, 1.0f, "%.2f",
                   shaped(&wem::PhysicsMaterial::restitution), setShapes(&wem::PhysicsMaterial::restitution));
        }
        number("physics.body.linear_damping", body.linearDamping, 0.01f, 0.0f, 100.0f, "%.3f",
               [](const wem::PhysicsBody& b) { return b.linearDamping; },
               [](wem::PhysicsBody& b, f32 v) { b.linearDamping = v; });
        number("physics.body.angular_damping", body.angularDamping, 0.01f, 0.0f, 100.0f, "%.3f",
               [](const wem::PhysicsBody& b) { return b.angularDamping; },
               [](wem::PhysicsBody& b, f32 v) { b.angularDamping = v; });
        ImGui::EndDisabled();
        // The mass, and against what holds it: red past 10 : 1, or heavier
        // than its holder (§11.2, §15).
        const f32 mass = edit::fit::MassOf(model.nodes, body);
        char text[192];
        std::snprintf(text, sizeof text, T("physics.inspector.mass"), edit::MassWords(mass).c_str());
        std::string line = text;
        bool warn = false;
        const std::vector<u32> above = edit::JointsAbove(physics, body.id);
        if (!above.empty())
            if (const wem::PhysicsBody* holder = physics.body(physics.joint(above.front())->bodyA)) {
                const f32 held = edit::fit::MassOf(model.nodes, *holder);
                std::snprintf(text, sizeof text, T("physics.inspector.holder_mass"),
                              NodeName(model.nodes, holder->node).c_str(), edit::MassWords(held).c_str(),
                              static_cast<double>(mass > 0.0f ? held / mass : 0.0f));
                line += "   ";
                line += text;
                warn = mass > held || (mass > 0.0f && held / mass > 10.0f);
            }
        if (warn)
            ImGui::PushStyleColor(ImGuiCol_Text, ui::ChromeInk(IM_COL32(235, 90, 80, 255)));
        ImGui::TextWrapped("%s", line.c_str());
        if (warn)
            ImGui::PopStyleColor();
    }

    // Shapes: one tab each, and +.
    if (ImGui::CollapsingHeader(Id("physics.inspector.shapes").c_str(), ImGuiTreeNodeFlags_DefaultOpen))
        BuildShape(session, editing);

    if (ImGui::CollapsingHeader(Id("physics.inspector.more").c_str())) {
        number("physics.body.gravity_scale", body.gravityScale, 0.01f, -10.0f, 10.0f, "%.2f",
               [](const wem::PhysicsBody& b) { return b.gravityScale; },
               [](wem::PhysicsBody& b, f32 v) { b.gravityScale = v; });
        number("physics.body.inertia_scale", body.inertiaScale, 0.01f, 0.01f, 100.0f, "%.2f",
               [](const wem::PhysicsBody& b) { return b.inertiaScale; },
               [](wem::PhysicsBody& b, f32 v) { b.inertiaScale = v; });
        // The four raw fields, for a body none of the States names.
        wem::BodyMotion motion = body.motion;
        if (EnumCombo(Id("physics.body.motion").c_str(), motion, static_cast<u32>(wem::BodyMotion::Count), &MotionKey))
            changeAll([motion](wem::PhysicsBody& each) { each.motion = motion; });
        bool simulates = body.simulates, inherit = body.inheritDynamic;
        if (ImGui::Checkbox(Id("physics.body.simulates").c_str(), &simulates))
            changeAll([simulates](wem::PhysicsBody& each) { each.simulates = simulates; });
        if (ImGui::Checkbox(Id("physics.body.inherit").c_str(), &inherit))
            changeAll([inherit](wem::PhysicsBody& each) { each.inheritDynamic = inherit; });
    }

    // The channels the model's fields and the world's push it on (R§25.2),
    // `localForces | worldForces << 16` in StarCraft II and read by every game's
    // Test and bake.
    if (ImGui::CollapsingHeader(Id("physics.inspector.forces").c_str(), ImGuiTreeNodeFlags_DefaultOpen)) {
        u32 mixed = 0;
        for (const u32 other : ids)
            if (const wem::PhysicsBody* found = physics.body(other))
                mixed |= found->forceChannels ^ body.forceChannels;
        if (const i32 bit = ChannelGrid(body.forceChannels, mixed); bit >= 0) {
            const bool on = (body.forceChannels >> bit & 1u) == 0 || (mixed >> bit & 1u) != 0;
            changeAll([bit, on](wem::PhysicsBody& each) {
                each.forceChannels = on ? each.forceChannels | (1u << bit) : each.forceChannels & ~(1u << bit);
            });
        }
        std::string names;
        for (const u32 field : edit::FieldsPushing(model, body))
            names += (names.empty() ? "" : ", ") + NodeName(model.nodes, field);
        if (names.empty()) {
            Note("physics.forces.pushed_by_none");
        } else {
            char text[512];
            std::snprintf(text, sizeof text, T("physics.forces.pushed_by"), names.c_str());
            ImGui::TextWrapped("%s", text);
        }
    }

    // StarCraft II's own: the collision filter and the bone bit.
    if (ImGui::CollapsingHeader(Id("physics.inspector.sc2").c_str())) {
        const wem::Sc2BodyExtension sc2 = body.sc2.value_or(wem::Sc2BodyExtension{});
        const auto flag = [&](const char* key, bool value, auto field) {
            bool on = value;
            if (ImGui::Checkbox(Id(key).c_str(), &on))
                changeAll([&](wem::PhysicsBody& each) {
                    if (!each.sc2)
                        each.sc2 = wem::Sc2BodyExtension{};
                    (*each.sc2).*field = on;
                });
        };
        flag("physics.sc2.collidable", sc2.collidable, &wem::Sc2BodyExtension::collidable);
        flag("physics.sc2.stackable", sc2.stackable, &wem::Sc2BodyExtension::stackable);
        flag("physics.sc2.walkable", sc2.walkable, &wem::Sc2BodyExtension::walkable);
        flag("physics.sc2.bone_driven", sc2.keepsBoneDriven, &wem::Sc2BodyExtension::keepsBoneDriven);
        if (ImGui::IsItemHovered())
            ui::Tooltip(T("physics.sc2.bone_driven.tip"));
    }
}

void PhysicsPanel::BuildForce(edit::EditSession& session, u32 node) {
    wem::Document& document = session.Document();
    const u32 m = session.ModelIndex();
    const wem::Model& model = document.models[m];
    const wem::ForceFieldPayload* current = edit::ForceFieldOf(model, node);
    if (current == nullptr) {
        Note("physics.inspector.none");
        forceEditing_ = false;
        return;
    }
    if (forceNode_ != node || !forceEditing_)
        force_ = *current;
    forceNode_ = node;
    wem::ForceFieldPayload& field = force_;
    bool editing = false;
    const auto settled = [&] {
        editing |= ImGui::IsItemActive();
        return ImGui::IsItemDeactivatedAfterEdit();
    };
    // Every picked field takes a change, as one entry (§11.6).
    std::vector<u32> nodes{node};
    for (const edit::PhysicsPick& pick : session.PhysicsPicks().items)
        if (pick.kind == Kind::Force && pick.id != node && edit::ForceFieldOf(model, pick.id) != nullptr)
            nodes.push_back(pick.id);
    const auto changeAll = [&](auto change) {
        std::vector<edit::ForceState> changed;
        for (const u32 n : nodes) {
            edit::ForceState state{n, *edit::ForceFieldOf(model, n)};
            change(state.field);
            changed.push_back(state);
        }
        session.Commit(edit::SetForceFields(document, m, changed));
    };
    const f32 g = edit::OneG(document);

    ImGui::PushID("physics.force");
    // Its name, and the bone it hangs from, a link.
    const wem::Node& self = model.nodes.nodes[node];
    ImGui::TextUnformatted(self.name.c_str());
    if (self.parent < model.nodes.size()) {
        ImGui::SameLine();
        ImGui::TextDisabled("%s", T("physics.force.on"));
        ImGui::SameLine();
        if (ImGui::SmallButton(NodeName(model.nodes, self.parent).c_str()))
            session.PhysicsPicks().Set({Kind::Bone, self.parent});
        // On a bone it rides the bone's animation; unlinked, it stays put.
        ImGui::SameLine();
        if (ImGui::SmallButton(Id("edit.unlink").c_str()))
            session.Commit(edit::LinkNodes(document, m, nodes, wem::kInvalidNode));
        if (ImGui::IsItemHovered())
            ui::Tooltip(T("edit.unlink.tip"));
    }
    const f32 half = (ImGui::GetContentRegionAvail().x - ImGui::GetStyle().ItemSpacing.x) * 0.5f;
    for (u32 i = 0; i < edit::kCreateForceKinds.size(); ++i) {
        const wem::ForceKind kind = edit::kCreateForceKinds[i];
        if (i % 2 != 0)
            ImGui::SameLine();
        ImGui::PushID(static_cast<i32>(i));
        if (GlyphButton(Id(edit::ForceKindKey(kind)).c_str(), edit::ForceKindIcon(kind), field.kind == kind,
                        ImVec2(half, 0.0f)) &&
            field.kind != kind)
            changeAll([kind](wem::ForceFieldPayload& each) { each.kind = kind; });
        if (ImGui::IsItemHovered())
            ui::Tooltip(T((std::string(edit::ForceKindKey(kind)) + ".tip").c_str()));
        ImGui::PopID();
    }
    if (!edit::PushesBodies(field.kind, field.volume))
        Note("physics.force.particles_only");
    ImGui::PushItemWidth(-kLabelWidth);
    wem::ForceVolume volume = field.volume;
    if (EnumCombo(Id("physics.force.volume").c_str(), volume, static_cast<u32>(wem::ForceVolume::Count),
                  &edit::ForceVolumeKey))
        changeAll([volume](wem::ForceFieldPayload& each) {
            // A cone's height is an angle's cosine; anything else's a length.
            if ((volume == wem::ForceVolume::Cone) != (each.volume == wem::ForceVolume::Cone)) {
                if (volume == wem::ForceVolume::Cone)
                    edit::SetConeAngle(each, 3.14159265f / 6.0f);
                else
                    each.height = each.width;
            }
            each.volume = volume;
        });
    ImGui::DragFloat(Id("physics.force.strength").c_str(), &field.strength, std::max(g * 0.01f, 0.01f), -1.0e9f,
                     1.0e9f, "%.4g");
    if (ImGui::IsItemHovered())
        ui::Tooltip(T("physics.force.strength.tip"));
    if (settled()) {
        const f32 now = field.strength;
        changeAll([now](wem::ForceFieldPayload& each) { each.strength = now; });
    }
    if (g > 0.0f) {
        char text[96];
        std::snprintf(text, sizeof text, T("physics.force.in_g"), static_cast<double>(field.strength / g));
        ImGui::TextDisabled("%s", text);
    }
    const auto size = [&](const char* key, f32 wem::ForceFieldPayload::* member) {
        ImGui::DragFloat(Id(key).c_str(), &(field.*member), std::max(field.*member * 0.01f, 0.01f), 0.0f, 1.0e9f,
                         "%.4g");
        if (settled()) {
            const f32 now = field.*member;
            changeAll([member, now](wem::ForceFieldPayload& each) { each.*member = now; });
        }
    };
    switch (field.volume) {
    case wem::ForceVolume::Box:
        size("physics.force.width", &wem::ForceFieldPayload::width);
        size("physics.force.length", &wem::ForceFieldPayload::length);
        size("physics.force.height", &wem::ForceFieldPayload::height);
        break;
    case wem::ForceVolume::Cylinder:
        size("physics.force.radius", &wem::ForceFieldPayload::width);
        size("physics.force.height", &wem::ForceFieldPayload::height);
        if (ImGui::IsItemHovered())
            ui::Tooltip(T("physics.force.cylinder_height.tip"));
        break;
    case wem::ForceVolume::Cone: {
        size("physics.force.radius", &wem::ForceFieldPayload::width);
        f32 degrees = edit::ConeAngle(field) * kDegrees;
        if (ImGui::DragFloat(Id("physics.force.angle").c_str(), &degrees, 0.5f, 1.0f, 179.0f, "%.0f\xC2\xB0"))
            edit::SetConeAngle(field, degrees / kDegrees);
        if (settled()) {
            const f32 now = degrees / kDegrees;
            changeAll([now](wem::ForceFieldPayload& each) { edit::SetConeAngle(each, now); });
        }
        break;
    }
    default:
        size("physics.force.radius", &wem::ForceFieldPayload::width);
        break;
    }
    const auto flag = [&](const char* key, bool wem::ForceFieldPayload::* member) {
        bool on = field.*member;
        if (ImGui::Checkbox(Id(key).c_str(), &on))
            changeAll([member, on](wem::ForceFieldPayload& each) { each.*member = on; });
        if (ImGui::IsItemHovered())
            ui::Tooltip(T((std::string(key) + ".tip").c_str()));
    };
    flag("physics.force.falloff", &wem::ForceFieldPayload::falloff);
    flag("physics.force.height_gradient", &wem::ForceFieldPayload::heightGradient);
    flag("physics.force.unbounded", &wem::ForceFieldPayload::unbounded);
    flag("physics.force.affects_bodies", &wem::ForceFieldPayload::affectsBodies);
    flag("physics.force.affects_particles", &wem::ForceFieldPayload::affectsParticles);
    ImGui::PopItemWidth();

    ImGui::SeparatorText(T("physics.inspector.channels"));
    u32 mixed = 0;
    for (const u32 other : nodes)
        mixed |= edit::ForceFieldOf(model, other)->channels ^ field.channels;
    if (const i32 bit = ChannelGrid(field.channels, mixed); bit >= 0) {
        const bool on = (field.channels >> bit & 1u) == 0 || (mixed >> bit & 1u) != 0;
        changeAll([bit, on](wem::ForceFieldPayload& each) {
            each.channels = on ? each.channels | (1u << bit) : each.channels & ~(1u << bit);
        });
    }
    // What it reaches, and a way to pick them.
    const std::vector<u32> bodies = edit::BodiesPushedBy(model, field);
    if (bodies.empty()) {
        Note("physics.force.pushes_none");
    } else {
        char text[96];
        std::snprintf(text, sizeof text, T("physics.force.pushes"), static_cast<int>(bodies.size()));
        ImGui::TextUnformatted(text);
        ImGui::SameLine();
        if (ImGui::SmallButton(Id("physics.force.select_pushed").c_str())) {
            std::vector<edit::PhysicsPick> picks;
            for (const u32 id : bodies)
                picks.push_back({Kind::Body, id});
            session.PhysicsPicks().SetAll(picks);
        }
    }
    ImGui::Spacing();
    if (ImGui::Button(Id("physics.delete").c_str())) {
        if (session.Commit(edit::RemoveNodes(document, m, nodes)))
            session.PhysicsPicks().Clear();
    }
    ImGui::PopID();
    forceEditing_ = editing;
}

void PhysicsPanel::BuildShape(edit::EditSession& session, bool& editing) {
    wem::Document& document = session.Document();
    const u32 m = session.ModelIndex();
    wem::PhysicsBody& body = body_;
    u32& active = session.PhysicsPicks().shape;
    if (active >= body.shapes.size())
        active = 0;
    const auto settled = [&] {
        editing |= ImGui::IsItemActive();
        return ImGui::IsItemDeactivatedAfterEdit();
    };
    // A typed shape is a hand edit: it locks the body (§8.7).
    const auto commit = [&] {
        body.locked = true;
        session.Commit(edit::SetBody(document, m, body));
    };
    if (ImGui::BeginTabBar("##shapes", ImGuiTabBarFlags_FittingPolicyScroll)) {
        for (u32 s = 0; s < body.shapes.size(); ++s) {
            const std::string tab =
                std::to_string(s + 1) + " " + T(edit::ShapeKindKey(body.shapes[s].kind)) + "##shape" + std::to_string(s);
            const ImGuiTabItemFlags flags = s == active && ImGui::IsWindowAppearing() ? ImGuiTabItemFlags_SetSelected
                                                                                     : ImGuiTabItemFlags_None;
            if (ImGui::BeginTabItem(tab.c_str(), nullptr, flags)) {
                active = s;
                ImGui::EndTabItem();
            }
        }
        if (ImGui::TabItemButton("+", ImGuiTabItemFlags_Trailing | ImGuiTabItemFlags_NoTooltip))
            ImGui::OpenPopup("##addshape");
        if (ImGui::IsItemHovered())
            ui::Tooltip(T("physics.inspector.add_shape.tip"));
        ImGui::EndTabBar();
    }
    if (ImGui::BeginPopup("##addshape")) {
        for (const wem::PhysicsShapeKind kind : edit::kCreateBodyKinds)
            if (ImGui::MenuItem(Id(edit::ShapeKindKey(kind)).c_str()))
                session.Commit(edit::AddShape(document, m, body.id, kind, hullPoints_));
        ImGui::EndPopup();
    }
    if (active >= body.shapes.size())
        return;
    wem::PhysicsShape& shape = body.shapes[active];
    ImGui::PushID(static_cast<i32>(active));
    wem::PhysicsShapeKind kind = shape.kind;
    if (ImGui::BeginCombo(Id("physics.inspector.kind").c_str(), T(edit::ShapeKindKey(kind)))) {
        for (const wem::PhysicsShapeKind option : edit::kCreateBodyKinds)
            if (ImGui::Selectable(Id(edit::ShapeKindKey(option)).c_str(), option == kind) && option != kind)
                session.Commit(edit::ChangeShape(document, m, body.id, active, option, hullPoints_));
        ImGui::EndCombo();
    }
    if (ImGui::IsItemHovered())
        ui::Tooltip(T("physics.inspector.kind.tip"));
    const f32 speed = std::max(shape.radius * 0.01f, 0.01f);
    const auto amount = [&](const char* key, f32& value, f32 scale = 1.0f) {
        f32 shown = value * scale;
        if (ImGui::DragFloat(Id(key).c_str(), &shown, speed, 0.0f, 1.0e6f, "%.3f"))
            value = shown / scale;
        if (settled())
            commit();
    };
    const bool ends = shape.kind == wem::PhysicsShapeKind::Capsule && shape.points.size() == 2;
    switch (shape.kind) {
    case wem::PhysicsShapeKind::Capsule:
        amount("physics.shape.radius", shape.radius);
        if (ends) {
            ImGui::DragFloat3(Id("physics.shape.end_a").c_str(), &shape.points[0].x, speed);
            if (settled())
                commit();
            ImGui::DragFloat3(Id("physics.shape.end_b").c_str(), &shape.points[1].x, speed);
            if (settled())
                commit();
        } else {
            amount("physics.shape.length", shape.length);
        }
        break;
    case wem::PhysicsShapeKind::Sphere:
        amount("physics.shape.radius", shape.radius);
        break;
    case wem::PhysicsShapeKind::Box:
        amount("physics.shape.width", shape.halfExtents.x, 2.0f);
        amount("physics.shape.box_length", shape.halfExtents.y, 2.0f);
        amount("physics.shape.height", shape.halfExtents.z, 2.0f);
        break;
    case wem::PhysicsShapeKind::Cylinder:
        amount("physics.shape.radius", shape.radius);
        amount("physics.shape.height", shape.length);
        break;
    case wem::PhysicsShapeKind::ConvexHull:
    case wem::PhysicsShapeKind::TriangleMesh: {
        char count[96];
        const bool hull = shape.kind == wem::PhysicsShapeKind::ConvexHull;
        std::snprintf(count, sizeof count, T(hull ? "physics.inspector.points" : "physics.inspector.triangles"),
                      static_cast<int>(hull ? shape.points.size() : shape.triangles.size() / 3));
        ImGui::TextUnformatted(count);
        if (hull) {
            Note("physics.inspector.hull_handles");
            i32 points = static_cast<i32>(hullPoints_);
            if (ImGui::SliderInt(Id("physics.create.hull_points").c_str(), &points, 4, 64))
                hullPoints_ = static_cast<u32>(points);
        }
        const std::vector<Vector3f> picked = MeshPickPoints(session);
        ImGui::BeginDisabled(picked.empty());
        if (ImGui::Button(Id("physics.create.add_mesh").c_str()))
            session.Commit(edit::AddMeshPoints(document, m, body.id, active, picked, hullPoints_));
        ImGui::EndDisabled();
        TipOrRefusal("physics.create.add_mesh.tip", picked.empty() ? "physics.refused.no_mesh_picks" : nullptr);
        break;
    }
    default:
        break;
    }
    // Where it stands on its bone, unless its two ends say so already.
    if (!ends) {
        const wem::Transform place = wem::FromMatrix(shape.transform);
        Vector3f at = place.translation;
        ImGui::DragFloat3(Id("physics.shape.position").c_str(), &at.x, speed);
        if (ImGui::IsItemEdited()) {
            shape.transform.data[3][0] = at.x;
            shape.transform.data[3][1] = at.y;
            shape.transform.data[3][2] = at.z;
        }
        if (settled())
            commit();
        if (!draftEditing_)
            rotation_ = edit::EulerOf(place.rotation) * (180.0f / 3.14159265f);
        if (ImGui::DragFloat3(Id("physics.shape.rotation").c_str(), &rotation_.x, 0.5f, -360.0f, 360.0f,
                              "%.1f\xC2\xB0")) {
            wem::Transform turned = place;
            turned.rotation = edit::QuatOfEuler(rotation_ * (3.14159265f / 180.0f));
            shape.transform = wem::ToMatrix(turned);
        }
        if (settled())
            commit();
        // StarCraft II squashes a shape by its own rows, each kind as the game
        // reads them (`RoundShapeScale`); a hull's are not read but its longest.
        if (wem::GameOf(session.Profile()) == wem::Game::StarCraft && shape.kind != wem::PhysicsShapeKind::ConvexHull &&
            shape.kind != wem::PhysicsShapeKind::TriangleMesh) {
            Vector3f scale = place.scale;
            if (ImGui::DragFloat3(Id("edit.panel.scale").c_str(), &scale.x, 0.01f, 0.0f, 0.0f, "%.3f")) {
                // A row of no length would lose the shape's turn with it.
                const auto kept = [](f32 typed, f32 was) { return std::abs(typed) > 1e-3f ? typed : was; };
                wem::Transform sized = wem::FromMatrix(shape.transform);
                sized.scale = Vector3f{kept(scale.x, sized.scale.x), kept(scale.y, sized.scale.y),
                                       kept(scale.z, sized.scale.z)};
                shape.transform = wem::ToMatrix(sized);
            }
            if (settled())
                commit();
        }
    }
    // Blizzard's colliders are bodies' capsules marked so (§7).
    if (wem::CollidesCloth(shape)) {
        bool drapes = wem::ShapeCollider(document.models[m].physics, body.id, active) != nullptr;
        if (ImGui::Checkbox(Id("physics.shape.cloth_collider").c_str(), &drapes))
            session.Commit(edit::SetShapeCollider(document, m, body.id, active, drapes));
        if (ImGui::IsItemHovered())
            ui::Tooltip(T("physics.shape.cloth_collider.tip"));
    }
    if (ImGui::Button(Id("physics.fit").c_str()))
        session.Commit(edit::RefitShape(document, m, body.id, active, hullPoints_));
    if (ImGui::IsItemHovered())
        ui::Tooltip(T("physics.inspector.fit_shape.tip"));
    ImGui::SameLine();
    ImGui::BeginDisabled(body.shapes.size() < 2);
    if (ImGui::Button(Id("physics.inspector.remove_shape").c_str()))
        session.Commit(edit::RemoveShape(document, m, body.id, active));
    ImGui::EndDisabled();
    if (ImGui::Button(Id("physics.fit.grow").c_str()))
        ribbon_.Scale(true);
    if (ImGui::IsItemHovered())
        ui::Tooltip(hotkeys::WithKeys(T("physics.fit.grow.tip"), hotkeys::Hotkey::PhysicsGrow).c_str());
    ImGui::SameLine();
    if (ImGui::Button(Id("physics.fit.shrink").c_str()))
        ribbon_.Scale(false);
    if (ImGui::IsItemHovered())
        ui::Tooltip(hotkeys::WithKeys(T("physics.fit.shrink.tip"), hotkeys::Hotkey::PhysicsShrink).c_str());
    ImGui::PopID();
}

void PhysicsPanel::BuildJoint(edit::EditSession& session, bool& editing) {
    wem::Document& document = session.Document();
    const u32 m = session.ModelIndex();
    const wem::Model& model = document.models[m];
    const wem::PhysicsSet& physics = model.physics;
    wem::PhysicsJoint& joint = joint_;
    const std::vector<u32> ids = edit::Resolve(model, session.PhysicsPicks(), edit::PhysicsNeed::Joints).ids;
    const auto settled = [&] {
        editing |= ImGui::IsItemActive();
        return ImGui::IsItemDeactivatedAfterEdit();
    };
    // @p change on every picked joint of this one's kind, one entry; a range
    // typed by hand locks each (§8.7, §11.6).
    const auto changeAll = [&](auto change, bool lock) {
        std::vector<wem::PhysicsJoint> changed;
        for (const u32 other : ids)
            if (const wem::PhysicsJoint* found = physics.joint(other); found != nullptr && found->kind == joint.kind) {
                changed.push_back(*found);
                change(changed.back());
                changed.back().locked = changed.back().locked || lock;
            }
        session.Commit(edit::SetRecords(document, m, {}, changed));
    };
    const auto degrees = [&](const char* key, f32& radians, f32 low, f32 high, auto set) {
        f32 value = radians * kDegrees;
        if (ImGui::DragFloat(Id(key).c_str(), &value, 0.5f, low, high, "%.1f\xC2\xB0"))
            radians = value / kDegrees;
        if (settled()) {
            const f32 now = radians;
            changeAll([&](wem::PhysicsJoint& each) { set(each, now); }, true);
        }
    };

    // Kind: the four StarCraft II keeps, and More for World of Warcraft's two,
    // of what the profile carries (K7).
    const edit::PhysicsOffers offers = edit::OffersFor(session.Profile());
    const wem::JointKind main[] = {wem::JointKind::ConeTwist, wem::JointKind::Revolute, wem::JointKind::Spherical,
                                   wem::JointKind::Weld};
    const f32 third = (ImGui::GetContentRegionAvail().x - ImGui::GetStyle().ItemSpacing.x * 2.0f) / 3.0f;
    u32 drawn = 0;
    for (u32 k = 0; k < std::size(main); ++k) {
        if (!offers.Joint(main[k]))
            continue;
        if (drawn++ % 3 != 0)
            ImGui::SameLine();
        ImGui::PushID(static_cast<i32>(k));
        if (LitButton(Id(JointKey(main[k])).c_str(), joint.kind == main[k], ImVec2(third, 0.0f)) &&
            joint.kind != main[k])
            session.Commit(edit::RetypeJoints(document, m, ids, main[k]));
        ImGui::PopID();
    }
    const bool more = joint.kind == wem::JointKind::Prismatic || joint.kind == wem::JointKind::Distance;
    if (offers.Joint(wem::JointKind::Prismatic) || offers.Joint(wem::JointKind::Distance)) {
        if (drawn % 3 != 0)
            ImGui::SameLine();
        if (LitButton(Id("physics.inspector.more_kinds").c_str(), more, ImVec2(third, 0.0f)))
            ImGui::OpenPopup("##morekinds");
    }
    if (ImGui::BeginPopup("##morekinds")) {
        for (const wem::JointKind kind : {wem::JointKind::Prismatic, wem::JointKind::Distance})
            if (offers.Joint(kind) && ImGui::MenuItem(Id(JointKey(kind)).c_str(), nullptr, joint.kind == kind) &&
                joint.kind != kind)
                session.Commit(edit::RetypeJoints(document, m, ids, kind));
        ImGui::EndPopup();
    }

    // Range: the presets, then the kind's own fields.
    if (ImGui::CollapsingHeader(Id("physics.inspector.range").c_str(), ImGuiTreeNodeFlags_DefaultOpen)) {
        for (u32 r = 0; r < static_cast<u32>(edit::RangePreset::Count); ++r) {
            if (r > 0)
                ImGui::SameLine();
            ImGui::PushID(static_cast<i32>(r));
            if (ImGui::SmallButton(Id(kRangeKeys[r]).c_str()))
                session.Commit(edit::ApplyRangeTo(document, m, ids, static_cast<edit::RangePreset>(r)));
            ImGui::PopID();
        }
        // From animation (§13.10): the clips to sample, and the margin.
        if (ImGui::SmallButton(Id("physics.wheel.from_animation").c_str()))
            ImGui::OpenPopup("##fromanimation");
        if (ImGui::IsItemHovered())
            ui::Tooltip(T("physics.inspector.from_animation.tip"));
        if (ImGui::BeginPopup("##fromanimation")) {
            clipChecks_.resize(document.clips.size(), 1);
            for (u32 c = 0; c < document.clips.size(); ++c) {
                if (document.clips[c].model != m)
                    continue;
                bool on = clipChecks_[c] != 0;
                ImGui::PushID(static_cast<i32>(c));
                if (ImGui::Checkbox(document.clips[c].name.c_str(), &on))
                    clipChecks_[c] = on ? 1 : 0;
                ImGui::PopID();
            }
            ImGui::DragFloat(Id("physics.inspector.margin").c_str(), &marginDegrees_, 0.5f, 0.0f, 45.0f,
                             "%.1f\xC2\xB0");
            if (ImGui::Button(Id("physics.ragdoll.apply").c_str())) {
                std::vector<u32> clips;
                for (u32 c = 0; c < clipChecks_.size(); ++c)
                    if (clipChecks_[c] != 0 && document.clips[c].model == m)
                        clips.push_back(c);
                // None checked samples the rest pose alone, not every clip.
                if (!clips.empty())
                    ribbon_.LimitsFromAnimation(clips, marginDegrees_ / kDegrees);
                ImGui::CloseCurrentPopup();
            }
            ImGui::EndPopup();
        }
        const auto limits = [&] {
            bool on = joint.limitEnabled;
            if (ImGui::Checkbox(Id("physics.joint.limits").c_str(), &on))
                changeAll([on](wem::PhysicsJoint& each) { each.limitEnabled = on; }, true);
        };
        switch (joint.kind) {
        case wem::JointKind::ConeTwist:
            degrees("physics.joint.cone", joint.cone, edit::kMinCone * kDegrees, edit::kMaxCone * kDegrees,
                    [](wem::PhysicsJoint& j, f32 v) { j.cone = v; });
            limits();
            if (joint.limitEnabled) {
                ImGui::Checkbox(Id("physics.inspector.symmetric").c_str(), &symmetric_);
                degrees("physics.joint.twist_lower", joint.lower, -180.0f, 0.0f,
                        [this](wem::PhysicsJoint& j, f32 v) {
                            j.lower = v;
                            if (symmetric_)
                                j.upper = -v;
                        });
                degrees("physics.joint.twist_upper", joint.upper, 0.0f, 180.0f,
                        [this](wem::PhysicsJoint& j, f32 v) {
                            j.upper = v;
                            if (symmetric_)
                                j.lower = -v;
                        });
            }
            break;
        case wem::JointKind::Revolute: {
            limits();
            if (joint.limitEnabled) {
                degrees("physics.inspector.opens_to", joint.lower, -180.0f, joint.upper * kDegrees,
                        [](wem::PhysicsJoint& j, f32 v) { j.lower = v; });
                degrees("physics.inspector.closes_to", joint.upper, joint.lower * kDegrees, 180.0f,
                        [](wem::PhysicsJoint& j, f32 v) { j.upper = v; });
            }
            // The presets count from straight; the stored range from rest.
            const wem::PhysicsBody* a = physics.body(joint.bodyA);
            const wem::PhysicsBody* b = physics.body(joint.bodyB);
            if (a != nullptr && b != nullptr) {
                const edit::fit::Figure figure(model);
                const f32 bend = edit::fit::RestBend(figure, a->node, b->node, edit::fit::BoneOut(figure, *a, *b));
                if (std::abs(bend) * kDegrees > 1.0f) {
                    char text[128];
                    std::snprintf(text, sizeof text, T("physics.inspector.rest_bent"),
                                  static_cast<double>(std::abs(bend) * kDegrees));
                    ImGui::TextDisabled("%s", text);
                }
            }
            break;
        }
        case wem::JointKind::Spherical:
            Note("physics.inspector.ball_note");
            break;
        case wem::JointKind::Weld:
        case wem::JointKind::Distance: {
            const bool weld = joint.kind == wem::JointKind::Weld;
            wem::JointSpring& spring = weld ? joint.angularSpring : joint.linearSpring;
            if (!weld) {
                ImGui::DragFloat(Id("physics.inspector.rest_length").c_str(), &joint.restLength, 0.1f, 0.0f, 1.0e6f,
                                 "%.2f");
                if (settled()) {
                    const f32 now = joint.restLength;
                    changeAll([now](wem::PhysicsJoint& j) { j.restLength = now; }, true);
                }
            }
            ImGui::DragFloat(Id("physics.inspector.frequency").c_str(), &spring.hz, 0.05f, 0.0f, 1000.0f, "%.2f");
            if (settled()) {
                const f32 now = spring.hz;
                changeAll([weld, now](wem::PhysicsJoint& j) { (weld ? j.angularSpring : j.linearSpring).hz = now; },
                          true);
            }
            ImGui::DragFloat(Id("physics.inspector.damping_ratio").c_str(), &spring.damping, 0.01f, 0.0f, 10.0f,
                             "%.2f");
            if (settled()) {
                const f32 now = spring.damping;
                changeAll([weld, now](wem::PhysicsJoint& j) { (weld ? j.angularSpring : j.linearSpring).damping = now; },
                          true);
            }
            break;
        }
        case wem::JointKind::Prismatic:
            limits();
            if (joint.limitEnabled) {
                ImGui::DragFloat(Id("physics.joint.lower_distance").c_str(), &joint.lower, 0.1f);
                if (settled()) {
                    const f32 now = joint.lower;
                    changeAll([now](wem::PhysicsJoint& j) { j.lower = now; }, true);
                }
                ImGui::DragFloat(Id("physics.joint.upper_distance").c_str(), &joint.upper, 0.1f);
                if (settled()) {
                    const f32 now = joint.upper;
                    changeAll([now](wem::PhysicsJoint& j) { j.upper = now; }, true);
                }
            }
            break;
        default:
            break;
        }
    }

    // Pivot & axes (§13.6): each writes both frames from one.
    if (ImGui::CollapsingHeader(Id("physics.inspector.pivot_axes").c_str(), ImGuiTreeNodeFlags_DefaultOpen)) {
        const auto row = [&](const char* key, std::initializer_list<std::pair<edit::JointFrameOp, const char*>> ops) {
            ImGui::TextUnformatted(T(key));
            const ImGuiStyle& style = ImGui::GetStyle();
            const f32 right = ImGui::GetWindowPos().x + ImGui::GetWindowContentRegionMax().x;
            for (const auto& [op, label] : ops) {
                const f32 wide = ImGui::CalcTextSize(T(label)).x + style.FramePadding.x * 2.0f;
                if (ImGui::GetItemRectMax().x + style.ItemSpacing.x + wide <= right)
                    ImGui::SameLine();
                const char* refusal = edit::CanReframe(model, joint, op);
                ImGui::BeginDisabled(refusal != nullptr);
                if (ImGui::SmallButton(Id(label).c_str()))
                    session.Commit(edit::ReframeJoints(document, m, ids, op));
                ImGui::EndDisabled();
                TipOrRefusal(ReframeTip(op), refusal);
            }
        };
        using Op = edit::JointFrameOp;
        row("physics.inspector.pivot", {{Op::PivotOnChild, "physics.pivot.child"},
                                        {Op::PivotOnParent, "physics.pivot.parent"},
                                        {Op::PivotAtContact, "physics.pivot.contact"}});
        row("physics.inspector.axis", {{Op::AxisAlongBone, "physics.axis.along"},
                                       {Op::AxisAcrossBend, "physics.axis.across"},
                                       {Op::AxisOfHolder, "physics.axis.holder"},
                                       {Op::AxisOfHeld, "physics.axis.held"}});
        row("physics.inspector.turn", {{Op::TurnAboutBone, "physics.axis.turn_bone"},
                                       {Op::TurnAboutUp, "physics.axis.turn_up"},
                                       {Op::Flip, "physics.axis.flip"}});
        if (ImGui::Button(Id("physics.axis.reset").c_str()))
            session.Commit(edit::ReframeJoints(document, m, ids, Op::ResetToRig));
        if (ImGui::IsItemHovered())
            ui::Tooltip(T(ReframeTip(Op::ResetToRig)));
        // Numbers: the pivot and its axes in the holding bone's frame, the
        // held frame restated to meet it (§11.3).
        if (const wem::PhysicsBody* holder = physics.body(joint.bodyA)) {
            char title[160];
            std::snprintf(title, sizeof title, T("physics.inspector.numbers"), NodeName(model.nodes, holder->node).c_str());
            ImGui::TextDisabled("%s", title);
            const wem::Transform place = wem::FromMatrix(joint.frameA);
            Vector3f at = place.translation;
            if (ImGui::DragFloat3(Id("physics.shape.position").c_str(), &at.x, 0.05f, 0.0f, 0.0f, "%.3f")) {
                joint.frameA.data[3][0] = at.x;
                joint.frameA.data[3][1] = at.y;
                joint.frameA.data[3][2] = at.z;
            }
            if (settled())
                session.Commit(edit::SetJointFrame(document, m, joint.id, joint.frameA));
            if (!draftEditing_)
                jointRotation_ = edit::EulerOf(place.rotation) * kDegrees;
            if (ImGui::DragFloat3(Id("physics.shape.rotation").c_str(), &jointRotation_.x, 0.5f, -360.0f, 360.0f,
                                  "%.1f\xC2\xB0")) {
                wem::Transform turned = place;
                turned.rotation = edit::QuatOfEuler(jointRotation_ * (1.0f / kDegrees));
                joint.frameA = wem::ToMatrix(turned);
            }
            if (settled())
                session.Commit(edit::SetJointFrame(document, m, joint.id, joint.frameA));
        }
        // When an imported joint's two frames disagree at rest (§11.3).
        const auto [angle, gap] = edit::FramesDisagree(model, joint);
        if (angle > 0.1f || gap > 1e-3f) {
            char text[160];
            std::snprintf(text, sizeof text, T("physics.inspector.frames_disagree"), static_cast<double>(angle),
                          static_cast<double>(gap));
            ImGui::PushStyleColor(ImGuiCol_Text, ui::ChromeInk(IM_COL32(235, 90, 80, 255)));
            ImGui::TextWrapped("%s", text);
            ImGui::PopStyleColor();
            for (const bool holder : {true, false}) {
                if (!holder)
                    ImGui::SameLine();
                const char* snap = holder ? "physics.inspector.snap_holder" : "physics.inspector.snap_held";
                if (ImGui::SmallButton(Id(snap).c_str())) {
                    wem::PhysicsJoint snapped = *physics.joint(joint.id);
                    edit::SnapFrames(model, snapped, holder);
                    snapped.locked = true;
                    session.Commit(edit::SetJoint(document, m, snapped));
                }
            }
        }
    }

    // How it holds: collision, friction, and for a joint that moves one way,
    // a motor.
    if (ImGui::CollapsingHeader(Id("physics.inspector.behaviour").c_str(), ImGuiTreeNodeFlags_DefaultOpen)) {
        bool collide = joint.collideConnected;
        if (ImGui::Checkbox(Id("physics.joint.collide").c_str(), &collide))
            session.Commit(edit::SetCollide(document, m, ids, collide));
        if (EnumCombo(Id("physics.joint.friction").c_str(), joint.friction, static_cast<u32>(wem::JointFriction::Count),
                      &FrictionKey)) {
            const wem::JointFriction now = joint.friction;
            changeAll([now](wem::PhysicsJoint& j) { j.friction = now; }, false);
        }
        if (joint.friction != wem::JointFriction::None) {
            ImGui::DragFloat(Id("physics.joint.friction_amount").c_str(), &joint.frictionAmount,
                             std::max(joint.frictionAmount * 0.01f, 0.01f), 0.0f, 1.0e12f, "%.3g");
            if (settled()) {
                const f32 now = joint.frictionAmount;
                changeAll([now](wem::PhysicsJoint& j) { j.frictionAmount = now; }, false);
            }
        }
        const bool turns = joint.kind == wem::JointKind::ConeTwist || joint.kind == wem::JointKind::Revolute;
        if (offers.motors && (turns || joint.kind == wem::JointKind::Prismatic)) {
            if (EnumCombo(Id("physics.joint.motor").c_str(), joint.motor, static_cast<u32>(wem::JointMotorMode::Count),
                          &MotorKey)) {
                const wem::JointMotorMode now = joint.motor;
                changeAll([now](wem::PhysicsJoint& j) { j.motor = now; }, false);
            }
            if (ImGui::IsItemHovered())
                ui::Tooltip(T("physics.joint.motor.tip"));
            if (joint.motor != wem::JointMotorMode::Off) {
                ImGui::DragFloat(Id("physics.joint.strength").c_str(), &joint.maxMotorForce,
                                 std::max(joint.maxMotorForce * 0.01f, 0.01f), 0.0f, 1.0e12f, "%.3g");
                if (settled()) {
                    const f32 now = joint.maxMotorForce;
                    changeAll([now](wem::PhysicsJoint& j) { j.maxMotorForce = now; }, false);
                }
            }
            if (joint.motor == wem::JointMotorMode::Velocity) {
                f32 speed = joint.kind == wem::JointKind::Prismatic ? joint.motorSpeed : joint.motorSpeed * kDegrees;
                if (ImGui::DragFloat(Id("physics.joint.speed").c_str(), &speed, 1.0f))
                    joint.motorSpeed = joint.kind == wem::JointKind::Prismatic ? speed : speed / kDegrees;
                if (settled()) {
                    const f32 now = joint.motorSpeed;
                    changeAll([now](wem::PhysicsJoint& j) { j.motorSpeed = now; }, false);
                }
            }
        }
    }
    if (offers.jointBreaking && ImGui::CollapsingHeader(Id("physics.inspector.more").c_str())) {
        ImGui::DragFloat(Id("physics.joint.break_force").c_str(), &joint.breakForce, 1.0f, 0.0f, 1.0e12f, "%.1f");
        if (settled()) {
            const f32 now = joint.breakForce;
            changeAll([now](wem::PhysicsJoint& j) { j.breakForce = now; }, false);
        }
        ImGui::DragFloat(Id("physics.inspector.break_torque").c_str(), &joint.breakTorque, 1.0f, 0.0f, 1.0e12f, "%.1f");
        if (settled()) {
            const f32 now = joint.breakTorque;
            changeAll([now](wem::PhysicsJoint& j) { j.breakTorque = now; }, false);
        }
        Note("physics.joint.break_note");
    }
}

void PhysicsPanel::BuildBone(edit::EditSession& session, u32 bone) {
    const wem::Model& model = session.Document().models[session.ModelIndex()];
    edit::PhysicsViewOptions& view = session.PhysicsView();
    ImGui::TextUnformatted(NodeName(model.nodes, bone).c_str());
    Note("physics.inspector.no_body");
    // A body of each kind, fitted, straight from here (§11.5).
    const f32 half = (ImGui::GetContentRegionAvail().x - ImGui::GetStyle().ItemSpacing.x) * 0.5f;
    for (u32 i = 0; i < edit::kCreateBodyKinds.size(); ++i) {
        const wem::PhysicsShapeKind kind = edit::kCreateBodyKinds[i];
        if (i % 2 != 0)
            ImGui::SameLine();
        ImGui::PushID(static_cast<i32>(i));
        if (GlyphButton(Id(edit::ShapeKindKey(kind)).c_str(), edit::ShapeKindIcon(kind), false, ImVec2(half, 0.0f))) {
            view.bodyKind = kind;
            ribbon_.AddBodies();
        }
        ImGui::PopID();
    }
    ImGui::Spacing();
    if (ImGui::Button(Id("physics.create.join").c_str(), ImVec2(-FLT_MIN, 0.0f)))
        ribbon_.Connect();
    const bool ragdoll = edit::ChosenRagdoll(model.physics, view.ragdoll) != 0;
    ImGui::BeginDisabled(!ragdoll);
    if (ImGui::Button(Id("physics.wheel.add_to").c_str(), ImVec2(-FLT_MIN, 0.0f)))
        ribbon_.RunRagdoll(edit::RagdollCommand::Add);
    ImGui::EndDisabled();
    TipOrRefusal("physics.wheel.add_to", ragdoll ? nullptr : "physics.refused.no_ragdoll");
}

void PhysicsPanel::BuildCollider(edit::EditSession& session, bool& editing) {
    wem::Document& document = session.Document();
    const u32 model = session.ModelIndex();
    wem::ClothCollider& collider = collider_;
    const auto commit = [&] { session.Commit(edit::SetCollider(document, model, collider)); };
    const auto settled = [&] {
        editing |= ImGui::IsItemActive();
        return ImGui::IsItemDeactivatedAfterEdit();
    };
    ImGui::TextUnformatted(NodeName(document.models[model].nodes, collider.node).c_str());
    // A shape's own follows the shape: it is edited there.
    const bool follows = collider.body != 0;
    if (follows)
        Note("physics.collider.follows_note");
    ImGui::BeginDisabled(follows);
    if (EnumCombo(Id("physics.collider.kind").c_str(), collider.kind, static_cast<u32>(wem::ClothColliderKind::Count),
                  &ColliderKey))
        commit();
    const f32 speed = std::max(collider.radius * 0.01f, 0.01f);
    ImGui::DragFloat(Id("physics.shape.radius").c_str(), &collider.radius, speed, 0.0f, 1.0e6f, "%.3f");
    if (settled())
        commit();
    if (collider.kind == wem::ClothColliderKind::Capsule) {
        ImGui::DragFloat(Id("physics.shape.length").c_str(), &collider.length, speed, 0.0f, 1.0e6f, "%.3f");
        if (settled())
            commit();
    }
    ImGui::EndDisabled();
    if (collider.kind == wem::ClothColliderKind::Plane)
        Note("physics.collider.plane_note");
}

void PhysicsPanel::BuildCloth(edit::EditSession& session, bool& editing) {
    wem::Document& document = session.Document();
    const u32 model = session.ModelIndex();
    const wem::Model& owner = document.models[model];
    wem::Cloth& cloth = cloth_;
    const auto commit = [&] { session.Commit(edit::SetCloth(document, model, cloth)); };
    const auto settled = [&] {
        editing |= ImGui::IsItemActive();
        return ImGui::IsItemDeactivatedAfterEdit();
    };
    // Each field's tooltip is Blizzard's sentence for it (D§8).
    const auto tip = [](const char* key) {
        if (ImGui::IsItemHovered())
            ui::Tooltip(T((std::string(key) + ".tip").c_str()));
    };
    const auto amount = [&](const char* key, f32& value, f32 high) {
        ImGui::DragFloat(Id(key).c_str(), &value, 0.01f, 0.0f, high, "%.3f");
        tip(key);
        if (settled())
            commit();
    };
    ImGui::TextUnformatted(cloth.recipe ? cloth.recipe->name.c_str()
                                        : SectionName(cloth.cage.mesh, cloth.cage.section).c_str());
    // How many particles hold on, of how many.
    const std::vector<u8> cage = edit::CageVertices(owner, cloth);
    const auto movable = cloth.cage.mesh < owner.meshes.size()
                             ? owner.meshes[cloth.cage.mesh].attributes.get<u8>(geom::names::kClothMovable,
                                                                                geom::Domain::Vertex)
                             : std::span<const u8>{};
    int particles = 0, pinned = 0;
    for (u32 v = 0; v < cage.size(); ++v) {
        particles += cage[v];
        pinned += cage[v] != 0 && (v >= movable.size() || movable[v] == 0) ? 1 : 0;
    }
    char counts[128];
    std::snprintf(counts, sizeof counts, T("physics.cloth.pins"), pinned, particles);
    ImGui::TextUnformatted(counts);

    // How it was made, and the commands that make it again (D§6.2).
    if (cloth.recipe) {
        wem::ClothRecipe& recipe = *cloth.recipe;
        ImGui::SeparatorText(T("physics.cloth.recipe"));
        if (BoneChecklist("physics.cloth.bones.edit", owner.nodes, recipe.bones, "physics.cloth.bones.none"))
            commit();
        ImGui::SliderFloat(Id("physics.cloth.threshold").c_str(), &recipe.threshold, 0.01f, 1.0f, "%.2f");
        tip("physics.cloth.threshold");
        if (settled())
            commit();
        if (EnumCombo(Id("physics.cloth.cage").c_str(), recipe.cage, static_cast<u32>(wem::ClothCageKind::Count),
                      &CageKindKey))
            commit();
        tip("physics.cloth.cage");
        int budget = static_cast<int>(recipe.particles);
        if (ImGui::SliderInt(Id("physics.cloth.particles").c_str(), &budget, 12, 256))
            recipe.particles = static_cast<u32>(budget);
        tip("physics.cloth.particles");
        if (settled())
            commit();
        f32 reach = recipe.reach * 100.0f;
        if (ImGui::SliderFloat(Id("physics.cloth.reach").c_str(), &reach, 0.5f, 50.0f, "%.1f%%"))
            recipe.reach = reach / 100.0f;
        tip("physics.cloth.reach");
        if (settled())
            commit();
        if (EnumCombo(Id("physics.cloth.bake_into").c_str(), recipe.bakeInto,
                      static_cast<u32>(wem::ClothBakeInto::Count), &BakeIntoKey))
            commit();
        tip("physics.cloth.bake_into");
        const f32 third = (ImGui::GetContentRegionAvail().x - ImGui::GetStyle().ItemSpacing.x * 2.0f) / 3.0f;
        if (ImGui::Button(Id("physics.cloth.remake").c_str(), ImVec2(third, 0.0f)))
            ribbon_.RemakeCloth();
        tip("physics.cloth.remake");
        ImGui::SameLine();
        if (ImGui::Button(Id("physics.cloth.faces").c_str(), ImVec2(third, 0.0f)))
            ribbon_.ClothFaces();
        tip("physics.cloth.faces");
        ImGui::SameLine();
        if (ImGui::Button(Id("physics.cloth.delete").c_str(), ImVec2(third, 0.0f)))
            ribbon_.DeleteCloth();
        tip("physics.cloth.delete");
    } else {
        Note("physics.cloth.imported_note");
    }

    ImGui::SeparatorText(T("physics.cloth.tuning"));
    // The preset its values are, or Custom: worked out, never stored (R§11.2).
    const std::span<const wem::ClothPreset> presets = wem::Sc2ClothPresets();
    const std::optional<u32> preset = wem::MatchClothPreset(cloth);
    const std::string presetName =
        preset ? T(("physics.cloth.preset." + std::string(presets[*preset].name)).c_str()) : T("physics.cloth.preset.custom");
    if (ImGui::BeginCombo(Id("physics.cloth.preset").c_str(), presetName.c_str())) {
        for (u32 i = 0; i < presets.size(); ++i) {
            const std::string key = "physics.cloth.preset." + std::string(presets[i].name);
            if (ImGui::Selectable(T(key.c_str()), preset == i)) {
                wem::ApplyClothPreset(cloth, presets[i]);
                commit();
            }
            if (ImGui::IsItemHovered())
                ui::Tooltip(T((key + ".tip").c_str()));
        }
        ImGui::EndCombo();
    }
    if (ImGui::Checkbox(Id("physics.cloth.active").c_str(), &cloth.active))
        commit();
    tip("physics.cloth.active");
    amount("physics.cloth.density", cloth.density, 1000.0f);
    amount("physics.cloth.damping", cloth.damping, 100.0f);
    amount("physics.cloth.friction", cloth.friction, 10.0f);
    amount("physics.cloth.stretch", cloth.stretchStiffness, 1.0f);
    amount("physics.cloth.bend", cloth.bendStiffness, 1.0f);
    ImGui::DragFloat(Id("physics.body.gravity_scale").c_str(), &cloth.gravityScale, 0.01f, -10.0f, 10.0f, "%.2f");
    tip("physics.cloth.gravity");
    if (settled())
        commit();
    ImGui::DragFloat3(Id("physics.cloth.wind").c_str(), &cloth.wind.x, 0.1f);
    tip("physics.cloth.wind");
    if (settled())
        commit();
    if (cloth.sc2 && ImGui::CollapsingHeader(Id("physics.cloth.sc2").c_str())) {
        wem::Sc2ClothParams& sc2 = *cloth.sc2;
        amount("physics.cloth.tracking", sc2.tracking, 1.0f);
        amount("physics.cloth.horizontal", sc2.horizontalStiffness, 1.0f);
        amount("physics.cloth.shear", sc2.shearStiffness, 1.0f);
        amount("physics.cloth.explosion", sc2.explosionScale, 10.0f);
        amount("physics.cloth.wind_scale", sc2.windScale, 10.0f);
        amount("physics.cloth.drag", sc2.dragFactor, 10.0f);
        amount("physics.cloth.lift", sc2.liftFactor, 10.0f);
        amount("physics.cloth.sphere", sc2.sphereStiffness, 1.0f);
    }
    if (!owner.physics.colliders.empty()) {
        ImGui::SeparatorText(T("physics.cloth.colliders"));
        for (const wem::ClothCollider& collider : owner.physics.colliders) {
            bool uses = Contains(cloth.colliders, collider.id);
            ImGui::PushID(static_cast<int>(collider.id));
            if (ImGui::Checkbox(NodeName(owner.nodes, collider.node).c_str(), &uses)) {
                if (uses)
                    cloth.colliders.push_back(collider.id);
                else
                    std::erase(cloth.colliders, collider.id);
                commit();
            }
            ImGui::PopID();
        }
    }
    Note("physics.cloth.preview_note");
}

void PhysicsPanel::BuildRig(edit::EditSession& session, bool& editing) {
    wem::Document& document = session.Document();
    const u32 model = session.ModelIndex();
    wem::PhysicsRig& rig = rig_;
    const auto commit = [&] { session.Commit(edit::SetRig(document, model, rig)); };
    ImGui::InputText(Id("physics.rig.name").c_str(), &rig.name);
    editing |= ImGui::IsItemActive();
    if (ImGui::IsItemDeactivatedAfterEdit() && !rig.name.empty())
        commit();
    if (EnumCombo(Id("physics.rig.start").c_str(), rig.start, static_cast<u32>(wem::RigStart::Count), &StartKey))
        commit();
    Note(rig.start == wem::RigStart::OnDeath ? "physics.start.on_death.tip"
         : rig.start == wem::RigStart::Always ? "physics.start.always.tip"
         : rig.start == wem::RigStart::Never  ? "physics.start.never.tip"
                                              : "physics.start.animated.tip");
    char count[96];
    std::snprintf(count, sizeof count, T("physics.rig.bodies"), static_cast<int>(rig.bodies.size()));
    ImGui::TextUnformatted(count);
    if (ImGui::Button(Id("physics.rig.pick_bodies").c_str()) && !rig.bodies.empty()) {
        session.PhysicsPicks().Clear();
        for (const u32 body : rig.bodies)
            session.PhysicsPicks().Add({Kind::Body, body});
    }
    // The whole-ragdoll tools (§13.7, §13.8).
    if (ImGui::Button(Id("physics.wheel.balance").c_str()))
        ribbon_.Balance();
    if (ImGui::IsItemHovered())
        ui::Tooltip(T("physics.wheel.balance.tip"));
    ImGui::SameLine();
    if (ImGui::Button(Id("physics.wheel.clear_overlaps").c_str()))
        ribbon_.ClearOverlaps();
    if (ImGui::IsItemHovered())
        ui::Tooltip(T("physics.wheel.clear_overlaps.tip"));
    // Its recipe is the Ragdoll tab's form (§11.4).
    if (ImGui::Button(Id("physics.inspector.open_ragdoll").c_str())) {
        session.PhysicsView().ragdoll = rig.id;
        ShowTab(Tab::Ragdoll);
    }
}

void PhysicsPanel::BuildProblems(edit::EditSession& session) {
    const std::vector<edit::PhysicsProblem>& problems = PhysicsProblemsOf(session, ctx_.app.Edit().SimulateRecording());
    char title[96];
    std::snprintf(title, sizeof title, T("physics.problems.title"), static_cast<int>(problems.size()));
    if (!ImGui::CollapsingHeader((std::string(title) + "##problems").c_str(), ImGuiTreeNodeFlags_DefaultOpen))
        return;
    if (problems.empty()) {
        Note("physics.problems.none");
        return;
    }
    // Copied: a Fix commits, and the rows are found again for the next frame.
    const std::vector<edit::PhysicsProblem> rows = problems;
    const auto colourOf = [](wem::Severity severity) {
        return severity == wem::Severity::Error     ? IM_COL32(235, 90, 80, 255)
               : severity == wem::Severity::Warning ? IM_COL32(230, 180, 80, 255)
                                                    : ImGui::GetColorU32(ImGuiCol_TextDisabled);
    };
    const auto fixButton = [&](const char* label, const edit::PhysicsProblem& fixing) {
        ImGui::SameLine();
        // A clip's Bake runs on the worker, as the Clip tab's does.
        const bool bakes = fixing.fix == edit::ProblemFix::Bake || fixing.fix == edit::ProblemFix::Rebake;
        ImGui::BeginDisabled(bakes && ctx_.app.Edit().Baking());
        if (ImGui::SmallButton(label)) {
            if (bakes)
                ctx_.app.Edit().StartBake({fixing.clip});
            else if (edit::ClipFix(fixing.fix))
                session.Commit(edit::FixClipProblem(session.Document(), session.ModelIndex(), fixing));
            else if (edit::StageFix(fixing.fix))
                session.Commit(edit::FixStageProblem(session.Document(), session.ModelIndex(), fixing,
                                                     T("edit.constraints.kind.link")));
            else
                session.Commit(edit::FixProblem(session.Document(), session.ModelIndex(), fixing));
        }
        ImGui::EndDisabled();
        if (ImGui::IsItemHovered())
            ui::Tooltip(T(FixKey(fixing.fix)));
    };
    const auto rowOf = [&](const edit::PhysicsProblem& row) {
        std::string sentence = row.subject;
        if (!row.key.empty()) {
            char text[320];
            std::snprintf(text, sizeof text, T(row.key.c_str()), row.subject.c_str());
            sentence = text;
        }
        if (row.profile != wem::ProfileId::Count)
            sentence = std::string(wem::ToString(row.profile)) + ": " + sentence;
        ImGui::PushStyleColor(ImGuiCol_Text, ui::ChromeInk(colourOf(row.severity)));
        ImGui::TextWrapped("%s", sentence.c_str());
        ImGui::PopStyleColor();
        ImGui::BeginDisabled(row.picks.empty());
        if (ImGui::SmallButton(Id("physics.problems.select").c_str()))
            session.PhysicsPicks().SetAll(row.picks);
        ImGui::SameLine();
        if (ImGui::SmallButton(Id("physics.problems.show").c_str())) {
            session.PhysicsPicks().SetAll(row.picks);
            list_.Open();
        }
        ImGui::EndDisabled();
        if (row.fix != edit::ProblemFix::None)
            fixButton(Id("physics.problems.fix").c_str(), row);
    };
    // A kind with several rows is one header, its rows folded under it: a
    // ragdoll made from the rig is unbalanced at every joint at once.
    std::vector<edit::ProblemKind> kinds;
    for (const edit::PhysicsProblem& row : rows)
        if (std::find(kinds.begin(), kinds.end(), row.kind) == kinds.end())
            kinds.push_back(row.kind);
    i32 id = 0;
    for (const edit::ProblemKind kind : kinds) {
        std::vector<edit::PhysicsProblem> group;
        for (const edit::PhysicsProblem& row : rows)
            if (row.kind == kind)
                group.push_back(row);
        const char* title = edit::ProblemKindKey(kind);
        if (group.size() == 1 || title == nullptr) {
            for (const edit::PhysicsProblem& row : group) {
                ImGui::PushID(id++);
                rowOf(row);
                ImGui::PopID();
            }
            continue;
        }
        ImGui::PushID(id++);
        ImGui::PushStyleColor(ImGuiCol_Text, ui::ChromeInk(colourOf(group.front().severity)));
        const bool open = ImGui::TreeNodeEx("##kind", ImGuiTreeNodeFlags_SpanAvailWidth, "%s (%d)", T(title),
                                            static_cast<int>(group.size()));
        ImGui::PopStyleColor();
        const edit::PhysicsProblem merged = edit::MergedProblem(group);
        ImGui::Indent();
        if (ImGui::SmallButton(Id("physics.problems.select").c_str()))
            session.PhysicsPicks().SetAll(merged.picks);
        if (edit::FixesTogether(merged.fix))
            fixButton(Id("physics.problems.fix_all").c_str(), merged);
        ImGui::Unindent();
        if (open) {
            for (usize i = 0; i < group.size(); ++i) {
                ImGui::PushID(static_cast<i32>(i));
                rowOf(group[i]);
                ImGui::PopID();
            }
            ImGui::TreePop();
        }
        ImGui::PopID();
    }
}

} // namespace whiteout::flakes

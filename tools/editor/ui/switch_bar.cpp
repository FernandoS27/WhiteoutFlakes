#include "ui/switch_bar.h"

#include "app/viewer_app.h"
#include "documents/document_manager.h"
#include "documents/workshop_state.h"
#include "edit/edit_document.h"
#include "edit/edit_session.h"
#include "edit/element_selection.h"
#include "edit/node_edits.h"
#include "edit/normals_state.h"
#include "edit/physics_edits.h"
#include "edit/physics_select.h"
#include "edit/skin_state.h"
#include "edit/transform_options.h"
#include "edit/uv_state.h"
#include "imgui_palette.h"
#include "localization.h"
#include "ui/form_kit.h"
#include "ui/theme_ink.h"
#include "ui/ui_context.h"
#include "ui/ui_layout.h"
#include "ui/workspaces/normals/normals_overlay.h"

#include <imgui.h>

#include <algorithm>
#include <array>
#include <cfloat>
#include <cmath>
#include <iterator>
#include <string>
#include <utility>

namespace whiteout::flakes {

namespace {

using H = hotkeys::Hotkey;
using I = ui::Icon;

constexpr const char* kPopup = "##switchbar";

/// The plate under the row and the squares on it: dark under either
/// interface, as the wheel's band is, so its inks are a well's.
constexpr ImU32 kPlate = IM_COL32(22, 26, 33, 232);
constexpr ImU32 kSquare = IM_COL32(34, 39, 48, 255);
constexpr ImU32 kRim = IM_COL32(255, 255, 255, 30);
/// How long the bar takes to open, and the light to cross one square.
constexpr f32 kOpen = 0.12f;
constexpr f32 kSlide = 0.06f;

using form_kit::T;

/// The gizmo's three, wherever the gizmo is the workspace's.
constexpr std::array<std::pair<ui::Icon, const char*>, 3> kTransformLooks = {{
    {I::Move, "edit.move"},
    {I::Rotate, "edit.rotate"},
    {I::Scale, "edit.scale"},
}};
constexpr H kTransformKeys[] = {H::Move, H::Rotate, H::Scale};
constexpr edit::TransformTool kTransformTools[] = {edit::TransformTool::Move, edit::TransformTool::Rotate,
                                                   edit::TransformTool::Scale};

/// Its four spaces, in the ribbon's Space box's order.
struct SpaceLook {
    ui::Icon icon;
    const char* name;
    edit::TransformSpace space;
};
constexpr SpaceLook kSpaces[] = {
    {I::SpaceLocal, "edit.space.local", edit::TransformSpace::Local},
    {I::SpaceParent, "edit.space.parent", edit::TransformSpace::Parent},
    {I::SpaceWorld, "edit.space.world", edit::TransformSpace::World},
    {I::SpaceView, "edit.space.view", edit::TransformSpace::View},
};

ImU32 Faded(ImU32 col, f32 by) {
    const f32 a = static_cast<f32>((col >> IM_COL32_A_SHIFT) & 0xFFu) * std::clamp(by, 0.0f, 1.0f);
    return (col & ~IM_COL32_A_MASK) | (static_cast<ImU32>(a) << IM_COL32_A_SHIFT);
}

} // namespace

std::vector<SwitchBar::Square> SwitchBar::SquaresOf(Bar bar, edit::EditSession& session, i32* current) const {
    ViewerApp& app = ctx_.app;
    const DocumentState& doc = app.Documents().ActiveState();
    std::vector<Square> out;
    *current = -1;
    const auto transform = [&](edit::TransformTool tool, bool scales) {
        for (usize i = 0; i < std::size(kTransformKeys); ++i) {
            if (kTransformTools[i] == edit::TransformTool::Scale && !scales)
                continue;
            if (kTransformTools[i] == tool)
                *current = static_cast<i32>(out.size());
            out.push_back({kTransformLooks[i].first, kTransformLooks[i].second, kTransformKeys[i]});
        }
    };
    // Each square, and whether it is the one in use.
    const auto add = [&](I icon, const char* name, H runs, bool inUse) {
        if (inUse)
            *current = static_cast<i32>(out.size());
        out.push_back({icon, name, runs});
    };
    const bool tools = bar == Bar::Tools;
    switch (doc.workspace) {
    case Workspace::Nodes:
    case Workspace::Animations: {
        // Scale where the ribbon offers it: Animations, and Nodes under
        // StarCraft with Reposing down. With no levels, Back sets the space,
        // except under Scale, which keeps to the node's own axes.
        const edit::TransformOptions& gizmo = session.Gizmo();
        if (tools) {
            const bool nodes = doc.workspace == Workspace::Nodes;
            const bool scales = !nodes || (!app.Edit().ReposeOpen() && session.Nodes() &&
                                           edit::ScalesRests(session.Profile(), *session.Nodes()));
            transform(gizmo.tool, scales);
        } else if (gizmo.tool != edit::TransformTool::Scale) {
            for (const SpaceLook& look : kSpaces) {
                if (look.space == gizmo.space)
                    *current = static_cast<i32>(out.size());
                out.push_back({look.icon, look.name, H::Count, look.space});
            }
        }
        break;
    }
    case Workspace::Mesh:
        // Not while Preview level draws meshes that are not the document's
        // (§8.3), where the level keys stand down.
        if (tools) {
            transform(session.Gizmo().tool, true);
        } else if (!app.Edit().LodPreviewing()) {
            const edit::MeshLevel level = session.Level();
            add(I::MeshLevel, "edit.mesh.level.mesh", H::LevelNone, level == edit::MeshLevel::Mesh);
            add(I::Vertex, "edit.mesh.level.vertex", H::Level1, level == edit::MeshLevel::Vertex);
            add(I::Edge, "edit.mesh.level.edge", H::Level2, level == edit::MeshLevel::Edge);
            add(I::Border, "edit.mesh.level.border", H::Level3, level == edit::MeshLevel::Border);
            add(I::Polygon, "edit.mesh.level.polygon", H::Level4, level == edit::MeshLevel::Polygon);
        }
        break;
    case Workspace::Physics:
        // Rig and Cloth have the gizmo; every mode has the pick filter
        // (EDIT_MODE_PHYSICS_MODES_REDESIGN.md §4).
        if (tools) {
            const edit::PhysicsMode mode = session.PhysicsView().mode;
            if (mode == edit::PhysicsMode::Rig || mode == edit::PhysicsMode::Cloth)
                transform(session.Gizmo().tool, true);
        } else if (session.PhysicsView().mode == edit::PhysicsMode::Cloth) {
            // Cloth's 1-4 open its steps, the last three once a cloth exists
            // (EDIT_MODE_PHYSICS_MODES_REDESIGN.md §6.3).
            const std::optional<edit::ClothStep> step = session.PhysicsView().clothStep;
            add(I::PickFace, "physics.cloth.step.faces", H::Level1, step == edit::ClothStep::Faces);
            if (!session.Document().models[session.ModelIndex()].physics.cloths.empty()) {
                add(I::Pin, "physics.cloth.step.hang", H::Level2, step == edit::ClothStep::Hang);
                add(I::Envelope, "physics.cloth.step.collide", H::Level3, step == edit::ClothStep::Collide);
                add(I::Cloth, "physics.cloth.step.feel", H::Level4, step == edit::ClothStep::Feel);
            }
        } else {
            const u8 filter = session.PhysicsView().filter;
            add(I::PickBones, "physics.pick.bones", H::Level1, filter == edit::kPickBones);
            add(I::PickBodies, "physics.pick.bodies", H::Level2, filter == edit::kPickBodies);
            add(I::PickJoints, "physics.pick.joints", H::Level3, filter == edit::kPickJoints);
            add(I::SelectAll, "physics.pick.everything", H::Level4, filter == edit::kPickEverything);
        }
        break;
    case Workspace::Uv: {
        const edit::UvViewOptions& view = session.UvView();
        if (tools) {
            add(I::Pointer, "uv.window.tool.select", H::UvSelectTool, view.tool == edit::UvTool::Select);
            add(I::Unlink, "uv.tool.cut_brush", H::UvCutTool, view.tool == edit::UvTool::CutBrush);
        } else {
            const bool picking = !view.meshLevel && !view.autoLevel;
            add(I::MeshLevel, "uv.level.mesh", H::LevelMesh, view.meshLevel);
            add(I::Auto, "uv.level.auto", H::LevelNone, !view.meshLevel && view.autoLevel);
            add(I::Vertex, "uv.level.vertex", H::Level1, picking && view.level == edit::UvLevel::Vertex);
            add(I::Edge, "uv.level.edge", H::Level2, picking && view.level == edit::UvLevel::Edge);
            add(I::Polygon, "uv.level.face", H::Level3, picking && view.level == edit::UvLevel::Face);
            add(I::PickIsland, "uv.level.island", H::Level4, picking && view.level == edit::UvLevel::Island);
        }
        break;
    }
    case Workspace::Skin:
        if (tools) {
            const edit::SkinTool tool = session.SkinTools().tool;
            add(I::Pointer, "skin.tool.select", H::SkinSelectTool, tool == edit::SkinTool::Select);
            add(I::Paint, "skin.tool.paint", H::SkinPaintTool, tool == edit::SkinTool::Paint);
            add(I::Envelope, "skin.tool.envelopes", H::SkinEnvelopesTool, tool == edit::SkinTool::Envelopes);
            add(I::Pose, "skin.tool.pose", H::SkinPoseTool, tool == edit::SkinTool::Pose);
        } else {
            const u8 mode = session.SkinView().mode;
            add(I::Vertex, "skin.pick.point", H::Level1, mode == 0);
            add(I::Polygon, "skin.pick.face", H::Level2, mode == 1);
            add(I::PickIsland, "skin.pick.island", H::Level3, mode == 2);
            add(I::MeshLevel, "skin.pick.mesh", H::Level4, mode == 3);
        }
        break;
    case Workspace::Normals: {
        if (!normals_.Active())
            break;
        const edit::NormalsViewOptions& view = normals_.Options(session);
        if (tools) {
            add(I::Pointer, "edit.normals.tool.select", H::NormalsSelectTool, view.tool == edit::NormalsTool::Select);
            add(I::Move, "edit.normals.aim", H::NormalsAim, view.tool == edit::NormalsTool::Aim);
            add(I::Rotate, "edit.normals.rotate", H::NormalsRotate, view.tool == edit::NormalsTool::Rotate);
        } else {
            // Auto is lit with the kind it took, as the ribbon's is.
            const edit::MeshLevel level = session.Level();
            const bool automatic =
                view.autoLevel && level != edit::MeshLevel::Mesh && level != edit::MeshLevel::Vertex;
            add(I::MeshLevel, "edit.mesh.level.mesh", H::LevelMesh, level == edit::MeshLevel::Mesh);
            add(I::Auto, "edit.normals.level.auto", H::NormalsLevelAuto, automatic);
            add(I::Vertex, "edit.mesh.level.vertex", H::Level1, level == edit::MeshLevel::Vertex);
            add(I::Edge, "edit.mesh.level.edge", H::Level2, !automatic && level == edit::MeshLevel::Edge);
            add(I::Polygon, "edit.mesh.level.polygon", H::Level3, !automatic && level == edit::MeshLevel::Polygon);
        }
        break;
    }
    case Workspace::Workshop:
        // The Scene Merger places a group with the gizmo; the Fracture's view
        // picks meshes or pieces, as Mesh's levels are keyed.
        if (doc.workshop->tool == WorkshopState::Tool::SceneMerge && tools) {
            transform(app.Edit().Workshop().mergeTool, true);
        } else if (doc.workshop->tool == WorkshopState::Tool::Fracture && !tools) {
            const bool meshes = app.Edit().Workshop().fracture.picking;
            add(I::MeshLevel, "fracture.pick.meshes", H::FracturePickMeshes, meshes);
            add(I::Fracture, "fracture.pick.pieces", H::FracturePickPieces, !meshes);
        }
        break;
    default:
        break;
    }
    return out;
}

void SwitchBar::Step(i32 by, i32 count) {
    if (count <= 0)
        return;
    const i32 to = ((lit_ + by) % count + count) % count;
    // Round an end, the light jumps rather than sweeping back across the row.
    if (std::abs(to - lit_) != std::abs(by))
        shown_ = static_cast<f32>(to);
    lit_ = to;
    moved_ = true;
}

void SwitchBar::Build() {
    ViewerApp& app = ctx_.app;
    const DocumentState& doc = app.Documents().ActiveState();
    edit::EditSession* session = app.Edit().Session();
    // A popup no one draws stays open and holds the mouse: shut the one left
    // up by a Close, or by the harness that held it.
    if (bar_ == Bar::None && ImGui::IsPopupOpen(kPopup)) {
        ImGui::SetNextWindowSize(ImVec2(1.0f, 1.0f));
        if (ImGui::BeginPopup(kPopup, ImGuiWindowFlags_NoDecoration | ImGuiWindowFlags_NoBackground)) {
            ImGui::CloseCurrentPopup();
            ImGui::EndPopup();
        }
    }
    if (doc.mode != ViewerMode::Edit || !session) {
        Close();
        shotHold_ = false;
        return;
    }
    // Another document's buffer: a bar opened on one model never runs on the next.
    if (session != session_)
        Close();

    const ImGuiIO& io = ImGui::GetIO();
    const bool harness = shotHold_;
    Bar asked = hotkeys::Pressed(H::SwitchTool)    ? Bar::Tools
                : hotkeys::Pressed(H::SwitchLevel) ? Bar::Levels
                                                   : Bar::None;
    if (harness)
        asked = bar_ == Bar::None ? (shotLevels_ ? Bar::Levels : Bar::Tools) : Bar::None;
    if (asked != Bar::None && asked == bar_) {
        // Pressed again: one along, and letting go takes it.
        i32 current = -1;
        Step(1, static_cast<i32>(SquaresOf(bar_, *session, &current).size()));
        held_ = true;
    } else if (asked != Bar::None) {
        // Not over a question, a menu or a wheel, nor into a drag in flight,
        // which the shortcuts would not run under either.
        const bool free = bar_ != Bar::None ||
                          (!ImGui::IsPopupOpen(nullptr, ImGuiPopupFlags_AnyPopupId | ImGuiPopupFlags_AnyPopupLevel) &&
                           !io.WantTextInput && !ImGui::IsAnyMouseDown());
        i32 current = -1;
        if ((free || harness) && !SquaresOf(asked, *session, &current).empty()) {
            bar_ = asked;
            session_ = session;
            lit_ = std::max(current, 0);
            shown_ = static_cast<f32>(lit_);
            opened_ = 0.0f;
            wheel_ = 0.0f;
            held_ = !harness;
            moved_ = false;
            ImGui::OpenPopup(kPopup, harness ? ImGuiPopupFlags_NoReopen : 0);
        }
    }
    if (bar_ == Bar::None)
        return;

    i32 current = -1;
    const std::vector<Square> squares = SquaresOf(bar_, *session, &current);
    const i32 count = static_cast<i32>(squares.size());
    // The row, its name under it and a line of help, centred on the view.
    const f32 font = ImGui::GetFontSize();
    const f32 side = std::round(font * 3.4f);
    const f32 gap = std::round(side * 0.18f);
    const f32 pad = std::round(font * 0.9f);
    const f32 nameSize = font * 1.25f;
    const std::string hint = hotkeys::Expand(T(held_ ? "switch.hint.held" : "switch.hint.click"));
    // As wide as the widest name, so the bar keeps its size as the light moves.
    ImFont* face = ImGui::GetFont();
    const auto spreadOf = [&](const Square& square, ImVec2* nameExtent, std::string* keys) {
        *nameExtent = face->CalcTextSizeA(nameSize, FLT_MAX, 0.0f, T(square.name));
        *keys = hotkeys::Label(square.runs);
        return nameExtent->x + (keys->empty() ? 0.0f : font * 0.6f + ImGui::CalcTextSize(keys->c_str()).x);
    };
    f32 widest = ImGui::CalcTextSize(hint.c_str()).x;
    for (const Square& square : squares) {
        ImVec2 extent;
        std::string keys;
        widest = std::max(widest, spreadOf(square, &extent, &keys));
    }
    const f32 row = static_cast<f32>(count) * side + static_cast<f32>(std::max(count - 1, 0)) * gap;
    const f32 width = std::max(row, widest) + pad * 2.0f;
    const f32 height = pad + side + font * 0.7f + nameSize + font * 0.35f + font + pad;
    const ui::Rect view = ui::ViewportRect(app);
    const ImVec2 middle((view.min.x + view.max.x) * 0.5f, (view.min.y + view.max.y) * 0.5f);
    ImGui::SetNextWindowPos(ImVec2(std::round(middle.x - width * 0.5f), std::round(middle.y - pad - side * 0.5f)));
    ImGui::SetNextWindowSize(ImVec2(width, height));
    ImGui::SetNextWindowBgAlpha(0.0f);
    constexpr ImGuiWindowFlags kFlags = ImGuiWindowFlags_NoDecoration | ImGuiWindowFlags_NoMove |
                                        ImGuiWindowFlags_NoSavedSettings | ImGuiWindowFlags_NoNav;
    ImGui::PushStyleVar(ImGuiStyleVar_WindowPadding, ImVec2(0, 0));
    ImGui::PushStyleVar(ImGuiStyleVar_PopupBorderSize, 0.0f);
    const bool up = ImGui::BeginPopup(kPopup, kFlags);
    ImGui::PopStyleVar(2);
    // Closed by ImGui -- a click away from it -- or with nothing to switch any
    // more: the workspace changed under it.
    if (!up || count == 0) {
        if (up) {
            ImGui::CloseCurrentPopup();
            ImGui::EndPopup();
        }
        Close();
        return;
    }
    lit_ = std::clamp(lit_, 0, count - 1);

    const ImVec2 origin = ImGui::GetWindowPos();
    const ImVec2 rowAt(origin.x + std::round((width - row) * 0.5f), origin.y + pad);
    const auto squareAt = [&](i32 i) {
        return ImVec2(rowAt.x + static_cast<f32>(i) * (side + gap), rowAt.y);
    };
    // Where the pointer is, by the squares as they stand: a lit square swells,
    // and what the pointer is over never depends on that.
    i32 under = -1;
    if (ImGui::IsWindowHovered())
        for (i32 i = 0; i < count; ++i) {
            const ImVec2 at = squareAt(i);
            if (io.MousePos.x >= at.x && io.MousePos.x < at.x + side && io.MousePos.y >= at.y &&
                io.MousePos.y < at.y + side)
                under = i;
        }

    // What moves the light: the pointer over a square once it moves, and the
    // wheel a notch a square, rolled back to the right.
    if (under >= 0 && under != lit_ && (io.MouseDelta.x != 0.0f || io.MouseDelta.y != 0.0f)) {
        lit_ = under;
        moved_ = true;
    }
    wheel_ -= io.MouseWheel;
    for (; wheel_ >= 1.0f; wheel_ -= 1.0f)
        Step(1, count);
    for (; wheel_ <= -1.0f; wheel_ += 1.0f)
        Step(-1, count);

    // What takes a square: letting go of what opened the bar once the light
    // has moved, or a click on one. A right click or Esc puts it down.
    i32 taken = -1;
    bool dismissed = false;
    if (held_ && !harness) {
        held_ = hotkeys::Down(bar_ == Bar::Tools ? H::SwitchTool : H::SwitchLevel);
        if (!held_ && moved_)
            taken = lit_;
    }
    if (!harness) {
        if (under >= 0 && ImGui::IsMouseReleased(ImGuiMouseButton_Left)) {
            const ImVec2 at = squareAt(under);
            const ImVec2 press = io.MouseClickedPos[ImGuiMouseButton_Left];
            if (press.x >= at.x && press.x < at.x + side && press.y >= at.y && press.y < at.y + side)
                taken = under;
        }
        dismissed = ImGui::IsMouseClicked(ImGuiMouseButton_Right) || ImGui::IsKeyPressed(ImGuiKey_Escape);
    }

    // ---- Drawn ----
    const f32 dt = io.DeltaTime;
    opened_ = ui::Motion() ? std::min(1.0f, opened_ + dt / kOpen) : 1.0f;
    const f32 eased = 1.0f - (1.0f - opened_) * (1.0f - opened_) * (1.0f - opened_);
    const f32 show = std::min(1.0f, opened_ * 1.6f);
    // A square in `kSlide`, and a longer way as quickly.
    const f32 left = static_cast<f32>(lit_) - shown_;
    const f32 slide = dt / kSlide * std::max(1.0f, std::abs(left));
    shown_ = !ui::Motion() || std::abs(left) <= slide ? static_cast<f32>(lit_) : shown_ + (left > 0.0f ? slide : -slide);

    const ImU32 accent = ui::Colors().accent.a > 0.0f ? ui::Ink(ui::Colors().accent)
                                                       : ImGui::GetColorU32(ImGuiCol_ButtonActive);
    const ImU32 plain = ui::WellInk();
    const ImU32 quiet = ui::WellInkQuiet();
    const ImU32 litFill = ui::Toward(kSquare, accent | IM_COL32_A_MASK, 0.46f);
    const ImU32 ice = ui::Toward(accent | IM_COL32_A_MASK, IM_COL32_WHITE, 0.55f);
    ImDrawList* dl = ImGui::GetWindowDrawList();
    const f32 drop = (1.0f - eased) * font * 0.3f;
    dl->AddRectFilled(ImVec2(origin.x, origin.y + drop), ImVec2(origin.x + width, origin.y + height + drop),
                      Faded(kPlate, show), font * 0.7f);
    dl->AddRect(ImVec2(origin.x, origin.y + drop), ImVec2(origin.x + width, origin.y + height + drop),
                Faded(kRim, show), font * 0.7f);
    for (i32 i = 0; i < count; ++i) {
        const f32 glow = std::max(0.0f, 1.0f - std::abs(static_cast<f32>(i) - shown_));
        const f32 grow = side * 0.06f * glow;
        const ImVec2 at = squareAt(i);
        const ImVec2 lo(at.x - grow, at.y - grow + drop);
        const ImVec2 hi(at.x + side + grow, at.y + side + grow + drop);
        dl->AddRectFilled(lo, hi, Faded(ui::Toward(kSquare, litFill, glow), show), font * 0.35f);
        dl->AddRect(lo, hi, Faded(kRim, show), font * 0.35f);
        const ImU32 ink = Faded(ui::Toward(plain, IM_COL32_WHITE, glow), show);
        ui::DrawIcon(dl, squares[static_cast<usize>(i)].icon,
                     ImVec2(at.x + side * 0.5f, at.y + side * 0.5f + drop), side * (0.78f + 0.06f * glow), ink);
        // The one in use, marked under its square whichever is lit.
        if (i == current)
            dl->AddRectFilled(ImVec2(at.x + side * 0.3f, hi.y + 3.0f), ImVec2(at.x + side * 0.7f, hi.y + 6.0f),
                              Faded(ice, show), 1.5f);
    }
    // The light, sliding between squares.
    {
        const f32 grow = side * 0.06f;
        const f32 x = rowAt.x + shown_ * (side + gap);
        dl->AddRect(ImVec2(x - grow, rowAt.y - grow + drop), ImVec2(x + side + grow, rowAt.y + side + grow + drop),
                    Faded(accent | IM_COL32_A_MASK, show), font * 0.35f, 0, 2.0f);
    }
    // What is lit, by name, and its keys; then how to take it.
    const Square& lit = squares[static_cast<usize>(lit_)];
    const char* name = T(lit.name);
    ImVec2 nameExtent;
    std::string keys;
    const f32 spread = spreadOf(lit, &nameExtent, &keys);
    const f32 nameY = rowAt.y + side + font * 0.7f + drop;
    const f32 nameX = std::round(origin.x + (width - spread) * 0.5f);
    dl->AddText(face, nameSize, ImVec2(nameX, nameY), Faded(plain, show), name);
    if (!keys.empty())
        dl->AddText(ImVec2(nameX + nameExtent.x + font * 0.6f, nameY + (nameSize - font) * 0.6f), Faded(quiet, show),
                    keys.c_str());
    const ImVec2 hintExtent = ImGui::CalcTextSize(hint.c_str());
    dl->AddText(ImVec2(std::round(origin.x + (width - hintExtent.x) * 0.5f), nameY + nameSize + font * 0.35f),
                Faded(quiet, show), hint.c_str());

    if (taken >= 0 || dismissed) {
        // The one in use again is nothing to run: its key would put it down
        // where a second press means that (a level back to Mesh, Pose out).
        if (taken >= 0 && taken != current) {
            const Square& square = squares[static_cast<usize>(taken)];
            if (square.space)
                session->Gizmo().space = *square.space;
            else
                hotkeys::Trigger(square.runs);
        }
        ImGui::CloseCurrentPopup();
        Close();
    }
    ImGui::EndPopup();
}

} // namespace whiteout::flakes

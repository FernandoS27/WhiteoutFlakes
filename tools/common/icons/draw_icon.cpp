// DrawIcon: a row an Icon, its name for the `icons` capture and what draws it.

#include "glyphs.h"
#include "imgui_ribbon.h"

namespace whiteout::flakes::ui {

using namespace glyphs;

namespace {

/// What draws an icon. Every glyph a family draws takes the icon it is asked for,
/// so one family can serve many rows; a glyph that draws one icon is wrapped.
using IconDraw = void (*)(ImDrawList* dl, Icon icon, ImVec2 centre, f32 size, ImU32 col);

template <void (*Draw)(ImDrawList*, ImVec2, f32, ImU32)>
void One(ImDrawList* dl, Icon, ImVec2 centre, f32 size, ImU32 col) {
    Draw(dl, centre, size, col);
}

void DrawNothing(ImDrawList*, Icon, ImVec2, f32, ImU32) {}

void DrawUndo(ImDrawList* dl, Icon, ImVec2 centre, f32 size, ImU32 col) {
    DrawUndoArrow(dl, centre, size, col, false);
}

void DrawRedo(ImDrawList* dl, Icon, ImVec2 centre, f32 size, ImU32 col) {
    DrawUndoArrow(dl, centre, size, col, true);
}

void DrawLink(ImDrawList* dl, Icon icon, ImVec2 centre, f32 size, ImU32 col) {
    DrawChain(dl, centre, size, col, icon == Icon::Unlink);
}

void DrawHidden(ImDrawList* dl, Icon, ImVec2 centre, f32 size, ImU32 col) {
    DrawEye(dl, centre, size, col, /*shut=*/true);
}

void DrawSeeThrough(ImDrawList* dl, Icon, ImVec2 centre, f32 size, ImU32 col) {
    // The back square whole, edges and all, and the front one a faint pane
    // over it: the back's corner reads through the glass.
    const f32 th = Stroke(size);
    const f32 r = size * kUnit;
    const ImVec2 back(centre.x - r * 0.3f, centre.y - r * 0.3f);
    const ImVec2 front(centre.x + r * 0.3f, centre.y + r * 0.3f);
    dl->AddRect(ImVec2(back.x - r * 0.62f, back.y - r * 0.62f), ImVec2(back.x + r * 0.62f, back.y + r * 0.62f),
                col, 0.0f, ImDrawFlags_None, th);
    const ImVec2 lo(front.x - r * 0.62f, front.y - r * 0.62f);
    const ImVec2 hi(front.x + r * 0.62f, front.y + r * 0.62f);
    dl->AddRectFilled(lo, hi, Fade(col, 0.28f));
    dl->AddRect(lo, hi, Fade(col, 0.75f), 0.0f, ImDrawFlags_None, th);
}

void DrawPopOut(ImDrawList* dl, Icon, ImVec2 centre, f32 size, ImU32 col) {
    // A floating panel's title-bar Float at a glyph's weight: a frame whose
    // top-right corner is left open, and an arrow leaving through it.
    const f32 th = Stroke(size);
    const f32 r = size * kUnit;
    const f32 top = centre.y - r * 0.45f;
    const f32 right = centre.x + r * 0.45f;
    dl->PathLineTo(ImVec2(centre.x - r * 0.1f, top));
    dl->PathLineTo(ImVec2(centre.x - r, top));
    dl->PathLineTo(ImVec2(centre.x - r, centre.y + r));
    dl->PathLineTo(ImVec2(right, centre.y + r));
    dl->PathLineTo(ImVec2(right, centre.y + r * 0.1f));
    dl->PathStroke(col, ImDrawFlags_None, th);
    Arrow(dl, ImVec2(centre.x - r * 0.2f, centre.y + r * 0.2f), ImVec2(centre.x + r, centre.y - r), th, th * 3.0f,
          col);
}

void DrawVoice(ImDrawList* dl, Icon, ImVec2 centre, f32 size, ImU32 col) {
    // The box and its cone in two fills, since together they are not convex.
    const f32 th = Stroke(size);
    const f32 r = size * kUnit;
    const f32 box = r * 0.32f;
    const f32 neck = centre.x - r * 0.55f;
    const f32 mouth = centre.x - r * 0.05f;
    dl->AddRectFilled(ImVec2(centre.x - r, centre.y - box), ImVec2(neck, centre.y + box), col);
    dl->AddQuadFilled(ImVec2(neck, centre.y - box), ImVec2(mouth, centre.y - r * 0.8f),
                      ImVec2(mouth, centre.y + r * 0.8f), ImVec2(neck, centre.y + box), col);
    for (const f32 reach : {0.5f, 0.95f}) {
        dl->PathArcTo(ImVec2(mouth, centre.y), r * reach, -0.28f * kPi, 0.28f * kPi, 8);
        dl->PathStroke(col, ImDrawFlags_None, th);
    }
}

struct IconRow {
    Icon icon;
    /// The enumerator as written: the `icons` capture's caption.
    const char* name;
    IconDraw draw;
};

/// Every Icon's row, in the enum's order. A value appended to `Icon` appends its
/// row here and moves the asserts' last value with it.
constexpr IconRow kIcons[] = {
    {Icon::None, "None", DrawNothing},
    {Icon::Logo, "Logo", One<DrawSnowflake>},
    {Icon::File, "File", One<DrawPage>},
    {Icon::Open, "Open", One<DrawFolder>},
    {Icon::Save, "Save", One<DrawFloppy>},
    {Icon::Export, "Export", One<DrawTray>},
    {Icon::Frames, "Frames", One<DrawFrames>},
    {Icon::Play, "Play", DrawTransport},
    {Icon::Pause, "Pause", DrawTransport},
    {Icon::Restart, "Restart", DrawTransport},
    {Icon::Tracks, "Tracks", DrawTransport},
    {Icon::Settings, "Settings", One<DrawGear>},
    {Icon::Storage, "Storage", One<DrawStack>},
    {Icon::Person, "Person", One<DrawPerson>},
    {Icon::Cube, "Cube", One<DrawCube>},
    {Icon::Nodes, "Nodes", One<DrawNodes>},
    {Icon::Edit, "Edit", One<DrawAnvil>},
    {Icon::Move, "Move", One<DrawMove>},
    {Icon::Rotate, "Rotate", One<DrawRotate>},
    {Icon::Undo, "Undo", DrawUndo},
    {Icon::Redo, "Redo", DrawRedo},
    {Icon::Delete, "Delete", One<DrawBin>},
    {Icon::Link, "Link", DrawLink},
    {Icon::Unlink, "Unlink", DrawLink},
    {Icon::List, "List", One<DrawTreeList>},
    {Icon::Material, "Material", One<DrawSampleSphere>},
    {Icon::Texture, "Texture", One<DrawChecker>},
    {Icon::Copy, "Copy", One<DrawCopy>},
    {Icon::Purge, "Purge", One<DrawPurge>},
    {Icon::Animation, "Animation", One<DrawRunner>},
    {Icon::Scale, "Scale", One<DrawScaleBoxes>},
    {Icon::Extents, "Extents", One<DrawExtents>},
    {Icon::Curve, "Curve", One<DrawCurve>},
    {Icon::MoveKeys, "MoveKeys", DrawCurveTool},
    {Icon::MoveKeysTime, "MoveKeysTime", DrawCurveTool},
    {Icon::MoveKeysValue, "MoveKeysValue", DrawCurveTool},
    {Icon::AddKey, "AddKey", DrawCurveTool},
    {Icon::ScaleTime, "ScaleTime", DrawCurveTool},
    {Icon::ScaleValues, "ScaleValues", DrawCurveTool},
    {Icon::TangentSmooth, "TangentSmooth", DrawCurveTool},
    {Icon::TangentFlat, "TangentFlat", DrawCurveTool},
    {Icon::TangentLinear, "TangentLinear", DrawCurveTool},
    {Icon::Normalize, "Normalize", DrawCurveTool},
    {Icon::FrameKeys, "FrameKeys", DrawCurveTool},
    {Icon::KeyedOnly, "KeyedOnly", DrawCurveTool},
    {Icon::Pointer, "Pointer", DrawCurveTool},
    {Icon::KeyProperties, "KeyProperties", DrawCurveTool},
    {Icon::Stop, "Stop", DrawTimelineTransport},
    {Icon::GoStart, "GoStart", DrawTimelineTransport},
    {Icon::GoEnd, "GoEnd", DrawTimelineTransport},
    {Icon::StepBack, "StepBack", DrawTimelineTransport},
    {Icon::StepForward, "StepForward", DrawTimelineTransport},
    {Icon::PrevKey, "PrevKey", DrawTimelineTransport},
    {Icon::NextKey, "NextKey", DrawTimelineTransport},
    {Icon::Mesh, "Mesh", One<DrawMeshQuad>},
    {Icon::Merge, "Merge", One<DrawMerge>},
    {Icon::Skin, "Skin", One<DrawSkin>},
    {Icon::Paint, "Paint", One<DrawPaint>},
    {Icon::Envelope, "Envelope", One<DrawEnvelope>},
    {Icon::Pose, "Pose", One<DrawPose>},
    {Icon::Rigid, "Rigid", One<DrawRigid>},
    {Icon::Auto, "Auto", One<DrawAuto>},
    {Icon::Hidden, "Hidden", DrawHidden},
    {Icon::Frozen, "Frozen", One<DrawPadlock>},
    {Icon::SeeThrough, "SeeThrough", DrawSeeThrough},
    {Icon::Profiles, "Profiles", One<DrawProfiles>},
    {Icon::PickPoint, "PickPoint", DrawSkinGlyph},
    {Icon::PickFace, "PickFace", DrawSkinGlyph},
    {Icon::PickIsland, "PickIsland", DrawSkinGlyph},
    {Icon::PickMesh, "PickMesh", DrawSkinGlyph},
    {Icon::RegionBox, "RegionBox", DrawSkinGlyph},
    {Icon::RegionLasso, "RegionLasso", DrawSkinGlyph},
    {Icon::RegionBrush, "RegionBrush", DrawSkinGlyph},
    {Icon::Visible, "Visible", DrawSkinGlyph},
    {Icon::SelectAll, "SelectAll", DrawSkinGlyph},
    {Icon::SelectNone, "SelectNone", DrawSkinGlyph},
    {Icon::SelectInvert, "SelectInvert", DrawSkinGlyph},
    {Icon::Grow, "Grow", DrawSkinGlyph},
    {Icon::Shrink, "Shrink", DrawSkinGlyph},
    {Icon::Islands, "Islands", DrawSkinGlyph},
    {Icon::ByBone, "ByBone", DrawSkinGlyph},
    {Icon::MirrorSelect, "MirrorSelect", DrawSkinGlyph},
    {Icon::Sets, "Sets", DrawSkinGlyph},
    {Icon::Smooth, "Smooth", DrawSkinGlyph},
    {Icon::RemoveBone, "RemoveBone", DrawSkinGlyph},
    {Icon::ReplaceBone, "ReplaceBone", DrawSkinGlyph},
    {Icon::MirrorWeights, "MirrorWeights", DrawSkinGlyph},
    {Icon::Soften, "Soften", DrawSkinGlyph},
    {Icon::Prune, "Prune", DrawSkinGlyph},
    {Icon::Limit, "Limit", DrawSkinGlyph},
    {Icon::Unify, "Unify", DrawSkinGlyph},
    {Icon::NewPart, "NewPart", DrawSkinGlyph},
    {Icon::LockPoints, "LockPoints", DrawSkinGlyph},
    {Icon::UnlockPoints, "UnlockPoints", DrawSkinGlyph},
    {Icon::Unlocked, "Unlocked", DrawSkinGlyph},
    {Icon::Paste, "Paste", DrawSkinGlyph},
    {Icon::PasteNearest, "PasteNearest", DrawSkinGlyph},
    {Icon::Transfer, "Transfer", DrawSkinGlyph},
    {Icon::Lods, "Lods", DrawSkinGlyph},
    {Icon::Heat, "Heat", DrawSkinGlyph},
    {Icon::Geodesic, "Geodesic", DrawSkinGlyph},
    {Icon::BrushAdd, "BrushAdd", DrawSkinGlyph},
    {Icon::BrushSubtract, "BrushSubtract", DrawSkinGlyph},
    {Icon::BrushSet, "BrushSet", DrawSkinGlyph},
    {Icon::BrushSmooth, "BrushSmooth", DrawSkinGlyph},
    {Icon::BrushSharpen, "BrushSharpen", DrawSkinGlyph},
    {Icon::Symmetry, "Symmetry", DrawSkinGlyph},
    {Icon::FrontFaces, "FrontFaces", DrawSkinGlyph},
    {Icon::Through, "Through", DrawSkinGlyph},
    {Icon::FalloffSmooth, "FalloffSmooth", DrawSkinGlyph},
    {Icon::FalloffLinear, "FalloffLinear", DrawSkinGlyph},
    {Icon::FalloffConstant, "FalloffConstant", DrawSkinGlyph},
    {Icon::ViewBone, "ViewBone", DrawSkinGlyph},
    {Icon::ViewInfluences, "ViewInfluences", DrawSkinGlyph},
    {Icon::ViewCount, "ViewCount", DrawSkinGlyph},
    {Icon::ViewProblems, "ViewProblems", DrawSkinGlyph},
    {Icon::ViewStretch, "ViewStretch", DrawSkinGlyph},
    {Icon::Stress, "Stress", DrawSkinGlyph},
    {Icon::BonesHere, "BonesHere", DrawSkinGlyph},
    {Icon::SetWeight, "SetWeight", DrawSkinGlyph},
    {Icon::Cross, "Cross", DrawSkinGlyph},
    {Icon::MeshLevel, "MeshLevel", DrawModellingGlyph},
    {Icon::Vertex, "Vertex", DrawModellingGlyph},
    {Icon::Edge, "Edge", DrawModellingGlyph},
    {Icon::Border, "Border", DrawModellingGlyph},
    {Icon::Polygon, "Polygon", DrawModellingGlyph},
    {Icon::Extrude, "Extrude", DrawModellingGlyph},
    {Icon::Inset, "Inset", DrawModellingGlyph},
    {Icon::Hinge, "Hinge", DrawModellingGlyph},
    {Icon::Chamfer, "Chamfer", DrawModellingGlyph},
    {Icon::Collapse, "Collapse", DrawModellingGlyph},
    {Icon::TargetWeld, "TargetWeld", DrawModellingGlyph},
    {Icon::Weld, "Weld", DrawModellingGlyph},
    {Icon::Remove, "Remove", DrawModellingGlyph},
    {Icon::Cap, "Cap", DrawModellingGlyph},
    {Icon::Flip, "Flip", DrawModellingGlyph},
    {Icon::Turn, "Turn", DrawModellingGlyph},
    {Icon::ToQuads, "ToQuads", DrawModellingGlyph},
    {Icon::ToPolygons, "ToPolygons", DrawModellingGlyph},
    {Icon::Triangulate, "Triangulate", DrawModellingGlyph},
    {Icon::Retopology, "Retopology", DrawModellingGlyph},
    {Icon::Hard, "Hard", DrawModellingGlyph},
    {Icon::Soft, "Soft", DrawModellingGlyph},
    {Icon::SnapVertex, "SnapVertex", DrawModellingGlyph},
    {Icon::Connect, "Connect", DrawModellingGlyph},
    {Icon::LoopCut, "LoopCut", DrawModellingGlyph},
    {Icon::InsertVertex, "InsertVertex", DrawModellingGlyph},
    {Icon::Cut, "Cut", DrawModellingGlyph},
    {Icon::Slice, "Slice", DrawModellingGlyph},
    {Icon::Bridge, "Bridge", DrawModellingGlyph},
    {Icon::CreatePolygon, "CreatePolygon", DrawModellingGlyph},
    {Icon::Detach, "Detach", DrawModellingGlyph},
    {Icon::Symmetrize, "Symmetrize", DrawModellingGlyph},
    {Icon::Primitive, "Primitive", DrawModellingGlyph},
    {Icon::PreserveUvs, "PreserveUvs", DrawModellingGlyph},
    {Icon::EdgeSlide, "EdgeSlide", DrawModellingGlyph},
    {Icon::MakePlanar, "MakePlanar", DrawModellingGlyph},
    {Icon::TPose, "TPose", One<DrawTPose>},
    {Icon::Sequences, "Sequences", One<DrawSequences>},
    {Icon::Lattice, "Lattice", DrawModellingGlyph},
    {Icon::Mirror, "Mirror", DrawModellingGlyph},
    {Icon::Physics, "Physics", DrawPhysicsGlyph},
    {Icon::Capsule, "Capsule", DrawModellingGlyph},
    {Icon::Cloth, "Cloth", DrawModellingGlyph},
    {Icon::Pin, "Pin", DrawModellingGlyph},
    {Icon::Sphere, "Sphere", DrawPhysicsGlyph},
    {Icon::PhysBox, "PhysBox", DrawPhysicsGlyph},
    {Icon::Cylinder, "Cylinder", DrawPhysicsGlyph},
    {Icon::Hull, "Hull", DrawPhysicsGlyph},
    {Icon::TriMesh, "TriMesh", DrawPhysicsGlyph},
    {Icon::ConeTwist, "ConeTwist", DrawPhysicsGlyph},
    {Icon::JointHinge, "JointHinge", DrawPhysicsGlyph},
    {Icon::JointBall, "JointBall", DrawPhysicsGlyph},
    {Icon::JointWeld, "JointWeld", DrawPhysicsGlyph},
    {Icon::JointSlider, "JointSlider", DrawPhysicsGlyph},
    {Icon::JointDistance, "JointDistance", DrawPhysicsGlyph},
    {Icon::Padlock, "Padlock", DrawPhysicsGlyph},
    {Icon::Ragdoll, "Ragdoll", DrawPhysicsGlyph},
    {Icon::PickBones, "PickBones", DrawPhysicsGlyph},
    {Icon::PickBodies, "PickBodies", DrawPhysicsGlyph},
    {Icon::PickJoints, "PickJoints", DrawPhysicsGlyph},
    {Icon::Drop, "Drop", DrawPhysicsGlyph},
    {Icon::Tilt, "Tilt", DrawPhysicsGlyph},
    {Icon::Kick, "Kick", DrawPhysicsGlyph},
    {Icon::ForceField, "ForceField", DrawPhysicsGlyph},
    {Icon::ForceDirectional, "ForceDirectional", DrawPhysicsGlyph},
    {Icon::ForceRadial, "ForceRadial", DrawPhysicsGlyph},
    {Icon::ForceDrag, "ForceDrag", DrawPhysicsGlyph},
    {Icon::ForceVortex, "ForceVortex", DrawPhysicsGlyph},
    {Icon::Hemisphere, "Hemisphere", DrawPhysicsGlyph},
    {Icon::Cone, "Cone", DrawPhysicsGlyph},
    {Icon::Wind, "Wind", DrawPhysicsGlyph},
    {Icon::Blast, "Blast", DrawPhysicsGlyph},
    {Icon::Effects, "Effects", DrawPhysicsGlyph},
    {Icon::BodyChain, "BodyChain", DrawPhysicsGlyph},
    {Icon::Fracture, "Fracture", DrawPhysicsGlyph},
    {Icon::Transform, "Transform", One<DrawTransformBox>},
    {Icon::Loop, "Loop", DrawTimelineTransport},
    {Icon::Magnet, "Magnet", DrawTimelineTransport},
    {Icon::Gamepad, "Gamepad", DrawTimelineTransport},
    {Icon::More, "More", DrawTimelineTransport},
    {Icon::SoftBody, "SoftBody", DrawPhysicsGlyph},
    {Icon::CopyKey, "CopyKey", DrawCurveTool},
    {Icon::MulticopyKeys, "MulticopyKeys", DrawCurveTool},
    {Icon::Rigging, "Rigging", One<DrawRigging>},
    {Icon::SpaceLocal, "SpaceLocal", DrawSpace},
    {Icon::SpaceParent, "SpaceParent", DrawSpace},
    {Icon::SpaceWorld, "SpaceWorld", DrawSpace},
    {Icon::SpaceView, "SpaceView", DrawSpace},
    {Icon::BooleanUnion, "BooleanUnion", DrawModellingGlyph},
    {Icon::BooleanIntersect, "BooleanIntersect", DrawModellingGlyph},
    {Icon::BooleanSubtract, "BooleanSubtract", DrawModellingGlyph},
    {Icon::FrameSelected, "FrameSelected", DrawNavigation},
    {Icon::Home, "Home", DrawNavigation},
    {Icon::Orbit, "Orbit", DrawNavigation},
    {Icon::OrbitSelected, "OrbitSelected", DrawNavigation},
    {Icon::Pan, "Pan", DrawNavigation},
    {Icon::Zoom, "Zoom", DrawNavigation},
    {Icon::Perspective, "Perspective", DrawNavigation},
    {Icon::Orthographic, "Orthographic", DrawNavigation},
    {Icon::Switch, "Switch", DrawTimelineTransport},
    {Icon::PopOut, "PopOut", DrawPopOut},
    {Icon::Voice, "Voice", DrawVoice},
    {Icon::ShortestPath, "ShortestPath", DrawMeshToolGlyph},
    {Icon::PartialLoop, "PartialLoop", DrawMeshToolGlyph},
    {Icon::SwiftLoop, "SwiftLoop", DrawMeshToolGlyph},
    {Icon::DissolveLoop, "DissolveLoop", DrawMeshToolGlyph},
    {Icon::LoopSegment, "LoopSegment", DrawMeshToolGlyph},
    {Icon::Divide, "Divide", DrawMeshToolGlyph},
    {Icon::Bevel, "Bevel", DrawMeshToolGlyph},
    {Icon::Array, "Array", DrawMeshToolGlyph},
    {Icon::Poke, "Poke", DrawMeshToolGlyph},
    {Icon::GridFill, "GridFill", DrawMeshToolGlyph},
    {Icon::Stitch, "Stitch", DrawMeshToolGlyph},
    {Icon::CollapseFirst, "CollapseFirst", DrawMeshToolGlyph},
    {Icon::CollapseLast, "CollapseLast", DrawMeshToolGlyph},
    {Icon::EditTriangulation, "EditTriangulation", DrawMeshToolGlyph},
    {Icon::Retriangulate, "Retriangulate", DrawMeshToolGlyph},
    {Icon::Straighten, "Straighten", DrawMeshToolGlyph},
    {Icon::SpaceEvenly, "SpaceEvenly", DrawMeshToolGlyph},
    {Icon::Circularize, "Circularize", DrawMeshToolGlyph},
    {Icon::Flow, "Flow", DrawMeshToolGlyph},
    {Icon::Conform, "Conform", DrawMeshToolGlyph},
    {Icon::Solidify, "Solidify", DrawMeshToolGlyph},
};
constexpr usize kIconRows = sizeof(kIcons) / sizeof(kIcons[0]);
static_assert(kIconRows == static_cast<usize>(Icon::Solidify) + 1, "every Icon needs its row in kIcons");

constexpr bool InIconOrder() {
    for (usize i = 0; i < kIconRows; ++i)
        if (static_cast<usize>(kIcons[i].icon) != i)
            return false;
    return true;
}
static_assert(InIconOrder(), "kIcons is in the order of Icon");

} // namespace

void DrawIcon(ImDrawList* dl, Icon icon, ImVec2 centre, f32 size, ImU32 col) {
    const usize i = static_cast<usize>(icon);
    if (i < kIconRows)
        kIcons[i].draw(dl, icon, centre, size, col);
}

i32 IconCount() {
    return static_cast<i32>(kIconRows);
}

const char* IconDebugName(Icon icon) {
    const i32 i = static_cast<i32>(icon);
    return i >= 0 && i < IconCount() ? kIcons[i].name : "";
}

} // namespace whiteout::flakes::ui

// DrawIcon: a row an Icon, its name for the `icons` capture, its role and what
// draws it.

#include "drawings.h"
#include "icon_paint.h"
#include "imgui_ribbon.h"
#include "pen.h"

#include <cmath>

namespace whiteout::flakes::ui {

namespace {

struct IconRow {
    Icon icon;
    /// The enumerator as written: the `icons` capture's caption.
    const char* name;
    /// Whose colour its mark wears.
    IconRole role;
    icons::Drawing draw;
};

/// Every Icon's row, in the enum's order. A value appended to `Icon` appends its
/// row here and moves the first assert's last value with it.
constexpr IconRow kIcons[] = {
    {Icon::None, "None", IconRole::None, nullptr},
    {Icon::File, "File", IconRole::None, icons::File},
    {Icon::Open, "Open", IconRole::None, icons::Open},
    {Icon::Save, "Save", IconRole::None, icons::Save},
    {Icon::Export, "Export", IconRole::None, icons::Export},
    {Icon::Frames, "Frames", IconRole::None, icons::Frames},
    {Icon::Play, "Play", IconRole::None, icons::Play},
    {Icon::Pause, "Pause", IconRole::None, icons::Pause},
    {Icon::Restart, "Restart", IconRole::None, icons::Restart},
    {Icon::Tracks, "Tracks", IconRole::None, icons::Tracks},
    {Icon::Settings, "Settings", IconRole::None, icons::Settings},
    {Icon::Storage, "Storage", IconRole::None, icons::Storage},
    {Icon::Person, "Person", IconRole::None, icons::Person},
    {Icon::Cube, "Cube", IconRole::None, icons::Cube},
    {Icon::Nodes, "Nodes", IconRole::None, icons::Nodes},
    {Icon::Edit, "Edit", IconRole::None, icons::Edit},
    {Icon::Move, "Move", IconRole::Move, icons::Move},
    {Icon::Rotate, "Rotate", IconRole::Rotate, icons::Rotate},
    {Icon::Undo, "Undo", IconRole::None, icons::Undo},
    {Icon::Redo, "Redo", IconRole::None, icons::Redo},
    {Icon::Delete, "Delete", IconRole::Remove, icons::Delete},
    {Icon::Link, "Link", IconRole::None, icons::Link},
    {Icon::Unlink, "Unlink", IconRole::None, icons::Unlink},
    {Icon::List, "List", IconRole::None, icons::List},
    {Icon::Material, "Material", IconRole::None, icons::Material},
    {Icon::Texture, "Texture", IconRole::None, icons::Texture},
    {Icon::Copy, "Copy", IconRole::None, icons::Copy},
    {Icon::Purge, "Purge", IconRole::Remove, icons::Purge},
    {Icon::Animation, "Animation", IconRole::None, icons::Animation},
    {Icon::Scale, "Scale", IconRole::Scale, icons::Scale},
    {Icon::Extents, "Extents", IconRole::None, icons::Extents},
    {Icon::Curve, "Curve", IconRole::None, icons::Curve},
    {Icon::MoveKeys, "MoveKeys", IconRole::Adjust, icons::MoveKeys},
    {Icon::MoveKeysTime, "MoveKeysTime", IconRole::Adjust, icons::MoveKeysTime},
    {Icon::MoveKeysValue, "MoveKeysValue", IconRole::Adjust, icons::MoveKeysValue},
    {Icon::AddKey, "AddKey", IconRole::Add, icons::AddKey},
    {Icon::ScaleTime, "ScaleTime", IconRole::Adjust, icons::ScaleTime},
    {Icon::ScaleValues, "ScaleValues", IconRole::Adjust, icons::ScaleValues},
    {Icon::TangentSmooth, "TangentSmooth", IconRole::Adjust, icons::TangentSmooth},
    {Icon::TangentFlat, "TangentFlat", IconRole::Adjust, icons::TangentFlat},
    {Icon::TangentLinear, "TangentLinear", IconRole::Adjust, icons::TangentLinear},
    {Icon::Normalize, "Normalize", IconRole::Adjust, icons::Normalize},
    {Icon::FrameKeys, "FrameKeys", IconRole::None, icons::FrameKeys},
    {Icon::KeyedOnly, "KeyedOnly", IconRole::None, icons::KeyedOnly},
    {Icon::Pointer, "Pointer", IconRole::None, icons::Pointer},
    {Icon::KeyProperties, "KeyProperties", IconRole::None, icons::KeyProperties},
    {Icon::Stop, "Stop", IconRole::None, icons::Stop},
    {Icon::GoStart, "GoStart", IconRole::None, icons::GoStart},
    {Icon::GoEnd, "GoEnd", IconRole::None, icons::GoEnd},
    {Icon::StepBack, "StepBack", IconRole::None, icons::StepBack},
    {Icon::StepForward, "StepForward", IconRole::None, icons::StepForward},
    {Icon::PrevKey, "PrevKey", IconRole::None, icons::PrevKey},
    {Icon::NextKey, "NextKey", IconRole::None, icons::NextKey},
    {Icon::Mesh, "Mesh", IconRole::None, icons::Mesh},
    {Icon::Merge, "Merge", IconRole::None, icons::Merge},
    {Icon::Skin, "Skin", IconRole::None, icons::Skin},
    {Icon::Paint, "Paint", IconRole::Adjust, icons::Paint},
    {Icon::Envelope, "Envelope", IconRole::Adjust, icons::Envelope},
    {Icon::Pose, "Pose", IconRole::Adjust, icons::Pose},
    {Icon::Rigid, "Rigid", IconRole::Adjust, icons::Rigid},
    {Icon::Auto, "Auto", IconRole::Adjust, icons::Auto},
    {Icon::Hidden, "Hidden", IconRole::None, icons::Hidden},
    {Icon::Frozen, "Frozen", IconRole::None, icons::Padlock},
    {Icon::SeeThrough, "SeeThrough", IconRole::None, icons::SeeThrough},
    {Icon::Profiles, "Profiles", IconRole::None, icons::Profiles},
    {Icon::PickPoint, "PickPoint", IconRole::Adjust, icons::PickPoint},
    {Icon::PickFace, "PickFace", IconRole::Adjust, icons::PickFace},
    {Icon::PickIsland, "PickIsland", IconRole::Adjust, icons::Islands},
    {Icon::PickMesh, "PickMesh", IconRole::Adjust, icons::MeshLevel},
    {Icon::RegionBox, "RegionBox", IconRole::None, icons::RegionBox},
    {Icon::RegionLasso, "RegionLasso", IconRole::None, icons::RegionLasso},
    {Icon::RegionBrush, "RegionBrush", IconRole::None, icons::RegionBrush},
    {Icon::Visible, "Visible", IconRole::None, icons::Visible},
    {Icon::SelectAll, "SelectAll", IconRole::Adjust, icons::SelectAll},
    {Icon::SelectNone, "SelectNone", IconRole::None, icons::SelectNone},
    {Icon::SelectInvert, "SelectInvert", IconRole::Adjust, icons::SelectInvert},
    {Icon::Grow, "Grow", IconRole::Adjust, icons::Grow},
    {Icon::Shrink, "Shrink", IconRole::Adjust, icons::Shrink},
    {Icon::Islands, "Islands", IconRole::Adjust, icons::Islands},
    {Icon::ByBone, "ByBone", IconRole::Adjust, icons::ByBone},
    {Icon::MirrorSelect, "MirrorSelect", IconRole::Adjust, icons::MirrorSelect},
    {Icon::Sets, "Sets", IconRole::None, icons::Sets},
    {Icon::Smooth, "Smooth", IconRole::Adjust, icons::Smooth},
    {Icon::RemoveBone, "RemoveBone", IconRole::Remove, icons::RemoveBone},
    {Icon::ReplaceBone, "ReplaceBone", IconRole::Adjust, icons::ReplaceBone},
    {Icon::MirrorWeights, "MirrorWeights", IconRole::Adjust, icons::MirrorWeights},
    {Icon::Soften, "Soften", IconRole::Adjust, icons::Soften},
    {Icon::Prune, "Prune", IconRole::Remove, icons::Prune},
    {Icon::Limit, "Limit", IconRole::Remove, icons::Limit},
    {Icon::Unify, "Unify", IconRole::Adjust, icons::Unify},
    {Icon::NewPart, "NewPart", IconRole::Add, icons::NewPart},
    {Icon::LockPoints, "LockPoints", IconRole::Adjust, icons::LockPoints},
    {Icon::UnlockPoints, "UnlockPoints", IconRole::Adjust, icons::UnlockPoints},
    {Icon::Unlocked, "Unlocked", IconRole::None, icons::Unlocked},
    {Icon::Paste, "Paste", IconRole::None, icons::Paste},
    {Icon::PasteNearest, "PasteNearest", IconRole::None, icons::PasteNearest},
    {Icon::Transfer, "Transfer", IconRole::Adjust, icons::Transfer},
    {Icon::Lods, "Lods", IconRole::None, icons::Lods},
    {Icon::Heat, "Heat", IconRole::Adjust, icons::Heat},
    {Icon::Geodesic, "Geodesic", IconRole::Adjust, icons::Geodesic},
    {Icon::BrushAdd, "BrushAdd", IconRole::Add, icons::BrushAdd},
    {Icon::BrushSubtract, "BrushSubtract", IconRole::Remove, icons::BrushSubtract},
    {Icon::BrushSet, "BrushSet", IconRole::Adjust, icons::BrushSet},
    {Icon::BrushSmooth, "BrushSmooth", IconRole::Adjust, icons::BrushSmooth},
    {Icon::BrushSharpen, "BrushSharpen", IconRole::Adjust, icons::BrushSharpen},
    {Icon::Symmetry, "Symmetry", IconRole::Adjust, icons::Symmetry},
    {Icon::FrontFaces, "FrontFaces", IconRole::None, icons::FrontFaces},
    {Icon::Through, "Through", IconRole::None, icons::Through},
    {Icon::FalloffSmooth, "FalloffSmooth", IconRole::Adjust, icons::FalloffSmooth},
    {Icon::FalloffLinear, "FalloffLinear", IconRole::Adjust, icons::FalloffLinear},
    {Icon::FalloffConstant, "FalloffConstant", IconRole::Adjust, icons::FalloffConstant},
    {Icon::ViewBone, "ViewBone", IconRole::None, icons::ViewBone},
    {Icon::ViewInfluences, "ViewInfluences", IconRole::None, icons::ViewInfluences},
    {Icon::ViewCount, "ViewCount", IconRole::None, icons::ViewCount},
    {Icon::ViewProblems, "ViewProblems", IconRole::None, icons::ViewProblems},
    {Icon::ViewStretch, "ViewStretch", IconRole::None, icons::ViewStretch},
    {Icon::Stress, "Stress", IconRole::None, icons::Stress},
    {Icon::BonesHere, "BonesHere", IconRole::Adjust, icons::BonesHere},
    {Icon::SetWeight, "SetWeight", IconRole::Adjust, icons::SetWeight},
    {Icon::Cross, "Cross", IconRole::None, icons::Cross},
    {Icon::MeshLevel, "MeshLevel", IconRole::Adjust, icons::MeshLevel},
    {Icon::Vertex, "Vertex", IconRole::Adjust, icons::Vertex},
    {Icon::Edge, "Edge", IconRole::Adjust, icons::Edge},
    {Icon::Border, "Border", IconRole::Adjust, icons::Border},
    {Icon::Polygon, "Polygon", IconRole::Adjust, icons::Polygon},
    {Icon::Extrude, "Extrude", IconRole::Add, icons::Extrude},
    {Icon::Inset, "Inset", IconRole::Add, icons::Inset},
    {Icon::Hinge, "Hinge", IconRole::Add, icons::Hinge},
    {Icon::Chamfer, "Chamfer", IconRole::Add, icons::Chamfer},
    {Icon::Collapse, "Collapse", IconRole::Remove, icons::Collapse},
    {Icon::TargetWeld, "TargetWeld", IconRole::Remove, icons::TargetWeld},
    {Icon::Weld, "Weld", IconRole::Remove, icons::Weld},
    {Icon::Remove, "Remove", IconRole::Remove, icons::Remove},
    {Icon::Cap, "Cap", IconRole::Add, icons::Cap},
    {Icon::Flip, "Flip", IconRole::Adjust, icons::Flip},
    {Icon::Turn, "Turn", IconRole::Adjust, icons::Turn},
    {Icon::ToQuads, "ToQuads", IconRole::Adjust, icons::ToQuads},
    {Icon::ToPolygons, "ToPolygons", IconRole::Adjust, icons::ToPolygons},
    {Icon::Triangulate, "Triangulate", IconRole::Adjust, icons::Triangulate},
    {Icon::Retopology, "Retopology", IconRole::Adjust, icons::Retopology},
    {Icon::Hard, "Hard", IconRole::Adjust, icons::Hard},
    {Icon::Soft, "Soft", IconRole::Adjust, icons::Soft},
    {Icon::SnapVertex, "SnapVertex", IconRole::Adjust, icons::SnapVertex},
    {Icon::Connect, "Connect", IconRole::Add, icons::Connect},
    {Icon::LoopCut, "LoopCut", IconRole::Add, icons::LoopCut},
    {Icon::InsertVertex, "InsertVertex", IconRole::Add, icons::InsertVertex},
    {Icon::Cut, "Cut", IconRole::Add, icons::Cut},
    {Icon::Slice, "Slice", IconRole::Add, icons::Slice},
    {Icon::Bridge, "Bridge", IconRole::Add, icons::Bridge},
    {Icon::CreatePolygon, "CreatePolygon", IconRole::Add, icons::CreatePolygon},
    {Icon::Detach, "Detach", IconRole::Adjust, icons::Detach},
    {Icon::Symmetrize, "Symmetrize", IconRole::Add, icons::Symmetrize},
    {Icon::Primitive, "Primitive", IconRole::Add, icons::Primitive},
    {Icon::PreserveUvs, "PreserveUvs", IconRole::Adjust, icons::PreserveUvs},
    {Icon::EdgeSlide, "EdgeSlide", IconRole::Adjust, icons::EdgeSlide},
    {Icon::MakePlanar, "MakePlanar", IconRole::Adjust, icons::MakePlanar},
    {Icon::TPose, "TPose", IconRole::None, icons::TPose},
    {Icon::Sequences, "Sequences", IconRole::None, icons::Sequences},
    {Icon::Lattice, "Lattice", IconRole::Adjust, icons::Lattice},
    {Icon::Mirror, "Mirror", IconRole::Add, icons::Mirror},
    {Icon::Physics, "Physics", IconRole::None, icons::Physics},
    {Icon::Capsule, "Capsule", IconRole::None, icons::Capsule},
    {Icon::Cloth, "Cloth", IconRole::None, icons::Cloth},
    {Icon::Pin, "Pin", IconRole::None, icons::Pin},
    {Icon::Sphere, "Sphere", IconRole::None, icons::Sphere},
    {Icon::PhysBox, "PhysBox", IconRole::None, icons::PhysBox},
    {Icon::Cylinder, "Cylinder", IconRole::None, icons::Cylinder},
    {Icon::Hull, "Hull", IconRole::None, icons::Hull},
    {Icon::TriMesh, "TriMesh", IconRole::None, icons::TriMesh},
    {Icon::ConeTwist, "ConeTwist", IconRole::Adjust, icons::ConeTwist},
    {Icon::JointHinge, "JointHinge", IconRole::Adjust, icons::JointHinge},
    {Icon::JointBall, "JointBall", IconRole::Adjust, icons::JointBall},
    {Icon::JointWeld, "JointWeld", IconRole::Adjust, icons::JointWeld},
    {Icon::JointSlider, "JointSlider", IconRole::Adjust, icons::JointSlider},
    {Icon::JointDistance, "JointDistance", IconRole::Adjust, icons::JointDistance},
    {Icon::Padlock, "Padlock", IconRole::None, icons::Padlock},
    {Icon::Ragdoll, "Ragdoll", IconRole::None, icons::Ragdoll},
    {Icon::PickBones, "PickBones", IconRole::Adjust, icons::PickBones},
    {Icon::PickBodies, "PickBodies", IconRole::Adjust, icons::PickBodies},
    {Icon::PickJoints, "PickJoints", IconRole::Adjust, icons::PickJoints},
    {Icon::Drop, "Drop", IconRole::Adjust, icons::Drop},
    {Icon::Tilt, "Tilt", IconRole::Adjust, icons::Tilt},
    {Icon::ForceField, "ForceField", IconRole::None, icons::ForceField},
    {Icon::ForceDirectional, "ForceDirectional", IconRole::None, icons::ForceDirectional},
    {Icon::ForceRadial, "ForceRadial", IconRole::None, icons::ForceRadial},
    {Icon::ForceDrag, "ForceDrag", IconRole::None, icons::ForceDrag},
    {Icon::ForceVortex, "ForceVortex", IconRole::None, icons::ForceVortex},
    {Icon::Hemisphere, "Hemisphere", IconRole::None, icons::Hemisphere},
    {Icon::Cone, "Cone", IconRole::None, icons::Cone},
    {Icon::Wind, "Wind", IconRole::None, icons::Wind},
    {Icon::Blast, "Blast", IconRole::None, icons::Blast},
    {Icon::Effects, "Effects", IconRole::None, icons::Effects},
    {Icon::BodyChain, "BodyChain", IconRole::None, icons::BodyChain},
    {Icon::Fracture, "Fracture", IconRole::Add, icons::Fracture},
    {Icon::Transform, "Transform", IconRole::Adjust, icons::Transform},
    {Icon::Loop, "Loop", IconRole::None, icons::Loop},
    {Icon::Magnet, "Magnet", IconRole::None, icons::Magnet},
    {Icon::Gamepad, "Gamepad", IconRole::None, icons::Gamepad},
    {Icon::More, "More", IconRole::None, icons::More},
    {Icon::SoftBody, "SoftBody", IconRole::None, icons::SoftBody},
    {Icon::CopyKey, "CopyKey", IconRole::Add, icons::CopyKey},
    {Icon::MulticopyKeys, "MulticopyKeys", IconRole::Add, icons::MulticopyKeys},
    {Icon::Rigging, "Rigging", IconRole::Adjust, icons::Rigging},
    {Icon::SpaceLocal, "SpaceLocal", IconRole::None, icons::SpaceLocal},
    {Icon::SpaceParent, "SpaceParent", IconRole::None, icons::SpaceParent},
    {Icon::SpaceWorld, "SpaceWorld", IconRole::None, icons::SpaceWorld},
    {Icon::SpaceView, "SpaceView", IconRole::None, icons::SpaceView},
    {Icon::BooleanUnion, "BooleanUnion", IconRole::Adjust, icons::BooleanUnion},
    {Icon::BooleanIntersect, "BooleanIntersect", IconRole::Adjust, icons::BooleanIntersect},
    {Icon::BooleanSubtract, "BooleanSubtract", IconRole::Adjust, icons::BooleanSubtract},
    {Icon::FrameSelected, "FrameSelected", IconRole::None, icons::FrameSelected},
    {Icon::Home, "Home", IconRole::None, icons::Home},
    {Icon::Orbit, "Orbit", IconRole::None, icons::Orbit},
    {Icon::OrbitSelected, "OrbitSelected", IconRole::None, icons::OrbitSelected},
    {Icon::Pan, "Pan", IconRole::None, icons::Pan},
    {Icon::Zoom, "Zoom", IconRole::None, icons::Zoom},
    {Icon::Perspective, "Perspective", IconRole::None, icons::Perspective},
    {Icon::Orthographic, "Orthographic", IconRole::None, icons::Orthographic},
    {Icon::Switch, "Switch", IconRole::None, icons::Switch},
    {Icon::PopOut, "PopOut", IconRole::None, icons::PopOut},
    {Icon::Voice, "Voice", IconRole::None, icons::Voice},
    {Icon::ShortestPath, "ShortestPath", IconRole::Adjust, icons::ShortestPath},
    {Icon::PartialLoop, "PartialLoop", IconRole::Adjust, icons::PartialLoop},
    {Icon::SwiftLoop, "SwiftLoop", IconRole::Add, icons::SwiftLoop},
    {Icon::DissolveLoop, "DissolveLoop", IconRole::Remove, icons::DissolveLoop},
    {Icon::LoopSegment, "LoopSegment", IconRole::Add, icons::LoopSegment},
    {Icon::Divide, "Divide", IconRole::Add, icons::Divide},
    {Icon::Bevel, "Bevel", IconRole::Add, icons::Bevel},
    {Icon::Array, "Array", IconRole::Add, icons::Array},
    {Icon::Poke, "Poke", IconRole::Add, icons::Poke},
    {Icon::GridFill, "GridFill", IconRole::Add, icons::GridFill},
    {Icon::Stitch, "Stitch", IconRole::Remove, icons::Stitch},
    {Icon::CollapseFirst, "CollapseFirst", IconRole::Remove, icons::CollapseFirst},
    {Icon::CollapseLast, "CollapseLast", IconRole::Remove, icons::CollapseLast},
    {Icon::EditTriangulation, "EditTriangulation", IconRole::Adjust, icons::EditTriangulation},
    {Icon::Retriangulate, "Retriangulate", IconRole::Adjust, icons::Retriangulate},
    {Icon::Straighten, "Straighten", IconRole::Adjust, icons::Straighten},
    {Icon::SpaceEvenly, "SpaceEvenly", IconRole::Adjust, icons::SpaceEvenly},
    {Icon::Circularize, "Circularize", IconRole::Adjust, icons::Circularize},
    {Icon::Flow, "Flow", IconRole::Adjust, icons::Flow},
    {Icon::Conform, "Conform", IconRole::Adjust, icons::Conform},
    {Icon::Solidify, "Solidify", IconRole::Add, icons::Solidify},
    {Icon::SelectLoop, "SelectLoop", IconRole::Adjust, icons::SelectLoop},
    {Icon::SelectRing, "SelectRing", IconRole::Adjust, icons::SelectRing},
    {Icon::RecomputeNormals, "RecomputeNormals", IconRole::Adjust, icons::RecomputeNormals},
    {Icon::Duplicate, "Duplicate", IconRole::Add, icons::Duplicate},
    {Icon::SelectSharp, "SelectSharp", IconRole::Adjust, icons::SelectSharp},
    {Icon::Radial, "Radial", IconRole::Add, icons::Radial},
    {Icon::Isolate, "Isolate", IconRole::None, icons::Isolate},
    {Icon::SelectSmooth, "SelectSmooth", IconRole::Adjust, icons::SelectSmooth},
    {Icon::Aim, "Aim", IconRole::Adjust, icons::Aim},
    {Icon::SeamMark, "SeamMark", IconRole::Add, icons::SeamMark},
    {Icon::SeamClear, "SeamClear", IconRole::Remove, icons::SeamClear},
    {Icon::SeamBrush, "SeamBrush", IconRole::Add, icons::SeamBrush},
    {Icon::AutoSeams, "AutoSeams", IconRole::Add, icons::AutoSeams},
    {Icon::Unwrap, "Unwrap", IconRole::Adjust, icons::Unwrap},
    {Icon::Project, "Project", IconRole::Adjust, icons::Project},
    {Icon::Pack, "Pack", IconRole::Adjust, icons::Pack},
    {Icon::Orient, "Orient", IconRole::Adjust, icons::Orient},
    {Icon::Rectify, "Rectify", IconRole::Adjust, icons::Rectify},
    {Icon::Align, "Align", IconRole::Adjust, icons::Align},
    {Icon::FlipIsland, "FlipIsland", IconRole::Adjust, icons::FlipIsland},
    {Icon::DensityMatch, "DensityMatch", IconRole::Adjust, icons::DensityMatch},
    {Icon::DensitySet, "DensitySet", IconRole::Adjust, icons::DensitySet},
    {Icon::Overlaps, "Overlaps", IconRole::None, icons::Overlaps},
    {Icon::Add, "Add", IconRole::Add, icons::Add},
    {Icon::Separate, "Separate", IconRole::Adjust, icons::Separate},
    {Icon::Taper, "Taper", IconRole::Adjust, icons::Taper},
    {Icon::SoftSelection, "SoftSelection", IconRole::Adjust, icons::SoftSelection},
    {Icon::Nothing, "Nothing", IconRole::None, icons::Nothing},
    {Icon::Dice, "Dice", IconRole::None, icons::Dice},
    {Icon::SliceAdd, "SliceAdd", IconRole::Add, icons::SliceAdd},
    {Icon::SliceSpread, "SliceSpread", IconRole::Add, icons::SliceSpread},
    {Icon::PieceStatic, "PieceStatic", IconRole::Adjust, icons::PieceStatic},
    {Icon::PieceDynamic, "PieceDynamic", IconRole::Adjust, icons::PieceDynamic},
    {Icon::BelowHeight, "BelowHeight", IconRole::Adjust, icons::BelowHeight},
    {Icon::OutsideRadius, "OutsideRadius", IconRole::Adjust, icons::OutsideRadius},
    {Icon::OnGround, "OnGround", IconRole::Adjust, icons::OnGround},
    {Icon::AllDynamic, "AllDynamic", IconRole::Adjust, icons::AllDynamic},
    {Icon::Slump, "Slump", IconRole::None, icons::Slump},
    {Icon::Crumble, "Crumble", IconRole::None, icons::Crumble},
    {Icon::Implosion, "Implosion", IconRole::None, icons::Implosion},
    {Icon::ForceInward, "ForceInward", IconRole::None, icons::ForceInward},
    {Icon::Bake, "Bake", IconRole::Add, icons::Bake},
    {Icon::Unbake, "Unbake", IconRole::Remove, icons::Unbake},
    {Icon::AtPlayhead, "AtPlayhead", IconRole::Add, icons::AtPlayhead},
    {Icon::FitSpan, "FitSpan", IconRole::Adjust, icons::FitSpan},
    {Icon::PlacePoint, "PlacePoint", IconRole::Adjust, icons::PlacePoint},
    {Icon::CameraAdd, "CameraAdd", IconRole::Add, icons::CameraAdd},
    {Icon::Level, "Level", IconRole::Adjust, icons::Level},
};
constexpr usize kIconRows = sizeof(kIcons) / sizeof(kIcons[0]);
static_assert(kIconRows == static_cast<usize>(Icon::Level) + 1, "every Icon needs its row in kIcons");

constexpr bool InIconOrder() {
    for (usize i = 0; i < kIconRows; ++i)
        if (static_cast<usize>(kIcons[i].icon) != i)
            return false;
    return true;
}
static_assert(InIconOrder(), "kIcons is in the order of Icon");

} // namespace

void DrawIcon(ImDrawList* dl, Icon icon, ImVec2 centre, f32 size, const IconPaint& paint) {
    const usize i = static_cast<usize>(icon);
    if (i >= kIconRows)
        return;
    const IconRow& row = kIcons[i];
    if (!row.draw)
        return;
    // A button an odd number of pixels tall has its centre on a half: the icon
    // goes down, to the words beside it, whose ink sits low in their line. The
    // hair is for a centre a rounding error short of whole.
    centre = ImVec2(std::floor(centre.x + 0.01f), std::floor(centre.y + 0.51f));
    icons::Pen pen(dl, centre, 2.0f * std::floor(size * 0.5f + 0.5f), paint, row.role);
    row.draw(pen);
}

icons::Drawing icons::DrawingOf(Icon icon) {
    const usize i = static_cast<usize>(icon);
    return i < kIconRows ? kIcons[i].draw : nullptr;
}

IconRole IconRoleOf(Icon icon) {
    const usize i = static_cast<usize>(icon);
    return i < kIconRows ? kIcons[i].role : IconRole::None;
}

i32 IconCount() {
    return static_cast<i32>(kIconRows);
}

const char* IconDebugName(Icon icon) {
    const i32 i = static_cast<i32>(icon);
    return i >= 0 && i < IconCount() ? kIcons[i].name : "";
}

} // namespace whiteout::flakes::ui

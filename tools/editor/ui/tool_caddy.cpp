#include "ui/hotkeys.h"
#include "ui/shown.h"
#include "ui/text_layout.h"
#include "ui/tool_caddy.h"

#include "edit/shape_tools.h"
#include "imgui_ribbon.h"
#include "localization.h"
#include "number_fields.h"
#include "ui/form_kit.h"
#include "ui/ui_metrics.h"

#include <imgui_internal.h>

#include <algorithm>
#include <cmath>
#include <cstdio>
#include <cstring>
#include <utility>

namespace whiteout::flakes {

namespace {

using form_kit::T;

constexpr i32 kPlaceFrames = 2;

/// A range the plans left open at one end is no scale to aim on: the field
/// takes it then, as the panel's amount row already decided (§5.4).
bool Bounded(const AmountRange& amount) {
    return amount.low > -1e9f && amount.high < 1e9f && amount.high > amount.low;
}

// ---- Reading and writing the one state -----------------------------------------
//
// A field names its `ElementTools` member and the host binds it. Four pairs,
// one per kind, and every tool's control goes through them: the caddy and the
// panel cannot disagree about where a value lives, because there is one place
// that knows.

u32 ReadChoice(edit::ToolParam param, const edit::ElementTools& tools) {
    switch (param) {
    case edit::ToolParam::ExtrudeType:
        return static_cast<u32>(tools.extrudeType);
    case edit::ToolParam::InsetType:
        return static_cast<u32>(tools.insetType);
    case edit::ToolParam::InsetSide:
        return std::min<u32>(tools.insetSide, 2);
    case edit::ToolParam::ExtrudeAim:
        return static_cast<u32>(tools.extrudeAim);
    case edit::ToolParam::ExtrudeWallUv:
        return std::min<u32>(tools.extrudeWallUv, 4);
    case edit::ToolParam::ExtrudeProjectAxis:
        return std::min<u32>(tools.extrudeProjectAxis, 2);
    case edit::ToolParam::EdgeType:
        return std::min<u32>(tools.edgeType, 2);
    case edit::ToolParam::EdgeAim:
        return static_cast<u32>(tools.edgeAim);
    case edit::ToolParam::EdgeEnd:
        return std::min<u32>(tools.edgeEnd, 2);
    case edit::ToolParam::EdgeWallUv:
        return std::min<u32>(tools.edgeWallUv, 4);
    case edit::ToolParam::EdgeProjectAxis:
        return std::min<u32>(tools.edgeProjectAxis, 2);
    case edit::ToolParam::SliceAxis:
        return std::min<u32>(tools.sliceAxis, 2);
    case edit::ToolParam::SliceMode:
        return std::min<u32>(tools.sliceMode, 2);
    case edit::ToolParam::SymmetryRadial:
        return tools.symmetryRadial ? 1u : 0u;
    case edit::ToolParam::SymmetryPlanes:
        return std::min<u32>(tools.symmetryPlanes, 6);
    case edit::ToolParam::SymmetryAround:
        return std::min<u32>(tools.symmetryAround, 2);
    case edit::ToolParam::SymmetryUvs:
        return std::min<u32>(tools.symmetryUvs, 3);
    case edit::ToolParam::SymmetryPivot:
        return std::min<u32>(tools.symmetryPivot, 1);
    case edit::ToolParam::PlanarAxis:
        return std::min<u32>(tools.planarAxis, 5);
    case edit::ToolParam::PlanarThrough:
        return std::min<u32>(tools.planarThrough, 3);
    case edit::ToolParam::DetachTo:
        return std::min<u32>(tools.detachTo, 2);
    case edit::ToolParam::PrimitiveTo:
        return std::min<u32>(tools.primitiveTo, 1);
    case edit::ToolParam::MirrorAxis:
        return std::min<u32>(tools.mirrorAxis, 2);
    case edit::ToolParam::MirrorPivot:
        return std::min<u32>(tools.mirrorPivot, 1);
    case edit::ToolParam::BooleanOp:
        return std::min<u32>(tools.booleanOp, 2);
    case edit::ToolParam::BooleanFaces:
        return std::min<u32>(tools.booleanFaces, 2);
    case edit::ToolParam::ArrayPivot:
        return std::min<u32>(tools.arrayPivot, 1);
    case edit::ToolParam::RelaxKind:
        return static_cast<u32>(tools.shape.relaxKind);
    case edit::ToolParam::ConformWay:
        return static_cast<u32>(tools.shape.conformWay);
    case edit::ToolParam::CircleAxis:
        return static_cast<u32>(tools.shape.circleAxis);
    case edit::ToolParam::CircleFit:
        return static_cast<u32>(tools.shape.circleFit);
    case edit::ToolParam::SolidifySide:
        return static_cast<u32>(tools.shape.solidifySide);
    default:
        return 0;
    }
}

void WriteChoice(edit::ToolParam param, edit::ElementTools& tools, u32 value) {
    switch (param) {
    case edit::ToolParam::ExtrudeType:
        tools.extrudeType = static_cast<edit::ExtrudeKind>(value);
        break;
    case edit::ToolParam::InsetType:
        tools.insetType = static_cast<edit::InsetKind>(value);
        break;
    case edit::ToolParam::InsetSide:
        tools.insetSide = value;
        break;
    case edit::ToolParam::ExtrudeAim:
        tools.extrudeAim = static_cast<edit::ExtrudeAim>(value);
        break;
    case edit::ToolParam::ExtrudeWallUv:
        tools.extrudeWallUv = value;
        break;
    case edit::ToolParam::ExtrudeProjectAxis:
        tools.extrudeProjectAxis = value;
        break;
    case edit::ToolParam::EdgeType:
        tools.edgeType = value;
        break;
    case edit::ToolParam::EdgeAim:
        tools.edgeAim = static_cast<edit::ExtrudeAim>(value);
        break;
    case edit::ToolParam::EdgeEnd:
        tools.edgeEnd = value;
        break;
    case edit::ToolParam::EdgeWallUv:
        tools.edgeWallUv = value;
        break;
    case edit::ToolParam::EdgeProjectAxis:
        tools.edgeProjectAxis = value;
        break;
    case edit::ToolParam::SliceAxis:
        tools.sliceAxis = value;
        break;
    case edit::ToolParam::SliceMode:
        tools.sliceMode = static_cast<u8>(value);
        break;
    case edit::ToolParam::SymmetryRadial:
        tools.symmetryRadial = value != 0;
        break;
    case edit::ToolParam::SymmetryPlanes:
        tools.symmetryPlanes = value;
        break;
    case edit::ToolParam::SymmetryAround:
        tools.symmetryAround = value;
        break;
    case edit::ToolParam::SymmetryUvs:
        tools.symmetryUvs = value;
        break;
    case edit::ToolParam::SymmetryPivot:
        tools.symmetryPivot = value;
        break;
    case edit::ToolParam::PlanarAxis:
        tools.planarAxis = value;
        break;
    case edit::ToolParam::PlanarThrough:
        tools.planarThrough = value;
        break;
    case edit::ToolParam::DetachTo:
        tools.detachTo = value;
        break;
    case edit::ToolParam::PrimitiveTo:
        tools.primitiveTo = value;
        break;
    case edit::ToolParam::MirrorAxis:
        tools.mirrorAxis = value;
        break;
    case edit::ToolParam::MirrorPivot:
        tools.mirrorPivot = value;
        break;
    case edit::ToolParam::BooleanOp:
        tools.booleanOp = value;
        break;
    case edit::ToolParam::BooleanFaces:
        tools.booleanFaces = value;
        break;
    case edit::ToolParam::ArrayPivot:
        tools.arrayPivot = value;
        break;
    case edit::ToolParam::RelaxKind:
        tools.shape.relaxKind = static_cast<edit::RelaxKind>(value);
        break;
    case edit::ToolParam::ConformWay:
        tools.shape.conformWay = static_cast<edit::ConformWay>(value);
        break;
    case edit::ToolParam::CircleAxis:
        edit::ChooseCircleAxis(tools.shape, static_cast<edit::CircleAxis>(value));
        break;
    case edit::ToolParam::CircleFit:
        tools.shape.circleFit = static_cast<edit::CircleFit>(value);
        break;
    case edit::ToolParam::SolidifySide:
        tools.shape.solidifySide = static_cast<edit::SolidifySide>(value);
        break;
    default:
        break;
    }
}

const u32* Int3Of(edit::ToolParam param, const edit::ElementTools& tools) {
    switch (param) {
    case edit::ToolParam::LatticeDivisions:
        return tools.latticeDivisions;
    default:
        return nullptr;
    }
}

u32* Int3Of(edit::ToolParam param, edit::ElementTools& tools) {
    return const_cast<u32*>(Int3Of(param, std::as_const(tools)));
}

i32 ReadInt(edit::ToolParam param, const edit::ElementTools& tools) {
    switch (param) {
    case edit::ToolParam::ConnectSegments:
        return static_cast<i32>(tools.connectSegments);
    case edit::ToolParam::ExtrudeSegments:
        return static_cast<i32>(tools.extrudeSegments);
    case edit::ToolParam::EdgeSegments:
        return static_cast<i32>(tools.edgeSegments);
    case edit::ToolParam::PokeSegments:
        return static_cast<i32>(tools.pokeSegments);
    case edit::ToolParam::InsetCorners:
        return static_cast<i32>(tools.insetCorners);
    case edit::ToolParam::InsetRows:
        return static_cast<i32>(tools.insetRows);
    case edit::ToolParam::DivideSegments:
        return static_cast<i32>(tools.divideSegments);
    case edit::ToolParam::PrimitiveSides:
        return static_cast<i32>(tools.primitiveSides);
    case edit::ToolParam::PrimitiveSegments:
        return static_cast<i32>(tools.primitiveSegments);
    case edit::ToolParam::ChamferSegments:
        return static_cast<i32>(tools.chamferSegments);
    case edit::ToolParam::BridgeSegments:
        return static_cast<i32>(tools.bridgeSegments);
    case edit::ToolParam::BridgeTwist:
        return tools.bridgeTwist;
    case edit::ToolParam::ArrayCount:
        return static_cast<i32>(tools.arrayCount);
    case edit::ToolParam::SymmetryCount:
        return static_cast<i32>(tools.symmetryCount);
    case edit::ToolParam::GridSpan:
        return static_cast<i32>(tools.gridSpan);
    case edit::ToolParam::GridOffset:
        return tools.gridOffset;
    case edit::ToolParam::RelaxPasses:
        return static_cast<i32>(tools.shape.relaxPasses);
    case edit::ToolParam::FlowPasses:
        return static_cast<i32>(tools.shape.flowPasses);
    default:
        return 0;
    }
}

/// Held to what the commands take (mesh_commands.cpp); a slider's end is less.
void WriteInt(edit::ToolParam param, edit::ElementTools& tools, i32 value) {
    switch (param) {
    case edit::ToolParam::ConnectSegments:
        tools.connectSegments = static_cast<u32>(std::clamp(value, 1, 64));
        break;
    case edit::ToolParam::ExtrudeSegments:
        tools.extrudeSegments = static_cast<u32>(std::clamp(value, 1, 64));
        break;
    case edit::ToolParam::EdgeSegments:
        tools.edgeSegments = static_cast<u32>(std::clamp(value, 1, 64));
        break;
    case edit::ToolParam::PokeSegments:
        tools.pokeSegments = static_cast<u32>(std::clamp(value, 1, 64));
        break;
    case edit::ToolParam::InsetCorners:
        tools.insetCorners = static_cast<u32>(std::clamp(value, 0, 16));
        break;
    case edit::ToolParam::InsetRows:
        tools.insetRows = static_cast<u32>(std::clamp(value, 1, 64));
        break;
    case edit::ToolParam::DivideSegments:
        tools.divideSegments = static_cast<u32>(std::clamp(value, 2, 64));
        break;
    case edit::ToolParam::PrimitiveSides:
        tools.primitiveSides = static_cast<u32>(std::clamp(value, 3, 256));
        break;
    case edit::ToolParam::PrimitiveSegments:
        tools.primitiveSegments = static_cast<u32>(std::clamp(value, 1, 256));
        break;
    case edit::ToolParam::ChamferSegments:
        tools.chamferSegments = static_cast<u32>(std::clamp(value, 1, 8));
        break;
    case edit::ToolParam::BridgeSegments:
        tools.bridgeSegments = static_cast<u32>(std::clamp(value, 1, 64));
        break;
    case edit::ToolParam::BridgeTwist:
        tools.bridgeTwist = value;
        break;
    case edit::ToolParam::ArrayCount:
        tools.arrayCount = static_cast<u32>(std::clamp(value, 2, 128));
        break;
    case edit::ToolParam::SymmetryCount:
        tools.symmetryCount = static_cast<u32>(std::clamp(value, 2, 64));
        break;
    case edit::ToolParam::GridSpan:
        tools.gridSpan = static_cast<u32>(std::max(1, value));
        break;
    case edit::ToolParam::GridOffset:
        tools.gridOffset = value;
        break;
    case edit::ToolParam::RelaxPasses:
        tools.shape.relaxPasses = static_cast<u32>(std::clamp(value, 1, static_cast<i32>(edit::kMostShapePasses)));
        break;
    case edit::ToolParam::FlowPasses:
        tools.shape.flowPasses = static_cast<u32>(std::clamp(value, 1, static_cast<i32>(edit::kMostShapePasses)));
        break;
    default:
        break;
    }
}

bool ReadBool(edit::ToolParam param, const edit::ElementTools& tools) {
    switch (param) {
    case edit::ToolParam::SliceKeep:
        return tools.sliceKeepPositive;
    case edit::ToolParam::ExtrudeEven:
        return tools.extrudeEven;
    case edit::ToolParam::EdgeEven:
        return tools.edgeEven;
    case edit::ToolParam::EdgeLevel:
        return tools.edgeLevel;
    case edit::ToolParam::InsetEven:
        return tools.insetEven;
    case edit::ToolParam::InsetRelative:
        return tools.insetRelative;
    case edit::ToolParam::InsetOutset:
        return tools.insetOutset;
    case edit::ToolParam::InsetKeepBorders:
        return tools.insetKeepBorders;
    case edit::ToolParam::InsetClamp:
        return tools.insetClamp;
    case edit::ToolParam::SymmetryFromX:
        return tools.symmetryFrom[0];
    case edit::ToolParam::SymmetryFromY:
        return tools.symmetryFrom[1];
    case edit::ToolParam::SymmetryFromZ:
        return tools.symmetryFrom[2];
    case edit::ToolParam::SymmetryWedges:
        return tools.symmetryWedges;
    case edit::ToolParam::SymmetryBones:
        return tools.symmetryBones;
    case edit::ToolParam::JoinFlagged:
        return tools.joinFlagged;
    case edit::ToolParam::DissolveFlagged:
        return tools.dissolveFlagged;
    case edit::ToolParam::CleanVertices:
        return tools.cleanVertices;
    case edit::ToolParam::MirrorCopy:
        return tools.mirrorCopy;
    case edit::ToolParam::MirrorBones:
        return tools.mirrorBones;
    case edit::ToolParam::PlanarEachPart:
        return tools.planarEachPart;
    case edit::ToolParam::ChamferOpen:
        return tools.chamferOpen;
    case edit::ToolParam::BooleanCloseCut:
        return tools.booleanCloseCut;
    case edit::ToolParam::BooleanKeepOperands:
        return tools.booleanKeepOperands;
    case edit::ToolParam::RelaxHold:
        return tools.shape.relaxHoldBorders;
    case edit::ToolParam::FlowHold:
        return tools.shape.flowHoldBorders;
    case edit::ToolParam::StraightenEven:
        return tools.shape.straightenEven;
    case edit::ToolParam::CircleOneAxis:
        return tools.shape.circleOneAxis;
    case edit::ToolParam::CircleOneRadius:
        return tools.shape.circleOneRadius;
    case edit::ToolParam::CircleFlatten:
        return tools.shape.circleFlatten;
    case edit::ToolParam::CircleEven:
        return tools.shape.circleEven;
    case edit::ToolParam::SolidifyEven:
        return tools.shape.solidifyEven;
    default:
        return false;
    }
}

void WriteBool(edit::ToolParam param, edit::ElementTools& tools, bool value) {
    switch (param) {
    case edit::ToolParam::SliceKeep:
        tools.sliceKeepPositive = value;
        break;
    case edit::ToolParam::ExtrudeEven:
        tools.extrudeEven = value;
        break;
    case edit::ToolParam::EdgeEven:
        tools.edgeEven = value;
        break;
    case edit::ToolParam::EdgeLevel:
        tools.edgeLevel = value;
        break;
    case edit::ToolParam::InsetEven:
        tools.insetEven = value;
        break;
    case edit::ToolParam::InsetRelative:
        tools.insetRelative = value;
        break;
    case edit::ToolParam::InsetOutset:
        tools.insetOutset = value;
        break;
    case edit::ToolParam::InsetKeepBorders:
        tools.insetKeepBorders = value;
        break;
    case edit::ToolParam::InsetClamp:
        tools.insetClamp = value;
        break;
    case edit::ToolParam::SymmetryFromX:
        tools.symmetryFrom[0] = value;
        break;
    case edit::ToolParam::SymmetryFromY:
        tools.symmetryFrom[1] = value;
        break;
    case edit::ToolParam::SymmetryFromZ:
        tools.symmetryFrom[2] = value;
        break;
    case edit::ToolParam::SymmetryWedges:
        tools.symmetryWedges = value;
        break;
    case edit::ToolParam::SymmetryBones:
        tools.symmetryBones = value;
        break;
    case edit::ToolParam::JoinFlagged:
        tools.joinFlagged = value;
        break;
    case edit::ToolParam::DissolveFlagged:
        tools.dissolveFlagged = value;
        break;
    case edit::ToolParam::CleanVertices:
        tools.cleanVertices = value;
        break;
    case edit::ToolParam::MirrorCopy:
        tools.mirrorCopy = value;
        break;
    case edit::ToolParam::MirrorBones:
        tools.mirrorBones = value;
        break;
    case edit::ToolParam::PlanarEachPart:
        tools.planarEachPart = value;
        break;
    case edit::ToolParam::ChamferOpen:
        tools.chamferOpen = value;
        break;
    case edit::ToolParam::BooleanCloseCut:
        tools.booleanCloseCut = value;
        break;
    case edit::ToolParam::BooleanKeepOperands:
        tools.booleanKeepOperands = value;
        break;
    case edit::ToolParam::RelaxHold:
        tools.shape.relaxHoldBorders = value;
        break;
    case edit::ToolParam::FlowHold:
        tools.shape.flowHoldBorders = value;
        break;
    case edit::ToolParam::StraightenEven:
        tools.shape.straightenEven = value;
        break;
    case edit::ToolParam::CircleOneAxis:
        tools.shape.circleOneAxis = value;
        break;
    case edit::ToolParam::CircleOneRadius:
        tools.shape.circleOneRadius = value;
        break;
    case edit::ToolParam::CircleFlatten:
        tools.shape.circleFlatten = value;
        break;
    case edit::ToolParam::CircleEven:
        tools.shape.circleEven = value;
        break;
    case edit::ToolParam::SolidifyEven:
        tools.shape.solidifyEven = value;
        break;
    default:
        break;
    }
}

f32 ReadFloat(edit::ToolParam param, const edit::ElementTools& tools) {
    switch (param) {
    case edit::ToolParam::WeldThreshold:
        return tools.weldThreshold;
    case edit::ToolParam::ExtrudeTaper:
        return tools.extrudeTaper;
    case edit::ToolParam::ExtrudeTwist:
        return tools.extrudeTwist;
    case edit::ToolParam::ExtrudeBend:
        return tools.extrudeBend;
    case edit::ToolParam::EdgeAngle:
        return tools.edgeAngle;
    case edit::ToolParam::EdgeCurl:
        return tools.edgeCurl;
    case edit::ToolParam::EdgeTaper:
        return tools.edgeTaper;
    case edit::ToolParam::EdgeTwist:
        return tools.edgeTwist;
    case edit::ToolParam::EdgeBend:
        return tools.edgeBend;
    case edit::ToolParam::PokeTaper:
        return tools.pokeTaper;
    case edit::ToolParam::PokeTwist:
        return tools.pokeTwist;
    case edit::ToolParam::PokeBend:
        return tools.pokeBend;
    case edit::ToolParam::InsetDepth:
        return tools.insetDepth;
    case edit::ToolParam::InsetEdgeDepth:
        return tools.insetEdgeDepth;
    case edit::ToolParam::JoinFaceAngle:
        return tools.joinFaceAngle;
    case edit::ToolParam::JoinShapeAngle:
        return tools.joinShapeAngle;
    case edit::ToolParam::DissolveAngle:
        return tools.dissolveAngle;
    case edit::ToolParam::PlanarStrength:
        return tools.planarStrength;
    case edit::ToolParam::SymmetryWeld:
        return tools.symmetryWeld;
    case edit::ToolParam::BridgeTaper:
        return tools.bridgeTaper;
    case edit::ToolParam::BevelHeight:
        return tools.bevelHeight;
    case edit::ToolParam::BevelOutline:
        return tools.bevelOutline;
    case edit::ToolParam::ArrayRotation:
        return tools.arrayRotation;
    case edit::ToolParam::ArrayScale:
        return tools.arrayScale;
    case edit::ToolParam::StitchMeet:
        return tools.stitchMeet;
    case edit::ToolParam::ConformOffset:
        return tools.shape.conformOffset;
    case edit::ToolParam::CircleStrength:
        return tools.shape.circleStrength;
    case edit::ToolParam::CircleRotation:
        return tools.shape.circleRotation;
    default:
        return 0.0f;
    }
}

Vector3f ReadFloat3(edit::ToolParam param, const edit::ElementTools& tools) {
    switch (param) {
    case edit::ToolParam::PrimitiveSize:
        return tools.primitiveSize;
    case edit::ToolParam::ArrayOffset:
        return tools.arrayOffset;
    case edit::ToolParam::PokeOffset:
        return tools.pokeOffset;
    default:
        return {};
    }
}

void WriteFloat3(edit::ToolParam param, edit::ElementTools& tools, const Vector3f& value, f32 least) {
    const Vector3f held{std::max(value.x, least), std::max(value.y, least), std::max(value.z, least)};
    switch (param) {
    case edit::ToolParam::PrimitiveSize:
        tools.primitiveSize = held;
        break;
    case edit::ToolParam::ArrayOffset:
        tools.arrayOffset = held;
        break;
    case edit::ToolParam::PokeOffset:
        tools.pokeOffset = held;
        break;
    default:
        break;
    }
}

void WriteFloat(edit::ToolParam param, edit::ElementTools& tools, f32 value) {
    switch (param) {
    case edit::ToolParam::WeldThreshold:
        tools.weldThreshold = std::max(value, 0.0f);
        break;
    case edit::ToolParam::ExtrudeTaper:
        tools.extrudeTaper = std::clamp(value, -0.95f, 4.0f);
        break;
    case edit::ToolParam::ExtrudeTwist:
        tools.extrudeTwist = std::clamp(value, -720.0f, 720.0f);
        break;
    case edit::ToolParam::ExtrudeBend:
        tools.extrudeBend = std::clamp(value, -180.0f, 180.0f);
        break;
    case edit::ToolParam::EdgeAngle:
        tools.edgeAngle = std::clamp(value, -180.0f, 180.0f);
        break;
    case edit::ToolParam::EdgeCurl:
        tools.edgeCurl = std::clamp(value, -360.0f, 360.0f);
        break;
    case edit::ToolParam::EdgeTaper:
        tools.edgeTaper = std::clamp(value, -0.95f, 4.0f);
        break;
    case edit::ToolParam::EdgeTwist:
        tools.edgeTwist = std::clamp(value, -720.0f, 720.0f);
        break;
    case edit::ToolParam::EdgeBend:
        tools.edgeBend = std::clamp(value, -180.0f, 180.0f);
        break;
    case edit::ToolParam::PokeTaper:
        tools.pokeTaper = std::clamp(value, -0.95f, 4.0f);
        break;
    case edit::ToolParam::PokeTwist:
        tools.pokeTwist = std::clamp(value, -720.0f, 720.0f);
        break;
    case edit::ToolParam::PokeBend:
        tools.pokeBend = std::clamp(value, -180.0f, 180.0f);
        break;
    case edit::ToolParam::InsetDepth:
        tools.insetDepth = value;
        break;
    case edit::ToolParam::InsetEdgeDepth:
        tools.insetEdgeDepth = value;
        break;
    case edit::ToolParam::JoinFaceAngle:
        tools.joinFaceAngle = value;
        break;
    case edit::ToolParam::JoinShapeAngle:
        tools.joinShapeAngle = value;
        break;
    case edit::ToolParam::DissolveAngle:
        tools.dissolveAngle = value;
        break;
    case edit::ToolParam::PlanarStrength:
        tools.planarStrength = std::clamp(value, 1.0f, 100.0f);
        break;
    case edit::ToolParam::SymmetryWeld:
        tools.symmetryWeld = std::clamp(value, 0.0f, 5.0f);
        break;
    case edit::ToolParam::BridgeTaper:
        tools.bridgeTaper = std::clamp(value, -0.95f, 2.0f);
        break;
    case edit::ToolParam::BevelHeight:
        tools.bevelHeight = value;
        break;
    case edit::ToolParam::BevelOutline:
        tools.bevelOutline = std::max(value, 0.0f);
        break;
    case edit::ToolParam::ArrayRotation:
        tools.arrayRotation = std::clamp(value, -360.0f, 360.0f);
        break;
    case edit::ToolParam::ArrayScale:
        tools.arrayScale = std::clamp(value, 0.01f, 10.0f);
        break;
    case edit::ToolParam::StitchMeet:
        tools.stitchMeet = std::clamp(value, 0.0f, 1.0f);
        break;
    case edit::ToolParam::ConformOffset:
        tools.shape.conformOffset = value;
        break;
    case edit::ToolParam::CircleStrength:
        tools.shape.circleStrength = std::clamp(value, 0.0f, 100.0f);
        break;
    case edit::ToolParam::CircleRotation:
        tools.shape.circleRotation = std::clamp(value, -180.0f, 180.0f);
        break;
    default:
        break;
    }
}

// ---- A number back where it starts ---------------------------------------------
//
// The default is a fresh `ElementTools`'s: the one place every field starts
// from, so a reset cannot drift from what a first use gets.

const edit::ElementTools& Defaults() {
    static const edit::ElementTools fresh{};
    return fresh;
}

/// The kinds a drag takes off their default with no quick way back. A checkbox
/// or a choice is one click from it already.
bool Resettable(edit::FieldKind kind) {
    return kind == edit::FieldKind::Float || kind == edit::FieldKind::Float3 || kind == edit::FieldKind::Int ||
           kind == edit::FieldKind::Int3;
}

bool AtDefault(const edit::ToolField& field, const edit::ElementTools& tools) {
    switch (field.kind) {
    case edit::FieldKind::Float:
        return ReadFloat(field.param, tools) == ReadFloat(field.param, Defaults());
    case edit::FieldKind::Float3: {
        const Vector3f now = ReadFloat3(field.param, tools);
        const Vector3f fresh = ReadFloat3(field.param, Defaults());
        return now.x == fresh.x && now.y == fresh.y && now.z == fresh.z;
    }
    case edit::FieldKind::Int:
        return ReadInt(field.param, tools) == ReadInt(field.param, Defaults());
    case edit::FieldKind::Int3: {
        const u32* now = Int3Of(field.param, tools);
        const u32* fresh = Int3Of(field.param, Defaults());
        return !now || !fresh || std::equal(now, now + 3, fresh);
    }
    default:
        return true;
    }
}

void ResetToDefault(const edit::ToolField& field, edit::ElementTools& tools) {
    switch (field.kind) {
    case edit::FieldKind::Float:
        WriteFloat(field.param, tools, ReadFloat(field.param, Defaults()));
        break;
    case edit::FieldKind::Float3:
        WriteFloat3(field.param, tools, ReadFloat3(field.param, Defaults()), field.low);
        break;
    case edit::FieldKind::Int:
        WriteInt(field.param, tools, ReadInt(field.param, Defaults()));
        break;
    case edit::FieldKind::Int3: {
        u32* counts = Int3Of(field.param, tools);
        const u32* fresh = Int3Of(field.param, Defaults());
        if (counts && fresh)
            std::copy(fresh, fresh + 3, counts);
        break;
    }
    default:
        break;
    }
}

/// The square between a number and its label. Drawn at the default too, dimmed
/// and inert, so the row never changes shape under the pointer.
bool ResetButton(bool atDefault) {
    const f32 side = ImGui::GetFrameHeight();
    ImGui::BeginDisabled(atDefault);
    const bool pressed = ui::SoftButton("##reset", ImVec2(side, side));
    ImGui::EndDisabled();
    const ImVec2 lo = ImGui::GetItemRectMin();
    const ImVec2 hi = ImGui::GetItemRectMax();
    ui::DrawIcon(ImGui::GetWindowDrawList(), ui::Icon::Undo, ImVec2((lo.x + hi.x) * 0.5f, (lo.y + hi.y) * 0.5f),
                 ui::IconSmall(), ui::SoftButtonPaint());
    return pressed && !atDefault;
}

} // namespace

ToolFieldEdit BuildToolFields(std::span<const edit::ToolField> fields, edit::ElementTools& tools,
                              const AmountRange& amount) {
    ToolFieldEdit result;
    const f32 inner = ImGui::GetStyle().ItemInnerSpacing.x;
    for (const edit::ToolField& field : fields) {
        // Two tools' fields can share a label -- Chamfer's Segments and
        // Connect's are both "Segments" -- so the param is the id.
        ImGui::PushID(static_cast<i32>(field.param));
        ImGui::BeginDisabled(!field.built);
        // A number's reset goes between it and its label: the widget is drawn
        // unlabelled and narrower by the button, so the labels keep one column.
        const bool resettable = Resettable(field.kind);
        const char* label = resettable ? "##value" : T(field.label);
        if (resettable)
            ImGui::SetNextItemWidth(
                std::max(ImGui::CalcItemWidth() - ImGui::GetFrameHeight() - inner, ImGui::GetFrameHeight()));
        bool moved = false;
        switch (field.kind) {
        case edit::FieldKind::Amount: {
            f32 value = amount.value;
            const char* format = field.format ? field.format : "%.3f";
            moved = Bounded(amount) ? ui::SliderFloat(label, &value, amount.low, amount.high, format)
                                    : ui::DragFloat(label, &value, amount.speed > 0.0f ? amount.speed : 0.01f,
                                                    amount.low, amount.high, format);
            // Carried whether or not this frame moved it: the release below
            // names the field it deactivated, and a zero left here then read as
            // an amount of zero -- letting go of the slider snapped the gesture
            // back to nothing.
            result.amount = value;
            if (moved)
                result.param = field.param;
            break;
        }
        case edit::FieldKind::Float: {
            f32 value = ReadFloat(field.param, tools);
            const char* format = field.format ? field.format : (field.step > 0.0f ? "%.3f" : "%.0f");
            moved = field.step > 0.0f
                        ? ui::DragFloat(label, &value, field.step, field.low, field.high, format)
                        : ui::SliderFloat(label, &value, field.low, field.high, format);
            if (moved) {
                WriteFloat(field.param, tools, value);
                result.param = field.param;
            }
            break;
        }
        case edit::FieldKind::Float3: {
            // Three in one row: the label is the row's, so the axes read as one
            // size rather than as three unrelated numbers.
            Vector3f value = ReadFloat3(field.param, tools);
            const char* format = field.format ? field.format : "%.3f";
            if (ui::DragFloat3(label, &value.x, std::max(field.step, 0.001f), field.low,
                               field.high, format)) {
                WriteFloat3(field.param, tools, value, field.low);
                result.param = field.param;
                moved = true;
            }
            break;
        }
        case edit::FieldKind::Int: {
            i32 value = ReadInt(field.param, tools);
            if (ui::SliderInt(label, &value, static_cast<i32>(field.low),
                              static_cast<i32>(field.high))) {
                WriteInt(field.param, tools, value);
                result.param = field.param;
                moved = true;
            }
            break;
        }
        case edit::FieldKind::Int3: {
            // One count per axis in one row, as a size is three numbers.
            u32* counts = Int3Of(field.param, tools);
            i32 value[3] = {counts ? static_cast<i32>(counts[0]) : 0, counts ? static_cast<i32>(counts[1]) : 0,
                            counts ? static_cast<i32>(counts[2]) : 0};
            if (counts && ui::SliderInt3(label, value, static_cast<i32>(field.low),
                                         static_cast<i32>(field.high))) {
                for (u32 a = 0; a < 3; ++a)
                    counts[a] = static_cast<u32>(std::clamp(value[a], static_cast<i32>(field.low),
                                                            static_cast<i32>(field.high)));
                result.param = field.param;
                moved = true;
            }
            break;
        }
        case edit::FieldKind::Press:
            // The press is the whole edit, released as it is made.
            if (ImGui::Button(label)) {
                result.param = field.param;
                result.released = true;
                moved = true;
            }
            break;
        case edit::FieldKind::Bool: {
            bool value = ReadBool(field.param, tools);
            if (ImGui::Checkbox(label, &value)) {
                WriteBool(field.param, tools, value);
                result.param = field.param;
                // A checkbox has no drag to let go of: it is released at once,
                // so a re-planning one re-plans on the click.
                result.released = true;
                moved = true;
            }
            break;
        }
        case edit::FieldKind::Choice: {
            const u32 current = ReadChoice(field.param, tools);
            const char* preview = current < field.choices.size() ? T(field.choices[current]) : "";
            if (ImGui::BeginCombo(label, preview)) {
                for (u32 i = 0; i < field.choices.size(); ++i)
                    if (ImGui::Selectable(T(field.choices[i]), i == current) && i != current) {
                        WriteChoice(field.param, tools, i);
                        result.param = field.param;
                        result.released = true;
                        moved = true;
                    }
                ImGui::EndCombo();
            }
            break;
        }
        }
        // The widget's own state, read before the reset and the label are
        // the last item.
        const bool deactivated = ImGui::IsItemDeactivatedAfterEdit();
        const bool held = ImGui::IsItemActive();
        bool pointed = ImGui::IsItemHovered(ImGuiHoveredFlags_AllowWhenDisabled);
        bool onReset = false;
        if (resettable) {
            ImGui::SameLine(0.0f, inner);
            // A press, let go as it is made, so a re-planning field re-plans on it.
            if (ResetButton(AtDefault(field, tools))) {
                ResetToDefault(field, tools);
                result.param = field.param;
                result.released = true;
                moved = true;
            }
            onReset = ImGui::IsItemHovered(ImGuiHoveredFlags_AllowWhenDisabled);
            ImGui::SameLine(0.0f, inner);
            ImGui::TextUnformatted(T(field.label));
            pointed = pointed || ImGui::IsItemHovered(ImGuiHoveredFlags_AllowWhenDisabled);
        }
        // A slider or a drag re-plans when it is let go, never per pixel
        // (§5.4): one rebuild for the gesture, not one for every frame the
        // mouse was down.
        if (deactivated) {
            result.released = true;
            if (result.param == edit::ToolParam::None)
                result.param = field.param;
        }
        if (result.param == field.param)
            result.replans = field.replans;
        // Held or merely pointed at: either says the hand is on this control.
        result.hovered = result.hovered || held || pointed || onReset;
        ImGui::EndDisabled();
        // An unbuilt field says so where the pointer already is, rather than
        // leaving the user to wonder why it will not move (§7.4).
        const char* tip = !field.built ? "edit.mesh.refused.not_built_yet"
                          : onReset    ? "edit.mesh.tool.reset.tip"
                                       : field.tip;
        if (tip && (pointed || onReset))
            ImGui::SetTooltip("%s", T(tip));
        ImGui::PopID();
        (void)moved;
    }
    return result;
}

ImVec2 PlaceBeside(ImVec2 at, f32 gap, ImVec2 size, ImVec2 viewMin, ImVec2 viewMax) {
    const f32 margin = ImGui::GetFontSize() * 0.5f;
    const ImVec2 lo(viewMin.x + margin, viewMin.y + margin);
    const ImVec2 hi(std::max(lo.x, viewMax.x - margin - size.x), std::max(lo.y, viewMax.y - margin - size.y));
    const f32 right = at.x + gap;
    const f32 left = at.x - gap - size.x;
    const bool wantsRight = at.x < viewMin.x + (viewMax.x - viewMin.x) * 0.6f;
    const f32 x = wantsRight ? (right > hi.x && left >= lo.x ? left : right)
                             : (left < lo.x && right <= hi.x ? right : left);
    return ImVec2(std::floor(std::clamp(x, lo.x, hi.x)), std::floor(std::clamp(at.y - size.y * 0.5f, lo.y, hi.y)));
}

void ToolCaddy::Open(edit::ToolId tool, ImVec2 at, f32 clear) {
    // The same tool again -- a second press, a re-plan -- leaves the box where
    // the user dragged it. A different tool is a different thing being held, so
    // it comes back to the pointer.
    if (tool != tool_ || !fields_.empty()) {
        at_ = at;
        // A whole mesh selected would push the box off the screen: past this
        // much, standing further clear buys nothing.
        clear_ = std::clamp(clear, 0.0f, 160.0f);
        place_ = kPlaceFrames;
    }
    tool_ = tool;
    fields_.clear();
    titleKey_ = nullptr;
}

void ToolCaddy::Open(std::span<const edit::ToolField> fields, const char* titleKey, ImVec2 at,
                     f32 clear) {
    // Same rule as a tool's: the same box again stays where it was dragged to,
    // a different one comes back to the pointer. The key is the identity,
    // because the rows themselves change as the command's own state does.
    const bool same = titleKey_ != nullptr && titleKey != nullptr &&
                      std::strcmp(titleKey_, titleKey) == 0;
    if (!same) {
        at_ = at;
        clear_ = std::clamp(clear, 0.0f, 160.0f);
        place_ = kPlaceFrames;
    }
    tool_ = edit::ToolId::None;
    fields_.assign(fields.begin(), fields.end());
    titleKey_ = titleKey;
}

ToolCaddy::Outcome ToolCaddy::Build(edit::MeshLevel level, edit::ElementTools& tools,
                                    const AmountRange& amount, const std::string& refusal, const char* note,
                                    const std::function<void()>& rows, bool noteLate) {
    Outcome outcome;
    if (!IsOpen())
        return outcome;
    // A tool's rows are asked for per frame, because the level and the tool's
    // own state decide them; a named list is the caller's, held as given.
    std::vector<edit::ToolField> resolved;
    if (fields_.empty())
        resolved = edit::FieldsOf(tool_, level, tools);
    const std::span<const edit::ToolField> fields =
        fields_.empty() ? std::span<const edit::ToolField>(resolved) : std::span<const edit::ToolField>(fields_);
    // §3's rule, kept here rather than trusted to every caller: a tool with
    // nothing to set never shows a box.
    if (fields.empty()) {
        Close();
        return outcome;
    }
    // The title is the tool's own name, and the id behind `###` is fixed: the
    // window keeps the place the user dragged it to when the tool changes.
    char title[160];
    std::snprintf(title, sizeof(title), "%s###toolcaddy",
                  T(titleKey_ != nullptr ? titleKey_ : edit::ToolNameKey(tool_)));
    if (place_ > 0) {
        // Beside the selection, not over it: the handle and the numbers for it
        // have to be on screen together, which they are not if the box lands on
        // the thing being dragged.
        ImGuiWindow* window = ImGui::FindWindowByName(title);
        if (window && place_ == kPlaceFrames)
            window->HiddenFramesCannotSkipItems = 2; // Begin takes one off before it reads it.
        ImGui::SetNextWindowPos(PlaceBeside(at_, clear_ + ImGui::GetFontSize() * 1.5f,
                                            window ? ImGui::CalcWindowNextAutoFitSize(window) : ImVec2(0.0f, 0.0f),
                                            viewMin_, viewMax_),
                                ImGuiCond_Always);
        --place_;
    }
    // No focus and no nav focus: the keys stay the viewport's, so Enter and Esc
    // keep meaning Apply and Cancel while the box is up (§5.2).
    constexpr ImGuiWindowFlags kFlags = ImGuiWindowFlags_NoCollapse | ImGuiWindowFlags_NoSavedSettings |
                                        ImGuiWindowFlags_AlwaysAutoResize |
                                        ImGuiWindowFlags_NoFocusOnAppearing | ImGuiWindowFlags_NoNavFocus |
                                        ImGuiWindowFlags_NoDocking;
    if (ImGui::Begin(title, nullptr, kFlags)) {
        outcome.hovered = ImGui::IsWindowHovered(ImGuiHoveredFlags_ChildWindows);
        ImGui::PushItemWidth(ImGui::GetFontSize() * 7.0f);
        outcome.edit = BuildToolFields(fields, tools, amount);
        ImGui::PopItemWidth();
        if (rows)
            rows();
        // §5.6's sentence, and the counts line, where the tool is rather than
        // across the screen.
        if (!refusal.empty())
            ui::WrappedText(refusal.c_str());
        if (note) {
            const ui::StaleDim dim(noteLate);
            ImGui::TextDisabled("%s", note);
        }
        ImGui::Separator();
        outcome.apply = ImGui::Button(T("edit.mesh.tool.apply"));
        if (ImGui::IsItemHovered())
            ui::Tooltip(hotkeys::KeysLine(hotkeys::Hotkey::Apply).c_str());
        ImGui::SameLine();
        // 3ds Max's caddy "+": apply, then start the same tool on what it made.
        outcome.repeat = ImGui::Button("+");
        if (ImGui::IsItemHovered())
            ui::Tooltip(hotkeys::WithKeys(T("edit.mesh.tool.repeat.tip"), hotkeys::Hotkey::ApplyRepeat).c_str());
        ImGui::SameLine();
        outcome.cancel = ImGui::Button(T("edit.mesh.tool.cancel"));
        if (ImGui::IsItemHovered())
            ui::Tooltip(hotkeys::KeysLine(hotkeys::Hotkey::Cancel).c_str());
    }
    ImGui::End();
    return outcome;
}

} // namespace whiteout::flakes

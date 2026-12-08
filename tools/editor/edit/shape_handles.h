#pragma once

// ============================================================================
// The handles a node's body is sized by in the Nodes view
// (EDIT_MODE_RIGGING_DESIGN.md §10): where each one stands on the body the
// view draws (node_shapes.h), which of the node's values a drag along it
// writes, and the drag itself, live and then one undo step.
//
// Device-free: `ShapeHandlesTool` (ui/services/shape_handles_tool.h) projects,
// picks and draws them, and `shape_handles_test` drives these.
// ============================================================================

#include "edit/bone_display.h"
#include "edit/node_edits.h"
#include "whiteout/flakes/types.h"

#include <whiteout/models/wem/nodes/tree.h>

#include <optional>
#include <span>
#include <utility>
#include <vector>

namespace whiteout::flakes::edit {

namespace wem = ::whiteout::models::wem;

/// What a handle drags: the field of the Edit tab it writes.
enum class ShapeValue : u8 {
    BoneWidth,     ///< `display.width`, half across the body.
    BoneHeight,    ///< `display.height`.
    BoneTip,       ///< The end of a body no single linked child ends (`display.tip`): its
                   ///< length out along it, and aside, its turn about the joint.
    BoneChild,     ///< The linked child, moved alone along the bone (Rigging's move).
    HelperWidth,   ///< `display.helper.width`, end to end.
    HelperLength,  ///< `display.helper.length`.
    HelperHeight,  ///< `display.helper.height`.
    HelperArea,    ///< A square's corner: its width, and its length second.
    HelperInner,   ///< A star's inner radius, a share of its outer one.
    ColliderMin,   ///< A collider's `box.minimum` on axis `index`.
    ColliderMax,   ///< Its `box.maximum`.
    ColliderRadius, ///< `sphere.radius`: a sphere's, a cylinder's, a capsule's.
    CylinderBase,  ///< A cylinder's base centre, out along its axis: its length.
    CylinderTop,   ///< Its top centre, the same way.
    CapsuleHeight, ///< A capsule's `height`.
    HitRadius,     ///< A hit test's `sizeX` (round shapes).
    HitLength,     ///< A hit test tube's `sizeY`, end to end.
    HitHalf,       ///< A hit test box's half size along model axis `index`.
    VolumeRadius,  ///< The same three on an attachment's volume `index`.
    VolumeLength,
    VolumeHalf,    ///< `index` packs the volume and the axis (`volume * 3 + axis`).
    EmitterWidth,  ///< A particle emitter 2's `width`, along its node's Y.
    EmitterLength, ///< Its `length`, along X.
    EmitterArea,   ///< A corner: its length, and its width second.
    RibbonAbove,   ///< A Warcraft III ribbon's `heightAbove`.
    RibbonBelow,   ///< Its `heightBelow`.
    Sc2RibbonSize, ///< A StarCraft II trail's Size (`sizeAnimation`'s rest).
};

/// A handle: what it drags, where it stands and how a drag along it moves the
/// value. Everything spatial is in the frames' space (render space, in the
/// view).
struct ShapeHandle {
    ShapeValue value = ShapeValue::BoneWidth;
    /// A collider's or a hit test's axis; an attachment's volume (and axis).
    u32 index = 0;
    Vector3f at{0, 0, 0};
    /// The way the value grows, unit, and how much it grows per unit of
    /// travel along it (signed: a collider's minimum falls as its face goes out).
    Vector3f along{0, 0, 1};
    f32 perUnit = 1.0f;
    /// A corner's second value: its way and rate. Zero rate for a handle of one.
    Vector3f across{0, 0, 0};
    f32 perUnitAcross = 0.0f;
    /// A tip's way aside, unit, in the frame its `display.tip` is kept in.
    Vector3f tipAside{0, 0, 0};
    /// The values the handle stands for now, as drawn: a drag starts from them.
    f32 current = 0.0f;
    f32 second = 0.0f;
    /// Draws its value on both sides of the node: the readout's half the story.
    bool centred = false;

    /// Travels in a plane: a corner, or a tip that turns.
    bool Planar() const {
        return perUnitAcross != 0.0f;
    }
    /// Sizes two ways at once: drawn square, and Shift keeps its ratio.
    bool Corner() const {
        return Planar() && value != ShapeValue::BoneTip;
    }
};

/// One node as the view drew it this frame.
struct BodyFrame {
    Matrix44f frame = Matrix44f::identity();
    /// The world size of one marker unit, and of one pixel, at the node.
    f32 unit = 1.0f;
    f32 pixel = 0.0f;
    bool drawn = false;
    /// Drawn as the helper a profile writes it as (`NodeShapeFrame::placement`).
    bool placement = false;
};

/// @p node's handles, where @p frames (one per tree node) drew its body: none
/// for a kind or a shape the view does not size (§10's last rule), nor one
/// seen end on along @p forward, the view's way in.
std::vector<ShapeHandle> ShapeHandlesOf(const wem::NodeTree& tree, u32 node, std::span<const BodyFrame> frames,
                                        const Vector3f& forward);

/// How far the ray passes along @p handle's way from where it stood, and a
/// corner's along its second way, in its plane: what a drag is measured in.
/// None where the ray runs along the way or the plane.
std::optional<std::pair<f32, f32>> ShapeTravel(const ShapeHandle& handle, const Vector3f& rayOrigin,
                                               const Vector3f& rayDir);

/// What a readout calls @p handle's values: the Edit tab's own labels, as
/// catalog keys (a corner's second, or null), and the axis a collider's
/// corner is on (null for none).
struct ShapeNames {
    const char* first = nullptr;
    const char* second = nullptr;
    const char* axis = nullptr;
};
ShapeNames ShapeNamesOf(const ShapeHandle& handle);

/// What a finished drag leaves: one of three entries, or none when it ended
/// where it began.
struct ShapeEntry {
    std::optional<DisplayEdit> display;
    std::optional<NodePropsEdit> props;
    std::optional<NodeRestEdit> rest;
};

/**
 * @brief One drag of one handle: the node's values captured on the press,
 *        written live as the pointer moves, and paired into one entry on
 *        release (§10).
 *
 * A display value writes the record (`DisplayEdit`), a payload value the
 * payload (`NodePropsEdit`, a hit test's shape mirrored after its record),
 * and a linked bone's end moves its child alone, as Rigging's move does
 * (`NodeRestEdit`).
 */
class ShapeGesture {
public:
    ShapeGesture(const wem::NodeTree& tree, u32 node, const ShapeHandle& handle);

    /// The values the drag has reached, clamped as the Edit tab clamps them,
    /// written to @p tree. A corner's second in @p second.
    void Set(wem::NodeTree& tree, f32 value, f32 second);
    /// The values written last: a tip's length, and the degrees it turned.
    std::pair<f32, f32> Values() const {
        return {value_, second_};
    }
    /// Back to the press.
    void Cancel(wem::NodeTree& tree);
    /// The entry the drag leaves.
    ShapeEntry Finish(const wem::NodeTree& tree);

    u32 Node() const {
        return node_;
    }
    const ShapeHandle& Handle() const {
        return handle_;
    }

private:
    u32 node_ = wem::kInvalidNode;
    ShapeHandle handle_;
    f32 value_ = 0.0f;
    f32 second_ = 0.0f;
    enum class Writes : u8 { Display, Props, Rest } writes_ = Writes::Display;
    DisplayRecords display_;
    NodeProps props_;
    std::vector<NodeRestState> rests_;
    RigMove move_;
    /// A linked bone's way out to its child, document space, unit.
    Vector3f childAxis_{0, 0, 1};
};

} // namespace whiteout::flakes::edit

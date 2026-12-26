#pragma once

// ============================================================================
// A model as a game binds a face rig's bones to it, and a rig bone's rest on
// it: what the editor hands the face library to fit a face, or carry it to
// another model (face_fit.h). Plain data, with no FrostFace type, so the
// editor's own layer builds it without linking the library.
// ============================================================================

#include "whiteout/flakes/types.h"

#include <array>
#include <optional>
#include <string>
#include <string_view>
#include <vector>

namespace whiteout::flakes::face {

/// A frame as `BPOS` stores it: a row-major 3x3, then a position. Row
/// vectors: each row an axis's image.
using BindFrame = std::array<f32, 12>;
inline constexpr BindFrame kIdentityFrame{1, 0, 0, 0, 1, 0, 0, 0, 1, 0, 0, 0};
inline constexpr u32 kNoNode = 0xFFFFFFFFu;

/// A bone's transform under its parent, as a face rig states one.
struct BoneLocal {
    Vector3f position{0.0f, 0.0f, 0.0f};
    Quaternion rotation{0.0f, 0.0f, 0.0f, 1.0f};
    Vector3f scale{1.0f, 1.0f, 1.0f};
};

/// A model node as the game binds a rig bone to it.
struct BindNode {
    std::string name;
    u32 parent = kNoNode; ///< Index into `BindModel::nodes`; parents come first.
    BindFrame bind = kIdentityFrame;
    /// The frame the model's own actor was last fitted at, where the model
    /// remembers one.
    std::optional<BindFrame> fitted;
    /// What the node is known by across a rename (an `.mdx` object id); -1
    /// for none.
    i64 id = -1;
    /// False for a node no face can name: Warcraft III looks a rig's bones up
    /// among the model's bone records alone.
    bool nameable = true;
    /// Where the bone stands with nothing keyed, when its file says so apart
    /// from the bind (StarCraft II's BONE values), in its game's own terms.
    std::optional<BoneLocal> unkeyed;
};

struct BindModel {
    std::vector<BindNode> nodes;
    /// The model's own axes and unit in the space its frames are given in:
    /// what a root node hangs from. The identity but for a model of the other
    /// game, or of another size, that a face crosses to (`ModelSpaceOf`).
    BindFrame space = kIdentityFrame;

    /// The first node named @p name, as the game looks one up; or kNoNode.
    u32 Find(std::string_view name) const {
        for (u32 n = 0; n < nodes.size(); ++n)
            if (nodes[n].name == name)
                return n;
        return kNoNode;
    }
};

/// Which game's frames a model's nodes are given in: where its mesh is bound to
/// each, Warcraft III's `BPOS` or the inverse of StarCraft II's `IREF`. A face
/// rig's transforms are in its game's (FrostFace's WFD_DESIGN.md §3.1).
enum class FrameGame : u8 {
    Warcraft3,
    StarCraft2,
};

/// @p model, given in its own axes and unit, put in a common space: WEM's
/// axes, a length of @p unit there being one of the model's. StarCraft II
/// models are in their own basis, `(x, y, z) -> (-y, x, z)` in WEM's.
inline BindModel ModelSpaceOf(BindModel model, FrameGame axes, f32 unit) {
    const auto place = [&](BindFrame& f) {
        for (usize row = 0; row < 4; ++row) {
            f32* v = f.data() + row * 3;
            const f32 x = v[0], y = v[1], z = v[2];
            if (axes == FrameGame::StarCraft2) {
                v[0] = -y;
                v[1] = x;
            } else {
                v[0] = x;
                v[1] = y;
            }
            v[2] = z;
            for (usize c = 0; c < 3; ++c)
                v[c] *= unit;
        }
    };
    for (BindNode& node : model.nodes) {
        place(node.bind);
        if (node.fitted)
            place(*node.fitted);
    }
    place(model.space);
    return model;
}

/// `Bind[X] . Bind[parent]^-1`, as a bind frame.
struct BoneRest {
    std::string bone; ///< The model node it binds to.
    BindFrame rest = kIdentityFrame;
};

} // namespace whiteout::flakes::face

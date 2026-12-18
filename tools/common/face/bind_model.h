#pragma once

// ============================================================================
// A model as Warcraft III binds a face rig's bones to it, and a rig bone's
// rest on it: what the editor hands the face library to fit an actor
// (face_fit.h). Plain data, with no FrostFace type, so the editor's own layer
// builds it without linking the library.
// ============================================================================

#include "whiteout/flakes/types.h"

#include <array>
#include <optional>
#include <string>
#include <string_view>
#include <vector>

namespace whiteout::flakes::face {

/// A frame as `BPOS` stores it: a row-major 3x3, then a position. Row
/// vectors, model axes.
using BindFrame = std::array<f32, 12>;
inline constexpr BindFrame kIdentityFrame{1, 0, 0, 0, 1, 0, 0, 0, 1, 0, 0, 0};
inline constexpr u32 kNoNode = 0xFFFFFFFFu;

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
};

struct BindModel {
    std::vector<BindNode> nodes;

    /// The first node named @p name, as the game looks one up; or kNoNode.
    u32 Find(std::string_view name) const {
        for (u32 n = 0; n < nodes.size(); ++n)
            if (nodes[n].name == name)
                return n;
        return kNoNode;
    }
};

/// A rig bone at rest: the frame its model node takes in its model parent's,
/// `Bind[X] . Bind[parent]^-1`, as a bind frame.
struct BoneRest {
    std::string bone; ///< The model node it binds to.
    BindFrame rest = kIdentityFrame;
};

} // namespace whiteout::flakes::face

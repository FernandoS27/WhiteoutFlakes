#pragma once

// ============================================================================
// The Skin workspace's prints of what `writtenSkin` reads, moved out of
// skin_view.cpp so the element levels' views can key on them too
// (EDIT_MODE_MODELLING_PLAN.md C44).
// ============================================================================

#include "whiteout/flakes/types.h"

#include <whiteout/models/wem/geometry/attributes.h>
#include <whiteout/models/wem/geometry/mesh.h>
#include <whiteout/models/wem/nodes/tree.h>

#include <cstring>
#include <span>

namespace whiteout::flakes::edit {

namespace wem = ::whiteout::models::wem;

/// What `writtenSkin` reads of the skeleton: each node's parent and kind, and
/// its bind -- the fold past four lanes walks the parents and measures to the
/// pivots, and the kind decides what the file writes at all. A reparent in
/// Nodes, or its undo, moves the written skin without touching a weight.
inline u64 SkeletonPrint(const wem::NodeTree& nodes) {
    u64 print = 0xcbf29ce484222325ull;
    const auto mix = [&](u64 value) { print = (print ^ value) * 0x100000001B3ull; };
    mix(nodes.size());
    for (u32 n = 0; n < nodes.size(); ++n) {
        mix(nodes.nodes[n].parent);
        mix(static_cast<u64>(nodes.nodes[n].kind));
        const Matrix44f bind = nodes.inverseBindMatrix(n);
        for (i32 r = 0; r < 4; ++r) {
            for (i32 c = 0; c < 4; ++c) {
                u32 bits = 0;
                std::memcpy(&bits, &bind.data[r][c], sizeof(bits));
                mix(bits);
            }
        }
    }
    return print;
}

/// Everything `writtenSkin` reads that a weight edit or a pin can move: the
/// binding, and the `classicBones` layer -- and @p skeleton, `SkeletonPrint`'s
/// answer for the model.
///
/// NOT the faces or the sections, which decide which geoset a vertex lands in:
/// hashing them per frame would cost what the print saves. They move through a
/// merge, which bumps the mesh numbering, and through a geometry edit, which
/// moves the mesh's @p topology counter (`EditSession::TopologyNumbering`,
/// EDIT_MODE_MODELLING_DESIGN.md §7.2), mixed in here; 0 where there is no
/// session.
inline u64 SkinPrint(const wem::Mesh& mesh, u64 skeleton, u32 topology) {
    u64 print = 0xcbf29ce484222325ull;
    const auto mix = [&](u64 value) { print = (print ^ value) * 0x100000001B3ull; };
    mix(skeleton);
    mix(topology);
    mix(mesh.skin.offsets.size());
    mix(mesh.skin.influences.size());
    for (const wem::geom::Influence& influence : mesh.skin.influences) {
        u32 bits = 0;
        std::memcpy(&bits, &influence.weight, sizeof(bits));
        mix((static_cast<u64>(influence.bone) << 32) | bits);
    }
    const std::span<const u16> pins =
        mesh.attributes.get<u16>(wem::geom::names::kClassicBones, wem::geom::Domain::Vertex);
    mix(pins.size());
    for (const u16 pin : pins)
        mix(pin);
    return print;
}

} // namespace whiteout::flakes::edit

#pragma once

// ============================================================================
// `EditService::BakeStatus`: what the last physics bake did. Its own header
// because it carries the bake report's lines, which only the Physics panel
// reads (`EditService::LastBake`).
// ============================================================================

#include "edit/edit_document.h"

#include <whiteout/models/wem/physics/bake.h>

#include <string>
#include <vector>

namespace whiteout::flakes {

/// What the last bake did, or why it did not, and in which session.
struct EditService::BakeStatus {
    u64 session = 0;
    u32 clips = 0;
    u32 nodes = 0;
    u32 keys = 0;
    f32 maxError = 0.0f;
    /// A catalog key; null when it baked.
    const char* refused = nullptr;
    std::string error;
    /// Nodes a global loop keys, which it left as they were (§8.2).
    u32 globalLoops = 0;
    /// Each cloth baked into its bones, its fit's error the worst of its
    /// clips' (EDIT_MODE_PHYSICS_CLOTH_DESIGN.md §10.2).
    std::vector<wem::BakeReport::ClothLine> cloths;
    /// Each soft body the bake carried, over all its clips: the lumps keyed
    /// in any, the keys in all, and the worst clip's *within* and *follows*
    /// (EDIT_MODE_SOFTBODY_DESIGN.md §11.2).
    std::vector<wem::BakeReport::SoftLine> soft;
};

} // namespace whiteout::flakes

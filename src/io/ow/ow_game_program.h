#pragma once

// The game's own programs for an Overwatch material, which D3D12 can run as they
// are: the reference our shaders are held against, never what is shipped
// (specs/OVERWATCH_MATERIAL_PLAN.md M6). OwAssetCache reads them from the install
// when it is asked to (SetGamePrograms).

#include "whiteout/flakes/types.h"

#include <whiteout/models/ow/guid.h>
#include <whiteout/models/ow/shader.h>

#include <memory>
#include <vector>

namespace whiteout::flakes::io {

struct OwMaterial;

/// A program and what it reads, by name and by register.
struct OwGameCode {
    models::ow::Guid shader = 0;
    std::vector<u8> code; ///< Empty where the group has none.
    models::ow::ShaderReflection reads;
    models::ow::ShaderSignature signature;

    explicit operator bool() const {
        return !code.empty();
    }
};

/// What a shader group draws the colour with, plain and at the best settings.
struct OwGameProgram {
    models::ow::Guid group = 0;
    u32 flags = 0; ///< ShaderGroup's.
    OwGameCode pixel;
    OwGameCode vertex;
    OwGameCode skinned; ///< @ref vertex, for vertices that follow bones.

    /// Where the frame has it.
    enum class Pass : u8 {
        Solid,   ///< Into the G-buffer.
        Decal,   ///< Over what is in the G-buffer, before it is lit.
        Forward, ///< Over the lit scene.
    };
    Pass pass() const;
    /// Whether it wants the frame's lights, shadows and surroundings, as the frame's
    /// own light pass does.
    bool lit() const;
};

/// A material and what the game draws it with.
struct OwGameMaterial {
    std::shared_ptr<const OwMaterial> material;
    std::shared_ptr<const OwGameProgram> program;
};

} // namespace whiteout::flakes::io

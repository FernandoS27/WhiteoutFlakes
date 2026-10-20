#pragma once

// Which retail program a Diablo III RenderPass compiles to.
//
// The engine never names a program: it rebuilds the `.fx` compile command line
// for a pass and hashes it (`sub_570990` emits the defines, `sub_56C5A0` hashes
// them), and the shipped `Windows\CompiledShader\<shaders>_<HASH>.pscod|.vscod`
// files are keyed by that hash. Reproducing the hash is what ties a pass to the
// exact program the d3_shaders reconstruction reproduces. All 1,831 shipped
// passes recompute to a shipped file (D3_RENDER_AUDIT/pipeline.md).

#include "whiteout/flakes/types.h"

#include <span>
#include <string>
#include <string_view>

namespace whiteout::sno::d3::native {
struct Shaders;
struct RenderPass;
} // namespace whiteout::sno::d3::native

namespace whiteout::flakes::io {

/// @brief The device state the engine folds into a pass's "Set Internally" tags.
///
/// The defaults are a D3D11 device with shadows off, which is what a viewer
/// draws and what the PC CompiledShader tree ships for every pass.
struct D3EngineConfig {
    u32 shaderModel = 0x400; ///< TAG_VS_SHADER_MODEL: 0x400 on D3D11, else 0x300.
    bool shadows = false;    ///< The settings' shadow switch.
    u32 shadowTechnique = 0; ///< The device's technique, read only when shadows are on.
};

struct D3ProgramKey {
    u32 psHash = 0;
    u32 vsHash = 0;
};

/// One row of the engine's 63-entry shader-tag registry (Win 0x148B680), in
/// table order — the order the defines are emitted in, which the hash covers.
struct D3ShaderTagInfo {
    u32 id;
    u32 type; ///< 0/1 float, 27 bool, anything else an integer or enum.
    u32 defaultValue;
    const char* name;
};
std::span<const D3ShaderTagInfo> D3ShaderTagRegistry();

/// `sub_4FE630`: Bob Jenkins' lookup2, except that the length it mixes in is
/// the tail's, not the key's.
u32 D3Lookup2(std::string_view key, u32 initval);

/// The define block the engine compiles @p pass with, `// NAME = value\n` per
/// tag, exactly as hashed.
std::string D3ProgramDefines(const sno::d3::native::RenderPass& pass, bool vertexShader,
                             const D3EngineConfig& config = {});

D3ProgramKey D3ProgramKeyFor(const sno::d3::native::Shaders& shaders, u32 pass,
                             const D3EngineConfig& config = {});

/// `Windows\CompiledShader\<name>_<HASH>.pscod` (or `.vscod`), the shipped file
/// that holds the program.
std::string D3CompiledShaderPath(std::string_view shadersName, u32 hash, bool vertexShader);

} // namespace whiteout::flakes::io

#pragma once

// D4GamePrograms — a material's pass-0 programs as the game ships them (route
// B, D4_ROUTE_B_PLAN.md P12).
//
// The shader's `pShaderData` holds them per permutation; the material picks
// one, as the game does (permutationFlags). Read at load, beside the material
// block: the programs' bytes (owned by the shader's parsed file), the rows the
// material fixes (d4_game_constants.h), what each texture and sampler register
// reads, and how the adapter's streams feed the vertex program. Free of the
// device: tools/d4_oracle/gbuffer reads programs and inputs here too.

#include "renderer/profiles/diablo4/d4_game_constants.h"
#include "renderer/profiles/diablo4/d4_material_block.h"
#include "whiteout/flakes/types.h"

#include <array>
#include <memory>
#include <optional>
#include <span>
#include <string>
#include <vector>

namespace whiteout::sno {
struct SnoFile;
}
namespace whiteout::sno::d4 {
class Game;
struct VertexBuffer;
}

namespace whiteout::flakes::renderer::profiles::diablo4 {

/// Which of the adapter's streams feeds a vertex program input: D4Vertex's
/// fields, or D4GameSkin's bone stream (slot 1). Instance is a row of the
/// scene shaders' instance stream (TEXCOORD2 on), which the module reads from
/// its draw constants and route B has no stream for.
enum class D4GameStream : u8 { Position, Normal, Uv0, Uv1, Tangent, Color, BoneIndices, BoneWeights, Instance };

struct D4GameInput {
    std::string semantic;
    u32 index = 0;
    D4GameStream stream = D4GameStream::Position;
};

/// @brief A game program's id: FNV-1a 64 of its bytes, with the atlas's
///        offset basis (tools/d4_shader_atlas), as the shader manifests name it.
u64 D4ProgramId(std::span<const u8> program);

/// @brief A vertex program's inputs (its ISG1), each fed from one stream;
///        nullopt when it reads one the adapter has not, named in @p missing.
///        A declared COLOR1, which the programs never read, takes COLOR0's.
std::optional<std::vector<D4GameInput>> D4GameInputs(std::span<const u8> dxbc, std::string* missing = nullptr);

/// @brief How many SV_Target outputs a pixel program writes (its OSG1).
u32 D4GameTargetCount(std::span<const u8> dxbc);

/// What a pixel program's texture register reads.
struct D4GameTexture {
    enum class Kind : u8 {
        None,
        Sno,       ///< a texture SNO: the material's, the shader's default or the engine's
        Exposure,  ///< slot 151: the 1 x 1 exposure, 2^EV / 8
        BlueNoise, ///< slot 40
        Volume,    ///< slot 134: the froxel fog, a 3D texture
        Pigment,   ///< slot 144: the terrain's pigment map, which a viewer has none of
        Noise,     ///< slot 97 with none named: the engine's noise (D4NoiseTexels)
    };
    Kind kind = Kind::None;
    i32 sno = -1;
};

/// @brief The engine's texture for @p slot when neither the material nor the
///        shader names one (sub_140E55A40's switch; the names sub_1415812A0
///        registers); null for none.
const char* D4EngineFallback(i32 slot);

/// @brief The engine's "PerlinNoise" (SubObjectGfx+120), 256 x 256 RGBA8,
///        row-major: Noise2D_Bilinear_q's value noise at the four half-texel
///        corners of each texel, the 2 x 2 means of a table of white noise.
///        The game seeds that table with the time, so any seed is its own:
///        this one is fixed.
std::vector<u8> D4NoiseTexels();

/// @brief What texture slot @p slot reads for @p material under @p pass.
D4GameTexture D4GameTextureFor(const sno::d4::Game& game, const sno::d4::Material& material,
                               const sno::d4::ShaderPass& pass, i32 slot);

/// One of the engine's samplers (the table at 0x1425B82A0, design §3.7).
struct D4EngineSampler {
    bool point = false;       ///< min and mag
    bool mipPoint = false;    ///< linear min and mag, point mips
    bool anisotropic = false; ///< at the user's setting
    bool clampU = true;
    bool clampV = true;
    /// The shadow sampler (8), compared LESS_EQUAL [inferred: §10.2 §8].
    bool comparison = false;
};
D4EngineSampler D4EngineSamplerOf(i32 id);

/// Everything route B draws a material with, read once at load.
struct D4GameMaterial {
    /// The shader's parsed file, which owns the programs' bytes.
    std::shared_ptr<const sno::SnoFile> file;
    std::span<const u8> vs, ps;
    /// Their ids (D4ProgramId), which find the module's slots.
    u64 vsProgram = 0, psProgram = 0;
    i32 shaderSno = -1;
    u32 pass = 0; ///< into Shader::passes
    u32 perm = 0; ///< into ShaderPass::perms
    D4Family family = D4Family::NotDrawn;
    D4GameMaterialRows rows;
    std::vector<D4GameInput> inputs;
    /// An input is an instance row: the module alone draws it.
    bool instanced = false;
    /// The module's vertex program reads the mesh's uv2 and uv3 (vat_rigid).
    bool meshUvs = false;
    /// The module's vertex program is SpeedTree's: it reads D4GameSkin::tree.
    bool tree = false;
    u32 targets = 0;
    /// The pixel program's by t-register, then the engine sampler ids by s-register.
    std::vector<D4GameTexture> textures;
    std::vector<i32> samplers;
    /// The vertex program's: the module alone draws them, since route B's root
    /// signature has one texture table for both stages.
    std::vector<D4GameTexture> vsTextures;
    std::vector<i32> vsSamplers;
    i32 cull = 0; ///< `eCullMode`: 1 none, 2 back
    bool depthWrite = true;
    /// Some target's write mask is not 0 (a depth pre-pass writes none).
    bool colorWrite = true;
    /// Pass 0 tests depth EQUAL and writes none: it draws only where an
    /// earlier depth pass did (SpeedTree 8's leaves, alpha-tested in pass 1).
    bool prePass = false;
    /// That depth pass, pass 1, as a material of its own; null where the
    /// shader has none or it cannot run.
    std::shared_ptr<const D4GameMaterial> depthPass;
    /// Pass 0's front-face stencil, D3D12's enums. The reference is before the
    /// draw's own bits (§10.1 §7): 0x40 for the actor shaders, 0 for props'.
    struct Stencil {
        bool enable = false;
        u8 ref = 0, readMask = 0xFF, writeMask = 0xFF;
        i32 func = 8, fail = 1, depthFail = 1, pass = 1;
    } stencil;
};

struct D4TreeWind;

/// A SpeedTree vertex as the game's input layout reads it: POSITION and
/// TEXCOORD0 (half4), TEXCOORD1's bytes (the game's Rgba8Uint), TEXCOORD2 and 3 (unorm; 3 is
/// SpeedTree 9's alone, else 0).
struct D4TreeVertex {
    Vector4f position, texcoord0;
    std::array<u8, 4> texcoord1;
    Vector4f texcoord2, texcoord3;
};
/// @p count of @p vb's vertices from @p first, as the game's input layout
/// reads them; an absent stream reads (0, 0, 0, 1), as the input assembler gives.
std::vector<D4TreeVertex> D4DecodeTreeVertices(const sno::d4::VertexBuffer& vb, u32 first, u32 count);

/// A geoset as the game draws it: segment by segment, each on its own palette
/// of at most kD4PaletteBones (Skin_SetSegmentBonePalette), so the vertex
/// program indexes CBBones as it does in the game.
struct D4GameSkin {
    struct Segment {
        u32 firstIndex = 0;
        u32 indexCount = 0;
        /// Palette entry k's node.
        std::vector<i32> nodes;
    };
    std::vector<Segment> segments;
    /// Per vertex of the geoset: four palette indices of its segment, then
    /// four UNORM weights (BLENDINDICES, BLENDWEIGHT).
    std::vector<std::array<u8, 8>> bones;
    /// Per vertex, (uv2.xy, uv3.xy): TEXCOORD2 and 3 where they are no instance rows. Empty unless
    /// its material's vertex program reads them (D4GameMaterial::meshUvs).
    std::vector<Vector4f> meshUvs;
    /// Per vertex, SpeedTree's packed streams, and the appearance's wind as the
    /// game builds it. Empty unless its material's vertex program reads them
    /// (D4GameMaterial::tree).
    std::vector<D4TreeVertex> tree;
    std::shared_ptr<const D4TreeWind> wind;
};

/// One of the engine's full-screen programs (§10.2): pass 0, permutation 0.
struct D4GameScreenProgram {
    std::span<const u8> vs, ps;
    /// The engine texture slots by t-register, then the sampler ids by
    /// s-register.
    std::vector<i32> slots;
    std::vector<i32> samplers;
};

/// One of the engine's compute programs (§10.3): pass 0, permutation 0.
struct D4GameComputeProgram {
    std::span<const u8> cs;
    std::vector<i32> slots;
    std::vector<i32> samplers;
};

/// The deferred lights' programs (§10.2) and the display map's that reads
/// their light (§10.3), read once from the install.
struct D4GameLightPrograms {
    /// The shaders' parsed files, which own the programs' bytes.
    std::vector<std::shared_ptr<const sno::SnoFile>> files;
    D4GameScreenProgram splitSum;  ///< `ibl_splitsum_generate`
    D4GameScreenProgram iblEnv;    ///< the global probe's specular
    D4GameScreenProgram iblEnvSh;  ///< its ambient
    D4GameScreenProgram sun;       ///< `gbuffer_light_dir_shadow_cascade`
    D4GameScreenProgram character; ///< `gbuffer_light_monster_cyl`, both sets'
    D4GameScreenProgram point, spot, capsule;
    D4GameComputeProgram clut;     ///< `PostFX Build CLUT BT709`
    D4GameScreenProgram display;   ///< `PostFX ToneMap DisplayMap`
    /// `postfx_identity_lut`, the grading tables' stand-in: 64³ RGBA16F, x fastest.
    std::vector<u8> identityLut;
};

/// @brief The lights' and the display map's programs; null, the reason in
///        @p why, when one is not in the install.
std::shared_ptr<const D4GameLightPrograms> BuildD4GameLightPrograms(const sno::d4::Game& game,
                                                                    std::string* why = nullptr);

/// @brief Route B's draw of @p material, under its medium shader's pass 0.
///        Null for a family the G-buffer does not draw, @p why left alone;
///        null with the reason in @p why when it cannot run: no program, or
///        an input the adapter's streams lack. A scene shader's instance rows
///        are kept, `instanced`: the module draws it, route B does not.
std::shared_ptr<const D4GameMaterial> BuildD4GameMaterial(const sno::d4::Game& game, const sno::d4::Material& material,
                                                          D4Family family, const Vector3f& boundsMin,
                                                          const Vector3f& boundsMax, std::string* why = nullptr);

} // namespace whiteout::flakes::renderer::profiles::diablo4

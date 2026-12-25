#pragma once

// D4GamePrograms — a material pass's programs as the game ships them (route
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
#include "renderer/profiles/diablo4/d4_persona.h"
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
struct ShaderMap;
struct ShaderMapOverrideDef;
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
        SceneDepth, ///< slot 39: the scene's device depth, which a forward program's soft edges read
        SplitSum,   ///< slot 83: the split-sum table [inferred: slot 19's, read alike]
        Environment, ///< slot 85: the sky's reflection cube, the probe's (slot 9)
        LocalProbe, ///< slots 146, 147: a local probe's cube, which a viewer has none of
        ColorTable, ///< slot 232 with none named: the display map's 3D grading table [inferred]
        Navmesh,    ///< slot 211: the level's navmesh seen from above [inferred], which a viewer has none of
        /// Slot 9 to layers 22 and 18: the G-buffer's albedo after layer 22, at
        /// half size ("PostFX Refraction Copy"); layer 22 reads the last frame's
        /// [inferred: both bindings]. Elsewhere slot 9 is the probe's cube.
        Refraction,
        RefractionNormal, ///< slot 131 to those layers: that copy's view-space normal
        Ripples, ///< slot 20: the water's ripple field (D4GameRipples), flat where nothing ripples
    };
    Kind kind = Kind::None;
    i32 sno = -1;
    /// A player's own, over @ref sno, where its persona has one.
    D4PersonaTexture persona = D4PersonaTexture::None;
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
    i32 layer = 0; ///< the pass's
    D4Family family = D4Family::NotDrawn;
    D4GameMaterialRows rows;
    std::vector<D4GameInput> inputs;
    /// An input is an instance row: the module alone draws it.
    bool instanced = false;
    /// The module's vertex program reads the mesh's uv2 and uv3 (vat_rigid).
    bool meshUvs = false;
    /// The module's vertex program is SpeedTree's: it reads D4GameSkin::tree.
    bool tree = false;
    /// The permutation's UV-set slots and flipbook slots (ShaderPerm), which
    /// place a particle's textures in its record.
    std::vector<i32> uvSlots, flipbookSlots;
    /// The MaterialValue each of the pass's scalars and vectors holds, in
    /// their rows' order (BuildD4GameMaterialRows).
    std::vector<i32> scalarValues, vectorValues;
    u32 targets = 0;
    /// The pixel program's by t-register, then the engine sampler ids by s-register.
    std::vector<D4GameTexture> textures;
    std::vector<i32> samplers;
    /// The vertex program's: the module alone draws them, since route B's root
    /// signature has one texture table for both stages.
    std::vector<D4GameTexture> vsTextures;
    std::vector<i32> vsSamplers;
    i32 cull = 0; ///< `eCullMode`: 1 none, 2 back, 3 front
    bool depthWrite = true;
    i32 depthFunc = 4; ///< `eZBufferCompareFunc`, D3D12's enum
    i32 depthBias = 0; ///< as D3D12 takes the pass's float: truncated
    f32 slopeBias = 0.0f;
    /// Some target's write mask is not 0 (a depth pre-pass writes none).
    bool colorWrite = true;
    /// Each target's blend, and whether any blends: a GBufferBlend pass lays
    /// each G-buffer target by its own.
    std::array<D4Blend, 4> blends{};
    bool blended = false;
    /// The pass draws only where the shader's depth pre-pass did
    /// (D4DrawsAtPrePassDepth: SpeedTree 8's leaves, alpha-tested there).
    bool prePass = false;
    /// That pre-pass (D4DepthPassOf), as a material of its own; null where the
    /// shader has none or it cannot run.
    std::shared_ptr<const D4GameMaterial> depthPass;
    /// The pass's front-face stencil, D3D12's enums. The reference is before the
    /// draw's own bits (§10.1 §7): 0x40 for the actor shaders, 0 for props'.
    struct Stencil {
        bool enable = false;
        u8 ref = 0, readMask = 0xFF, writeMask = 0xFF;
        i32 func = 8, fail = 1, depthFail = 1, pass = 1;
    } stencil;
};

/// @brief What @p motion moves of @p m, over its rows at rest: the UV sets
///        (CBMatTex_Upload_q), the values (DrawItem_SetMaterialConstants_q) and
///        the flipbooks (DrawItem_TexAnimFrames_q). Null leaves them.
void MoveD4GameMaterial(const D4GameMaterial& m, const particle::d4::MaterialMotion* motion, D4CbCommon& common,
                        D4CbMatTex& matTex, D4CbActor& actor);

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
    /// The passes that move the scene (D4GameScreenVectors). Unlike the rest,
    /// an install without them only leaves the scene unmoved: their bytes are
    /// empty then.
    D4GameScreenProgram distortion;       ///< `v15 PostFX Distortion`
    D4GameScreenProgram distortionCopy;   ///< `PostFX Distortion Copy`
    D4GameScreenProgram motionBlur;       ///< `PostFX Object Motion Blur`
    D4GameScreenProgram motionBlurDilate; ///< `PostFX Motion Blur Dilate`
    /// `postfx_identity_lut`, the grading tables' stand-in: 64³ RGBA16F, x fastest.
    std::vector<u8> identityLut;
    /// `BlueNoise_0` (slot 40), kD4BlueNoiseSize square, RGBA8: what the dithers
    /// compare with. Empty in an install without it.
    std::vector<u8> blueNoise;
    /// What the Global "av" file sets the lights and the temporal
    /// anti-aliasing to; the weights are the game's own defaults without it.
    D4LightSettings lightSettings;
    f32 taaOpaque = 0.75f, taaTransparent = 1.75f;
};

inline constexpr i32 kD4BlueNoiseSize = 64;

/// @brief The lights' and the display map's programs; null, the reason in
///        @p why, when one is not in the install.
std::shared_ptr<const D4GameLightPrograms> BuildD4GameLightPrograms(const sno::d4::Game& game,
                                                                    std::string* why = nullptr);

/// @brief The `dwShaderMapOverride` no state is: -1.
inline constexpr u32 kD4NoShaderMapState = 0xFFFFFFFFu;

/// @brief The medium shader @p map draws for an actor whose base state is
///        @p state, nothing stacked over it (`ShaderMap_IgnoresOverride_q`,
///        then `ShaderMap_ResolveOverrideShaders_q`), against GlobalData's
///        @p states. A state GlobalData lacks is dropped. A state whose
///        ShaderFX the game draws instead keeps the map's own shader: that
///        ShaderFX is not ported.
i32 D4MediumShader(const sno::d4::Game& game, const sno::d4::ShaderMap& map, u32 state,
                   std::span<const sno::d4::ShaderMapOverrideDef> states);

/// @brief Whether a pass of @p family draws forward, after the lights, rather
///        than into the G-buffer.
inline bool D4DrawsForward(D4Family family) {
    return family == D4Family::Vfx || family == D4Family::VfxParticle || family == D4Family::VfxTrail ||
           family == D4Family::ModuleParticle || family == D4Family::ModuleTrail;
}

/// @brief Route B's draw of @p material, under pass @p pass of @p shaderId (its
///        map's medium shader, as @ref D4MediumShader picks it), into the
///        G-buffer or forward (@ref D4DrawsForward), with the depth pre-pass it
///        draws at (@ref D4DepthPassOf). Null for a family drawn nowhere, @p why
///        left alone; null with the reason
///        in @p why when it cannot run: no program, or an input the adapter's
///        streams lack. A scene shader's instance rows are kept, `instanced`:
///        the module draws it, route B does not.
std::shared_ptr<const D4GameMaterial> BuildD4GameMaterial(const sno::d4::Game& game, const sno::d4::Material& material,
                                                          i32 shaderId, u32 pass, D4Family family,
                                                          const Vector3f& boundsMin, const Vector3f& boundsMax,
                                                          std::string* why = nullptr);

} // namespace whiteout::flakes::renderer::profiles::diablo4

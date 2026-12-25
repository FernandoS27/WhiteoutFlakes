#pragma once

// ============================================================================
// D3SurfaceTable — one entry per emitted SubObject, its material resolved.
//
// Indexed by GEOSET id, following M3SurfaceTable and not M2SurfaceTable,
// because one SubObject is one geoset is one material: there is no per-batch
// grouping to do.
//
// ---------------------------------------------------------------------------
// The texture entries are not an ordered layer list
//
// An UberMaterial is `{ snoShaderMap, MaterialColors, MaterialTextureEntry[] }`.
// Each entry carries an `EMaterialTextureType` and the engine binds it to
// whichever *stage* of the bound pass declares that type
// (Render_BindShaderPass builds `stageSlotMap[type] = stage` from the pass's
// own stage list; Render_ResolveMaterialTextureStages walks it back). So the
// join between a material and a pass is BY TYPE and never by position — which
// is why the type is a LUT key that never repeats inside one material, and why
// io/d3/d3_types.h owns the enum, the slot map and the reader for it.
//
// The pass is reached through `snoShaderMap`: a `.shm` tag map whose values are
// `Shaders` ids, probed along a fixed chain. That is also where every piece of
// render state lives — see D3PassState.
//
// ---------------------------------------------------------------------------
// Twelve, not sixteen
//
// The engine's texture matrices are matTex0..matTex11 and the per-draw flush
// runs `min(stageCount, 12)` times, which is why stage indices above 11 are
// rejected. This walks at most kD3MaxTextureStages entries for the same reason.
//
// Nothing animated lives here (core/surface_table.h states the split): the
// colours are MaterialColors' bind-pose values, and the Params() seam is where
// the tAnimU/V/Rotate triples land.
// ============================================================================

#include "core/surface_table.h"
#include "core/surface_vocabulary.h"
#include "whiteout/flakes/types.h"

#include "io/d3/d3_program_key.h"
#include "io/d3/d3_types.h"
#include "renderer/profiles/diablo3/d3_light_rig.h"

#include <whiteout/sno/d3/native/d3_native.h>

#include <array>
#include <memory>
#include <optional>
#include <span>
#include <string>
#include <vector>

namespace whiteout::flakes::io {
class D3SnoCache;
} // namespace whiteout::flakes::io

namespace whiteout::flakes::renderer::profiles::diablo3 {

namespace d3n = ::whiteout::sno::d3::native;

/// @brief The slots the shading model consumes, in shader order.
///
/// Defined beside the canonical texture list (io/d3/d3_types.h) because the two
/// are one statement: the list is exactly "the textures some slot samples".
using ::whiteout::flakes::io::D3SlotKind;
using ::whiteout::flakes::io::kD3SlotCount;

/// @brief matTex0..matTex11 — the ceiling the per-draw flush enforces.
inline constexpr u32 kD3MaxTextureStages = 12;

/// @brief Stages in a `Legacy.fx` fixed-function chain — six, and no shipped
///        pass declares more: over the corpus's 855 `Legacy.fx` passes the
///        content-stage counts run 1:168 2:225 3:178 4:206 5:49 6:27.
using ::whiteout::flakes::io::kD3MaxChainStages;

/// @brief One MaterialTextureEntry, resolved.
struct D3Slot {
    /// Index into the adapter's CollectD3Textures order; -1 = unresolved, and
    /// the shader falls back to the slot's documented default.
    i32 textureId = -1;
    u8 uvSource = 0; ///< Which of the two UV sets.
    u32 wrapFlags = 0x3;
    /// The engine's matTexN at rest — the transform with the clock stopped.
    Matrix44f uvTransform = Matrix44f::identity();
    /// @brief Index into `RenderableView::texAnimPalette`, or -1 when this slot
    ///        does not move.
    ///
    /// The animated half does not live here — the table is the static one by
    /// contract (core/surface_table.h) — so a scrolling slot names a palette
    /// entry the adapter refills every frame and the shading model prefers it
    /// over `uvTransform`. Same seam `.m3` layers use.
    i32 uvTransformId = -1;
    /// The `EMaterialTextureType` this came from, for diagnostics. Never
    /// switched on outside D3SlotOfType.
    i32 rawType = 0;
    /// @brief Which channels of this sample the surface consumes: bit 0 its
    ///        RGB, bit 1 its ALPHA. Zero = the pass did not say, and the slot
    ///        keeps its family default.
    ///
    /// Only a `Legacy.fx` pass states this, and it states it per stage - see
    /// D3StageArg. It is the difference between "type 14 is an alpha mask" and
    /// what the wing program actually does with type 14, which is multiply both
    /// its rgb AND its alpha in.
    u8 channels = 0;

    // ---- Chain use only (D3Surface::chain); ignored in the named slots ----
    //
    // One stage of `ps_legacy`'s D3D9 combiner, per channel. The same five
    // fields the particle path's MaterialLayer carries, because it is the same
    // machine: `Billboard.fx::ps_legacy` and `Legacy.fx::ps_legacy` are one
    // reconstruction scaled up.
    u8 colorOp = ::whiteout::flakes::io::kD3StageModulate;
    u8 alphaOp = ::whiteout::flakes::io::kD3StageModulate;
    f32 colorGain = 1.0f;
    f32 alphaGain = 1.0f;
    bool colorClamp = false; ///< Saturate after THIS stage, not at the end.
    bool alphaClamp = false;
};

/// @brief `D3Slot::channels` bits.
enum : u8 {
    kD3ChannelRgb = 0x1,
    kD3ChannelAlpha = 0x2,
};

/// @brief The render state a Diablo III material does not carry.
///
/// Blend, cull, depth and the alpha-test reference are all properties of the
/// bound *RenderPass*, reached through the sub-object's ShaderMap: `.shm` is a
/// tag map whose values are `Shaders` ids, `ShaderMap_ResolveShaderOpaque`
/// probes a fixed tag chain and takes the first that resolves, and
/// `Render_ApplyPassRenderState` (0x71001DBC80) replays the pass's fields onto
/// the device. `MaterialColors::dwMaterialFlags` was standing in for all of it
/// and is 0 on most of the content that needs blending — Imperius's wings among
/// them.
///
/// The values are the ENGINE's own enums, not D3D9's, and the two agree only
/// up to 6. The Windows 2.8.x build applies them through a translation layer
/// (`sub_73DAD0` for the blend factor, `sub_73DBB0` for a compare, `sub_73DCD0`
/// for an address mode) and only the blend factor is permuted:
///
///     1 ZERO  2 ONE  3 SRCCOLOR  4 INVSRCCOLOR  5 SRCALPHA  6 INVSRCALPHA
///     7 DESTCOLOR  8 INVDESTCOLOR  9 DESTALPHA  10 INVDESTALPHA
///     11 BLENDFACTOR, and the factor is the CONSTANT 0x00FFFFFF
///
/// so 7/8 and 9/10 are the opposite way round from D3DBLEND and 11 is not
/// SRCALPHASAT. See D3BlendFactor. Cull and the compare functions are D3DCULL /
/// D3DCMPFUNC verbatim, except that compare 0 means ALWAYS; the blend op is ADD
/// on all 1,831 passes. The (src, dst) pairs are led by (5, 6) on 1,029 passes,
/// (5, 2) on 283 and (11, 5) — premultiplied alpha — on 55.
///
/// The pass also says which of the material's texture entries are live, and
/// which program consumes them. `arTextureStages` is an ordered list of
/// `EMaterialTextureType` ids — unit *i* is bound the entry whose type is
/// `stages[i]` — and `szEffectFile` / `szVertexShaderEntry` name the program.
/// Both matter: an entry of a type the pass never declares is not bound at all
/// (types 26..38 are declared by none of 2,208 resolved passes), and the vertex
/// colour means something different per program family.
struct D3PassState {
    bool resolved = false; ///< False = nothing was found; the material flags stand.
    bool blendEnable = false;
    u32 blendSrc = 5; ///< Engine blend enum, not D3DBLEND. See above.
    u32 blendDst = 6;
    bool depthWrite = true;
    /// @brief The depth compare, D3DCMPFUNC. **8 = Always turns the depth test
    ///        OFF**, which is what `sub_73DA60` does with it: it sets ZFUNC and
    ///        then `ZENABLE = (func != 8)`. 4 on 1,680 passes, 8 on 150 — every
    ///        premultiplied one among them — and 6 on exactly one.
    u32 depthFunc = 4;
    u32 cull = 2;      ///< D3DCULL: 1 none, 2 CW, 3 CCW. Pass 0's, verbatim.

    /// @brief `RenderPass::dwUnknown00` — which phase of the frame this pass
    ///        belongs to. 3 is the distortion buffer; see @ref distortion.
    i32 renderPhase = 0;

    /// @brief This pass writes a screen-space OFFSET, not a colour.
    ///
    /// `renderPhase == kD3RenderPhaseDistortion`. The whole of what makes it
    /// different is where it draws: everything else here — the blend, the
    /// chain, the edge alpha — is read and applied exactly as for a scene pass,
    /// because the shipped programs are the same programs. 43 of the 48
    /// distortion passes are `ps_legacy`.
    bool distortion = false;

    /// @brief …and this one is `Distortion.fx::ps_distortion2tex`, whose six
    ///        instructions are not a combine chain at all.
    ///
    ///     out.rgb = texLayer0(uv0).rgb + texLayer1(uv1).rgb - 0.5
    ///     out.a   = COLOR0.w
    ///
    /// It ignores the combine block — `prop_transparent_distortion_gloss_vertalpha`
    /// ships one and the program cannot read it — so the surface table
    /// SYNTHESISES the two stages and this flag carries the `- 0.5` re-centring
    /// and the "alpha is the edge term alone" rule. The 43 `ps_legacy`
    /// distortion passes need neither: their combiner output IS the buffer
    /// value, already authored around 0.5.
    bool distortionTwoTex = false;

    /// @brief The colour-write mask, which the original carries as two flags.
    ///
    /// `sub_73D900` builds `COLORWRITEENABLE = (rgb ? RGB : 0) | (a ? A : 0)`,
    /// and 184 shipped passes write less than a whole pixel: 111 write the
    /// ALPHA ALONE — 52 of them named `*glow*`, the alpha channel being the
    /// bloom mask — and 73 write neither channel, which is a depth-only draw
    /// (`actor_diamondSkin`, `actor_timeStop`, `scene_invisilble_floor`).
    /// Ignoring the mask paints all 184 of them.
    bool colorWrite = true;
    bool alphaWrite = true;

    /// @brief D3DRS_DEPTHBIAS: a constant added to the [0,1] window depth.
    ///
    /// Non-zero on 28 passes, and the names say what for — `highlight_ztest`,
    /// `mesh_overlay`, and ten `particle_*_biased` variants that exist to stop
    /// a sprite z-fighting the surface it sits on. A retail program leaves it
    /// to the rasteriser, with the 1.5 slope `sub_73D940` adds when it is
    /// positive; the fallback shader applies it in its vertex stage, as
    /// `z += bias * w`, and without the slope.
    f32 depthBias = 0.0f;

    /// @brief `RenderParams::dwConstantColor`, a D3DCOLOR: what
    ///        `Render_BindShaderPass` uploads as `Constant0`.
    u32 constantColor = 0xFFFFFFFFu;
    /// @brief TAG_VS_TIMER_PERIOD (0xA0004), seconds: the cycle `randFloat.zw`
    ///        runs over.
    f32 timerPeriod = 1.0f;

    /// @brief 0 solid, 1 wireframe, 2 solid with flat shading (`sub_73D6C0`
    ///        sets FILLMODE and SHADEMODE from the one field). One shipped
    ///        wireframe pass, four flat ones; flat shading has no equivalent
    ///        here and is not reproduced.
    u32 fillMode = 0;

    /// @brief The premultiplied-alpha output mode the pass's program uses.
    ///
    /// A `_pma` program does not emit a straight colour: it multiplies the
    /// colour by the alpha it computed and then writes something else in the
    /// alpha channel, because the pass pairs `src = BLENDFACTOR (1,1,1,0)` with
    /// `dst = SRCALPHA`. `particle_transparent_pma` is the whole family in five
    /// instructions --
    ///
    ///     MUL_SAT R0.w, tex.a, color.a      ; a
    ///     MUL     R0.xyz, tex, color        ; C
    ///     MUL     result.color.xyz, R0.w, R0    ; rgb = C * a
    ///     ADD     result.color.w, -R0, 1        ; a'  = 1 - a
    ///
    /// -- and `C*a + dst*(1-a)` is exactly the over-composite the ordinary
    /// (SRCALPHA, INVSRCALPHA) pair performs. The additive variants write 1
    /// instead so the destination survives whole.
    ///
    /// 0 none. 1 premultiply and INVERT the alpha. 2 premultiply and write 1.
    /// 3 premultiply and leave the alpha alone (the `dst = INVSRCALPHA` pair,
    /// which needs no inversion). Tag 0xA002B states 1 or 2 on 56 passes; the
    /// other two `src == 11` passes carry no tag and are read from the dst.
    u32 pmaMode = 0;

    /// @brief The alpha test, which is three fields and not one.
    ///
    /// `sub_5717F0` passes (enable, func, ref) to one setter and, when the
    /// enable is clear, passes (0, 0) instead of skipping the call. Enabled on
    /// 1,346 of 1,831 passes; the func is GREATER on 1,704 and LESSEQUAL on 69,
    /// which is the same test INVERTED, so reading the ref alone gets those
    /// backwards.
    bool alphaTestEnable = false;
    u32 alphaFunc = 5; ///< D3DCMPFUNC; 5 = Greater.

    /// @brief Do these two passes together make ONE two-sided draw?
    ///
    /// D3DCULL has no two-sided value, so content that wants a sheet lit from
    /// both sides ships the same pass twice with opposite windings, the second
    /// raising the tag that negates the normal. Twelve corpus shaders do it,
    /// every one named `cloth_*`, and a build that draws pass 0 alone draws
    /// half of every cape. Set alongside `cull` rather than folded into it, so
    /// the field keeps saying what the asset says.
    bool twoSidedPair = false;
    /// TAG_VS_FLIP_NORMAL_BACKFACE (0xA003D): the back pass of such a pair,
    /// whose program negates the normal.
    bool flipBackface = false;
    u8 alphaRef = 0;   ///< 0..255; 0 = no alpha test.

    /// @brief One bit per declared `EMaterialTextureType`. A type is always a
    ///        bit position: the resolve pass indexes a 62-slot array.
    u64 declaredTypes = 0;

    /// @brief The pass's texture stages IN DECLARATION ORDER, with the address
    ///        modes only this side of the material system carries.
    ///
    /// `Render_ApplyPassRenderState` takes the sampler state from the stage,
    /// never from the MaterialTextureEntry — the entry's flags word says
    /// something else entirely (io/d3/d3_types.h: kD3UvFlagRandomPhaseU) — so
    /// this is where a layer's wrap has to come from. Ordered because
    /// `Render_GetTextureStageSlot` assigns the sampler register by POSITION in
    /// this array, which a build binding the shipped programs will need.
    struct Stage {
        i32 type = 0;
        u32 wrapBits = 0x3; ///< bit 0 repeat-U, bit 1 repeat-V.
    };
    static constexpr u32 kMaxStages = 8;
    std::array<Stage, kMaxStages> stages{};
    u32 stageCount = 0;

    /// @brief The address modes declared for @p type, or wrap/wrap when this
    ///        pass declares no such stage.
    ///
    /// Wrap is the right default rather than clamp: over the corpus's 243
    /// billboard passes the stages are 493 wrap against 140 clamp, and a
    /// clamped scrolling layer smears its last row across the whole quad.
    u32 WrapBitsFor(i32 type) const {
        for (u32 i = 0; i < stageCount; ++i)
            if (stages[i].type == type)
                return stages[i].wrapBits;
        return 0x3;
    }

    /// @brief Does this pass's vertex program ADD the vertex colour's RGB into
    ///        its light sum?
    ///
    /// True for the static-geometry families — `Scene.fx` and `Prop.fx`, whose
    /// meshes carry the level's baked light in the attribute and ship (0,0,0)
    /// outside a level. False for the actor families, which compute the whole
    /// light in the vertex shader and leave the attribute at (255,255,255);
    /// adding it there would blow every character out by a full unit.
    bool vertexColorLights = false;

    /// @brief Does this pass's vertex program route the vertex colour's ALPHA
    ///        into the interpolated alpha?
    ///
    /// `vs_irrad_*` opens `MOV result.color.w, vertex.attrib[3]`; `vs_scene`
    /// takes a uniform there instead and only the `*_vertalpha* `entries read
    /// the attribute. So this is the ActorIrrad family plus, by name, the
    /// entries that say so.
    bool vertexAlpha = false;

    /// @brief Does this pass's pixel program ADD the glow map (type 6) into its
    ///        light sum?
    ///
    /// The glow map's combine op is a property of the PROGRAM, not of the type,
    /// and the shipped programs do not agree on one:
    ///
    ///   `actor2_opaque_glow_skin`  albedo * (light * 2 + glow * k)   ADD
    ///   `scene_opaque_glow`        albedo * light * 2 + glow * k     ADD
    ///   `actor_glowTendril_..`     albedo * light * glow             MULTIPLY
    ///   `actor_complex_Trans..`    saturate(albedo + glow)           ADD to albedo
    ///
    /// So this is true only where two independent families agree — Scene.fx and
    /// ActorIrrad.fx, which both add it as light. Legacy.fx disagrees with
    /// *itself* across its own two programs, so there is no rule to implement
    /// there and the slot stays empty rather than taking one at random: adding
    /// where the original multiplies washed Imperius's wings from fire to
    /// white smoke.
    bool glowLights = false;

    /// @brief Is this an irradiance program (`ActorIrrad.fx`), whose light is
    ///        `2 * irr(N) * ambient + diffuse`?
    bool irradiance = false;

    /// @brief How many lights of each type the pass's program takes.
    D3LightCaps lightCaps;

    /// @brief Is this a level's own program (Scene, Prop, Landscape, the water,
    ///        puddle and fog families), lit by the scene lights rather than the
    ///        actor ones? See D3LightRigs::Rig.
    bool sceneLights = false;

    /// @brief Does this pass receive the scene's lights at all?
    ///
    /// `Render_EnsureShaderVariant` compiles one program per combination of
    /// five clamped light counts, each read from **this pass's own tag map**;
    /// and one further tag turns the whole light block off. `0xA000F` is that
    /// tag, and over the corpus it separates the two perfectly: value 0 on 666
    /// passes, every one of which binds a vertex program with no light block at
    /// all, and value 1 on 114, every one of which has one. Absent on the
    /// remaining 962 and the global default is ON.
    ///
    /// An unlit pass is not "dark": `result.color` is the **vertex colour,
    /// verbatim** (`MOV result.color, vertex.attrib[3]` on 552 of the 637 unlit
    /// assets), so the attribute is the whole light term and the pixel program
    /// multiplies its texture chain by it. Lighting such a surface with the
    /// scene's rig is what left Imperius's wings a dark sheet instead of fire.
    bool lit = true;

    /// `szEffectFile`, kept for the census and for diagnostics. Never switched
    /// on outside D3PassStateFor — the flags above are the switch.
    std::string effectFile;

    /// @brief `szPixelShaderEntry`, which NAMES the program the pass runs.
    ///
    /// Twelve entry points across the corpus's billboard `.prt`; `ps_legacy`
    /// covers 15,841 of 17,503 and the other eleven are a different program
    /// each. Only the particle path reads it - a surface's family is decided by
    /// @ref effectFile and the flags above.
    std::string pixelEntry;

    /// @brief The live `TAG_VS_TEXCOORD{i}_FUNC` codes, COMPACTED.
    ///
    /// Index j is the code of the j-th live slot, matching the vertex
    /// program's own output j -- `particle_blendAdd` tags
    /// (1, 10, 10, 1, 11, 11) and emits four, so entry 1 here is block slot 3.
    /// Storing it compacted is what lets a hole in the block stop mattering.
    /// See io/d3/d3_types.h for what a code says.
    std::array<u32, ::whiteout::flakes::io::kD3StageArgCount> texcoordFunc{};
    /// How many of @ref texcoordFunc are live. This is the program's texcoord
    /// count, and for a flow shader it is what separates one flow map from
    /// three.
    u32 texcoordCount = 0;

    /// @brief Does a content stage sit AFTER a type-0 hole in the stage block?
    ///
    /// This is what selects `ps_legacy`'s own BLENDADD permutation, which the
    /// entry name cannot: a `.shd` ships one compiled permutation and
    /// `szPixelShaderEntry` only names the entry it was built from. All five
    /// shipped BLENDADD shaders declare six stages as (1, 0, 0, 19, 0, 0), and
    /// they are the only five of 245 billboard passes with a hole -- the
    /// reconstruction's `BLENDADD_UNIT` is 3, which is that second content
    /// stage's DECLARED index. See D3_MATERIAL_AUDIT.md 12.4.
    bool stageHole = false;

    /// @brief Does the alpha block carry the EROSION marker (code 86)?
    ///
    /// It sits past the content stages, so `combines` never sees it. See
    /// io/d3/d3_types.h.
    bool erosion = false;

    /// @brief Did this pass carry the fixed-function stage block at all?
    ///
    /// `Legacy.fx` is the only family this shading model reproduces that does -
    /// all 855 of its corpus passes carry it - and where it is present it
    /// OVERRIDES the slot defaults, because it is the shipped answer and they
    /// are a majority rule. See D3StageArg for the grammar.
    bool stageArgs = false;

    /// @brief Types whose stage MODULATES the colour / the alpha, one bit per
    ///        `EMaterialTextureType`. Meaningless unless `stageArgs`.
    u64 colorTypes = 0;
    u64 alphaTypes = 0;

    /// @brief Types whose stage SAMPLES its texture for the colour / the alpha
    ///        at all, whatever it then does with it. Also `stageArgs` only.
    ///
    /// The weaker question, and for a chain this build cannot reproduce it is
    /// the answerable one: a stage whose code is a constant, the vertex colour
    /// or nothing genuinely does not feed that channel, while a REPLACE or an
    /// ADD does feed it and only differs in how. The particle path gates on
    /// this — over the corpus's 243 billboard passes it separates the two jobs
    /// of `alphaMap2Sampler` cleanly (type 19 alpha-only on 55, both channels
    /// on 95) where @ref colorTypes would have dropped the DIFFUSE's colour on
    /// 26 passes and drawn a plain quad.
    u64 colorSampledTypes = 0;
    u64 alphaSampledTypes = 0;
    /// @brief Types whose stage the combine block names at all. Zero bits means
    ///        the pass did not say, and the caller keeps its own default.
    u64 namedTypes = 0;

    /// @brief The stage block as an ORDERED chain, one entry per stage the pass
    ///        actually binds a texture for.
    ///
    /// The two summaries above answer "which types feed which channel", which is
    /// all a single-product shading model can use. Two of the block's operations
    /// are not commutative, though — an ADD, and a MODULATE2X/4X that saturates
    /// before the next stage reads it — so reproducing a chain needs its order.
    /// The particle path runs this; the surface path still runs the summaries.
    ///
    /// Indexed by CONTENT stage, which is not always `arTextureStages` position:
    /// a `SoftBillboard.fx` pass declares the scene depth (type 39) first and
    /// the combine block does not count it. Reading the block at the array's own
    /// index shifts every code by one on all 20 shipped soft passes.
    struct Combine {
        i32 type = 0;
        u8 colorOp = ::whiteout::flakes::io::kD3StageModulate; ///< kD3StageSkip / Modulate / Add.
        u8 alphaOp = ::whiteout::flakes::io::kD3StageModulate;
        f32 colorGain = 1.0f;
        f32 alphaGain = 1.0f;
        bool colorClamp = false; ///< Saturate after this stage, not at the end.
        bool alphaClamp = false;
    };
    std::array<Combine, kMaxStages> combines{};
    u32 combineCount = 0;

    /// @brief Where the vertex colour enters each chain.
    ///
    /// First is the ordinary case — D3D9's stage 0 takes DIFFUSE as its second
    /// argument. A leading code 3 starts from the texture alone and drops it
    /// (272 particle systems); a code-40 stage multiplies it in at the end (411);
    /// `particle_transparent_blizzard` does both.
    bool colorVcolFirst = true;
    bool colorVcolLast = false;
    bool alphaVcolFirst = true;
    bool alphaVcolLast = false;

    /// @brief The same two positions for the TEXTURE FACTOR — D3D9's
    ///        D3DTA_TFACTOR, which is `Factor` and which this renderer feeds
    ///        `(1, 1, 1, elementAlpha)`. See io/d3/d3_types.h.
    ///
    /// A chain takes it *instead of* the vertex colour at the head (units 2)
    /// and *as well as* it at the tail (code 41), so the two pairs are
    /// independent rather than an enum.
    bool colorFactorFirst = false;
    bool colorFactorLast = false;
    bool alphaFactorFirst = false;
    bool alphaFactorLast = false;

    /// @brief `TAG_VS_EDGEALPHA` (0xA0005, "Vertex Alpha Function") — what
    ///        `vs_legacy` puts in COLOR0.a.
    ///
    /// 0 is the vertex attribute; everything else is a facing term,
    /// `pow(dot(-V, N), 2 * edgealphaParams.x) * Factor.w`, with three
    /// independent sub-flags in the reconstruction and four shipped
    /// combinations. Measured over the corpus's 855 `Legacy.fx` passes and
    /// joined against the `vs_legacy` permutation that each names:
    ///
    ///     0  538   the vertex alpha                       COLOR0_A 0
    ///     1  172   rim, dot saturated                     EDGE_SAT
    ///     2  104   INVERSE rim, dot saturated             EDGE_SAT + ONEX
    ///     4   24   rim, dot raw, result clamped to <= 1   EDGE_MIN
    ///     5   17   INVERSE rim, dot raw, clamped          EDGE_MIN + ONEX
    ///
    /// The saturate/clamp axis separating {1, 2} from {4, 5} only bites where
    /// the dot leaves [0, 1], which for two unit vectors is the back face
    /// alone, so this renderer clamps both ends for all four and the pair
    /// collapses to "rim" and "inverse rim". `edgealphaParams.x` is
    /// `appearanceFX.x * surfaceTag(0x30100)`, both of which default to 1.0
    /// (`sub_746600`, `sub_746D10`), so the exponent is 2.
    u32 edgeAlpha = 0;

    /// @brief The chain's output gain per channel: the product of its stages'
    ///        MODULATE2X / MODULATE4X steps, 1 where nothing scales.
    ///
    /// Imperius's wings are (2, 4) - `cm2x` and `am4x`, which is also what the
    /// shader asset is named - and the alpha half is what makes the tendrils a
    /// sheet reaching the armour rather than a few separated strands: at x1
    /// only the peaks of `diffuse.a * mask12.a * mask14.a` clear the
    /// background, and the wing reads as detached from the model wearing it.
    f32 colorGain = 1.0f;
    f32 alphaGain = 1.0f;
};

/// @brief One texture stage of a pass, bound the way
///        `Render_ResolveMaterialTextureStages` binds it: the register is the
///        stage's POSITION in the pass, the texture the material entry of the
///        stage's TYPE, and a core asset where the material has none.
struct D3StageBinding {
    i32 type = 0; ///< `EMaterialTextureType`; 0 = an unused stage.
    /// Index into the adapter's CollectD3Textures order, or -1: then @ref core
    /// binds.
    i32 textureId = -1;
    ::whiteout::flakes::io::D3CoreTexture core = ::whiteout::flakes::io::D3CoreTexture::Black;
    bool cube = false;     ///< Sampled as a cube (type 8).
    u32 wrapBits = 0x3;    ///< D3StageWrapBits.
    u32 filter = 3;        ///< `dwFilter`: 1 point, 3 linear, 4/6 anisotropic.
    f32 lodBias = 0.0f;    ///< `flMipMapLodBias`, added to the global bias (0).
    /// `matTex[stage]` at rest: the bound entry's transform. A mode-1 entry with
    /// no authored matrix uploads ZEROS, as the engine does; a stage with no
    /// entry uploads nothing, which here is the identity.
    Matrix44f uvTransform = Matrix44f::identity();
    i32 uvTransformId = -1; ///< Palette id when the entry animates.
};

/// @brief Which half of a fade a draw belongs to.
///
/// `ActorModel_EmitSubObjectDrawCalls` draws a sub-object's opaque-chain Shaders
/// at full alpha and swaps to its translucent-chain Shaders below 1. Where the
/// two chains resolve to one asset its passes draw either way.
enum class D3FadeRole : u8 {
    Always,
    OpaqueOnly, ///< Hidden while the element alpha is below 1.
    FadedOnly,  ///< Drawn only while the element alpha is below 1.
};

/// @brief The sub-object's own shader parameters (`SubObjectAppearance::
///        arShaderParams`), which CBMain reads beside the pass's. Defaults are
///        the engine's for an absent tag (W:0x14B1098).
struct D3SurfaceTags {
    f32 edgeAlpha = 1.0f;        ///< 0x30100: scales `edgealphaParams.x`.
    f32 edgeGlow = 1.0f;         ///< 0x30101: `edgealphaParams.y`.
    f32 normalMapScale = 1.0f;   ///< 0x30102.
    f32 hitFlashExponent = 0.5f; ///< 0x30405: `hitFlashColorAdd.w`.
    /// 0x30300..0x30303: the appearanceFX curve, its two parameters and its
    /// period. Mode 0 leaves `appearanceFX` at (1, 0, 0, 0).
    i32 fxMode = 0;
    f32 fxA = 0.0f;
    f32 fxB = 0.0f;
    f32 fxPeriod = 0.0f;

    /// @brief `appearanceFX` at @p seconds, for an actor born at 0
    ///        (`sub_746D10`).
    Vector4f AppearanceFx(f32 seconds) const;
};

/// @brief Read @p params, the variant's tag map.
D3SurfaceTags D3SurfaceTagsOf(std::span<const d3n::TagMapEntry> params);

struct D3Surface {
    bool valid = false; ///< Resolved to a material with at least one texture.

    // ---- Which draw this is (D3SurfaceTable::Draws) ---------------------------
    u32 geoset = 0;
    /// Index of this pass in its `Shaders` asset.
    u32 passIndex = 0;
    i32 shadersSno = -1;
    std::string shadersName;
    /// The retail programs this pass compiles to (D3ProgramKeyFor), zero when
    /// no pass resolved.
    ::whiteout::flakes::io::D3ProgramKey program{};
    /// `dwMaterialFlags & 0xFFF`, signed: the draw's priority inside its phase.
    i16 priority = 0;
    /// This sub-object also draws a depth prepass (D3ResolvePrepass).
    bool prepassed = false;
    /// This draw is a prepass or ghost z-pass laid down for the main pass whose
    /// programs these are. Its depth has to come from the same vertex program
    /// as that pass's, or the two z-fight.
    bool depthFor = false;
    ::whiteout::flakes::io::D3ProgramKey depthForProgram{};
    D3FadeRole fade = D3FadeRole::Always;
    /// The pass's stages in declaration order — what the retail programs bind.
    std::vector<D3StageBinding> stages;
    /// Cull mode is a *pass* property in the original, and now comes from
    /// there: 713 of the corpus's 1,831 passes ask for no culling at all, and
    /// twelve more spell two-sided as a CW pass plus a CCW one.
    bool twoSided = false;
    /// RenderPass+60 x 1/255 in the original — now read from there when the
    /// ShaderMap resolves, and from the material flags when it does not.
    f32 alphaTestThreshold = 0.0f;
    /// @brief The alpha test's COMPARISON, D3DCMPFUNC, or 0 for no test.
    ///
    /// A reference alone gets 266 of the corpus's 1,831 passes wrong: 194 set a
    /// non-zero reference with the test switched OFF, and 72 compare the other
    /// way round (67 LessEqual, 5 Less), which is a cut-out with the kept and
    /// the discarded halves swapped. See D3PassState::alphaFunc.
    u32 alphaTestFunc = 0;
    bool alphaBlend = false;
    /// @brief Take no light: the vertex colour IS the light for this surface.
    ///
    /// `pass.lit` with one viewer deviation, made here because it needs the
    /// geometry. A static family's vertex colour is a LEVEL BAKE, and outside a
    /// level it ships (0, 0, 0) — measured 100 of the corpus's 132 unlit
    /// sub-objects, 39 of them `Scene.fx`. Honouring `lit` there would multiply
    /// the surface by black and draw a prop as a hole; the attribute is absent,
    /// not zero. So an all-black attribute falls back to the viewer's rig,
    /// which is the same call the shader's residency comment makes: in a viewer,
    /// missing data must not become an invisible mesh.
    ///
    /// The content this is actually for keeps its answer — Imperius's wings
    /// carry white on all 726 vertices, Malthael's on all 904.
    bool unlit = false;
    /// The pass this draw binds, when its ShaderMap resolved.
    D3PassState pass;
    D3SurfaceTags tags;

    /// MaterialColors, whole: what the light upload scales the rig with.
    d3n::MaterialColors colors{};
    // The same four, by WhiteoutLib's names, for the census and the tests.
    Vector4f diffuse = {1.0f, 1.0f, 1.0f, 1.0f};
    Vector4f specular = {0.0f, 0.0f, 0.0f, 1.0f};
    Vector4f emissive = {0.0f, 0.0f, 0.0f, 1.0f};
    Vector4f ambient = {0.0f, 0.0f, 0.0f, 1.0f};
    f32 shininess = 20.0f;
    u32 materialFlags = 0;
    /// This sub-object is positioned by one bone rather than skinned. 91% are.
    bool rigid = true;

    D3Slot slots[kD3SlotCount];

    /// @brief The `Legacy.fx` fixed-function chain, in stage order. Empty
    ///        (@ref chainCount 0) means this surface uses @ref slots.
    ///
    /// THE NAMED SLOTS ARE THE WRONG SHAPE FOR `Legacy.fx`, and it is the
    /// biggest family in the game — 855 of the corpus's 1,831 passes against
    /// ActorIrrad's 236 and Scene's 179. Every other family compiles a program
    /// per material shape and binds a texture BY TYPE, which is what makes
    /// "type 1 is the diffuse, 5 the gloss, 12/14/19 alpha masks" a reading of
    /// the data. `ps_legacy` binds by POSITION and combines by tag, so its type
    /// ids are join keys with no semantics at all: `actor_seismicSlam_wave`
    /// declares (12, 11, 13, 0) and its colour is `tex11 * tex13 * 2`, while
    /// the type 1 its material carries — `solid_alpha100`, a white square — is
    /// a stage the program never samples.
    ///
    /// Run through the slots that surface draws WHITE: the two colour layers
    /// have no slot at all (11 and 13 are unmapped), 12 lands in AlphaMask0 and
    /// contributes only its alpha, and the diffuse resolves to the white
    /// square. Which is exactly what the Death Maiden's fire swoosh, the
    /// unique two-hander's blade glow and Urzael's cannonball were.
    std::array<D3Slot, kD3MaxChainStages> chain{};
    u32 chainCount = 0;

    /// @brief This material's DISTORTION pass, resolved as a surface of its own.
    ///
    /// A `Shaders` asset can declare a scene pass and a distortion pass over the
    /// same geometry — `actor_mysticAlly` is (phase 6, phase 3) — and the two
    /// have nothing in common but the material: different stages, different
    /// chain, different edge alpha, and a different render target. So the
    /// distortion half is a second surface rather than extra fields on this
    /// one, and everything that reads a surface reads it unchanged.
    ///
    /// Null for all but 45 of the corpus's 1,506 shaders. Where the asset's
    /// ONLY pass is phase 3 — 26 of those 45, `distortion_2tex` and every
    /// `particle_distortion*` among them — this surface is a copy of that same
    /// pass and @ref D3SurfaceDrawsToScene is false: it must not reach the
    /// scene at all. Drawing it there is what made Urzael's blast wave a
    /// normal-map sphere and the Mystic Ally's caustics a blue square.
    std::shared_ptr<const D3Surface> distortion;
};

/// @brief Does this surface draw into the SCENE?
///
/// False only for a surface whose every pass is the distortion phase. The
/// distortion half then still draws, through @ref D3Surface::distortion.
inline bool D3SurfaceDrawsToScene(const D3Surface& s) {
    return !s.pass.distortion;
}

/// @brief Every pass of every sub-object, and a per-sub-object summary.
///
/// The DRAWS are what the renderer submits: one entry per pass of the
/// sub-object's Shaders (both fade halves where they differ), ordered by
/// geoset, and a SurfaceKey's `surface` indexes them. `Surface(g)` is geoset
/// g's summary — its opaque scene pass, with `distortion` naming its phase-3
/// pass — which is what the material census and the tests read.
class D3SurfaceTable final : public core::ISurfaceTable {
public:
    static constexpr core::ProductId kProduct = core::ProductId::D3;

    core::ProductId Product() const override {
        return kProduct;
    }
    usize Count() const override {
        return draws_.size();
    }

    /// @brief Geoset @p index's summary, or null when out of range — which a
    ///        draw can legitimately hit for an actor mid-reload.
    const D3Surface* Surface(u32 index) const {
        return index < surfaces_.size() ? &surfaces_[index] : nullptr;
    }
    std::vector<D3Surface>& Surfaces() {
        return surfaces_;
    }
    const std::vector<D3Surface>& Surfaces() const {
        return surfaces_;
    }

    /// @brief Draw @p index, or null when out of range.
    const D3Surface* Draw(u32 index) const {
        return index < draws_.size() ? &draws_[index] : nullptr;
    }
    std::vector<D3Surface>& Draws() {
        return draws_;
    }
    const std::vector<D3Surface>& Draws() const {
        return draws_;
    }

    /// @brief Where the hero light hangs, actor-local in game units: the
    ///        appearance's `HP_light`, else @ref kD3HeroLightFallback.
    void SetHeroLight(const Vector3f& p) {
        heroLight_ = p;
    }
    /// @brief Where a weather's head light hangs: `HP_head`, else the hero light's place.
    void SetHeadLight(const Vector3f& p) {
        headLight_ = p;
    }
    /// @brief Both of @p table (null for a model without one) under @p world,
    ///        the model's world matrix in game units.
    static D3LightPlaces LightPlaces(const D3SurfaceTable* table, const Matrix44f& world) {
        const Vector3f hero = table ? table->heroLight_ : kD3HeroLightFallback;
        const Vector3f head = table ? table->headLight_.value_or(hero) : hero;
        return {whiteout::transform_point(hero, world), whiteout::transform_point(head, world)};
    }

private:
    std::vector<D3Surface> surfaces_;
    std::vector<D3Surface> draws_;
    Vector3f heroLight_ = kD3HeroLightFallback;
    std::optional<Vector3f> headLight_;
};

/// @brief How many entries of each `EMaterialTextureType` a build saw.
///
/// Reported rather than asserted: an unrecognised type is content, and the
/// histogram is what turns "some slot is empty" into a number. The surface-table
/// test prints it over the corpus.
struct D3TypeCensus {
    std::vector<std::pair<i32, usize>> counts; ///< {rawType, entries}, ascending.
    usize unmatchedMaterials = 0;              ///< SubObjects whose name found no material.
    usize entriesPastStageCap = 0;             ///< Beyond matTex11.
};

/// @brief Build the table for @p app under @p lookIndex.
///
/// @p lookByGeoset overrides that index per geoset — a dressed character wears
/// one look per equipment slot, not one per model. Empty (the default) puts
/// every geoset on @p lookIndex, which is every model that is not a character.
///
/// @p emitted is the adapter's emission order (D3ModelAdapter::EmittedSubObjects)
/// — entry g describes geoset g — and @p textures is the same
/// `CollectD3Textures` call `GetTextures()` emits, so the two agree by
/// construction rather than by parallel iteration. @p cache resolves
/// `snoMaterial` variants and may be null. Returns an empty table rather than
/// null, so callers never branch on one.
std::unique_ptr<D3SurfaceTable>
BuildD3SurfaceTable(const d3n::Appearances& app, u32 lookIndex,
                    std::span<const ::whiteout::flakes::io::D3TextureRef> textures,
                    std::span<const ::whiteout::flakes::io::D3SubObjectRef> emitted,
                    ::whiteout::flakes::io::D3SnoCache* cache,
                    std::span<const u32> lookByGeoset = {}, D3TypeCensus* census = nullptr);

/// @brief Resolve @p variant's ShaderMap to the render state of its first pass.
///
/// Returns an unresolved state — every caller then keeps the material flags —
/// when there is no cache, no ShaderMap, or nothing on the tag chain.
/// @brief Is this Shaders one two-sided draw written as two passes?
///
/// Exposed for the corpus gate that pins the rule's population;
/// `D3PassStateFor` is what applies it. See `D3PassState::twoSidedPair`.
bool D3IsTwoSidedPassPair(const d3n::Shaders& shaders);

D3PassState D3PassStateFor(const d3n::SubObjectAppearance& variant,
                           ::whiteout::flakes::io::D3SnoCache* cache);

/// @brief The same resolve, off an `UberMaterial` alone.
///
/// A `.prt` embeds one of these and no SubObjectAppearance around it, and the
/// chain below the ShaderMap is identical for both — `ParticleSystem_Spawn`
/// calls the same `ShaderMap_ResolveShaderOpaque`. This is the whole of the
/// function; the overload above is a forwarder.
D3PassState D3PassStateFor(const d3n::UberMaterial& material,
                           ::whiteout::flakes::io::D3SnoCache* cache);

/// @brief Pass 0 of a `Shaders` asset, decoded. The entry point the corpus gate
///        uses: a `.shd` is name-keyed, so reading one needs no install and no
///        ShaderMap.
D3PassState D3PassStateOf(const d3n::Shaders& shaders);

/// @brief The same, for a NAMED pass. The tail of both resolves.
///
/// `D3PassStateFor` asks for `D3ScenePassIndex`, which is pass 0 on all but the
/// 45 shaders that declare a distortion pass; the surface builder asks a second
/// time for `D3DistortionPassIndex`.
D3PassState D3PassStateOf(const d3n::Shaders& shaders, u32 passIndex);

/// @brief Which bucket a surface draws in.
///
/// The phase decides: a pass of a phase the frame draws before Transparent (6)
/// goes in the opaque list, 6 and 7 in the transparent one, in
/// render_detail::D3Before's order. A pass with no RenderPass falls back to
/// blend-and-no-depth-write meaning Transparent. The per-frame fade half lives
/// in D3StandardShading::ClassifySurface, the only thing that sees the actor.
core::SurfaceClass D3ClassifySurface(const D3Surface& surface);

/// @brief The draw's rank in Diablo III's frame (render_detail::kD3PhaseOrder),
///        or -1 for a phase a viewer never draws. Distortion (3) answers -1:
///        its draws go to their own list.
i32 D3DrawRank(const D3Surface& surface);

/// @brief The draw's sort plane: its rank, then its material priority
///        (render_detail::D3SortPlane).
i32 D3DrawPlane(const D3Surface& surface);

/// @brief The draw's `SurfaceKey::sortOrder`: render_detail::kD3SortPrepassed
///        for a sub-object that also draws a depth prepass, else 0.
i16 D3DrawSortOrder(const D3Surface& surface);

} // namespace whiteout::flakes::renderer::profiles::diablo3

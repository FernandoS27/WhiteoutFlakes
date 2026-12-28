// ============================================================================
// WhiteoutFlakes Renderer — M3 simple material (StarCraft II / HotS `.m3`).
//
// The shader half of M3StandardShading (M3_SIMPLE_MATERIAL_DESIGN.md). NOT the
// retail permutation machine: nine of StandardMaterial's eighteen layers
// (diffuse, decal, specular, both emissives, normal, both alpha masks, gloss,
// the environment map and its mask), each through its own animated UV
// transform and fresnel term and the height layer's parallax offset,
// the retail lighting model (lighting.fx: shadowed Blinn key light + ambient +
// two diffuse-only fills, spec gated by sign(N.L)), the retail team-colour paths
// (psmateriallayer.fx: diffuse-alpha mask lerp + the TeamColor*Add combine
// ops), and the G-buffer sidecar the deferred local-light pass reads. The full
// retail-BLS system replaces this draw-for-draw behind the same surface table;
// this stays as its no-bundle fallback.
//
// Alpha follows psmaterial.fx:354-390: the material alpha is the alpha-mask
// layers times the alpha factor — the DIFFUSE alpha never reaches it (it is
// the team-colour mask, which is why using it as coverage tinted every unit's
// insignia instead of colouring it).
//
// An *engine* shader on the embedded slangc path, for m2_combiners' reason:
// `bls::PsoRequest` needs a `const BlsProgram*`, and producing a new `.bls`
// bundle needs WDX_BUILD_WC3_SHADERS — mutually exclusive with the
// WDX_USE_PREBUILT_SHADERS every fresh clone builds with.
//
// Layer presence is a uniform branch (`layerCtl[i].z`), not a permutation:
// m2_combiners' argument verbatim — a 2^6 matrix in compiled_shaders.h would
// buy back a few scalar selects. The one compile-time split is forward vs MRT,
// because Vulkan will not tolerate a PS declaring outputs the pass never
// binds — the same split WC3 keys as WC3_IS_MRT.
//
// G-buffer conventions match what GTAO already reads (gtao.slang): the normal
// MRT is VIEW-space packed *0.5+0.5 and faces the camera (z <= 0), LinearDepth
// is real view-space Z in scene units. The sidecar packs into the 4-attachment
// ceiling (gfx::kMaxColorAttachments, the WebGPU guaranteed minimum) the way
// the real engine does (m3_sidecar.slang): Normal.w carries the Blinn exponent
// and the fourth target the albedo and the coloured specular map.
// ============================================================================

// ---- Constant buffers ------------------------------------------------------
//
// Split by update frequency, both bound to both stages (Vulkan and WebGPU
// build one descriptor set from the shared layout — see m2_combiners.slang).

// The light rig is the recovered SC2 layout (core.sc2mod lightdata.xml): one
// shadowed key directional with its own specular colour, two diffuse-only
// fills ("Fill"/"Back"), and a flat ambient. lighting.fx applies the key's
// specular ONLY — fill SpecularColor exists in the data and the shader never
// reads it.
import debug_view;
import m3_sidecar;
import sc2_shadow_kernel;

// lighting.fx's single pass: 3 points and 7 spots, here one list.
static const int kM3ForwardLights = 10;

struct M3PassData
{
    float4x4 view;
    float4x4 projection;
    // The eye in world space, .w 1; an orthographic view's, the direction
    // back along it, .w 0 (Camera::SightOrigin).
    float4 cameraPosWS;
    float4 keyLightDir;      // .xyz direction the light TRAVELS, normalised
    float4 keyLightDiffuse;  // .rgb colour x multiplier
    float4 keyLightSpecular; // .rgb SpecularColor x SpecColorMultiplier (x rig HDR spec)
    float4 ambient;          // .rgb; .w = rig emissive multiplier (HDREmisMultiplier)
    float4 fillLightDir;     // .xyz direction the light travels
    float4 fillLightDiffuse; // .rgb; a zero colour disables the light
    float4 backLightDir;     // .xyz
    float4 backLightDiffuse; // .rgb
    // p_fTeamColorIntensity: .x diffuse mask exponent, .y emissive mask
    // exponent. Engine-set with no recovered data source; (1,1) is neutral and
    // shipped masks are near-binary, so the exponent barely bites.
    float4 teamParams;
    // The depth copy's axis: a world point's copy depth is dot(p, xyz) + w.
    // Not worldPos.w — the world-vertex pass's view is right-handed and a
    // geoset's left-handed.
    float4 depthAxis;
    // The grid as the floor an effect's soft fade meets (the copy leaves it
    // out): .x its height, .y 1 when this pass counts it.
    float4 ground;
    // The key cascade, for a transparent surface that samples it itself
    // (params0.w bit 16384, the map at t12): world to its clip space; .x the
    // kernel radius in shadow-map UV, .y the depth bias, .z one texel.
    float4x4 worldToShadow;
    float4 shadowKernel;
    // Forward local lights, world space, packed as m3_deferred_light.slang's;
    // .x of localCount the count. What a transparent surface with
    // TransparentLocalLights takes (params0.w bit 8192).
    float4 localCount;
    float4 localPos[kM3ForwardLights];      // .w attenuation end
    float4 localColor[kM3ForwardLights];    // .rgb diffuse; .w attenuation start
    float4 localSpecular[kM3ForwardLights]; // .rgb specular; .w cos hot
    float4 localSpot[kM3ForwardLights];     // .xyz direction; .w cos fall, < -1 omni
    // The map's height fog: .rgb its colour, .w 1 where it shows; .x density,
    // .y falloff, .z start height, .w game units a scene unit.
    float4 fogColor;
    float4 fogShape;
}

// Layer slots, in M3Surface order. Absent layers branch off on ctl.z and
// additionally bind the white default, belt and braces. Emissive2 is its own
// slot because retail pairs a team-mask emissive1 (TeamColor*Add) with the
// real glow in emissive2; AlphaMask2 is its own because retail multiplies both
// masks into the coverage rather than choosing between them.
static const int kM3LayerDiffuse = 0;
static const int kM3LayerDecal = 1;
static const int kM3LayerSpecular = 2;
static const int kM3LayerEmissive = 3;
static const int kM3LayerEmissive2 = 4;
static const int kM3LayerNormal = 5;
static const int kM3LayerAlphaMask = 6;
static const int kM3LayerGloss = 7;
static const int kM3LayerAlphaMask2 = 8;
static const int kM3LayerEnvironment = 9;
static const int kM3LayerEnvMask = 10;
static const int kM3LayerAmbientOcclusion = 11;
static const int kM3LayerLightmap = 12;
static const int kM3LayerNormalBlendMask = 13;
static const int kM3LayerNormalBlendMask2 = 14;
static const int kM3LayerNormalBlendNormal = 15;
static const int kM3LayerNormalBlendNormal2 = 16;
static const int kM3LayerHeight = 17;
static const int kM3LayerCount = 18;

// The layers an entry samples (M3SampleLayers): every 2D one but the height map
// for a colour (the environment's when it is a flat picture), the ones the alpha test reads for a caster, and those and the
// gloss for the prepass.
static const uint kM3CasterLayers =
    (1u << kM3LayerNormal) | (1u << kM3LayerAlphaMask) | (1u << kM3LayerAlphaMask2) |
    (1u << kM3LayerNormalBlendMask) | (1u << kM3LayerNormalBlendMask2) |
    (1u << kM3LayerNormalBlendNormal) | (1u << kM3LayerNormalBlendNormal2);
static const uint kM3CreepLayers = (1u << kM3LayerDiffuse) | (1u << kM3LayerSpecular) | (1u << kM3LayerNormal) |
                                    (1u << kM3LayerNormalBlendNormal);
static const uint kM3PrepassLayers = kM3CasterLayers | (1u << kM3LayerGloss);
static const uint kM3ColorLayers =
    ((1u << kM3LayerCount) - 1u) & ~(1u << kM3LayerHeight);

struct M3DrawData
{
    float4x4 world;
    // .x alphaRef (0 = no test), .y unshaded, .z specular exponent (the
    // material constant; a gloss layer modulates it per pixel),
    // .w flag bits: 1 = DoubleLambert (N.L remapped to 2*N.L - 1),
    //               2 = TwoSided (back faces flip the shading normal),
    //               4 = the energy-conserving specular dim is NOT folded into
    //                   the tint and must be evaluated per pixel,
    //               8 = the environment lookup reflects the view vector,
    //              16 = the environment cube is read at a mip biased by
    //                   (1 - gloss): SimulateRoughness beside a gloss layer,
    //              32 = ClampOutput (psmaterial.fx:432),
    //              64 = b_iModAlpha (blend 6/7), 128 = b_useBlendAdd (blend 7),
    //             256 = b_useVertexColors, 512 = b_useVertexAlpha
    //                   (MAT_ additionalFlags 0x4 / 0x8),
    //            1024 = the vertices carry a colour at all (geosets only),
    //            2048 = a world vertex's explicit frame,
    //            4096 = the surface receives the key light's shadow,
    //            8192 = the forward local lights reach it,
    //           16384 = t12 holds the key cascade, not the screen mask,
    //           32768 = those lights are per pixel and carry specular,
    //           65536 = a projector's splat laid on this geoset,
    //          131072 = a projector's splat on the ground: every layer reads
    //                   the box UV (splat.fx:229), planar ones too,
    //          262144 = a CREP (M3CreepNormal), its noise's drift in
    //                   displaceParams.x,
    //          524288 = a blend that adds, which the fog fades out instead of in.
    float4 params0;
    // `.m3` UVs are i16/2048 declared R16G16B16A16_SNORM, so the sampled value
    // is raw/32767 and the true coordinate is sample * (32767 * uvMultiply) +
    // uvOffset, where REGN v5+ carries per-region uvMultiply/uvOffset and older
    // regions imply 1/2048 and 0. The host folds the 32767 in; .x mul, .y add.
    // .z = material hdrEmissiveMultiplier (psmaterial.fx applies it to the
    // Add-family emissive sum, team adds included, so it cannot ride a tint).
    // .w = AlphaFactor (psmaterial.fx:358) — the per-draw coverage the alpha
    // mask layers multiply into, carrying the composite section multiplier.
    float4 uvTransform;
    // The instance's palette pair (gamedata.xml <TeamColors>): p_cDiffuseTeamColor
    // and p_cEmissiveTeamColor. .rgb only.
    float4 teamDiffuse;
    float4 teamEmissive;
    // rgbMultiply on all four channels.
    float4 layerTint[kM3LayerCount];
    // A solid layer's p_cConstantColor, which is its sample.
    float4 layerColor[kM3LayerCount];
    // .x = rgbAdd, the additive half of psmateriallayer.fx's
    // `cResult.rgba = cResult.rgba * multiply + add`. Its own array because an
    // HLSL cbuffer array strides by 16 bytes whatever the element type, so
    // packing it into a spare component of another array would save nothing.
    // .y on the environment slot = the blur's mip range (the cube's last
    // level), read when params0.w bit 16 is set.
    // .z = mapAlpha, the frame's sample or the layer's rest (one when neither).
    // .w = the material's multiplier on the finished layer rgb: hdrSpecular x
    // the energy dim on the specular slot.
    float4 layerAdd[kM3LayerCount];
    // .x = the UV source (M3UvSource: 0..15, see M3LayerSourceUV) in the low
    //      nibble, sampler wrap variant (0..3, the layer's UVWrapX/Y bits) in
    //      bits 4-5, ColorInvert in bit 6 and b_iClamp in bit 7;
    // .y ColorChannelSelect; .z mode (0 off, 1 texture, 2 solid colour —
    // TextureLayerFlag 0x400 —, 3 the environment's cube); .w = LayerBlendOp for the decal and emissive
    // slots, TEAMCOLOR_DIFFUSE mode (1) for the diffuse slot.
    uint4 layerCtl[kM3LayerCount];
    // p_m<L>UVTransform, the layer's animated 2x4 — psmateriallayer.fx feeds
    // it (u, v, 0, 1) and keeps .xy, so the third column and row can never
    // reach the output and only these two rows exist. .xy is the linear pair,
    // .z the translation, .w unused. Identity on 95% of shipped layers. An
    // environment cube's are the first two rows of p_mEnvironmentMapTransform
    // instead, envUvRow2 the third: .xyz linear, .w the translation.
    float4 layerUvRow0[kM3LayerCount];
    float4 layerUvRow1[kM3LayerCount];
    // CalcFresnelTerm's constants (psmateriallayer.fx).
    //   layerFresnel      .xyz p_v<L>FresnelExponentBiasScale, .w FresnelMode
    //                     (0 off, 1 standard, 2 inverted) | 4 FresnelSaturate
    //                     | 8 the transform applies | 16 re-normalise after it
    //   layerFresnelRow*  p_m<L>FresnelTransform's rows: .xyz the 3x3, .w the
    //                     translation (built per draw, against the camera)
    float4 layerFresnel[kM3LayerCount];
    float4 layerFresnelRow0[kM3LayerCount];
    float4 layerFresnelRow1[kM3LayerCount];
    float4 layerFresnelRow2[kM3LayerCount];
    // .x = SC2 units per renderer unit (1 / the profile's WorldScale), for the
    // planar-world UV mappings, which tile in game units; .y the soft falloff;
    // .z HeightMapScale, the parallax march's reach (0 off).
    float4 worldParams;
    // p_vNormalBlendingFactors and ...2: each normal-blend mask's channels,
    // dotted into the blend factor.
    float4 normalBlend[2];
    // .rgb an SC2 model particle's pose tint (white for anything else).
    float4 modelTint;
    // A DIS_: .x p_vStrength2D's numerator (strength x fade x 0.1), .yz the
    // viewport's reciprocal size in pixels, .w the buffer's encode gain
    // reciprocal.
    float4 displaceParams;
    // A splat laid on a geoset (params0.w bit 65536): world space to the
    // projector's unit cube, and its U axis in world space; .w the depth
    // fade's scale on the unit z (Sc2SplatFadeScale), 0 for none.
    float4x4 splatBox;
    float4 splatU;
    // A REF_ (psreflection.fx): .xyz p_fReflectionNormal, the mirror plane's
    // normal; .w its switches (1 the normal map bends it, 2 the strength map
    // scales it, 8 the blurred mirror is bound, 16 the blur mask picks it).
    float4 reflectNormal;
    // .x p_fReflectionStrengthMultiplier, .yz p_fDistortionStrength (per
    // view right and forward); .zw of reflectScreen the target's reciprocal size.
    float4 reflectParams;
    float4 reflectScreen;
    // A VON_ (psvolume.fx WalkVolume): world space to its UVW (the game's
    // p_mView2UV, from the world rather than the view). volumeParams .x
    // p_fDensity, .y p_fNearPlane, .z p_fFallOffValue, .w 1 when it marches
    // from the eye; volumeScroll .xyz p_vVolumeUvScroll. Per noise map: .x what
    // it reads (0 nothing, 1 its file, 2 a generated volume), .y that volume's
    // width | height << 16, .z its depth | the atlas's columns << 16.
    float4x4 volumeToUv;
    float4 volumeParams;
    float4 volumeScroll;
    uint4 volumeNoise[2];
    float4 envUvRow2;
    // p_vEnvioConstantDiffSpec, .w b_iEnvioMultipliers.
    float4 envMultipliers;
}

struct M3BoneData
{
    float4 rows[768]; // 256 bones x 3 transposed rows, bls::PackBone's layout.
}

// Per-backend binding shifts — see m2_combiners.slang for why these must be
// stated: left to itself Slang co-locates textures with the CBs in set 0,
// where nothing ever writes them.
#if defined(WGSL_TARGET) || defined(METAL_TARGET)
static const int WF_PS_BIND_OFFSET = 12;
#else
static const int WF_PS_BIND_OFFSET = 16;
#endif

[[vk::binding(0, 0)]] ConstantBuffer<M3PassData> pass : register(b0);
[[vk::binding(1, 0)]] ConstantBuffer<M3DrawData> draw : register(b1);
// Vertex stage only; the rigid entry never references it and Slang strips it
// from that entry's reflection.
[[vk::binding(2, 0)]] ConstantBuffer<M3BoneData> bones : register(b2);
// The debug entries only (DEBUG_VIEW_DESIGN.md); stripped from the others.
[[vk::binding(3, 0)]] ConstantBuffer<DebugViewData> debugView : register(b3);

// The 2D layer pool (D2): t0-t11 and t14. Each layer names its register in
// layerCtl.x bits 8-11 (M3Layer::reg, the host's kM3RegisterPool order).
[[vk::binding(WF_PS_BIND_OFFSET + 0, 1)]] Texture2D texPool0 : register(t0);
[[vk::binding(WF_PS_BIND_OFFSET + 1, 1)]] Texture2D texPool1 : register(t1);
[[vk::binding(WF_PS_BIND_OFFSET + 2, 1)]] Texture2D texPool2 : register(t2);
[[vk::binding(WF_PS_BIND_OFFSET + 3, 1)]] Texture2D texPool3 : register(t3);
[[vk::binding(WF_PS_BIND_OFFSET + 4, 1)]] Texture2D texPool4 : register(t4);
[[vk::binding(WF_PS_BIND_OFFSET + 5, 1)]] Texture2D texPool5 : register(t5);
[[vk::binding(WF_PS_BIND_OFFSET + 6, 1)]] Texture2D texPool6 : register(t6);
[[vk::binding(WF_PS_BIND_OFFSET + 7, 1)]] Texture2D texPool7 : register(t7);
[[vk::binding(WF_PS_BIND_OFFSET + 8, 1)]] Texture2D texPool8 : register(t8);
[[vk::binding(WF_PS_BIND_OFFSET + 9, 1)]] Texture2D texPool9 : register(t9);
[[vk::binding(WF_PS_BIND_OFFSET + 10, 1)]] Texture2D texPool10 : register(t10);
[[vk::binding(WF_PS_BIND_OFFSET + 11, 1)]] Texture2D texPool11 : register(t11);
[[vk::binding(WF_PS_BIND_OFFSET + 14, 1)]] Texture2D texPool12 : register(t14);
// The environment map, and the one cube in this shader. t13 rather than the
// next free register because the shared SRV bind-group layout types only
// t13/t14 as cube arrays — that layout is a slot-TYPE map, and the WC3 HD IBL
// probe that also lives at t13 never draws in the same frame as an `.m3`.
// CubeArray rather than Cube because D3D builds TEXTURECUBEARRAY SRVs for
// every cube; a lone cube is a one-element array on all four backends.
[[vk::binding(WF_PS_BIND_OFFSET + 13, 1)]] TextureCubeArray<float4> texEnv : register(t13);
// The scene's depth copy, the soft fade's (D2: t15, read by Load).
[[vk::binding(WF_PS_BIND_OFFSET + 15, 1)]] Texture2D<float4> texSceneDepth : register(t15);
// The screen mask (D2: t12, read by Load): .rba the key light's shadow colour,
// .g the AO, all 1 where nothing darkens. A transparent draw binds the key
// cascade here instead (params0.w bit 16384), or white.
[[vk::binding(WF_PS_BIND_OFFSET + 12, 1)]] Texture2D<float4> texScreenMask : register(t12);
// One sampler PER WRAP VARIANT, not per layer: the D3D12 root signature (and
// its siblings) budget four samplers per stage, and four is also exactly how
// many distinct states exist — wrap/clamp x U/V. Slot = the layer's wrap bits.
[[vk::binding(WF_PS_BIND_OFFSET + 0, 2)]] SamplerState sampWrap0 : register(s0);
[[vk::binding(WF_PS_BIND_OFFSET + 1, 2)]] SamplerState sampWrap1 : register(s1);
[[vk::binding(WF_PS_BIND_OFFSET + 2, 2)]] SamplerState sampWrap2 : register(s2);
[[vk::binding(WF_PS_BIND_OFFSET + 3, 2)]] SamplerState sampWrap3 : register(s3);

// ---- Vertex side -----------------------------------------------------------

// The `.m3` record as the adapter describes it. Normal and tangent arrive
// UNORM (retail's `ubyte4n`) and decode `2 * v - 1`; the bitangent handedness
// is normal.w, not tangent.w (which is 255 on every shipped vertex) — see
// vsmodelvertexformat.fx TranslateVert and model.fx EmitModelBinormal. Both
// UV sets ride one float4 for the TEXCOORD1 -> TEXCOORD10 toolchain reason
// m2_combiners.slang documents. The colour is the record's BGRA bytes read as
// RGBA (D3DCOLOR's order); a record without one feeds the normal's bytes, and
// params0.w bit 1024 says so.
struct VSInput
{
    float3 position    : POSITION;
    float4 boneWeights : BLENDWEIGHT;  // R8G8B8A8_UNORM
    uint4  boneIndices : BLENDINDICES; // R8G8B8A8_UINT
    float4 normal      : NORMAL;       // R8G8B8A8_UNORM: .xyz normal, .w handedness
    float4 uvs         : TEXCOORD0;    // .xy set 0, .zw set 1 (SNORM raw)
    float4 tangent     : TANGENT;      // R8G8B8A8_UNORM: .xyz tangent, .w unused
    float4 color       : COLOR;        // R8G8B8A8_UNORM over BGRA bytes
    // UV sets 2/3 (SNORM raw), under a semantic with index 0: a TEXCOORD with
    // any other index comes out of slangc renumbered (m2_combiners.slang).
    float4 uv23        : UVTWO;
}

struct VSInputRigid
{
    float3 position : POSITION;
    float4 normal   : NORMAL;
    float4 uvs      : TEXCOORD0;
    float4 tangent  : TANGENT;
    float4 color    : COLOR;
    float4 uv23     : UVTWO;
}

// One interstage signature for both PS entries, so either VS pairs with
// either PS.
struct PSInput
{
    float4 position  : SV_POSITION;
    float4 uv01      : TEXCOORD0; // decoded UV set 0 (.xy) and set 1 (.zw)
    float4 worldPos  : TEXCOORD1; // .xyz world position, .w view-space Z
    float3 normalWS  : TEXCOORD2;
    float4 tangentWS : TEXCOORD3; // .xyz tangent, .w handedness sign
    // The vertex colour: a geoset's record (1 without one), a ribbon's or a
    // particle's interpolated rgba. The material decides whether it reaches the
    // colour and the alpha (params0.w 256 / 512).
    float4 vColor    : COLOR0;
    // .xy the particle's random UV offset (zero on a geoset), .zw the screen
    // position as GenUV computes it, per vertex; and a world vertex's explicit
    // binormal, read under params0.w bit 2048 (a splat's box position under
    // 65536).
    float4 uvExtra    : TEXCOORD4;
    float4 binormalWS : TEXCOORD5;
    // A geoset's UV sets 2/3 and its bind-pose position (the planar-local
    // mappings tile it, in game units), and its bind-pose normal (the
    // triplanar-local mapping's).
    float4 uv23        : TEXCOORD6;
    float3 localPos    : TEXCOORD7;
    float3 localNormal : TEXCOORD8;
}

// vsuvmapping.fx GenUV's screen-space arm: projected and divided per vertex.
float2 M3ScreenUV(float4 clip)
{
    return (clip.xy / clip.w) * float2(0.5, -0.5) + 0.5;
}

float3 M3DecodeBasis(float3 unorm)
{
    return unorm * 2.0 - 1.0;
}

float M3Handedness(float4 normal)
{
    return (normal.w < 0.5) ? -1.0 : 1.0;
}

// Model space to animated model space, m2_combiners' M2Skin with the tangent
// along for the ride. Weights are normalised at pack time; unused lanes carry
// weight 0 and index 0, so every read is in range.
//
// Plain values rather than VSInput, and M3ClipPosition beside it, because the
// mesh overlay (m3_overlay.slang) positions through the same two: a function
// outside a stage that takes or returns a semantic-carrying struct makes the
// SDK slangc emit WGSL with `@location(0)` on every field.
void M3SkinBasis(float3 position, float3 normal, float3 tangent, float4 boneWeights,
                 uint4 boneIndices, out float3 pos, out float3 nrm, out float3 tan)
{
    pos = float3(0.0, 0.0, 0.0);
    nrm = float3(0.0, 0.0, 0.0);
    tan = float3(0.0, 0.0, 0.0);
    let p = float4(position, 1.0);
    let n = float4(normal, 0.0);
    let t = float4(tangent, 0.0);
    [unroll]
    for (int i = 0; i < 4; ++i)
    {
        let w = boneWeights[i];
        let b = boneIndices[i] * 3;
        let r0 = bones.rows[b + 0];
        let r1 = bones.rows[b + 1];
        let r2 = bones.rows[b + 2];
        pos += w * float3(dot(p, r0), dot(p, r1), dot(p, r2));
        nrm += w * float3(dot(n, r0), dot(n, r1), dot(n, r2));
        tan += w * float3(dot(t, r0), dot(t, r1), dot(t, r2));
    }
}

float4 M3ClipPosition(float3 pos, out float4 worldPos, out float4 viewPos)
{
    worldPos = mul(float4(pos, 1.0), draw.world);
    viewPos = mul(worldPos, pass.view);
    return mul(viewPos, pass.projection);
}

// A world vector on the game's axes, the inverse of the quarter turn an `.m3`
// takes into the renderer's: what the game reads off its world is read here.
float3 M3GameAxes(float3 v)
{
    return float3(v.y, -v.x, v.z);
}

// common.fx ComputeTriPlanarBlendingWeights.
float3 M3TriPlanarWeights(float3 n)
{
    let w = pow(saturate((abs(n) - 0.2) * 7.0), 3.0);
    return w / dot(w, float3(1.0, 1.0, 1.0));
}

// model.fx ComputeTriPlanarTangentSpace: the planes' tangents weighted
// together, the handedness from the weighted binormal. The game's yz plane
// takes Z as its xz plane does, so the two share a term.
float4 M3TriPlanarTangent(float3 n)
{
    let w = M3TriPlanarWeights(n);
    let tz = cross(float3(0.0, 1.0, 0.0), n);
    let txy = cross(float3(0.0, 0.0, 1.0), n);
    let t = normalize(tz * w.z + txy * (w.y + w.x));
    let b = normalize(cross(tz, n) * w.z + cross(txy, n) * (w.y + w.x));
    return float4(t, dot(b, cross(n, t)) >= 0.0 ? 1.0 : -1.0);
}

// The normal layer's triplanar mapping, which replaces the vertex's tangent
// frame (b_iUse*TriPlanarTangentSpace): 13 local, 14/15 world.
uint M3NormalTriPlanar()
{
    let ctl = draw.layerCtl[kM3LayerNormal];
    return ctl.z == 1u ? (ctl.x & 0xFu) : 0u;
}

// The local frame, before skinning, as the game builds it.
void M3LocalTriPlanarFrame(float3 n, inout float3 t, inout float handedness)
{
    if (M3NormalTriPlanar() != 13u)
        return;
    let frame = M3TriPlanarTangent(n);
    t = frame.xyz;
    handedness = frame.w;
}

PSInput M3Vertex(float3 pos, float3 nrm, float3 tan, float tanSign, float4 rawUvs, float4 rawUv23,
                 float4 rawColor, float3 localPos, float3 localNormal)
{
    PSInput o;
    float4 worldPos, viewPos;
    o.position = M3ClipPosition(pos, worldPos, viewPos);
    o.worldPos = float4(worldPos.xyz, viewPos.z);
    // Uniform scale only in the world transform, so no inverse transpose.
    //
    // No negation: decoded UNORM, the `.m3` normal agrees with its triangle
    // winding 96% of the time, the same as `.m2` (normal_orientation_test).
    // The negation this used to carry was compensating for the SNORM misread.
    o.normalWS = normalize(mul(float4(nrm, 0.0), draw.world).xyz);
    o.tangentWS = float4(normalize(mul(float4(tan, 0.0), draw.world).xyz), tanSign);
    // The world frame, after skinning.
    let tri = M3NormalTriPlanar();
    if (tri == 14u || tri == 15u)
    {
        let frame = M3TriPlanarTangent(M3GameAxes(o.normalWS));
        o.tangentWS = float4(-frame.y, frame.x, frame.z, frame.w);
    }
    o.uv01 = rawUvs * draw.uvTransform.x + draw.uvTransform.y;
    o.uv23 = rawUv23 * draw.uvTransform.x + draw.uvTransform.y;
    o.localPos = localPos;
    o.localNormal = localNormal;
    o.vColor = ((uint(draw.params0.w) & 1024u) != 0u) ? rawColor.zyxw : float4(1.0, 1.0, 1.0, 1.0);
    o.uvExtra = float4(0.0, 0.0, M3ScreenUV(o.position));
    o.binormalWS = float4(0.0, 0.0, 0.0, 0.0);
    // A splat laid on this geoset (model.fx b_splatTextureProjectorEnabled):
    // UV 0 and 1 through the projector's box, the tangent its U axis on the
    // surface; the box position rides binormalWS for the pixel's clip.
    if ((uint(draw.params0.w) & 65536u) != 0u)
    {
        let box = mul(float4(worldPos.xyz, 1.0), draw.splatBox).xyz;
        o.uv01 = float4(box.xy, box.xy);
        o.binormalWS = float4(box, 0.0);
        let t = cross(cross(o.normalWS, draw.splatU.xyz), o.normalWS);
        if (dot(t, t) > 1e-8)
            o.tangentWS = float4(normalize(t), -1.0);
    }
    return o;
}

[shader("vertex")]
PSInput vsM3Standard(VSInputRigid input)
{
    let n = M3DecodeBasis(input.normal.xyz);
    float3 t = M3DecodeBasis(input.tangent.xyz);
    float handedness = M3Handedness(input.normal);
    M3LocalTriPlanarFrame(n, t, handedness);
    return M3Vertex(input.position, n, t, handedness, input.uvs, input.uv23, input.color, input.position, n);
}

[shader("vertex")]
PSInput vsM3StandardSkinned(VSInput input)
{
    let n = M3DecodeBasis(input.normal.xyz);
    float3 t = M3DecodeBasis(input.tangent.xyz);
    float handedness = M3Handedness(input.normal);
    M3LocalTriPlanarFrame(n, t, handedness);
    float3 pos, nrm, tan;
    M3SkinBasis(input.position, n, t, input.boneWeights, input.boneIndices, pos, nrm, tan);
    return M3Vertex(pos, nrm, tan, handedness, input.uvs, input.uv23, input.color, input.position, n);
}

// ---- Pixel side ------------------------------------------------------------

// ColorChannelSelect. RGB forces alpha to 1; the single-channel modes splat,
// which is what lets one helper serve colour layers and mask layers alike.
// 6 is the renderer's own (kM3ChannelsLuminance): an STBM's specular.
float4 SelectChannels(float4 t, uint sel)
{
    switch (sel)
    {
    case 1u: return t;                            // RGBA
    case 2u: return float4(t.a, t.a, t.a, t.a);   // Alpha
    case 3u: return float4(t.r, t.r, t.r, t.r);   // Red
    case 4u: return float4(t.g, t.g, t.g, t.g);   // Green
    case 5u: return float4(t.b, t.b, t.b, t.b);   // Blue
    case 6u: { float l = dot(t.rgb, float3(0.3, 0.59, 0.11)); return float4(l, l, l, l); }
    default: return float4(t.rgb, 1.0);           // RGB
    }
}

// One layer's contribution: channel select, team colour, tint. Callers branch
// on ctl.z != 0 themselves so an absent layer costs nothing.
//
// A solid layer's constant colour IS its sample (psmateriallayercolor.fx:14),
// so everything below acts on it: an RGB select forces its alpha to 1, an
// invert inverts it.
//
// The team-colour lerp is psmateriallayer.fx:213-215 verbatim: gated on
// ChannelSelect != RGB, keyed on the RAW sampled alpha (pre-select, pre-tint),
// and it forces the layer alpha to 1. Only the diffuse slot carries mode 1 —
// emissive team colour arrives through the TeamColor*Add combine ops instead.
float4 M3LayerValue(uint slot, float4 texel, float3 n, float3 toEye)
{
    let ctl = draw.layerCtl[slot];
    let sample = (ctl.z == 2u) ? draw.layerColor[slot] : texel;
    float4 v = SelectChannels(sample, ctl.y);
    // psmateriallayer.fx: `cResult.a *= p_vMultiplyAddAlphaTrans.z` right after
    // the channel select, so the ops below and the alpha masks all read it.
    v.a *= draw.layerAdd[slot].z;
    if (ctl.w == 1u && ctl.y != 0u)
    {
        let mask = saturate(pow(max(sample.a, 0.0), pass.teamParams.x));
        v = float4(lerp(draw.teamDiffuse.rgb, v.rgb, mask), 1.0);
    }
    // psmateriallayer.fx ComputeLayerColorInternal, its last four steps:
    // ColorInvert, then `rgba * multiply + add`, then ColorClamp, then the
    // fresnel term scaling the whole thing. `add` is not cosmetic — the
    // environment layer that ships with the golden Adept is authored (x1.5,
    // +0.4) under a Mod op, so dropping the +0.4 multiplied the whole model
    // down to bronze.
    if ((ctl.x & 0x40u) != 0u)
        v = float4(1.0, 1.0, 1.0, 1.0) - v;
    v = v * draw.layerTint[slot] + draw.layerAdd[slot].x;
    if ((ctl.x & 0x80u) != 0u)
        v = saturate(v);
    if (draw.layerFresnel[slot].w != 0.0)
        v *= M3FresnelTerm(slot, n, toEye);
    // The material's own multiplier, after the clamp, as retail applies it.
    v.rgb *= draw.layerAdd[slot].w;
    return v;
}

// p_vTerrainTiling as the game sets it with no map loaded (4.8 0x1029726ca
// writes qword_103C2C0B0); on a map it is the terrain's own, about the same.
static const float kM3TerrainTiling = 0.09375;

// The layer's UV before its transform, by its source code (M3UvSource):
// vsuvmapping.fx GenUV's arms, each read from what this producer's vertex
// carries. Planar local tiles the bind-pose position at 0.09375 per game
// unit; planar world the world position at the terrain tiling.
float2 M3LayerSourceUV(uint slot, PSInput input)
{
    if ((uint(draw.params0.w) & 131072u) != 0u)
        return input.uv01.xy;
    switch (draw.layerCtl[slot].x & 0xFu)
    {
    case 1u: return input.uv01.zw;
    case 2u: return input.uv23.xy;
    case 3u: return input.uv23.zw;
    case 4u: return input.uv01.zw + input.uvExtra.xy;
    case 5u: return input.uvExtra.zw;
    case 6u: { let p = input.localPos.yz * 0.09375; return float2(p.x, 1.0 - p.y); }
    case 7u: { let p = input.localPos.xz * 0.09375; return float2(p.x, 1.0 - p.y); }
    case 8u: { let p = input.localPos.xy * 0.09375; return float2(p.x, 1.0 - p.y); }
    case 9u: { let p = M3GameAxes(input.worldPos.xyz).yz * (draw.worldParams.x * kM3TerrainTiling); return float2(p.x, 1.0 - p.y); }
    case 10u: { let p = M3GameAxes(input.worldPos.xyz).xz * (draw.worldParams.x * kM3TerrainTiling); return float2(p.x, 1.0 - p.y); }
    case 11u: { let p = M3GameAxes(input.worldPos.xyz).xy * (draw.worldParams.x * kM3TerrainTiling); return float2(p.x, 1.0 - p.y); }
    case 12u: return float2(0.0, 0.0);
    default: return input.uv01.xy;
    }
}

// psparallax.fx OffsetUVEmitter: the parallax offset every UV emitter takes
// before its transform. Set once, at the top of ShadeM3.
static float2 gParallax = float2(0.0, 0.0);

// The layer's UV, through its own UV transform — pscommon.fx GetUVEmitter,
// which is where a scrolling texture actually scrolls.
float2 M3LayerUV(uint slot, PSInput input)
{
    let p = float3(M3LayerSourceUV(slot, input) + gParallax, 1.0);
    return float2(dot(p, draw.layerUvRow0[slot].xyz), dot(p, draw.layerUvRow1[slot].xyz));
}

// Sample @p t with the layer's wrap variant. The selector is a per-draw
// constant, so the branch is uniform and the implicit gradients are safe.
float4 M3SampleWrap(Texture2D t, uint wrap, float2 uv)
{
    switch (wrap)
    {
    case 1u: return t.Sample(sampWrap1, uv);
    case 2u: return t.Sample(sampWrap2, uv);
    case 3u: return t.Sample(sampWrap3, uv);
    default: return t.Sample(sampWrap0, uv);
    }
}

// Both selectors are per-draw constants, so the branches are uniform.
float4 M3SampleReg(uint reg, uint wrap, float2 uv)
{
    switch (reg)
    {
    case 1u: return M3SampleWrap(texPool1, wrap, uv);
    case 2u: return M3SampleWrap(texPool2, wrap, uv);
    case 3u: return M3SampleWrap(texPool3, wrap, uv);
    case 4u: return M3SampleWrap(texPool4, wrap, uv);
    case 5u: return M3SampleWrap(texPool5, wrap, uv);
    case 6u: return M3SampleWrap(texPool6, wrap, uv);
    case 7u: return M3SampleWrap(texPool7, wrap, uv);
    case 8u: return M3SampleWrap(texPool8, wrap, uv);
    case 9u: return M3SampleWrap(texPool9, wrap, uv);
    case 10u: return M3SampleWrap(texPool10, wrap, uv);
    case 11u: return M3SampleWrap(texPool11, wrap, uv);
    case 12u: return M3SampleWrap(texPool12, wrap, uv);
    default: return M3SampleWrap(texPool0, wrap, uv);
    }
}

// One sample, or a triplanar layer's three blended (M3TriPlanarUVs), through
// ONE register switch in a loop: inlined at every call site, three more
// switches made the debug entries' fxc compile take minutes.
float4 M3SampleLayer(uint slot, PSInput input)
{
    let ctl = draw.layerCtl[slot].x;
    let reg = (ctl >> 8) & 0xFu;
    let wrap = (ctl >> 4) & 0x3u;
    float2 uv[3];
    float3 weight = float3(1.0, 0.0, 0.0);
    float2 dx = float2(0.0, 0.0);
    float2 dy = float2(0.0, 0.0);
    uint planes = 1u;
    if ((ctl & 0xFu) >= 13u)
    {
        M3TriPlanarUVs(slot, input, reg, uv[0], uv[1], uv[2], weight);
        planes = 3u;
    }
    else
    {
        uv[0] = M3LayerUV(slot, input);
        uv[1] = uv[0];
        uv[2] = uv[0];
        dx = ddx(uv[0]);
        dy = ddy(uv[0]);
    }
    float4 texel = float4(0.0, 0.0, 0.0, 0.0);
    [loop]
    for (uint k = 0u; k < planes; ++k)
        texel += M3SampleRegGrad(reg, wrap, uv[k], dx, dy) * weight[k];
    return texel;
}

// Every mapped layer's sample, by slot, taken in one loop so ShadeM3 holds ONE
// register switch: inlined at each of its seventeen reads it was a thousand
// texture reads, ten seconds of fxc in a browser. @p wanted is a mask of slots.
static float4 gTexel[kM3LayerCount];

void M3SampleLayers(PSInput input, uint wanted)
{
    [loop]
    for (uint slot = 0u; slot < uint(kM3LayerCount); ++slot)
    {
        gTexel[slot] = float4(0.0, 0.0, 0.0, 0.0);
        if (((wanted >> slot) & 1u) != 0u && draw.layerCtl[slot].z == 1u)
            gTexel[slot] = M3SampleLayer(slot, input);
    }
}

// psuvmapping.fx TriplanarAtlas: a two-cell atlas, the Z plane's image on the
// left and the X and Y planes' on the right, each frac'd into its cell.
void M3TriPlanarAtlas(float4 p, float3 n, float3 s, out float2 uvZ, out float2 uvY, out float2 uvX)
{
    var uvCalc = frac(s.xy);
    var uvReverse = frac(-s.xyzy);
    uvCalc = uvCalc * p.x + p.w;
    uvReverse = uvReverse * p.xyyx + p.wzzw;
    uvZ = float2(n.z >= 0.0 ? uvCalc.x : uvReverse.x, uvReverse.y);
    uvY = float2((n.y >= 0.0 ? uvReverse.x : uvCalc.x) + 0.5, uvReverse.z);
    uvX = float2((n.x >= 0.0 ? uvCalc.y : uvReverse.w) + 0.5, uvReverse.z);
}

// psmateriallayercolor.fx SampleLayer's triplanar arm (a geoset's mappings
// 16-18): vsuvmapping.fx's (position + offset) x scale, in game units,
// through the atlas the texture's size sets (CMaterial_BindStandardLayers
// 0x1028ba180, a half-texel inset per cell). The Z, Y and X planes' UVs and
// the normal's weights for them, which the caller samples at mip 0 (psutils.fx
// SampleTriPlanarTexture's -20 bias). The layer's UV rows carry its offset and
// scale.
void M3TriPlanarUVs(uint slot, PSInput input, uint reg, out float2 uvZ, out float2 uvY, out float2 uvX,
                    out float3 weight)
{
    let source = draw.layerCtl[slot].x & 0xFu;
    let worldPos = M3GameAxes(input.worldPos.xyz) * draw.worldParams.x;
    let pos = source == 13u ? input.localPos
              : source == 14u ? worldPos
                              : float3(worldPos.xy, input.localPos.z);
    let s = (pos + draw.layerUvRow0[slot].xyz) * draw.layerUvRow1[slot].xyz;
    let n = normalize(source == 13u ? input.localNormal : M3GameAxes(input.normalWS));
    weight = M3TriPlanarWeights(n).zyx;
    let size = float2(M3RegDimensions(reg));
    let atlas = float4(0.5 - 1.0 / size.x, 1.0 - 1.0 / size.y, 0.5 / size.y, 0.5 / size.x);
    M3TriPlanarAtlas(atlas, n, s, uvZ, uvY, uvX);
}

uint2 M3RegDimensions(uint reg)
{
    uint w = 1, h = 1;
    switch (reg)
    {
    case 1u: texPool1.GetDimensions(w, h); break;
    case 2u: texPool2.GetDimensions(w, h); break;
    case 3u: texPool3.GetDimensions(w, h); break;
    case 4u: texPool4.GetDimensions(w, h); break;
    case 5u: texPool5.GetDimensions(w, h); break;
    case 6u: texPool6.GetDimensions(w, h); break;
    case 7u: texPool7.GetDimensions(w, h); break;
    case 8u: texPool8.GetDimensions(w, h); break;
    case 9u: texPool9.GetDimensions(w, h); break;
    case 10u: texPool10.GetDimensions(w, h); break;
    case 11u: texPool11.GetDimensions(w, h); break;
    case 12u: texPool12.GetDimensions(w, h); break;
    default: texPool0.GetDimensions(w, h); break;
    }
    return uint2(w, h);
}

// psmaterial.fx DecodeNormalInternal: a DXT5nm map — x rides alpha, y green,
// z reconstructed — onto the surface's frame. RAW, through the layer's UV
// transform and nothing else (see the normal slot in ShadeM3).
float3 M3DecodeNormalMap(float4 texel, PSInput input, float3 n, uint flags)
{
    float2 nxy = texel.ag * 2.0 - 1.0;
    let nz = sqrt(saturate(1.0 - dot(nxy, nxy)));
    if ((flags & 2048u) != 0u)
    {
        // A world vertex hands over its whole frame, unnormalised as the
        // game's (pslighting.fx:39-64): a stretched particle's binormal
        // carries its length.
        return normalize(input.tangentWS.xyz * nxy.x + input.binormalWS.xyz * nxy.y + n * nz);
    }
    let t = normalize(input.tangentWS.xyz);
    let b = cross(n, t) * input.tangentWS.w;
    return normalize(t * nxy.x + b * nxy.y + n * nz);
}

// M3SampleWrap and M3SampleReg at explicit gradients, for a sample in a loop.
float4 M3SampleWrapGrad(Texture2D t, uint wrap, float2 uv, float2 dx, float2 dy)
{
    switch (wrap)
    {
    case 1u: return t.SampleGrad(sampWrap1, uv, dx, dy);
    case 2u: return t.SampleGrad(sampWrap2, uv, dx, dy);
    case 3u: return t.SampleGrad(sampWrap3, uv, dx, dy);
    default: return t.SampleGrad(sampWrap0, uv, dx, dy);
    }
}

float4 M3SampleRegGrad(uint reg, uint wrap, float2 uv, float2 dx, float2 dy)
{
    switch (reg)
    {
    case 1u: return M3SampleWrapGrad(texPool1, wrap, uv, dx, dy);
    case 2u: return M3SampleWrapGrad(texPool2, wrap, uv, dx, dy);
    case 3u: return M3SampleWrapGrad(texPool3, wrap, uv, dx, dy);
    case 4u: return M3SampleWrapGrad(texPool4, wrap, uv, dx, dy);
    case 5u: return M3SampleWrapGrad(texPool5, wrap, uv, dx, dy);
    case 6u: return M3SampleWrapGrad(texPool6, wrap, uv, dx, dy);
    case 7u: return M3SampleWrapGrad(texPool7, wrap, uv, dx, dy);
    case 8u: return M3SampleWrapGrad(texPool8, wrap, uv, dx, dy);
    case 9u: return M3SampleWrapGrad(texPool9, wrap, uv, dx, dy);
    case 10u: return M3SampleWrapGrad(texPool10, wrap, uv, dx, dy);
    case 11u: return M3SampleWrapGrad(texPool11, wrap, uv, dx, dy);
    case 12u: return M3SampleWrapGrad(texPool12, wrap, uv, dx, dy);
    default: return M3SampleWrapGrad(texPool0, wrap, uv, dx, dy);
    }
}

// From a world point toward the eye, not normalised.
float3 M3TowardEye(float3 worldPos)
{
    return pass.cameraPosWS.xyz - worldPos * pass.cameraPosWS.w;
}

// Where a world point's line of sight starts: the eye, or, orthographic, the
// point of the eye's plane straight behind it.
float3 M3SightStart(float3 worldPos)
{
    if (pass.cameraPosWS.w > 0.5)
        return pass.cameraPosWS.xyz;
    return worldPos - pass.depthAxis.xyz * (dot(worldPos, pass.depthAxis.xyz) + pass.depthAxis.w);
}

// psparallax.fx ApplyParallax, the arm retail keys take (b_iUsePOMNew,
// ComputeParallaxOffsetNew): the eye in the normal map's tangent frame
// (model.fx EmitParallaxVector), marched down the height layer's channel from
// height 1 in 12 linear steps, then 4 binary ones. The height is read raw,
// through the normal layer's UV and its own transform (psmainshading.fx:136),
// at the start's gradients as the old arm reads it. The host gives the height
// map register 0 (AssignRegisters), so the loops carry no register switch.
float2 M3ParallaxOffset(PSInput input)
{
    let scale = draw.worldParams.z;
    let ctl = draw.layerCtl[kM3LayerHeight];
    if (scale <= 0.0 || ctl.z != 1u)
        return float2(0.0, 0.0);
    let n = normalize(input.normalWS);
    let t = normalize(input.tangentWS.xyz);
    let b = cross(n, t) * input.tangentWS.w;
    let toEye = normalize(M3TowardEye(input.worldPos.xyz));
    float3 ray = float3(dot(t, toEye), dot(b, toEye), dot(n, toEye));
    ray /= -ray.z;
    ray.xy *= scale;

    let source = draw.layerCtl[kM3LayerNormal].z == 1u ? kM3LayerNormal : kM3LayerHeight;
    let s = float3(M3LayerSourceUV(source, input), 1.0);
    let uv = float2(dot(s, draw.layerUvRow0[kM3LayerHeight].xyz), dot(s, draw.layerUvRow1[kM3LayerHeight].xyz));
    let wrap = (ctl.x >> 4) & 0x3u;
    let dx = ddx(uv);
    let dy = ddy(uv);
    float3 p = float3(uv, 1.0);
    ray /= 12.0;
    [loop]
    for (int i = 0; i <= 12; ++i)
    {
        if (p.z > SelectChannels(M3SampleWrapGrad(texPool0, wrap, p.xy, dx, dy), ctl.y).a)
            p += ray;
    }
    [loop]
    for (int j = 0; j < 4; ++j)
    {
        ray *= 0.5;
        if (p.z > SelectChannels(M3SampleWrapGrad(texPool0, wrap, p.xy, dx, dy), ctl.y).a)
            p += 2.0 * ray;
        p -= ray;
    }
    return p.xy - uv;
}

// The grid's depth along this pixel's ray, seen from above only, as the depth
// copy lays it (depth_copy.slang); far where the ray never meets it.
float M3GroundDepth(float3 worldPos)
{
    let eye = M3SightStart(worldPos);
    let dir = worldPos - eye;
    if (eye.z <= pass.ground.x || dir.z >= 0.0)
        return 3.0e38;
    let hit = eye + dir * ((pass.ground.x - eye.z) / dir.z);
    return dot(hit, pass.depthAxis.xyz) + pass.depthAxis.w;
}

// psshadow.fx ShadowIntensity at this pixel's own position, for a transparent
// surface: the screen mask is the opaques', so it reads the cascade bound at
// t12 instead. The mask pass's kernel; each tap a 2x2 compare by Load, there being no comparison sampler to spare.
float M3ShadowTap(float2 uv, float ref, int2 size)
{
    let t = uv * float2(size) - 0.5;
    let i = int2(floor(t));
    let f = t - float2(i);
    float s[4];
    [unroll]
    for (int k = 0; k < 4; ++k)
    {
        let at = clamp(i + int2(k & 1, k >> 1), int2(0, 0), size - 1);
        s[k] = (ref <= texScreenMask.Load(int3(at, 0)).r) ? 1.0 : 0.0;
    }
    return lerp(lerp(s[0], s[1], f.x), lerp(s[2], s[3], f.x), f.y);
}

float M3KeyShadow(float3 worldPos, float2 pixel)
{
    let clip = mul(float4(worldPos, 1.0), pass.worldToShadow);
    let sc = clip.xyz / clip.w;
    let uv = float2(sc.x * 0.5 + 0.5, 0.5 - sc.y * 0.5);
    // b_iBiasAdjustment: each tap compares against the receiver's plane. The
    // derivatives first, while every lane of the quad is still here.
    let d = float3(uv, sc.z);
    let dx = ddx(d);
    let dy = ddy(d);
    if (any(uv <= 0.0) || any(uv >= 1.0) || sc.z >= 1.0)
        return 1.0;
    uint w, h;
    texScreenMask.GetDimensions(w, h);
    let slope = Sc2ShadowSlope(dx, dy);
    let bias = pass.shadowKernel.y + (abs(slope.x) + abs(slope.y)) * pass.shadowKernel.z;
    let turn = Sc2ShadowTurn(pixel);
    float sum = 0.0;
    [unroll]
    for (int i = 0; i < kSc2ShadowTapCount; ++i)
    {
        let o = Sc2ShadowTap(i, turn) * pass.shadowKernel.x;
        sum += M3ShadowTap(uv + o, sc.z - bias + dot(slope, o), int2(int(w), int(h)));
    }
    return sum / float(kSc2ShadowTapCount);
}

// lighting.fx's single-passed point and spot lights (lighttypes.fx), what a
// transparent surface with TransparentLocalLights takes: the deferred pass's
// curve (m3_deferred_light.slang), its diffuse and the light's own specular
// colour added to the totals the material multiplies.
void M3AddLocalLights(float3 worldPos, float3 n, float3 toEye, float specPower, bool dblLambert,
                      inout float3 lightDiffuse, inout float3 lightSpecular)
{
    let count = int(pass.localCount.x);
    for (int i = 0; i < kM3ForwardLights; ++i)
    {
        if (i >= count)
            break;
        let toLight = pass.localPos[i].xyz - worldPos;
        let d = length(toLight);
        let attenEnd = pass.localPos[i].w;
        let attenStart = pass.localColor[i].w;
        let window = saturate((attenEnd - d) / max(attenEnd - attenStart, 1e-4));
        float atten = window * window;
        let cosFall = pass.localSpot[i].w;
        if (cosFall >= -1.0)
        {
            let cosHot = pass.localSpecular[i].w;
            let cosTheta = saturate(dot(-toLight / max(d, 1e-4), pass.localSpot[i].xyz));
            let cone = saturate((cosTheta - cosFall) / max(cosHot - cosFall, 1e-4));
            atten *= cone * cone;
        }
        let l = toLight / max(d, 1e-4);
        float ndl = dot(n, l);
        if (dblLambert)
            ndl = 2.0 * ndl - 1.0;
        ndl = saturate(ndl);
        if (atten <= 0.0 || ndl <= 0.0)
            continue;
        lightDiffuse += pass.localColor[i].rgb * ndl * atten;
        lightSpecular += pass.localSpecular[i].rgb * pow(saturate(dot(n, normalize(l + toEye))), specPower) * atten;
    }
}

// psmateriallayer.fx CalcFresnelTerm. `V` is EyeToVertexFresnel, which
// model_vs.fx emits as normalize(worldPos - eyePos) — the negation of the
// view vector this shader already carries.
//
// b_i<Layer>FresnelSaturate (LAYR 0x20000) picks `1 - saturate(-dot)` over
// `1 - abs(dot)`; the two differ only where the normal faces away.
float M3FresnelTerm(uint slot, float3 n, float3 toEye)
{
    let p = draw.layerFresnel[slot];
    let mode = uint(p.w);
    float3 v = -toEye;
    if ((mode & 8u) != 0u)
    {
        let r0 = draw.layerFresnelRow0[slot];
        let r1 = draw.layerFresnelRow1[slot];
        let r2 = draw.layerFresnelRow2[slot];
        v = float3(dot(r0.xyz, v) + r0.w, dot(r1.xyz, v) + r1.w, dot(r2.xyz, v) + r2.w);
        if ((mode & 16u) != 0u)
            v = normalize(v);
    }
    float f = ((mode & 4u) != 0u) ? 1.0 - saturate(-dot(n, v)) : 1.0 - abs(dot(n, v));
    f = pow(max(f, 0.0001), p.x);
    if ((mode & 3u) == 2u)
        f = 1.0 - f;
    return saturate(f * p.z + p.y);
}

// LayerBlendOp — psmateriallayer.fx : CombineLayerColor, all seven ops. The
// TeamColor ops add the team colour scaled by the layer's (tinted) alpha; the
// layer's own rgb never reaches them.
float3 M3ApplyBlendOp(float3 base, float4 layer, uint op)
{
    switch (op)
    {
    case 1u: return base * layer.rgb * 2.0;                 // Mod2x
    case 2u: return base + layer.rgb * layer.a;             // Add
    case 3u: return lerp(base, layer.rgb, layer.a);         // Lerp
    case 4u:                                                // TeamColorEmissiveAdd
        return base + saturate(pow(max(layer.a, 0.0), pass.teamParams.y)) *
                          draw.teamEmissive.rgb;
    case 5u: return base + layer.a * draw.teamDiffuse.rgb;  // TeamColorDiffuseAdd
    case 6u: return base + layer.rgb;                       // AddNoAlpha
    default: return base * layer.rgb;                       // Mod
    }
}

// True for the ops that fold straight into the lit colour; the Add family
// accumulates and is scaled by the emissive multipliers (psmaterial.fx:240-276).
bool M3OpIsModFamily(uint op)
{
    return op == 0u || op == 1u || op == 3u;
}

// noisequad.fx's height pass: the creep's height under two drifts of its noise.
// The host puts the height map on register 0 and the noise on 1.
float M3CreepHeight(float2 uv, float2 dx, float2 dy)
{
    let drift = float2(draw.displaceParams.x, draw.displaceParams.x * 0.05);
    let h = texPool0.SampleGrad(sampWrap3, uv, dx, dy);
    let noise = texPool1.SampleGrad(sampWrap3, uv + drift, dx, dy).x +
                texPool1.SampleGrad(sampWrap3, uv - drift, dx, dy).x - 1.0;
    return h.x + noise * 2.0 * 0.45 * h.w;
}

// p_vCreepBaseTextureTiling (0x103BA136C), taken as game units a tile, and the
// textures' 15 degree turn.
static const float kM3CreepTile = 14.0;
static const float2 kM3CreepTurn = float2(0.9659258, 0.2588190);

// pscreep.fx over its three planes (GetCreepTextureUV), the base, the specular
// and the edge map (registers 2 to 4) left in gTexel. The normal is the edge
// map's own, giving way inside to the one noisequad.fx makes of the height map,
// a 256th apart. @p edged is false until the edge map is in.
float3 M3CreepSample(PSInput input, float3 nGeom, float cover, bool edged)
{
    let p = M3GameAxes(input.worldPos.xyz) * (draw.worldParams.x / kM3CreepTile);
    let px = ddx(p);
    let py = ddy(p);
    let n = M3GameAxes(nGeom);
    let weights = M3TriPlanarWeights(n).zyx;
    let side = float3(n.x < 0.0 ? -1.0 : 1.0, n.y < 0.0 ? -1.0 : 1.0, n.z < 0.0 ? -1.0 : 1.0);
    float4 base = float4(0.0, 0.0, 0.0, 0.0);
    float4 spec = base;
    float4 edge = base;
    float3 normal = float3(0.0, 0.0, 0.0);
    [loop]
    for (uint k = 0u; k < 3u; ++k)
    {
        let w = weights[k];
        if (w < 0.004)
            continue;
        let a = k == 0u ? float3(side.z, 0.0, 0.0) : k == 1u ? float3(-side.y, 0.0, 0.0) : float3(0.0, side.x, 0.0);
        let b = k == 0u ? float3(0.0, -1.0, 0.0) : float3(0.0, 0.0, -1.0);
        let u = kM3CreepTurn.x * a - kM3CreepTurn.y * b;
        let v = kM3CreepTurn.y * a + kM3CreepTurn.x * b;
        let uv = float2(dot(p, u), dot(p, v));
        let dx = float2(dot(px, u), dot(px, v));
        let dy = float2(dot(py, u), dot(py, v));
        base += texPool2.SampleGrad(sampWrap3, uv, dx, dy) * w;
        spec += texPool3.SampleGrad(sampWrap3, uv, dx, dy) * w;
        let rim = edged ? texPool4.SampleGrad(sampWrap3, uv, dx, dy) : float4(0.5, 0.5, 1.0, 1.0);
        edge += rim * w;
        let h = M3CreepHeight(uv, dx, dy);
        let d = clamp(float2(M3CreepHeight(uv + float2(1.0 / 256.0, 0.0), dx, dy) - h,
                             M3CreepHeight(uv + float2(0.0, 1.0 / 256.0), dx, dy) - h) * 8.0, -1.0, 1.0);
        let c = sqrt(1.0 - d * d);
        let inner = normalize(float3(-d.x * c.y, -c.x * d.y, c.x * c.y));
        let m = normalize(lerp(rim.rgb * 2.0 - 1.0, inner, saturate((cover - 0.75) * 4.0)));
        let t = normalize(u - n * dot(n, u));
        let s = normalize(v - n * dot(n, v));
        normal += (t * m.x + s * m.y + n * m.z) * w;
    }
    gTexel[kM3LayerDiffuse] = base;
    gTexel[kM3LayerSpecular] = spec;
    gTexel[kM3LayerNormal] = edge;
    normal = normalize(normal);
    return float3(-normal.y, normal.x, normal.z);
}

// common.fx FogDensity: the height fog integrated from the eye to the surface.
float M3FogDensity(float3 worldPos)
{
    let eye = M3SightStart(worldPos) * pass.fogShape.w;
    let ray = worldPos * pass.fogShape.w - eye;
    float fog = pass.fogShape.x * length(ray) * exp((pass.fogShape.z - eye.z) * pass.fogShape.y);
    if (abs(ray.z) > 0.01)
    {
        let t = clamp(pass.fogShape.y * ray.z, -88.0, 88.0);
        fog = t == 0.0 ? 0.0 : fog * (1.0 - exp(-t)) / t;
    }
    return saturate(fog);
}

// psfog.fx ApplyFog: an additive surface bends to the fog's colour, then to
// nothing (or to what it covers of the fog, premultiplied); any other becomes it.
float3 M3ApplyFog(float3 color, float alpha, float3 worldPos, uint flags)
{
    let fog = M3FogDensity(worldPos);
    if ((flags & 524288u) == 0u)
        return lerp(color, pass.fogColor.rgb, fog);
    let lit = saturate(dot(color, color) * alpha);
    let bent = lerp(color, pass.fogColor.rgb + color, fog * lit);
    return lerp(bent, (flags & 128u) != 0u ? pass.fogColor.rgb * alpha : float3(0.0, 0.0, 0.0), fog * fog);
}

struct M3Shaded
{
    float3 color;
    float alpha;
    float3 normalWS;    // shading normal, after the map and the viewer flip
    float3 albedo;      // what the sidecar's diffuse target carries
    float3 specColor;   // what the sidecar's specular target carries
    float specPower;
    // The terms the colour is built from, for the debug entries. The sidecar
    // fields above collapse to zero on an unshaded surface; these do not.
    float3 diffuse;
    float3 specular;
    float3 nGeom;
    float3 lightDiffuse;
    float3 lightSpecular;
    float3 emissiveAdd;
    bool emissiveMultiplies; // an emissive layer folded into the lit colour
};

// psmaterial.fx ApplyEnv: only these three ops do anything.
float3 M3ApplyEnv(float3 color, float3 env, float4 mask, uint op)
{
    switch (op)
    {
    case 0u: return color * env * mask.rgb;   // Mod
    case 2u: return color + env * mask.rgb;   // Add
    case 3u: return lerp(color, env, mask.a); // Lerp
    default: return color;
    }
}

M3Shaded ShadeM3(PSInput input, bool isFront, uint wanted)
{
    M3Shaded o;
    let flags = uint(draw.params0.w);
    // A splat laid on a geoset paints only inside its box.
    if ((flags & 65536u) != 0u && any(abs(input.binormalWS.xyz - 0.5) > 0.5))
        discard;
    let twoSided = (flags & 2u) != 0u;
    let toEye = normalize(M3TowardEye(input.worldPos.xyz));
    // Before any layer is read, the normal map's included (psmainshading.fx:136).
    gParallax = M3ParallaxOffset(input);
    let creep = (flags & 262144u) != 0u;
    // M3CreepSample takes the map's textures itself.
    M3SampleLayers(input, creep ? wanted & ~kM3CreepLayers : wanted);

    // Shading normal, FIRST: every layer's fresnel term reads it, and retail
    // decodes it once at the top of mainShading for exactly that reason
    // (psmainshading.fx:139 feeds the same vDeferredNormal to lighting and to
    // MaterialColor). SC2 normal maps are DXT5nm — x rides alpha, y green — so
    // the decode is .ag, with z reconstructed.
    //
    // `nGeom` is kept for the debug views' vertex normal.
    let nGeom = normalize(input.normalWS);
    float3 n = nGeom;
    let ctlNormal = draw.layerCtl[kM3LayerNormal];
    // pscreep.fx's alpha: the mask, thinned by the edge map's own.
    float creepAlpha = 1.0;
    float creepEdge = 1.0;
    if (creep)
    {
        if (draw.layerCtl[kM3LayerAlphaMask].z != 0u)
            creepAlpha = M3LayerValue(kM3LayerAlphaMask, gTexel[kM3LayerAlphaMask], n, toEye).a;
        n = M3CreepSample(input, nGeom, creepAlpha, ctlNormal.z == 1u);
        creepEdge = gTexel[kM3LayerNormal].a;
        creepAlpha *= creepEdge;
    }
    else if (ctlNormal.z == 1u)
    {
        // model.fx EmitModelBinormal: cross(normal, tangent) * sign(normal.w).
        //
        // The sample is RAW — it goes through M3SampleLayer for the UV
        // transform and NOTHING else. psmaterial.fx DecodeNormal reaches for
        // the texture directly (model_normal.slang:126 decodeTextureNormal),
        // never through ComputeLayerColorInternal, so the channel select, the
        // tint and the fresnel term all skip this slot. That is not an
        // optimisation: a normal layer's colorType is RGB on shipped content,
        // and CHANNELSELECT_RGB forces alpha to 1 — which is the x component
        // here, so routing it through the layer pipeline pins nx to +1 and
        // collapses the shading normal onto the tangent. The tangent flips
        // sign across a mirrored UV seam, so that draws a hard vertical line
        // down the centre of every SC2 character.
        n = M3DecodeNormalMap(gTexel[kM3LayerNormal], input, n, flags);
    }
    // psmaterial.fx NormalBlending (MAT_ v19+): the masks, weighed by the
    // material's factors, lean the normal to one of two more maps. Both are
    // sampled outside the choice, as the game takes their gradients there.
    if (draw.layerCtl[kM3LayerNormalBlendMask].z != 0u)
    {
        float bf = dot(M3LayerValue(kM3LayerNormalBlendMask,
                                    gTexel[kM3LayerNormalBlendMask], n, toEye),
                       draw.normalBlend[0]);
        if (draw.layerCtl[kM3LayerNormalBlendMask2].z != 0u)
            bf += dot(M3LayerValue(kM3LayerNormalBlendMask2,
                                   gTexel[kM3LayerNormalBlendMask2], n, toEye),
                      draw.normalBlend[1]);
        bf = clamp(bf, -1.0, 1.0);
        bf *= abs(bf);
        let n1 = (draw.layerCtl[kM3LayerNormalBlendNormal].z == 1u)
                     ? M3DecodeNormalMap(gTexel[kM3LayerNormalBlendNormal], input, nGeom, flags)
                     : n;
        let n2 = (draw.layerCtl[kM3LayerNormalBlendNormal2].z == 1u)
                     ? M3DecodeNormalMap(gTexel[kM3LayerNormalBlendNormal2], input, nGeom, flags)
                     : n;
        n = normalize(lerp(n, bf < 0.0 ? n1 : n2, abs(bf)));
    }
    // Two-sided back faces light from behind (psmaterial.fx:468-489). Keyed on
    // the rasterizer's winding bit and gated on the material flag, exactly as
    // retail is — NOT on dot(n, toEye), which was the previous spelling. A
    // view-vector test puts the flip boundary at a camera-dependent place on
    // the surface, so shading swam across the model as the camera orbited.
    //
    // Retail negates when its FrontFace bit is set because SC2's winding makes
    // that the back side; ours makes it the front, so the test is inverted.
    if (twoSided && !isFront)
        n = -n;

    // Albedo: diffuse layer, then the decal over it.
    float4 albedo = float4(0.0, 0.0, 0.0, 1.0);
    let ctlDiffuse = draw.layerCtl[kM3LayerDiffuse];
    if (ctlDiffuse.z != 0u)
    {
        // b_iDiffuseOp is Add (0x102B362F0): the colour by the layer's alpha,
        // so its multiply, add, map alpha and fresnel count twice.
        let diffuse = M3LayerValue(kM3LayerDiffuse,
                                   gTexel[kM3LayerDiffuse], n, toEye);
        albedo = float4(diffuse.rgb * diffuse.a, diffuse.a);
    }
    let ctlDecal = draw.layerCtl[kM3LayerDecal];
    if (ctlDecal.z != 0u)
    {
        let decal = M3LayerValue(kM3LayerDecal,
                                 gTexel[kM3LayerDecal], n, toEye);
        albedo.rgb = M3ApplyBlendOp(albedo.rgb, decal, ctlDecal.w);
    }

    // Material alpha (psmaterial.fx:354-397), the one alpha block every
    // producer shares: the vertex alpha (when the material takes it) times
    // the AlphaFactor is the `fade`; the alpha-mask layers multiply into it —
    // NOT the diffuse alpha, which is the team-colour mask. BOTH masks
    // multiply in (`*=` each, lines 380-390). Then the test, on the alpha the
    // game's fixed-function test sees; >= survives, as everywhere else in
    // this renderer. Past it, a non-premultiplied blend fades by the full
    // alpha, and the ModAlpha modes fade the colour itself.
    float fade = draw.uvTransform.w;
    if ((flags & 512u) != 0u)
        fade *= saturate(input.vColor.a);
    // A splat on a geoset: model.fx's vertex alpha is the box's depth fade.
    if ((flags & 65536u) != 0u && draw.splatU.w > 0.0)
        fade *= saturate((1.0 - abs(2.0 * input.binormalWS.z - 1.0)) * draw.splatU.w);
    // b_useDepthBlend: fade where the surface nears the scene behind it.
    let falloff = draw.worldParams.y;
    if (falloff > 0.0)
    {
        float scene = texSceneDepth.Load(int3(int2(input.position.xy), 0)).r;
        if (pass.ground.y > 0.5)
            scene = min(scene, M3GroundDepth(input.worldPos.xyz));
        let d = max(0.0, scene - (dot(input.worldPos.xyz, pass.depthAxis.xyz) + pass.depthAxis.w));
        if (d < falloff)
            fade *= d / falloff;
    }
    float alpha = fade;
    let ctlMask = draw.layerCtl[kM3LayerAlphaMask];
    // Its opaque pass from 0.18, over a translucent one ramped 0.05 to 0.15.
    if (creep)
        alpha *= saturate((creepAlpha - 0.05) * 10.0);
    else if (ctlMask.z != 0u)
        alpha *= M3LayerValue(kM3LayerAlphaMask,
                              gTexel[kM3LayerAlphaMask], n, toEye)
                     .a;
    let ctlMask2 = draw.layerCtl[kM3LayerAlphaMask2];
    if (ctlMask2.z != 0u)
        alpha *= M3LayerValue(kM3LayerAlphaMask2,
                              gTexel[kM3LayerAlphaMask2], n,
                              toEye)
                     .a;
    if (draw.params0.x > 0.0 && alpha < draw.params0.x)
        discard;
    if ((flags & 128u) == 0u)
        fade = alpha;

    // Specular colour: the layer's channels (the material's SpecularMode is
    // folded into ctl.y host-side), hdrSpecularMultiplier its post scale.
    // b_useTeamColorSpecular's lerp is not here: the team-select diffuse
    // returns alpha 1 (psmateriallayer.fx:215), so retail's fTeamColorAlpha
    // is 1 and the lerp keeps the specular as it is.
    float3 specColor = float3(0.0, 0.0, 0.0);
    let ctlSpec = draw.layerCtl[kM3LayerSpecular];
    if (ctlSpec.z != 0u)
        specColor = M3LayerValue(kM3LayerSpecular,
                                 gTexel[kM3LayerSpecular], n, toEye)
                        .rgb;
    if (creep)
        specColor *= saturate(creepEdge * 5.0 - 0.5);

    // psmaterial.fx:579 MaterialSpecularity — a gloss (SpecularExponent) layer
    // scales the material's exponent by its alpha SQUARED; without one the
    // exponent is the constant. Squared, so a mid-grey gloss pixel lands at a
    // quarter of the exponent, not half.
    float specPower = draw.params0.z;
    float gloss = 1.0;
    let ctlGloss = draw.layerCtl[kM3LayerGloss];
    if (ctlGloss.z != 0u)
    {
        let g = M3LayerValue(kM3LayerGloss,
                             gTexel[kM3LayerGloss], n, toEye)
                    .a;
        gloss = g;
        specPower *= g * g;
        // FakeEnergyConservingSpec (psmaterial.fx:203) reads the SPECULARITY,
        // i.e. this gloss-modulated exponent — so with a gloss layer the dim
        // varies per pixel and the host cannot fold it into the tint. Flag bit
        // 4 says it did not; without a gloss layer the fold still happens
        // there and this branch never runs.
        if ((uint(draw.params0.w) & 4u) != 0u)
        {
            let pc = clamp(specPower, 1.0, 512.0);
            specColor *= saturate(-0.000004444 * pc * pc + 0.004333 * pc + 0.0020834);
        }
    }
    // No floor in the game: a zero exponent is a flat highlight. This one only
    // keeps pow(0, 0) out.
    specPower = max(specPower, 1.0e-4);

    // The lighting accumulation (lighting.fx : Lighting, per-pixel arm, no
    // regions): shadowed Blinn key light, flat ambient, then the diffuse-only
    // fill lights. Shadow and ambient occlusion are 1 here — no shadow map or
    // AO layer in the simple system. Unshaded (b_useLighting == 0) is a
    // light colour of exactly 1 with no specular.
    float3 color;
    // cLightDiffuse and cLightSpecular as a lit reflection reads them.
    float3 envDiffuse = float3(1.0, 1.0, 1.0);
    float3 envSpecular = float3(0.0, 0.0, 0.0);
    let unshaded = draw.params0.y > 0.5;
    if (unshaded)
    {
        color = albedo.rgb;
        // A lightmap colours it all the same (psmaterial.fx:220).
        if (draw.layerCtl[kM3LayerLightmap].z != 0u)
        {
            envDiffuse = M3LayerValue(kM3LayerLightmap, gTexel[kM3LayerLightmap], n, toEye).rgb * 2.0;
            color *= envDiffuse;
        }
        o.lightDiffuse = float3(0.0, 0.0, 0.0);
        o.lightSpecular = float3(0.0, 0.0, 0.0);
        // The sidecar collapse: unshaded pixels survive the deferred pass
        // untouched because their albedo and specular read back as zero.
        o.albedo = float3(0.0, 0.0, 0.0);
        o.specColor = float3(0.0, 0.0, 0.0);
        o.specPower = 1.0;
    }
    else
    {
        let dblLambert = (uint(draw.params0.w) & 1u) != 0u;

        // The mask: the AO scales the ambient and the fills, the shadow the
        // key's diffuse and specular (pslighting.fx), unless the material
        // takes no shadows (params0.w bit 4096 clear). A draw with no mask (a
        // transparent geoset, a ribbon, a particle) binds the 1x1 white
        // default, so the read is clamped into it: unclamped it lands out of
        // bounds, reads 0, and takes every light with it.
        // A transparent surface that has the cascade at t12 instead (bit
        // 16384) samples the shadow at its own position, with no AO.
        let cascade = (flags & 16384u) != 0u;
        float4 mask = float4(1.0, 1.0, 1.0, 1.0);
        if (!cascade)
        {
            uint maskW, maskH;
            texScreenMask.GetDimensions(maskW, maskH);
            let maskAt = min(int2(input.position.xy), int2(int(maskW), int(maskH)) - 1);
            mask = texScreenMask.Load(int3(maskAt, 0));
        }
        // psmaterial.fx DecodeAOValue: the AO layer's alpha times the dynamic AO.
        float ao = mask.g;
        if (draw.layerCtl[kM3LayerAmbientOcclusion].z != 0u)
            ao *= M3LayerValue(kM3LayerAmbientOcclusion,
                               gTexel[kM3LayerAmbientOcclusion], n, toEye)
                      .a;
        // The mask's shadow is a colour (.rba), a transparent caster's tint in it.
        float3 shadow = float3(1.0, 1.0, 1.0);
        if ((flags & 4096u) != 0u)
            shadow = cascade ? M3KeyShadow(input.worldPos.xyz, input.position.xy).xxx : mask.rba;

        // Key light — lightingmodels.fx : BlinnShading with the sign(N.L)
        // gate: the highlight dies exactly where the light does, without the
        // hard `if (ndl > 0)` cliff on the DoubleLambert remap.
        float3 lightDiffuse = pass.ambient.rgb * ao;
        float3 lightSpecular = float3(0.0, 0.0, 0.0);
        {
            let l = -pass.keyLightDir.xyz;
            float nl = dot(n, l);
            if (dblLambert)
                nl = 2.0 * nl - 1.0;
            let h = normalize(l + toEye);
            let sp = saturate(pow(saturate(dot(n, h)), specPower) * sign(nl));
            lightDiffuse += pass.keyLightDiffuse.rgb * saturate(nl) * shadow;
            lightSpecular = pass.keyLightSpecular.rgb * sp * shadow;
        }
        // Fill lights (directionals 1..2): diffuse only, no specular — the
        // shipped shader never reads their SpecularColor.
        {
            let l = -pass.fillLightDir.xyz;
            float nl = dot(n, l);
            if (dblLambert)
                nl = 2.0 * nl - 1.0;
            lightDiffuse += pass.fillLightDiffuse.rgb * saturate(nl) * ao;
        }
        {
            let l = -pass.backLightDir.xyz;
            float nl = dot(n, l);
            if (dblLambert)
                nl = 2.0 * nl - 1.0;
            lightDiffuse += pass.backLightDiffuse.rgb * saturate(nl) * ao;
        }
        // The forward local lights; specular only per pixel (bit 32768,
        // PixelForwardLighting), as the vertex arm has none.
        if ((flags & 8192u) != 0u)
        {
            float3 localSpecular = float3(0.0, 0.0, 0.0);
            M3AddLocalLights(input.worldPos.xyz, n, toEye, specPower, dblLambert, lightDiffuse, localSpecular);
            if ((flags & 32768u) != 0u)
                lightSpecular += localSpecular;
        }

        // Colour by lightmap (psmaterial.fx:220): twice its colour is the
        // diffuse light, and nothing is specular. The key's shadow takes it
        // halfway down (b_iLightmapShadow, a textured lightmap's): 0.5 is what
        // the game puts in with no map's light loaded (0x1028BA180).
        if (draw.layerCtl[kM3LayerLightmap].z != 0u)
        {
            lightDiffuse = M3LayerValue(kM3LayerLightmap, gTexel[kM3LayerLightmap], n,
                                        toEye)
                               .rgb *
                           2.0;
            if (draw.layerCtl[kM3LayerLightmap].z == 1u)
                lightDiffuse *= lerp(0.5, 1.0, dot(shadow, float3(1.0, 1.0, 1.0) / 3.0));
            lightSpecular = float3(0.0, 0.0, 0.0);
        }
        envDiffuse = lightDiffuse;
        envSpecular = lightSpecular;

        color = albedo.rgb * lightDiffuse + specColor * lightSpecular;
        o.lightDiffuse = lightDiffuse;
        o.lightSpecular = lightSpecular;
        o.albedo = albedo.rgb;
        o.specColor = specColor;
        o.specPower = specPower;
    }

    // Emissive layers (psmaterial.fx:240-276): Mod/Mod2x/Lerp fold straight
    // into the lit colour; the Add family (the TeamColor adds included)
    // accumulates and is scaled by hdrEmissiveMultiplier x the rig's emissive
    // multiplier. The shipped oddity is kept: a Mod-family emissive2 lands on
    // the accumulator instead of the colour when emissive1 already added.
    float3 cEmissive = float3(0.0, 0.0, 0.0);
    bool addFamily = false;
    let ctlEmis = draw.layerCtl[kM3LayerEmissive];
    if (ctlEmis.z != 0u)
    {
        let emis = M3LayerValue(kM3LayerEmissive,
                                gTexel[kM3LayerEmissive], n, toEye);
        if (M3OpIsModFamily(ctlEmis.w))
        {
            color = M3ApplyBlendOp(color, emis, ctlEmis.w);
        }
        else
        {
            cEmissive = M3ApplyBlendOp(cEmissive, emis, ctlEmis.w);
            addFamily = true;
        }
    }
    let ctlEmis2 = draw.layerCtl[kM3LayerEmissive2];
    if (ctlEmis2.z != 0u)
    {
        let emis = M3LayerValue(kM3LayerEmissive2,
                                gTexel[kM3LayerEmissive2], n,
                                toEye);
        if (M3OpIsModFamily(ctlEmis2.w) && !addFamily)
        {
            color = M3ApplyBlendOp(color, emis, ctlEmis2.w);
        }
        else
        {
            cEmissive = M3ApplyBlendOp(cEmissive, emis, ctlEmis2.w);
            addFamily = true;
        }
    }
    o.emissiveAdd = addFamily ? cEmissive * (draw.uvTransform.z * pass.ambient.w)
                              : float3(0.0, 0.0, 0.0);
    o.emissiveMultiplies = (ctlEmis.z != 0u || ctlEmis2.z != 0u) && !addFamily;
    if (addFamily)
        color += cEmissive * (draw.uvTransform.z * pass.ambient.w);

    // Environment (reflection) layer — psmaterial.fx:281-338, after emissive
    // and on top of it, which is where retail runs it.
    let ctlEnv = draw.layerCtl[kM3LayerEnvironment];
    if (ctlEnv.z != 0u)
    {
        // psuvmapping.fx GenCubicEnvio: reflect the eye-to-vertex vector about
        // the shading normal — MaterialColor's vNormal is vDeferredNormal,
        // decoded with the normal map before lighting (psmainshading.fx:139,
        // psmaterial.fx:155). The non-Reflect mappings use the normal directly.
        //
        // Both vectors go through p_mEnvironmentMapTransform first, the
        // layer's own offset, turn and tiling, on the game's axes, which the
        // cubes are authored in.
        //
        // The flat maps behind the Spherical mappings were projected into
        // cubes at decode time (BuildCubeFromSphereMap), so there is one
        // lookup here rather than two texture slots — which is what makes this
        // fit the shared binding layout at all. On a mapping that does not
        // surround the model (ctl.z 1) the layer is a flat picture, already
        // sampled with the others.
        let envReflect = (uint(draw.params0.w) & 8u) != 0u;
        let row0 = draw.layerUvRow0[kM3LayerEnvironment];
        let row1 = draw.layerUvRow1[kM3LayerEnvironment];
        let n1 = float4(M3GameAxes(n), 1.0);
        let e1 = float4(M3GameAxes(-toEye), 1.0);
        let envN = float3(dot(row0, n1), dot(row1, n1), dot(draw.envUvRow2, n1));
        let envE = float3(dot(row0, e1), dot(row1, e1), dot(draw.envUvRow2, e1));
        let bounced = envE - 2.0 * dot(envE, envN) * envN;
        let dir = envReflect ? bounced / max(length(bounced), 1e-6) : envN;
        // b_iBlurEnvironmentMap (psmaterial.fx:290-313): under SimulateRoughness
        // the cube is read `(1 - glossiness) * range` levels below a base mip
        // of the game's own, the gloss layer's alpha being the glossiness -- a
        // rough texel reflects a blur, a glossy one the mirror. The base comes
        // from the normal layer's UV scaled to the cube's size (or the view
        // vector's, without one), not from the bent normal, whose derivatives
        // shimmer.
        let envBlur = (uint(draw.params0.w) & 16u) != 0u;
        let envCoord = float4(dir, 0.0);
        float4 envTexel;
        if (ctlEnv.z != 3u)
        {
            envTexel = gTexel[kM3LayerEnvironment];
        }
        else if (envBlur)
        {
            uint envW, envH, envCount;
            texEnv.GetDimensions(envW, envH, envCount);
            let size = float2(envW, envH);
            float3 dX, dY;
            if (ctlNormal.z == 1u)
            {
                let uv = M3LayerUV(kM3LayerNormal, input);
                dX = float3(ddx(uv) * size.x, 0.0);
                dY = float3(ddy(uv) * size.y, 0.0);
            }
            else
            {
                dX = ddx(toEye * 0.25 * size.x);
                dY = ddy(toEye * 0.25 * size.y);
            }
            // Floored: an orthographic view vector has no derivative, and
            // SPIR-V leaves log2(0) undefined.
            let base = max(0.0, 0.5 * log2(max(max(dot(dX, dX), dot(dY, dY)), 1e-12)));
            envTexel = texEnv.SampleLevel(sampWrap0, envCoord,
                                          base + (1.0 - gloss) * draw.layerAdd[kM3LayerEnvironment].y);
        }
        else
        {
            envTexel = texEnv.Sample(sampWrap0, envCoord);
        }
        let env = M3LayerValue(kM3LayerEnvironment, envTexel, n, toEye);

        // The mask defaults to the env layer's own alpha and the mask layer
        // multiplies into it, rather than replacing it (psmaterial.fx:320-325).
        float4 mask = float4(env.a, env.a, env.a, env.a);
        let ctlEnvMask = draw.layerCtl[kM3LayerEnvMask];
        if (ctlEnvMask.z != 0u)
        {
            float4 m = M3LayerValue(kM3LayerEnvMask,
                                    gTexel[kM3LayerEnvMask], n,
                                    toEye);
            if (ctlEnvMask.y == 1u) // CHANNELSELECT_RGBA
                m = float4(m.rgb * m.a, m.a);
            mask = m * env.a;
        }

        // b_iEnvioMultipliers (psmaterial.fx:328): the reflection is lit, and
        // it goes into the surface's own colours too, which the local lights
        // read after this pass.
        let mul = draw.envMultipliers;
        if (mul.w > 0.5)
        {
            color = M3ApplyEnv(color, env.rgb * (mul.x + envDiffuse * mul.y + envSpecular * mul.z), mask, ctlEnv.w);
            if (!unshaded)
            {
                o.albedo = M3ApplyEnv(o.albedo, env.rgb * mul.y, mask, ctlEnv.w);
                o.specColor = M3ApplyEnv(o.specColor, env.rgb * mul.z, mask, ctlEnv.w);
            }
        }
        else
        {
            color = M3ApplyEnv(color, env.rgb, mask, ctlEnv.w);
        }
    }

    // Tinting (psmaterial.fx:342-346): the vertex colour, when the material
    // takes it, on the colour and on the sidecar's albedo alike.
    if ((flags & 256u) != 0u)
    {
        let tint = saturate(input.vColor.rgb);
        color *= tint;
        o.albedo *= tint;
    }
    // The translucent pass's p_cTransparentTintColor.
    if (creep && creepAlpha < 0.18)
    {
        let thin = float3(1.0, 0.85, 0.75);
        color *= thin;
        o.albedo *= thin;
    }
    color *= draw.modelTint.rgb;
    o.albedo *= draw.modelTint.rgb;
    if ((flags & 64u) != 0u)
        color *= fade;

    // b_iClampOutput, last, as psmaterial.fx:432 does it.
    if ((flags & 32u) != 0u)
    {
        color = saturate(color);
        alpha = saturate(alpha);
    }
    if (pass.fogColor.w > 0.5)
        color = M3ApplyFog(color, alpha, input.worldPos.xyz, flags);

    o.color = color;
    o.alpha = alpha;
    o.normalWS = n;
    o.diffuse = albedo.rgb;
    o.specular = specColor;
    o.nGeom = nGeom;
    return o;
}

// SV_IsFrontFace on both entries even though only one is live per pass: Vulkan
// rejects two entry points that disagree about the system-value signature.
[shader("pixel")]
float4 psM3Standard(PSInput input, bool isFront : SV_IsFrontFace) : SV_Target0
{
    let s = ShadeM3(input, isFront, kM3ColorLayers);
    return float4(s.color, s.alpha);
}

struct MrtOut
{
    float4 color       : SV_Target0;
    float  linearDepth : SV_Target1; // view-space Z, scene units
    float4 normalSpec  : SV_Target2; // .xyz view normal *0.5+0.5, .w the exponent, packed
    float2 diffuseSpec : SV_Target3; // the albedo and the specular map, packed
}

// The sidecar is the left-handed view's, which GTAO, the shadow mask and the
// deferred lights rebuild positions in. The prepass draws under that view and
// the scene pass under the right-handed one, the same x and y with z mirrored,
// so the depth and the normal's z go along depthAxis, the forward axis of both.
float M3SidecarDepth(PSInput input)
{
    return dot(input.worldPos.xyz, pass.depthAxis.xyz) + pass.depthAxis.w;
}

float3 M3SidecarNormal(float3 normalWS)
{
    let n = mul(float4(normalWS, 0.0), pass.view).xyz;
    let nVS0 = normalize(float3(n.xy, dot(normalWS, pass.depthAxis.xyz)));
    // Camera-facing (z <= 0) is a G-buffer *encoding* contract, not a shading
    // decision: gtao.slang trusts the stored orientation and documents at
    // length why it will not re-flip defensively. The shading normal follows
    // retail's two-sided rule and so no longer guarantees it, which is why
    // the orient lives here — the same thing the HD path's orientNormal()
    // does before its own MRT write.
    return (nVS0.z > 0.0) ? -nVS0 : nVS0;
}

[shader("pixel")]
MrtOut psM3StandardMrt(PSInput input, bool isFront : SV_IsFrontFace)
{
    let s = ShadeM3(input, isFront, kM3ColorLayers);

    MrtOut o;
    o.color = float4(s.color, s.alpha);
    o.linearDepth = M3SidecarDepth(input);
    o.normalSpec = float4(M3SidecarNormal(s.normalWS) * 0.5 + 0.5, M3PackExponent(s.specPower));
    o.diffuseSpec = float2(M3PackColor(s.albedo), M3PackColor(s.specColor));
    return o;
}

// The SC2 prepass (D7): the opaque surfaces' linear depth and normal ahead
// of the scene pass, for the AO and the shadow mask. The same values the MRT
// entry writes, and the same alpha test.
struct PrepassOut
{
    float  linearDepth : SV_Target0;
    float4 normalSpec  : SV_Target1;
}

[shader("pixel")]
PrepassOut psM3Prepass(PSInput input, bool isFront : SV_IsFrontFace)
{
    let s = ShadeM3(input, isFront, kM3PrepassLayers);
    PrepassOut o;
    o.linearDepth = M3SidecarDepth(input);
    o.normalSpec = float4(M3SidecarNormal(s.normalWS) * 0.5 + 0.5, M3PackExponent(s.specPower));
    return o;
}

// A shadow caster: depth only, the material's alpha test kept.
[shader("pixel")]
void psM3Caster(PSInput input, bool isFront : SV_IsFrontFace)
{
    ShadeM3(input, isFront, kM3CasterLayers);
}

// A DIS_ (psdisplacement.fx, SINGLEPASS_DISPLACE): the normal map's view-space
// normal over the view depth, times the strength and its map, is how far the
// scene behind is pulled. Written as an offset into D3's distortion buffer
// (around 0.5, at worldParams.w per UV), which the resolve bends the scene by.
// Where the scene at the pulled pixel is nearer than the surface, the pull is
// cancelled (b_distortionDepthFix), against the depth copy at t15.
[shader("pixel")]
float4 psM3DisplaceOffset(PSInput input, bool isFront : SV_IsFrontFace) : SV_Target0
{
    let flags = uint(draw.params0.w);
    let nGeom = normalize(input.normalWS);
    let toEye = normalize(M3TowardEye(input.worldPos.xyz));
    float3 n = nGeom;
    if (draw.layerCtl[kM3LayerNormal].z == 1u)
        n = M3DecodeNormalMap(M3SampleLayer(kM3LayerNormal, input), input, nGeom, flags);
    float strength = 1.0;
    if (draw.layerCtl[kM3LayerAlphaMask].z != 0u)
        strength *= M3LayerValue(kM3LayerAlphaMask, M3SampleLayer(kM3LayerAlphaMask, input), nGeom,
                                 toEye)
                        .a;
    if ((flags & 512u) != 0u)
        strength *= saturate(input.vColor.a);

    // The view depth in game units, as the game divides by it; .yz is the
    // projection's (p_vStrength2D without the strength, p_vViewportScale 1).
    // An orthographic view's is the same at every depth, so nothing divides.
    // The game adds the view normal's up to V as it is, so a normal facing up
    // pulls from below.
    let depth = pass.cameraPosWS.w > 0.5 ? max(abs(input.worldPos.w) * draw.worldParams.x, 1e-3) : 1.0;
    let vN = mul(float4(n, 0.0), pass.view).xyz;
    float2 offset = vN.xy * draw.displaceParams.yz * (draw.displaceParams.x * strength / depth);

    if (draw.worldParams.y > 0.5)
    {
        uint w, h;
        texSceneDepth.GetDimensions(w, h);
        let size = float2(w, h);
        let at = clamp(int2((input.position.xy / size + offset) * size), int2(0, 0), int2(size) - 1);
        let scene = texSceneDepth.Load(int3(at, 0)).r;
        if (scene < dot(input.worldPos.xyz, pass.depthAxis.xyz) + pass.depthAxis.w)
            offset = float2(0.0, 0.0);
    }
    // Unclamped: the buffer is half float on a StarCraft frame.
    return float4(offset * draw.displaceParams.w * 0.5 + 0.5, 0.5, 1.0);
}

// A REF_ (psreflection.fx Reflection, its pass 0): the mirror the frame
// rendered for it (t12, drawn turned left to right; its blur at t15), read at
// the pixel's own screen UV, which the normal map's tilt off the plane bends
// along the view's right and forward, times the strength and the strength
// map's alpha. Added ONE/ONE; unlit and unfogged. The blur mask, which the
// game lays into the mirror's alpha from the same surface, picks the blurred
// mirror here at the same pixel.
[shader("pixel")]
float4 psM3Reflection(PSInput input, bool isFront : SV_IsFrontFace) : SV_Target0
{
    let flags = uint(draw.params0.w);
    let switches = uint(draw.reflectNormal.w);
    let nGeom = normalize(input.normalWS);
    let toEye = normalize(M3TowardEye(input.worldPos.xyz));
    float2 uv = input.position.xy * draw.reflectScreen.zw;
    if ((switches & 1u) != 0u && draw.layerCtl[kM3LayerNormal].z != 0u)
    {
        float3 n = M3DecodeNormalMap(M3SampleLayer(kM3LayerNormal, input), input, nGeom, flags);
        let plane = draw.reflectNormal.xyz;
        n -= dot(n, plane) * plane;
        // The game's view space has y forward; this one has it along -z.
        let v = mul(float4(n, 0.0), pass.view).xyz;
        uv += float2(v.x, -v.z) * draw.reflectParams.yz;
    }
    float strength = draw.reflectParams.x;
    if ((switches & 2u) != 0u && draw.layerCtl[kM3LayerAlphaMask].z != 0u)
        strength *= M3LayerValue(kM3LayerAlphaMask, M3SampleLayer(kM3LayerAlphaMask, input), nGeom, toEye).a;
    // Wrapped, as the game samples it (its preset 9).
    let at = float2(1.0 - uv.x, uv.y);
    float3 c = texScreenMask.SampleLevel(sampWrap3, at, 0.0).rgb;
    if ((switches & 8u) != 0u)
    {
        float mask = 1.0;
        if ((switches & 16u) != 0u && draw.layerCtl[kM3LayerAlphaMask2].z != 0u)
            mask = M3LayerValue(kM3LayerAlphaMask2, M3SampleLayer(kM3LayerAlphaMask2, input), nGeom, toEye).a;
        c = lerp(c, texSceneDepth.SampleLevel(sampWrap3, at, 0.0).rgb, saturate(mask));
    }
    return float4(c * strength, strength);
}

// A VOL_ (psvolume.fx VolumeUniform). The thickness passes: every face adds
// its view depth, or the scene's where the scene is nearer, back faces up and
// front faces down, into a float target; in game units.
[shader("pixel")]
float4 psM3VolumeThickness(PSInput input, bool isFront : SV_IsFrontFace) : SV_Target0
{
    float scene = texSceneDepth.Load(int3(int2(input.position.xy), 0)).r;
    if (pass.ground.y > 0.5)
        scene = min(scene, M3GroundDepth(input.worldPos.xyz));
    let d = min(dot(input.worldPos.xyz, pass.depthAxis.xyz) + pass.depthAxis.w, scene) *
            draw.worldParams.x;
    return float4(isFront ? -d : d, 0.0, 0.0, 0.0);
}

// The fog pass (PASS_VOLUME_FOG): the thickness times the density, linear or
// 1 - e^-x by displaceParams.y, coloured by the colour layer. The thickness
// rides t12, which no other entry of a volume draw reads.
[shader("pixel")]
float4 psM3VolumeFog(PSInput input, bool isFront : SV_IsFrontFace) : SV_Target0
{
    let thickness = max(0.0, texScreenMask.Load(int3(int2(input.position.xy), 0)).r * draw.displaceParams.x);
    let density = draw.displaceParams.y > 0.5 ? 1.0 - saturate(exp(-thickness)) : saturate(thickness);
    float3 color = float3(1.0, 1.0, 1.0);
    if (draw.layerCtl[kM3LayerDiffuse].z != 0u)
    {
        let n = normalize(input.normalWS);
        let toEye = normalize(M3TowardEye(input.worldPos.xyz));
        color = M3LayerValue(kM3LayerDiffuse, M3SampleLayer(kM3LayerDiffuse, input), n, toEye).rgb;
    }
    if (draw.params0.x > 0.0 && density < draw.params0.x)
        discard;
    return float4(color, density);
}

// A VON_ (psvolume.fx VolumeNoisy), NOISY_PASS0 with the camera outside: the
// back faces' view depth, which the march stops at.
[shader("pixel")]
float4 psM3VolumeNoiseBack(PSInput input) : SV_Target0
{
    return float4(dot(input.worldPos.xyz, pass.depthAxis.xyz) + pass.depthAxis.w, 0.0, 0.0, 0.0);
}

// One noise map at uvw: its file at .xy, or the volume the game generated
// for it, laid out as a slice atlas and filtered trilinearly here, wrapping as
// its sampler does; zero for neither, as a null texture reads.
float4 M3NoiseSample(Texture2D t, uint4 ctl, float3 uvw)
{
    if (ctl.x == 1u)
        return t.SampleLevel(sampWrap3, uvw.xy, 0.0);
    if (ctl.x != 2u)
        return float4(0.0, 0.0, 0.0, 0.0);
    let size = int3(int(ctl.y & 0xFFFFu), int(ctl.y >> 16), int(ctl.z & 0xFFFFu));
    let columns = int(ctl.z >> 16);
    let p = uvw * float3(size) - 0.5;
    let base = floor(p);
    let f = p - base;
    let i0 = int3(base);
    float4 sum = float4(0.0, 0.0, 0.0, 0.0);
    // Not unrolled: fxc cannot unroll it inside the march's loop.
    [loop]
    for (int c = 0; c < 8; ++c)
    {
        let o = int3(c & 1, (c >> 1) & 1, c >> 2);
        let i = ((i0 + o) % size + size) % size;
        let at = int2(i.x + (i.z % columns) * size.x, i.y + (i.z / columns) * size.y);
        let w = lerp(1.0 - f, f, float3(o));
        sum += t.Load(int3(at, 0)) * (w.x * w.y * w.z);
    }
    return sum;
}

// WalkVolume: 40 steps along the view ray in UVW, as far as the entry is from
// the exit, through both noise maps scrolled apart. Each step adds the average's
// .x x .w x the density, faded in past the near plane; the sum is the alpha
// over the colour layer's colour. Entry and exit are world points here (the
// game's are view points, the walk the same); the map fog is the game's, and
// the viewer draws none.
float4 M3WalkVolume(PSInput input, float3 color, float3 entryWS, float3 exitWS)
{
    let viewDist = length(exitWS - entryWS) * draw.worldParams.x;
    if (!(viewDist > 0.0))
        discard;
    let uvEntry = mul(float4(entryWS, 1.0), draw.volumeToUv).xyz;
    let uvExit = mul(float4(exitWS, 1.0), draw.volumeToUv).xyz;
    let uvDist = length(uvEntry - uvExit);
    let uvViewDir = normalize(mul(-M3TowardEye(input.worldPos.xyz), (float3x3)draw.volumeToUv));
    let viewDistDelta = viewDist / 40.0;
    let uvDelta = uvViewDir * (viewDistDelta * uvDist / viewDist);
    float3 uv = uvEntry + draw.volumeScroll.xyz;
    float3 uv2 = uvEntry - draw.volumeScroll.xyz;
    float sum = 0.0;
    float current = 0.0;
    [loop]
    for (int i = 0; i < 40; ++i)
    {
        let noise = (M3NoiseSample(texPool1, draw.volumeNoise[0], uv) +
                      M3NoiseSample(texPool2, draw.volumeNoise[1], uv2)) / 2.0;
        let fallOff = saturate((current - draw.volumeParams.y) * draw.volumeParams.z);
        sum += noise.x * (noise.w * draw.volumeParams.x * fallOff);
        uv += uvDelta;
        uv2 += uvDelta;
        current += viewDistDelta;
        if (current >= viewDist)
            break;
    }
    let result = saturate(float4(color, sum));
    if (draw.params0.x > 0.0 && result.a < draw.params0.x)
        discard;
    return result;
}

// The march (NOISY_PASS1, the camera outside): from the front face to the back
// face NOISY_PASS0 laid down (t12), or the scene where that is nearer. With the
// camera inside (0x1028D94B0 each frame), the game's one inside pass
// (0x1028D9CC0): over the back faces, from the eye to them or the scene.
[shader("pixel")]
float4 psM3VolumeNoise(PSInput input) : SV_Target0
{
    // The colour first, while every pixel still runs.
    float3 color = float3(1.0, 1.0, 1.0);
    if (draw.layerCtl[kM3LayerDiffuse].z != 0u)
    {
        let n = normalize(input.normalWS);
        let toEye = normalize(M3TowardEye(input.worldPos.xyz));
        color = M3LayerValue(kM3LayerDiffuse, M3SampleLayer(kM3LayerDiffuse, input), n, toEye).rgb;
    }
    let at = int3(int2(input.position.xy), 0);
    float scene = texSceneDepth.Load(at).r;
    if (pass.ground.y > 0.5)
        scene = min(scene, M3GroundDepth(input.worldPos.xyz));
    let forward = pass.depthAxis.xyz;
    let depth = dot(input.worldPos.xyz, forward) + pass.depthAxis.w;
    // The exit keeps the pixel's place across the view and moves along it, as
    // the game's keeps its view x and z.
    if (draw.volumeParams.w > 0.5)
        return M3WalkVolume(input, color, M3SightStart(input.worldPos.xyz),
                            input.worldPos.xyz + forward * (min(depth, scene) - depth));
    let back = texScreenMask.Load(at).r;
    return M3WalkVolume(input, color, input.worldPos.xyz, input.worldPos.xyz + forward * (min(back, scene) - depth));
}

// ---- Debug views (DEBUG_VIEW_DESIGN.md) ------------------------------------
//
// The same ShadeM3 the real entries run, so every channel is the value the
// material actually shades with; its terms go out through DebugLegacy.

DebugSurface M3DebugSurface(PSInput input, M3Shaded sh, float mipLevel)
{
    let d = debugView;
    DebugSurface s = DebugSurfaceInit();
    s.mipLevel = mipLevel;
    s.albedo = sh.diffuse;
    s.normalWS = sh.normalWS;
    s.vertexNormalWS = sh.nGeom;
    s.specular = sh.specular;
    s.gloss = sqrt(saturate(sh.specPower / 512.0));
    s.emissive = sh.emissiveAdd;
    s.opacity = sh.alpha;
    // The rig's three directionals; the local lights are the deferred pass's.
    s.lightCount = (any(pass.keyLightDiffuse.rgb > 0.0) ? 1.0 : 0.0) +
                   (any(pass.fillLightDiffuse.rgb > 0.0) ? 1.0 : 0.0) +
                   (any(pass.backLightDiffuse.rgb > 0.0) ? 1.0 : 0.0);
    s.present = kDbgHasAlbedo | kDbgHasNormal | kDbgHasVertexNormal | kDbgHasSpecular |
                kDbgHasGloss | kDbgHasLightCount | kDbgHasMip | kDbgHasLit;
    // A Mod-family emissive multiplies the lit colour and has no value alone.
    if (!sh.emissiveMultiplies)
        s.present |= kDbgHasEmissive;

    let lighting = DebugLightingOverride(d);
    if (lighting != 0u)
    {
        let unshaded = draw.params0.y > 0.5;
        let base = DebugOverrideAlbedo(d, sh.diffuse);
        s.lit = unshaded ? base : base * sh.lightDiffuse + sh.specular * sh.lightSpecular;
    }
    return s;
}

float M3DebugMip(PSInput input)
{
    let size = M3RegDimensions((draw.layerCtl[kM3LayerDiffuse].x >> 8) & 0xFu);
    return DebugMipLevel(M3LayerUV(kM3LayerDiffuse, input), float2(size));
}

[shader("pixel")]
float4 psM3StandardDebug(PSInput input, bool isFront : SV_IsFrontFace) : SV_Target0
{
    let mip = M3DebugMip(input);
    let sh = ShadeM3(input, isFront, kM3ColorLayers);
    return DebugLegacy(M3DebugSurface(input, sh, mip), debugView, input.position.xy);
}

// The G-buffer twin, for the lighting views: the deferred local lights multiply
// the sidecar albedo, so it has to carry the overridden one.
[shader("pixel")]
MrtOut psM3StandardDebugMrt(PSInput input, bool isFront : SV_IsFrontFace)
{
    let mip = M3DebugMip(input);
    let sh = ShadeM3(input, isFront, kM3ColorLayers);
    let surface = M3DebugSurface(input, sh, mip);

    MrtOut o;
    o.color = DebugLegacy(surface, debugView, input.position.xy);
    o.linearDepth = M3SidecarDepth(input);
    o.normalSpec = float4(M3SidecarNormal(sh.normalWS) * 0.5 + 0.5, M3PackExponent(sh.specPower));
    let unshaded = draw.params0.y > 0.5;
    let base = unshaded ? float3(0.0, 0.0, 0.0) : DebugOverrideAlbedo(debugView, sh.albedo);
    o.diffuseSpec = float2(M3PackColor(base), M3PackColor(sh.specColor));
    return o;
}

// ---- World vertices (SC2 `RIB_` strips and `PAR_` quads) -------------------
//
// Both share the FULL material PS (psM3Standard, ShadeM3) — same layer stack,
// emissive, team colour, blend and lighting a geoset gets — so a glowing energy
// ribbon renders through its real material rather than a stripped diffuse-only
// copy. Only the VS differs: the CPU builds the geometry in WORLD space
// (sc2::M3WorldVertex), shading frame included — the corner's normal, tangent
// and binormal as the game's vertex shaders emit them — so this VS projects
// and passes the frame through; ShadeM3 reads it under params0.w bit 2048.
// Forward-only: these are transparent and never write the G-buffer sidecar
// (extraColorWrite off in the PSO, as a transparent geoset draw stays on
// psM3Standard in the scene pass).
struct M3WorldVSInput
{
    float3 position : POSITION;  // already world-space
    float3 normal   : NORMAL;
    float4 tangent  : TANGENT;   // .w the particle's random UV offset, u
    float4 binormal : BINORMAL;  // .w ... v
    float4 color    : COLOR0;
    float4 uv       : TEXCOORD0; // final coordinates, NOT the SNORM `.m3` raw
}

[shader("vertex")]
PSInput vsM3World(M3WorldVSInput input)
{
    PSInput o;
    // draw.world is identity — the vertices are world-space already — but it
    // rides the shared M3DrawData CB so ShadeM3's layer state is the geoset
    // path's.
    let worldPos = mul(float4(input.position, 1.0), draw.world);
    let viewPos = mul(worldPos, pass.view);
    o.position = mul(viewPos, pass.projection);
    o.worldPos = float4(worldPos.xyz, viewPos.z);
    o.normalWS = input.normal;
    o.tangentWS = float4(input.tangent.xyz, 1.0);
    o.binormalWS = float4(input.binormal.xyz, 1.0);
    // No SNORM fold (draw.uvTransform.x/.y): these are real coordinates. The
    // layer's own animated transform still applies, in M3LayerUV.
    // .xy and .zw are the producer's pair (a particle's flipbook cell and plain
    // UV; a ribbon's (ringU, V) and (V, ringU)); each layer picks one. A Heroes
    // ribbon's .z and .w are two more Vs over the same ringU.
    o.uv01 = input.uv;
    o.uv23 = input.uv.xzxw;
    // Particle.fx hands GenUV the world corner as the local position, in game
    // units, so planar local tiles it at 0.09375.
    o.localPos = worldPos.xyz * draw.worldParams.x;
    o.localNormal = input.normal;
    o.uvExtra = float4(input.tangent.w, input.binormal.w, M3ScreenUV(o.position));
    o.vColor = input.color;
    return o;
}

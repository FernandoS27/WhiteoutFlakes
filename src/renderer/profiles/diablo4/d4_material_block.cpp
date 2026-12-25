#include "renderer/profiles/diablo4/d4_material_block.h"
#include "renderer/particle/d4/d4_material_anim.h"

#include "renderer/particle/output/particle_material.h"

#include <whiteout/sno/d4/material.h>
#include <whiteout/sno/d4/shader.h>
#include <whiteout/sno/sno_reader.h>
#include <whiteout/textures/texture.h>

#include <algorithm>
#include <cctype>
#include <cmath>
#include <span>
#include <string>
#include <vector>

namespace whiteout::flakes::renderer::profiles::diablo4 {

namespace d4 = ::whiteout::sno::d4;

static_assert(sizeof(D4MaterialData) == 92 * 16, "D4MaterialData mirrors d4_standard.slang's D4MaterialData");

namespace {

std::string Lower(std::string_view s) {
    std::string out(s);
    for (char& c : out)
        c = static_cast<char>(std::tolower(static_cast<unsigned char>(c)));
    return out;
}

// Slots by map (D4Map's order), design §3.7.
constexpr i32 kActorSlots[kD4MapCount] = {1,   3,   62,  63,  81,  86,  201, 11,  54,
                                          56,  212, 213, 214, 218, 219, 220, 109, 159};
constexpr i32 kEnvironmentSlots[kD4MapCount] = {1,  3,  62, 63, 81, 86, 109, 17, -1,
                                                -1, -1, -1, -1, -1, -1, -1, -1, -1};
// d4_layered.slang's maps: base, its normal; layer 1's roughness, metal,
// albedo and normal; layer 2's albedo, normal and roughness; the mask, the
// paint strokes, the world dye's mask and the world dye.
constexpr i32 kLayeredSlots[kD4MapCount] = {1,   3,   112, 63,  11,  47, 13, 48, 113,
                                            108, 159, 109, 17,  -1,  -1, -1, -1, -1};
enum : u32 { kLBase = 0, kLL1Metal = 3, kLPaint = 10, kLDyeMask = 11, kLDye = 12 };
// d4_vfx.slang's maps: colour, shape, noise 1 and 2, dissolve, distortion,
// the gradient's V mask, emission and the damage remap.
constexpr i32 kVfxSlots[kD4MapCount] = {11, 12, 97, 98, 94, 105, 93, 86, 91,
                                        -1, -1, -1, -1, -1, -1,  -1, -1, -1};

// `scene_def_gbuff_layered_2_directional_blend`'s scalars and vectors in its
// CBMaterial order, with its defaults: a variant without one reads the base
// program's default.
struct NamedValue {
    std::string_view name;
    f32 fallback;
};
constexpr NamedValue kLayeredScalars[] = {
    {"Metalness", 0.0f},
    {"layered_paintstrokes_distortion", 0.15f},
    {"layered_paintstrokes_tiling", 1.5f},
    {"layered_directional_bias", 0.0f},
    {"layered_directional_power", 1.0f},
    {"layered_directional_opacity", 1.0f},
    {"layered_roughness_multiplier", 1.0f},
    {"layered_tiling_1", 1.0f},
    {"layered_tiling_2", 1.0f},
    {"layered_directional_bias_2", 0.0f},
    {"layered_directional_power_2", 1.0f},
    {"layered_directional_height_intensity_2", 1.0f},
    {"layered_directional_height_invert_2", 0.0f},
    {"layered_edge_color_max", 1.0f},
    {"layered_cavity_color_max", 1.0f},
    {"layered_cavity_color_min", 0.5f},
    {"layered_edge_color_min", 0.5f},
    {"layered_edge_rough_min", 0.5f},
    {"layered_edge_rough_max", 1.0f},
    {"layered_edge_rough_max_1", 1.0f},
    {"layered_edge_rough_min_1", 0.5f},
    {"layered_edge_rough_multiplier", 1.0f},
    {"layered_edge_rough_multiplier_1", 1.0f},
    {"layered_cavity_rough_max", 1.0f},
    {"layered_cavity_rough_min", 0.5f},
    {"layered_cavity_rough_multiplier", 1.0f},
    {"layered_tileable_uv_switch", 0.0f},
    {"layered_edge_color_opacity", 1.0f},
    {"layered_cavity_color_opacity", 1.0f},
    {"Env Use Metalness Texture", 0.0f},
    {"Env Normal Blend Overwrite Strength", 0.0f},
    {"Env AO from Mask 1 Influence", 0.0f},
    {"HSV_HueShift", 0.0f},
    {"HSV_Saturation", 0.0f},
    {"HSV_Value", 0.0f},
    {"Env Directional Blend Mask1B Influence", 0.0f},
    {"Layer 1 - U Scale", 1.0f},
    {"Layer 1 - V Scale", 1.0f},
    {"Layer 2 - U Scale", 1.0f},
    {"Layer 2 - V Scale", 1.0f},
    {"Env Roughness Lerp", 0.5f},
    {"Env Albedo Brightness", 1.0f},
    {"layered_tileable_uv_switch_layer2", 0.0f},
    {"layered_directional_vector_x", 0.0f},
    {"layered_directional_vector_y", 0.0f},
    {"layered_directional_vector_z", 1.0f},
    {"Env Dir X", 0.0f},
    {"Env Dir Y", 0.0f},
    {"Env Dir Z", 1.0f},
    {"Env Static Use Paintstrokes Distortion", 0.0f},
    {"Env Metalness Mask Layer 2", 0.0f},
    {"layered_edge_metalness_threshold", 1.1f},
    {"Env Wetness Override", 0.0f},
    {"Env Wetness Modifier", 1.0f},
    {"Env Use Directional Color", 0.0f},
    {"Env Do Helltide Mods", 1.0f},
    {"Env Directional Blend Mask1B Invert", 0.0f},
    {"Env Wetness Min Roughness", 0.34f},
    {"Puddle Masked AO Intensity", 0.0f},
    {"Puddle Masked AO Width Edge", 0.025f},
    {"Env World Dye Active", 0.0f},
    {"Recolor Main Hue Env", 0.0f},
    {"Recolor Hue Range Env", 0.05f},
    {"Recolor Replace Hue Env", 0.05f},
    {"Recolor Saturation Offset Env", 0.0f},
    {"Recolor Value Offset Env", 0.0f},
    {"Recolor Roughness Offset Env", 0.0f},
    {"Env World Dye Blend Bias", 0.0f},
    {"Env World Dye Blend Power", 1.0f},
    {"Env World Dye Blend Opacity", 0.0f},
    {"Enable Recolor Env", 1.0f},
    {"Env World Dye Use Mask WorldUVs", 0.0f},
    {"Env World Scene Dye Size", 1.0f},
    {"Use Alpha color as HSV Mask", 0.0f},
    {"Use Double Sided Normals", 1.0f},
};
// `vfx_actor_blend_uber_unlit`'s scalars in its CBMaterial order, with its
// defaults; its one vector, "Color Global Tint", is row 36.
constexpr NamedValue kVfxScalars[] = {
    {"Color Intensity", 1.0f},
    {"emissive multiplier", 1.0f},
    {"Alpha Dissolve Power Max", 1.0f},
    {"UV Distortion Global Strength", 1.0f},
    {"Fresnel Power", 1.0f},
    {"Fresnel Slope", 1.0f},
    {"Color Gradient V", 1.0f},
    {"Fresnel Inverse", 0.0f},
    {"Alpha Brightness Global", 1.0f},
    {"Metalness", 0.0f},
    {"Roughness", 1.0f},
    {"Alpha Noise Multiplier", 2.0f},
    {"UV Distortion 1 U Strength", 1.0f},
    {"UV Distortion 1 V Strength", 1.0f},
    {"Alpha Shape-Noise Multiplier", 1.0f},
    {"UV Distortion Shape Strength", 1.0f},
    {"Color Dissolve Influence", 1.0f},
    {"Alpha Dissolve", 1.0f},
    {"Alpha Soft Distance", 0.35f},
    {"UV Distortion Color Strength", 1.0f},
    {"zSwitch Actor Fresnel Alpha Method", 0.0f},
    {"zSwitch Actor Color Method", 0.0f},
    {"Noise 1 - Alpha lerp to white", 0.0f},
    {"Noise 2 - Alpha lerp to white", 0.0f},
    {"UV Distortion Dissolve Strength", 0.0f},
    {"UV Distortion Noise1 Strength", 1.0f},
    {"UV Distortion Noise2 Strength", 1.0f},
    {"Fresnel Power Emissive", 1.0f},
    {"Fresnel Slope Emissive", 1.0f},
    {"Fresnel Inverse Emissive", 0.0f},
    {"zSwitch Actor Fresnel Emissive Method", 0.0f},
    {"Fresnel Add Emissive", 0.0f},
    {"HSV_HueShift", 0.0f},
    {"zSwitch UVsets Alpha 1", 0.0f},
    {"UV Distortion Normal 1 Strength", 0.0f},
    {"Normal Intensity", 1.0f},
    {"Noise 1 - Alpha Multiply", 1.0f},
    {"Noise 2 - Alpha Multiply", 1.0f},
    {"Fresnel Double Sided", 0.0f},
    {"Invert Soft Alpha", 0.0f},
    {"Exposure Compensation Enabled", 1.0f},
    {"Low EV Alpha", 1.0f},
    {"High EV Alpha", 1.0f},
    {"Alpha 2 Soft Distance", 0.35f},
    {"Use Alpha 2 Soft Distance", 0.0f},
    {"Color Saturation", 1.0f},
    {"Alpha Test Threshold", 0.0f},
    {"Alpha Dissolve Harshness", 1.0f},
    {"Use Vertex Alpha", 0.0f},
    {"Use Vertex Color", 0.0f},
    {"Shape Mask Color Gradient Influence", 1.0f},
    {"Recolor for Helltide Water", 0.0f},
    {"Invert Soft Alpha 2", 0.0f},
    {"Inherit Armor Dye Color non static", 0.0f},
    {"Druid Human Form Alpha", 1.0f},
    {"Fresnel Emissive Blend Mode", 0.0f},
    {"VFX Dye Gradient", 0.0f},
    {"VFX Dye Color Saturation", 1.0f},
    {"VFX Dye Color Intensity", 1.0f},
    {"Recolor Main Hue VFX", 0.0f},
    {"Recolor Hue Range VFX", 0.05f},
    {"Recolor Roughness Offset VFX", 0.0f},
    {"Recolor Saturation Offset VFX", 0.0f},
    {"Recolor Value Offset VFX", 0.0f},
    {"Recolor Replace Hue VFX", 0.42f},
    {"Secondary Recolor Main Hue VFX", 0.0f},
    {"Secondary Recolor Hue Range VFX", 0.0f},
    {"Secondary Recolor Value Offset VFX", 0.0f},
    {"Secondary Recolor Saturation Offset VFX", 0.0f},
    {"Secondary Recolor Replace Hue VFX", 0.7f},
    {"Enable Recolor VFX", 0.0f},
    {"Remote Player Alpha Fade Value", 1.0f},
    {"Secondary Recolor Value Multiply VFX", 1.0f},
    {"Recolor Value Multiply VFX", 1.0f},
    {"Color Mask Amount on Gradient V", 0.0f},
    {"Alpha Soft Fade Out Distance", 1.0f},
    {"Use Alpha Soft Fade Out Distance", 0.0f},
    {"Noise Uber Blend Mode", 3.0f},
    {"Enable Damage Remap", 1.0f},
};
constexpr u32 kVfxVectorRow = 20; // CBMaterial row 36
static_assert(std::size(kVfxScalars) <= kVfxVectorRow * 4);

// `vfx_particle_blend_uber_unlit`'s scalars, CBMaterial rows 10..24, with its
// defaults; its vectors are rows 36 and 37. The lit program's are the same.
constexpr NamedValue kParticleScalars[] = {
    {"Color Intensity", 1.0f},
    {"emissive multiplier", 1.0f},
    {"Alpha Dissolve Power Max", 1.0f},
    {"Fresnel Power", 1.0f},
    {"Fresnel Inverse", 0.0f},
    {"Alpha Brightness Global", 1.0f},
    {"Metalness", 0.0f},
    {"Roughness", 1.0f},
    {"Alpha Noise Multiplier", 2.0f},
    {"UV Distortion 1 U Strength", 1.0f},
    {"UV Distortion 1 V Strength", 1.0f},
    {"Alpha Shape-Noise Multiplier", 1.0f},
    {"UV Distortion Shape Strength", 1.0f},
    {"Color Dissolve Influence", 1.0f},
    {"Alpha Soft Distance", 0.35f},
    {"zSwitch Particle Color Method", 0.0f},
    {"Noise 1 - Alpha lerp to white", 0.0f},
    {"Noise 2 - Alpha lerp to white", 0.0f},
    {"UV Distortion Dissolve Strength", 0.0f},
    {"UV Distortion Noise1 Strength", 1.0f},
    {"UV Distortion Noise2 Strength", 1.0f},
    {"Noise 1 - Alpha Multiply", 1.0f},
    {"Noise 2 - Alpha Multiply", 1.0f},
    {"Exposure Compensation Enabled", 1.0f},
    {"Low EV Alpha", 1.0f},
    {"High EV Alpha", 1.0f},
    {"Alpha 2 Soft Distance", 0.35f},
    {"Use Alpha 2 Soft Distance", 0.0f},
    {"Color Saturation", 1.0f},
    {"Alpha Test Threshold", 0.0f},
    {"Alpha Dissolve Harshness", 1.0f},
    {"Shape Mask Color Gradient Influence", 1.0f},
    {"Inherit Armor Dye Color", 0.0f},
    {"Recolor for Helltide Water", 0.0f},
    {"Alpha 1 Inverse", 0.0f},
    {"Noise 1 Inverse", 0.0f},
    {"Noise 2 Inverse", 0.0f},
    {"VFX Dye Gradient", 0.0f},
    {"VFX Dye Color Saturation", 1.0f},
    {"VFX Dye Color Intensity", 1.0f},
    {"Recolor Main Hue VFX", 0.0f},
    {"Recolor Hue Range VFX", 0.05f},
    {"Recolor Roughness Offset VFX", 0.0f},
    {"Recolor Saturation Offset VFX", 0.0f},
    {"Recolor Value Offset VFX", 0.0f},
    {"Recolor Replace Hue VFX", 0.42f},
    {"Secondary Recolor Main Hue VFX", 0.0f},
    {"Secondary Recolor Hue Range VFX", 0.0f},
    {"Secondary Recolor Value Offset VFX", 0.0f},
    {"Secondary Recolor Saturation Offset VFX", 0.0f},
    {"Secondary Recolor Replace Hue VFX", 0.7f},
    {"Enable Recolor VFX", 0.0f},
    {"Remote Player Alpha Fade Value", 1.0f},
    {"Secondary Recolor Value Multiply VFX", 1.0f},
    {"Recolor Value Multiply VFX", 1.0f},
    {"Alpha Soft Fade Out Distance", 1.0f},
    {"Use Alpha Soft Fade Out Distance", 0.0f},
    {"Noise Uber Blend Mode", 3.0f},
    {"zSwitch Particle Fresnel Alpha Method", 0.0f},
    {"Enable Damage Remap", 1.0f},
};
constexpr u32 kParticleVectorRow = 15; // CBMaterial row 36
static_assert(std::size(kParticleScalars) == kParticleVectorRow * 4);
// The shaders whose pass 0 runs the uber unlit or lit particle programs; each
// differs from its base in render state alone (3.3.0: 14,084 unlit systems,
// 7,665 lit). The noDOF ones draw in layer 27 [inferred: the transparent
// layer after depth of field], the opaque one in layer 0, cut at its alpha
// test's reference.
constexpr std::string_view kParticleShaders[] = {
    "vfx_particle_blend_uber_unlit",          "vfx_particle_blend_uber_unlit_nodof",
    "vfx_particle_blend_uber_unlit_twosided", "vfx_particle_blend_uber_unlit_noaa",
    "vfx_particle_blend_uber_unlit_nouvdist", "vfx_particle_blend_uber_unlit_twosided_noaa",
    "vfx_particle_blend_uber_unlit_twosided_nodof", "vfx_particle_blend_uber_unlit_hlm",
    "vfx_particle_opaque_uber_unlit_noaa",    "deprecated_particle_add_uber_fogged",
    "vfx_particle_blend_uber_lit",            "vfx_particle_blend_uber_lit_nodof",
    "vfx_particle_blend_uber_lit_noaa",
};
// The particle shaders, then the rope and trail shaders, of layer 14: the
// module's `gbuffer_particle` domain and its G-buffer `trail` root
// (Wc3Shaders' d4_shaders.json).
constexpr std::string_view kGBufferParticleShaders[] = {
    "particle_pbr",
    "vfx_hollow_goop_liquid_proc_particle",
    "vfx_hollow_goop_puddle_proc_particle",
    "vfx_particle_gbuffer_uber_lit",
    "vfx_particle_gbuffer_uber_lit_alphaswipe",
    "vfx_particle_gbuffer_uber_lit_dissolvenormal",
    "vfx_particle_gbuffer_uber_lit_dissolvenormal_emissive",
    "vfx_particle_gbuffer_uber_lit_dissolvenormal_polaruv",
    "vfx_particle_gbuffer_uber_lit_dithered",
    "vfx_particle_gbuffer_uber_lit_noaa",
    "vfx_particle_gbuffer_uber_lit_noaa_doublesided",
    "vfx_particle_gbuffer_uber_lit_nouvdist_pbrtex",
    "vfx_particle_gbuffer_uber_lit_pbrtex",
    "vfx_particle_gbuffer_uber_lit_polar",
};
// The gSoft particle's: a G-buffer particle laid in layer 22, after that
// layer's depth copy, which its soft fade reads.
constexpr std::string_view kGBufferSoftParticleShader = "vfx_particle_gsoft_uber_lit_dithered";
constexpr std::string_view kGBufferTrailShaders[] = {
    "vfx_hatred_trail",
    "vfx_hollow_goop_liquid_rope",
    "vfx_ropeortrail_gbuffer_uber_lit_pbr_dissolvenormal_pbrtex",
    "vfx_ropeortrail_gbuffer_uber_lit_pbr_pbrtex",
};
// The forward particle shaders, then the rope and trail ones, whose programs
// only the module carries: its `forward` roots (D4_VFX_PLAN.md V5). Not
// `resurrect_trail_soulGlow`: it draws on layer 9, the effects' emissive
// target [inferred], which no pass here reads.
constexpr std::string_view kModuleParticleShaders[] = {
    "deprecated_particle_add_depth",
    "deprecated_particle_add_trans_cgrad",
    "deprecated_particle_add_trans_cgrad_fresnel",
    "deprecated_particle_add_uber_unfogged",
    "deprecated_particle_blend_flipbook_lit",
    "deprecated_particle_blend_trans_am2x_cgrad_agrad_uvdist2xfogged",
    "deprecated_particle_blend_trans_am2x_cgrad_amask",
    "deprecated_particle_blend_trans_am2x_cgrad_amorphmask",
    "deprecated_particle_blend_trans_am2x_cgrad_uvdist2x",
    "deprecated_particle_blend_trans_am2x_cgrad_uvdist2x_nolight",
    "deprecated_particle_blend_trans_cgrad_agrad",
    "deprecated_particle_blend_uber_lit_color_alpha_noise1_dissolve",
    "deprecated_particle_blend_uber_lit_moon",
    "deprecated_particle_blend_uber_unlit_color_alpha_noise1_dissolve_dist1",
    "deprecated_particle_blend_uber_unlit_moon",
    "environmentvfx_particle_blend_lit_fakedof",
    "environmentvfx_particle_blend_lit_noshadow",
    "eoverfelt_test_particle_blend_uber_lit_screenspaceavailable",
    "generated_igc_be_vfx_particle_blend_uber_lit_default_medium_base_946229",
    "igc_environmentvfx_particle_blend_lit_noshadow_nodof",
    "igc_particle_blend_uber_unlit_alphapower",
    "igc_vfx_particle_blend_uber_lit_fakereflection_nodof_noaa",
    "igc_vfx_particle_post_distortion",
    "igc_vfx_particle_sightlesseye_post_distortion",
    "particle_blend_flipbookblend_lit",
    "particle_blend_flipbookblend_unlit",
    "particle_blend_flipbookblend_unlit_alphasofterode",
    "particle_blend_flipbookblend_unlit_noaa",
    "particle_blend_flipbookblend_unlit_nodof",
    "particle_blend_rainsimple_distancemult",
    "particle_blend_uber_lit_additivenoise",
    "particle_blend_uber_lit_emissive",
    "vfx_particle_blend_flowmap_lit",
    "vfx_particle_blend_fog_lit_flow",
    "vfx_particle_blend_fullscreen_lowhealth",
    "vfx_particle_blend_uber_lit_fakereflection",
    "vfx_particle_blend_uber_lit_fakereflection_noaa",
    "vfx_particle_blend_uber_lit_fakereflection_nodof",
    "vfx_particle_blend_uber_lit_flow",
    "vfx_particle_blend_uber_lit_nearmask",
    "vfx_particle_blend_uber_lit_polar",
    "vfx_particle_blend_uber_lit_reactivedistortion",
    "vfx_particle_blend_uber_unlit_emissive",
    "vfx_particle_blend_uber_unlit_emissive_nodof",
    "vfx_particle_blend_uber_unlit_flow",
    "vfx_particle_blend_uber_unlit_nearmask_noaa",
    "vfx_particle_blend_uber_unlit_polar",
    "vfx_particle_blend_uber_unlit_polar_chromaticaberration",
    "vfx_particle_blend_uber_unlit_polar_doublesided",
    "vfx_particle_blend_uber_unlit_polar_nodof",
    "vfx_particle_blend_uber_unlit_polar_twodissolve",
    "vfx_particle_blend_uber_unlit_ui",
    "vfx_particle_blend_unique_simplecandle",
    "vfx_particle_blend_unique_unlit_nodof_spiritrealm_chromaticaberration",
    "vfx_particle_blend_unique_unlit_spiritrealm_chromaticaberration",
    "vfx_particle_post_blur",
    "vfx_particle_post_distortion",
    "vfx_particle_post_distortion_fullscreen",
    "vfx_particle_post_distortion_polar",
    "vfx_particle_post_motionblur",
    "vfx_particle_post_motionblur_uvdist",
    "vfx_particle_post_motionblur_uvdist_fullscreen",
    "vfx_particle_post_motionblur_uvdist_twosided",
    "vfx_particle_transparent_lit_noshadows_environment",
    "vfx_particle_unique_blend_lightning_noaa",
    "vfx_particle_unique_blend_lightning_noaa_nodof",
    "vfx_particle_unique_blend_lightning_noaa_twosided",
};
constexpr std::string_view kModuleTrailShaders[] = {
    "trail_blend_postd",
    "vfx_ropeortrail_blend_uber_lit_pbr",
    "vfx_ropeortrail_blend_uber_lit_pbr_alpha2add",
    "vfx_ropeortrail_blend_uber_lit_pbr_motionblur",
    "vfx_ropeortrail_blend_uber_lit_pbr_pbrtex",
    "vfx_ropeortrail_blend_uber_lit_pbr_pbrtex_nodof",
    "vfx_ropeortrail_blend_uber_lit_pbr_pbrtex_noiseadditive",
    "vfx_ropeortrail_blend_uber_lit_pbr_pbrtex_translucent",
    "vfx_ropeortrail_blend_uber_lit_twoalpha",
    "vfx_ropeortrail_blend_uber_unlit_flipbookverticalscroll",
    "vfx_ropeortrail_blend_uber_unlit_nodof",
    "vfx_ropeortrail_blend_uber_unlit_pbr_motionblur",
    "vfx_ropeortrail_blend_unique_unlit_nodof_spiritrealm_chromaticaberration",
    "vfx_ropeortrail_motionblur",
    "vfx_ropeortrail_postdistortion",
    "vfx_ropeortrail_uber_worldspace_lit_pbr_pbrtex",
    "vfx_ropeortrail_uber_worldspace_lit_pbr_pbrtex_flowmap",
};
// `vfx_ropeOrTrail_blend_uber_unlit`'s scalars in its CBMaterial order, with
// its defaults; it has no vector. Its noDOF, flipbook and lit variants run
// other programs.
constexpr NamedValue kTrailScalars[] = {
    {"Color Intensity", 1.0f},
    {"Alpha Dissolve Power Max", 1.0f},
    {"Fresnel Power", 1.0f},
    {"Fresnel Slope", 1.0f},
    {"Fresnel Inverse", 0.0f},
    {"Alpha Brightness Global", 1.0f},
    {"Metalness", 0.0f},
    {"Roughness", 1.0f},
    {"Alpha Noise Multiplier", 2.0f},
    {"UV Distortion 1 U Strength", 1.0f},
    {"UV Distortion 1 V Strength", 1.0f},
    {"Alpha Shape-Noise Multiplier", 1.0f},
    {"UV Distortion Shape Strength", 1.0f},
    {"Color Dissolve Influence", 1.0f},
    {"Alpha Soft Distance", 0.35f},
    {"UV Distortion Color Strength", 1.0f},
    {"zSwitch RopeOrTrail Fresnel Method", 0.0f},
    {"Per Meter UV - Color 1", 1.0f},
    {"Per Meter UV - Dissolve Mask", 0.0f},
    {"Per Meter UV - UV Distortion 1", 1.0f},
    {"Per Meter UV - Noise 1", 1.0f},
    {"Per Meter UV - Normal", 1.0f},
    {"Per Meter UV - Noise 2", 1.0f},
    {"Per Meter UV - Alpha1", 0.0f},
    {"Noise 1 - Alpha lerp to white", 0.0f},
    {"Noise 2 - Alpha lerp to white", 0.0f},
    {"UV Distortion Dissolve Strength", 0.0f},
    {"Fresnel Power Color", 1.0f},
    {"Fresnel Slope Color", 1.0f},
    {"Fresnel Inverse Color", 0.0f},
    {"UV Distortion Noise1 Strength", 1.0f},
    {"UV Distortion Noise2 Strength", 1.0f},
    {"Normal Intensity", 1.0f},
    {"Noise 1 - Alpha Multiply", 1.0f},
    {"Noise 2 - Alpha Multiply", 1.0f},
    {"Fresnel Double Sided", 0.0f},
    {"Low EV Alpha", 1.0f},
    {"High EV Alpha", 1.0f},
    {"Alpha 2 Soft Distance", 0.35f},
    {"Use Alpha 2 Soft Distance", 0.0f},
    {"Color Saturation", 1.0f},
    {"Alpha Test Threshold", 0.0f},
    {"Alpha Dissolve Harshness", 1.0f},
    {"Inherit Armor Dye Color", 0.0f},
    {"VFX Dye Gradient", 0.0f},
    {"VFX Dye Color Saturation", 1.0f},
    {"VFX Dye Color Intensity", 1.0f},
    {"Recolor Main Hue VFX", 0.0f},
    {"Recolor Hue Range VFX", 0.05f},
    {"Recolor Roughness Offset VFX", 0.0f},
    {"Recolor Saturation Offset VFX", 0.0f},
    {"Recolor Value Offset VFX", 0.0f},
    {"Recolor Replace Hue VFX", 0.42f},
    {"Secondary Recolor Main Hue VFX", 0.0f},
    {"Secondary Recolor Hue Range VFX", 0.0f},
    {"Secondary Recolor Value Offset VFX", 0.0f},
    {"Secondary Recolor Saturation Offset VFX", 0.0f},
    {"Secondary Recolor Replace Hue VFX", 0.7f},
    {"Enable Recolor VFX", 0.0f},
    {"Remote Player Alpha Fade Value", 1.0f},
    {"Secondary Recolor Value Multiply VFX", 1.0f},
    {"Recolor Value Multiply VFX", 1.0f},
    {"Noise Uber Blend Mode", 3.0f},
    {"Enable Damage Remap", 1.0f},
};
constexpr u32 kTrailBitsRow = 16;
static_assert(std::size(kTrailScalars) == kTrailBitsRow * 4);

constexpr std::string_view kLayeredVectors[] = {"layered_directional_color", "layered_edge_color",
                                                "layered_cavity_color", "color tint",
                                                "layered_directional_vector_2"};
constexpr u32 kLayeredVectorRow = 19; // CBMaterial row 36
static_assert(std::size(kLayeredScalars) <= kLayeredVectorRow * 4);

// `eAlphaTestCompareFunc` GREATER: the only cut the programs make.
constexpr i32 kCompareGreater = 5;

bool HasSlot(const d4::Material& m, i32 slot) {
    const d4::MaterialTexture* t = m.texture(slot);
    return t && t->texture >= 0;
}

/// A value the pass reads, by name: the material's, else the pass's default.
/// A value the program does not read takes @p fallback, the game's program not
/// having that feature.
class Values {
public:
    Values(const d4::Material& m, const d4::ShaderPass& p) : m_(m), p_(p) {}

    f32 operator()(std::string_view name, f32 fallback) const {
        return Read(name) ? d4::valueFor(m_, p_, name)->x : fallback;
    }
    Vector4f Vec(std::string_view name, const Vector4f& fallback) const {
        return Read(name) ? *d4::valueFor(m_, p_, name) : fallback;
    }
    bool Read(std::string_view name) const {
        for (const auto* list : {&p_.scalars, &p_.vectors})
            for (const d4::UsedValue& u : *list)
                if (u.name == name && d4::valueFor(m_, p_, name))
                    return true;
        return false;
    }

private:
    const d4::Material& m_;
    const d4::ShaderPass& p_;
};

void PutMatrix(Vector4f* rows, const std::array<Vector3f, 2>& m) {
    rows[0] = {m[0].x, m[0].y, m[0].z, 0.0f};
    rows[1] = {m[1].x, m[1].y, m[1].z, 0.0f};
}

constexpr std::array<Vector3f, 2> kIdentityUv{Vector3f{1.0f, 0.0f, 0.0f}, Vector3f{0.0f, 1.0f, 0.0f}};

// What a slot reads with neither the material's texture nor the shader's
// default: the engine's own (sub_140E55A40 binds it, sub_1415812A0 names it),
// each a solid 4x4. A slot with none reads a null view.
Vector4f EngineDefault(i32 slot) {
    switch (slot) {
    case 1:
    case 11:
    case 13:
    case 17:
        return {0.0843762f, 0.0908417f, 0.0843762f, 1.0f}; // MidGrey122: sRGB (82, 85, 82)
    case 3:
    case 47:
    case 48:
    case 212:
    case 213:
    case 214:
        return {0.5019608f, 0.5019608f, 0.0f, 1.0f}; // flat_NM, BC5
    case 62:
    case 112:
    case 113:
    case 218:
    case 219:
    case 220:
        return {1.0f, 0.0f, 0.0f, 1.0f}; // roughness_default, BC4
    case 81:
        return {1.0f, 1.0f, 1.0f, 1.0f}; // ao_default
    case 63:
    case 86:
    case 108:
    case 109:
    case 201:
        return {0.0f, 0.0f, 0.0f, 1.0f}; // metalness_default, emissive_default, black
    default:
        return {0.0f, 0.0f, 0.0f, 0.0f}; // transparent_black (54, 56), or none
    }
}

void SetMapEntry(D4MaterialData& d, u32 map, i32 binding, const Vector4f& absent) {
    d.binding[map / 4][map % 4] = binding;
    d.absent[map] = absent;
}

f32 SrgbToLinear(f32 f) {
    return f <= 0.04045f ? f / 12.92f : std::pow((f + 0.055f) / 1.055f, 2.4f);
}

u32 MetaU32(const sno::SnoValue* v) {
    if (!v)
        return 0;
    if (v->isUint())
        return v->asUint();
    if (v->isInt())
        return static_cast<u32>(v->asInt());
    if (v->isWord())
        return v->asWord();
    return 0;
}

} // namespace

particle::FilterMode D4ParticleFilter(const D4Blend& b) {
    // Factors as D4Blend numbers them: 2 one, 3 source colour, 5 source
    // alpha, 6 its inverse, 7 destination colour.
    using particle::FilterMode;
    if (!b.enable)
        return FilterMode::Blend;
    if (b.dst == 2)
        return b.src == 5 ? FilterMode::Additive : FilterMode::AddNoAlpha;
    if (b.src == 2 && b.dst == 6)
        return FilterMode::PremulBlend;
    if (b.src == 7 && b.dst == 3)
        return FilterMode::Modulate2X;
    if (b.src == 7 || b.dst == 3)
        return FilterMode::Modulate;
    return FilterMode::Blend;
}

bool D4SolidCandidate(const sno::SnoReader& reader, std::span<const u8> meta) {
    const auto file = reader.parse(meta, sno::SnoGroup::Texture);
    if (!file)
        return false;
    const u32 w = MetaU32(file->root.field("dwWidth")), h = MetaU32(file->root.field("dwHeight"));
    return w > 0 && h > 0 && w * h <= 64u * 64u;
}

std::optional<Vector4f> D4SolidColor(const textures::Texture& texture) {
    if (texture.type() != textures::TextureType::Texture2D || texture.layerCount() != 1 || texture.mipCount() == 0)
        return std::nullopt;
    // Decoded as the GPU reads it: R and RG formats give 0 for the channels
    // they lack and 1 for alpha.
    const textures::Texture f = texture.copyAsFormat(textures::PixelFormat::RGBA32F);
    if (f.dataSize() == 0)
        return std::nullopt;
    const auto* first = reinterpret_cast<const f32*>(f.mipData(0).data());
    for (u32 mip = 0; mip < f.mipCount(); ++mip) {
        const std::span<const u8> data = f.mipData(mip);
        const auto* px = reinterpret_cast<const f32*>(data.data());
        for (usize i = 0; i < data.size() / sizeof(f32); ++i)
            if (px[i] != first[i % 4])
                return std::nullopt;
    }
    Vector4f c{first[0], first[1], first[2], first[3]};
    if (texture.isSrgb())
        c = {SrgbToLinear(c.x), SrgbToLinear(c.y), SrgbToLinear(c.z), c.w};
    return c;
}

i32 D4MapSlot(D4Family family, u32 map) {
    if (map >= kD4MapCount)
        return -1;
    switch (family) {
    case D4Family::Environment:
        return kEnvironmentSlots[map];
    case D4Family::Layered:
        return kLayeredSlots[map];
    case D4Family::Vfx:
    case D4Family::VfxParticle:
    case D4Family::VfxTrail:
    case D4Family::ModuleParticle:
    case D4Family::ModuleTrail:
        return kVfxSlots[map];
    default:
        return kActorSlots[map];
    }
}

D4Family D4FamilyOf(std::string_view shaderName, const d4::ShaderPass& pass, const d4::Material& material,
                    u8 druidForm) {
    const std::string name = Lower(shaderName);
    if (name.starts_with("shadowproxy") || name.starts_with("fxmesh") || name.starts_with("collection_fxmesh"))
        return D4Family::NotDrawn;
    // A druid's beast forms and death meshes: at rest as a human, CBActor [62]
    // = (0, 1), their programs discard every pixel [oracle: the wereform opaque,
    // eye and death mesh programs; the fur and OVERRIDE ones by name]. A death
    // mesh shows only while the form changes; a beast in its form (a player's
    // dressing keeps only its form's pieces).
    if (name.find("deathmesh") != std::string::npos && name.starts_with("druid_"))
        return D4Family::NotDrawn;
    if (druidForm == 0 && name.find("druid_wereform") != std::string::npos)
        return D4Family::NotDrawn;
    const auto listed = [&](std::span<const std::string_view> names) {
        return std::find(names.begin(), names.end(), name) != names.end();
    };
    if (listed(kParticleShaders) && (pass.layer == 0 || pass.layer == 1 || pass.layer == 27))
        return D4Family::VfxParticle;
    if (name == "vfx_ropeortrail_blend_uber_unlit" && pass.layer == 1)
        return D4Family::VfxTrail;
    if ((listed(kGBufferParticleShaders) && pass.layer == 14) ||
        (name == kGBufferSoftParticleShader && pass.layer == 22))
        return D4Family::GBufferParticle;
    if (listed(kGBufferTrailShaders) && pass.layer == 14)
        return D4Family::GBufferTrail;
    const bool vectors = D4VectorLayerOf(pass.layer) != D4VectorLayer::None;
    if (listed(kModuleParticleShaders) && (pass.layer == 1 || pass.layer == 27 || vectors))
        return D4Family::ModuleParticle;
    if (listed(kModuleTrailShaders) && (pass.layer == 1 || pass.layer == 27 || vectors))
        return D4Family::ModuleTrail;
    if (name == "particle_water_sim" && pass.layer == kD4RippleLayer)
        return D4Family::ModuleParticle;
    // The decals' layers: the effects' boxes, which test the box's mark and a
    // receiver's first bit, their trails, and the meshes laid on the ground. The
    // world's baked decals (0x9) come with no actor.
    if (pass.layer == 15 || pass.layer == 3) {
        if (name.starts_with("vfx_ropeortrail_uber_decaltrail") || name == "accessibility_inworldnav_trail")
            return D4Family::DecalTrail;
        if (name == "scene_def_gdeca_basic" || name == "vfx_actor_weapontrail_grounded")
            return D4Family::GBufferBlend;
        constexpr u8 kBoxDecal = 0x5;
        return pass.state.stencil.enable && pass.state.stencil.ref == kBoxDecal ? D4Family::Decal
                                                                                : D4Family::NotDrawn;
    }
    // Every model surface of a forward layer, the sky's (2) among them; on all
    // but 1 the module draws it or nothing does (D4Surface::moduleOnly).
    if (pass.layer == 0 || pass.layer == 1 || pass.layer == 2 || pass.layer == 27 || vectors)
        return D4Family::Vfx;
    // Layers 22, 18 and 17's model surfaces; another particle or trail program
    // there reads a record no family builds for them.
    if (pass.layer == 22 || pass.layer == 18 || pass.layer == 17) {
        const bool record = listed(kParticleShaders) || listed(kGBufferParticleShaders) ||
                            listed(kGBufferTrailShaders) || listed(kModuleParticleShaders) ||
                            listed(kModuleTrailShaders) || name == "vfx_ropeortrail_blend_uber_unlit" ||
                            name == kGBufferSoftParticleShader;
        return record ? D4Family::NotDrawn : D4Family::GBufferBlend;
    }
    if (pass.layer != 14)
        return D4Family::NotDrawn;
    if ((HasSlot(material, 47) && HasSlot(material, 48)) || (HasSlot(material, 13) && HasSlot(material, 108)))
        return D4Family::Layered;
    if (name.starts_with("scene_") || name.starts_with("prop_") || name.starts_with("remesh") ||
        name.starts_with("speed_tree"))
        return D4Family::Environment;
    return D4Family::Actor;
}

D4Blend D4BlendOf(const d4::BlendTarget& t) {
    return {t.enable,
            static_cast<u8>(t.op),
            static_cast<u8>(t.src),
            static_cast<u8>(t.dst),
            static_cast<u8>(t.separateAlpha ? t.opAlpha : t.op),
            static_cast<u8>(t.separateAlpha ? t.srcAlpha : t.src),
            static_cast<u8>(t.separateAlpha ? t.dstAlpha : t.dst),
            t.writeMask};
}

D4VectorLayer D4VectorLayerOf(i32 layer) {
    return layer == 4 ? D4VectorLayer::Distortion : layer == 23 ? D4VectorLayer::MotionBlur : D4VectorLayer::None;
}

void MoveD4Maps(D4MaterialData& data, std::span<const i32, kD4MapCount + 1> uvSlots,
                const particle::d4::MaterialMotion* motion) {
    for (u32 map = 0; motion && map <= kD4MapCount; ++map)
        if (const auto* t = uvSlots[map] >= 0 ? motion->TextureAt(uvSlots[map]) : nullptr)
            PutMatrix(map < kD4MapCount ? &data.uv[map * 2] : data.emissiveUvPs,
                      {Vector3f{t->rows[0], t->rows[1], t->rows[2]}, Vector3f{t->rows[3], t->rows[4], t->rows[5]}});
}

i32 D4TransparentPlane(const D4MaterialBlock& block) {
    const i32 rank = block.layer == 0 ? -2 : block.layer == 2 ? -1 : block.layer == 27 ? 1 : 0;
    return rank * (1 << 25) + block.sortPriority;
}

bool D4DrawsAtPrePassDepth(const d4::ShaderPass& pass) {
    return pass.layer == 14 && !pass.state.depthWrite && pass.state.depthFunc == 3; // D3D12_COMPARISON_FUNC_EQUAL
}

i32 D4DepthPassOf(const d4::Shader& shader, u32 pass) {
    if (pass >= shader.passes.size() || !D4DrawsAtPrePassDepth(shader.passes[pass]))
        return -1;
    for (usize p = 0; p < shader.passes.size(); ++p)
        if (shader.passes[p].layer == 20 && shader.passes[p].shaderEffect < 0)
            return static_cast<i32>(p);
    return -1;
}

D4MaterialBlock BuildD4MaterialBlock(D4Family family, const d4::Material& material, const d4::ShaderPass& pass,
                                     const d4::ShaderPerm* perm, const Vector3f& boundsMin,
                                     const Vector3f& boundsMax, const D4SolidFn& solid,
                                     const d4::ShaderPass* depthPass) {
    D4MaterialBlock out;
    out.family = family;
    out.layer = pass.layer;
    out.sortPriority = static_cast<i32>((static_cast<u32>(material.sortPriority) +
                                         static_cast<u32>(pass.state.sortPriorityOffset))
                                        << 7) >>
                       7;
    out.fromActor = (pass.flags & 0x800) != 0;
    out.cull = pass.state.cull;
    out.depthWrite = pass.state.depthWrite;
    if (!pass.state.blend.empty())
        out.blend = D4BlendOf(pass.state.blend[0]);
    out.textures.fill(-1);

    const auto reads = [&](i32 slot) {
        if (!perm)
            return true;
        const auto& s = perm->programs[1].slots;
        return std::find(s.begin(), s.end(), slot) != s.end();
    };
    // The vertex program's transform: identity for a slot it does not list.
    const auto moves = [&](i32 slot) {
        return perm && material.texture(slot) &&
               std::find(perm->uvSlots.begin(), perm->uvSlots.end(), slot) != perm->uvSlots.end();
    };
    const auto vsMatrix = [&](i32 slot) { return moves(slot) ? d4::uvMatrix(*material.texture(slot)) : kIdentityUv; };

    D4MaterialData& d = out.data;
    for (u32 map = 0; map < kD4MapCount; ++map) {
        const i32 slot = D4MapSlot(family, map);
        // A particle's UVs come with its vertex, its texture animations'.
        const bool own = slot >= 0 && family != D4Family::VfxParticle && moves(slot);
        PutMatrix(&d.uv[map * 2], own ? vsMatrix(slot) : kIdentityUv);
        out.uvSlots[map] = own ? slot : -1;
    }
    out.uvSlots[kD4MapCount] = -1;
    PutMatrix(d.emissiveUvPs, kIdentityUv);
    d.boundsMin = {boundsMin.x, boundsMin.y, boundsMin.z, 0.0f};
    d.boundsMax = {boundsMax.x, boundsMax.y, boundsMax.z, 0.0f};

    const Values value(material, pass);
    // Drawn in one pass, a pre-pass's leaves take its cut: the albedo's alpha
    // times its `alpha scalar` against its reference. Its clutter dither keeps
    // every pixel of a tree at full fade, which the viewer's all are.
    const d4::ShaderPass& cut = depthPass ? *depthPass : pass;
    const bool alphaCut = cut.state.alphaTest && cut.state.alphaFunc == kCompareGreater;
    f32 alphaRef = alphaCut ? static_cast<f32>(cut.state.alphaRef) / 255.0f : -1.0f;
    if (depthPass && alphaCut) {
        const f32 scale = Values(material, *depthPass)("alpha scalar", 1.0f);
        alphaRef = scale > 0.0f ? alphaRef / scale : 2.0f; // 0 keeps no pixel
    }
    // Back faces flip their normal on a two-sided pass [inferred: the programs
    // flip by CBAppearance [10].y & 2, which a two-sided look entry sets; the
    // surface table sets it for those].
    f32 flip = pass.state.cull == 1 ? 1.0f : 0.0f;

    // The maps the program reads to some effect, given the material's values.
    std::array<bool, kD4MapCount> needed{};
    if (family == D4Family::Environment) {
        // prop_def_gbuff_basic: albedo, normal, roughness and metal share
        // slot 1's UVs; AO picks its set by "Override AO UV Set".
        for (u32 map : {kD4Normal, kD4Roughness, kD4Metal}) {
            d.uv[map * 2] = d.uv[kD4Albedo * 2];
            d.uv[map * 2 + 1] = d.uv[kD4Albedo * 2 + 1];
            out.uvSlots[map] = out.uvSlots[kD4Albedo];
        }
        d.v[0] = {value("emissive multiplier", 0.0f), value("Env Roughness Lerp", 0.5f),
                  value("Env Albedo Brightness", 1.0f), value("Opaque", 0.0f)};
        d.v[1] = {value("HSV_HueShift", 0.0f), value("HSV_Saturation", 0.0f), value("HSV_Value", 0.0f),
                  value("Use Alpha color as HSV Mask", 0.0f)};
        d.v[2] = {value("Standard Texture UV Type", 0.0f), value("Override AO UV Set", 0.0f),
                  value("ENV Emissive Exposure Compensation", 0.0f), value("Env World Dye Active", 0.0f)};
        d.v[3] = {value("PreDyed_Albedo_HueShift", 0.0f), value("PreDyed_Albedo_Saturation", 1.0f),
                  value("PreDyed_Albedo_Value", 0.0f), value("Env World Dye Clamp", 0.0f)};
        d.v[4] = {value("Env Dir X", 0.0f), value("Env Dir Y", 0.0f), value("Env Dir Z", 1.0f),
                  value("Env World Dye Size", 1000.0f)};
        d.v[5] = {value("Env World Dye Blend Bias", 0.0f), value("Env World Dye Blend Power", 1.0f),
                  value("Env World Dye Blend Opacity", 0.0f), 0.0f};
        d.color = value.Vec("color tint", {1.0f, 1.0f, 1.0f, 1.0f});
        if (value.Read("Use Double Sided Normals"))
            flip *= value("Use Double Sided Normals", 1.0f) != 0.0f ? 1.0f : 0.0f;
        for (u32 map : {kD4Albedo, kD4Normal, kD4Roughness, kD4Metal, kD4Ao})
            needed[map] = true;
        needed[kD4EmissiveMask] = d.v[0].x != 0.0f;
        needed[kD4FresnelMask] = needed[kD4EmissiveColor] = d.v[2].w > 0.5f;
    } else if (family == D4Family::Layered) {
        for (u32 i = 0; i < std::size(kLayeredScalars); ++i)
            d.v[i / 4].data[i % 4] = value(kLayeredScalars[i].name, kLayeredScalars[i].fallback);
        for (u32 j = 0; j < std::size(kLayeredVectors); ++j)
            d.v[kLayeredVectorRow + j] =
                value.Vec(kLayeredVectors[j], j == 4 ? Vector4f{0.0f, 0.0f, 1.0f, 0.0f} : Vector4f{1.0f, 1.0f, 1.0f, 1.0f});
        needed.fill(true);
        // A map whose switch is off reads its constant to the same effect.
        needed[kLBase] = value("Use Alpha color as HSV Mask", 0.0f) != 0.0f;
        needed[kLL1Metal] = value("Env Use Metalness Texture", 0.0f) > 0.5f;
        needed[kLPaint] = value("Env Static Use Paintstrokes Distortion", 0.0f) > 0.5f;
        needed[kLDyeMask] = needed[kLDye] = value("Env World Dye Active", 0.0f) > 0.5f;
    } else if (family == D4Family::Vfx) {
        for (u32 i = 0; i < std::size(kVfxScalars); ++i)
            d.v[i / 4].data[i % 4] = value(kVfxScalars[i].name, kVfxScalars[i].fallback);
        d.v[kVfxVectorRow] = value.Vec("Color Global Tint", {1.0f, 1.0f, 1.0f, 1.0f});
        // The pixel program's permutations, by their branches' bits.
        const auto bit = [&](std::string_view name) {
            for (const d4::StaticBranch& b : pass.staticBranches)
                if (b.name == name)
                    return perm && ((perm->flags >> b.bitOffset) & 1u) ? 1.0f : 0.0f;
            return 0.0f;
        };
        d.v[kVfxVectorRow + 1] = {bit("zSwitch Actor Noise Method"), bit("zSwitch Actor Distortion Method"), 0.0f,
                                  0.0f};
        needed.fill(true);
    } else if (family == D4Family::VfxParticle) {
        for (u32 i = 0; i < std::size(kParticleScalars); ++i)
            d.v[i / 4].data[i % 4] = value(kParticleScalars[i].name, kParticleScalars[i].fallback);
        d.v[kParticleVectorRow] = value.Vec("Color Global Tint", {1.0f, 1.0f, 1.0f, 1.0f});
        d.v[kParticleVectorRow + 1] = value.Vec("Particle Translucency Color", {0.0f, 0.0f, 0.0f, 1.0f});
        // The permutation's features, by its branches' bits: the noise method
        // is two (none, one noise, two).
        const auto field = [&](std::string_view name, u32 mask) {
            for (const d4::StaticBranch& b : pass.staticBranches)
                if (b.name == name)
                    return perm ? static_cast<f32>((perm->flags >> b.bitOffset) & mask) : 0.0f;
            return 0.0f;
        };
        // The lit program's vertex program lights the quad, reading the
        // lights' shadow maps; the unlit one binds nothing.
        const bool lit = perm && !perm->programs[0].slots.empty();
        const Vector4f bits{field("zSwitch Particle Distortion Method", 1u), field("zSwitch Particle Noise Method", 3u),
                            field("zSwitch Dissolve", 1u), lit ? 1.0f : 0.0f};
        d.v[kParticleVectorRow + 2] = bits;
        // kVfxSlots' maps: the gradient mask (93) and emission (86) are the actor program's.
        needed = {true, true, bits.y >= 1.0f, bits.y >= 2.0f, bits.z != 0.0f, bits.x != 0.0f, false, false, true};
    } else if (family == D4Family::VfxTrail) {
        for (u32 i = 0; i < std::size(kTrailScalars); ++i)
            d.v[i / 4].data[i % 4] = value(kTrailScalars[i].name, kTrailScalars[i].fallback);
        const auto bit = [&](std::string_view name) {
            for (const d4::StaticBranch& b : pass.staticBranches)
                if (b.name == name)
                    return perm && ((perm->flags >> b.bitOffset) & 1u) ? 1.0f : 0.0f;
            return 0.0f;
        };
        // The colour as a gradient, the distortion, and the second noise.
        const Vector4f bits{bit("zSwitch RopeOrTrail Color Method"), bit("zSwitch RopeOrTrail Distortion Method"),
                            bit("zSwitch RopeOrTrail Noise Method"), 0.0f};
        d.v[kTrailBitsRow] = bits;
        needed = {true, true, true, bits.z != 0.0f, true, bits.y != 0.0f, false, false, true};
    } else {
        // hero_opaque: each detail roughness map rides its normal map's UVs,
        // and slot 11's transform is applied again in the pixel program.
        for (u32 k = 0; k < 3; ++k) {
            d.uv[(kD4DetailRough1 + k) * 2] = d.uv[(kD4DetailNormal1 + k) * 2];
            d.uv[(kD4DetailRough1 + k) * 2 + 1] = d.uv[(kD4DetailNormal1 + k) * 2 + 1];
            out.uvSlots[kD4DetailRough1 + k] = out.uvSlots[kD4DetailNormal1 + k];
        }
        PutMatrix(d.emissiveUvPs, vsMatrix(11));
        out.uvSlots[kD4MapCount] = moves(11) ? 11 : -1;
        d.v[0] = {value("emissive multiplier", 0.0f), value("emissive color lerp", 0.0f),
                  value("Emissive Texture Multiplier", 1.0f), value("AO Multiplier", 1.0f)};
        d.v[1] = {value("Fresnel Power", 1.0f), value("Fresnel Slope", 1.0f), value("Fresnel Strength", 0.0f),
                  value("Character Fresnel Toggle", 0.0f)};
        d.v[2] = {value("Fresnel Power Emissive", 1.0f), value("Fresnel Slope Emissive", 1.0f),
                  value("Fresnel Inverse Emissive", 0.0f), value("Fresnel Double Sided", 0.0f)};
        d.v[3] = {value("Normal Intensity - Detail Map 1", 1.0f), value("Normal Intensity - Detail Map 2", 1.0f),
                  value("Normal Intensity - Detail Map 3", 1.0f), value("Wetness Bias", 0.0f)};
        d.v[4] = {value("Roughness Intensity - Detail Map 1", 0.0f),
                  value("Roughness Intensity - Detail Map 2", 0.0f),
                  value("Roughness Intensity - Detail Map 3", 0.0f), value("Emissive Color Source", 0.0f)};
        d.v[5] = {value("Dye Ramp Levels Min", 0.0f), value("Dye Ramp Levels Mid", 0.5f),
                  value("Dye Ramp Levels Max", 1.0f), value("Uses Dye Opacity Packed Texture", 0.0f)};
        d.v[6] = {value("zSwitch UVsets Emissive", 0.0f), value("Use Sharpen", 0.0f),
                  value("Emissive Sharpen Middle Value", 0.5f), value("Emissive Sharpen Width", 0.35f)};
        d.v[7] = {value("Emissive Color Texture UV", 0.0f), value("Bloodiness Bias", 0.0f), 0.0f, 0.0f};
        d.color = value.Vec("emissive color", {1.0f, 1.0f, 1.0f, 1.0f});
        d.blood = value.Vec("Blood Color", {0.0f, 0.0f, 0.0f, 0.0f});
        d.detail[0] = {static_cast<f32>(material.detailMaps[0]), static_cast<f32>(material.detailMaps[1]),
                       static_cast<f32>(material.detailMaps[2]), static_cast<f32>(material.detailMaps[3])};
        d.detail[1] = {static_cast<f32>(material.detailMaps[4]), static_cast<f32>(material.detailMaps[5]),
                       static_cast<f32>(material.detailMaps[6]), static_cast<f32>(material.detailMaps[7])};

        for (u32 map : {kD4Albedo, kD4Normal, kD4Roughness, kD4Ao, kD4FresnelMask, kD4DyeMask, kD4DyeRamp})
            needed[map] = true;
        needed[kD4Metal] = d.v[5].w <= 0.5f;
        needed[kD4EmissiveMask] = d.v[0].z * d.v[0].x != 0.0f || d.v[0].y != 0.0f;
        needed[kD4EmissiveColor] = d.v[4].w == 1.0f;
        for (u32 k = 0; k < 3; ++k) {
            const bool referenced =
                std::find(material.detailMaps.begin(), material.detailMaps.end(), static_cast<i32>(k + 1)) !=
                material.detailMaps.end();
            needed[kD4DetailNormal1 + k] = referenced;
            needed[kD4DetailRough1 + k] = referenced && d.v[4].data[k] != 0.0f;
        }
        needed[kD4CharFresnel] = d.v[1].w != 0.0f && d.v[1].z != 0.0f;
        needed[kD4Blood] = d.v[7].y != 0.0f && d.blood.w != 0.0f;
    }
    d.family = {static_cast<f32>(family), alphaRef, flip, 0.0f};

    // The texture each needed map reads, and how many distinct ones.
    std::array<i32, kD4MapCount> wants;
    std::vector<i32> distinct;
    for (u32 map = 0; map < kD4MapCount; ++map) {
        const i32 slot = D4MapSlot(family, map);
        SetMapEntry(d, map, -1, EngineDefault(slot));
        wants[map] = slot >= 0 && needed[map] && reads(slot) ? d4::textureFor(material, pass, slot) : -1;
        if (wants[map] >= 0 && std::find(distinct.begin(), distinct.end(), wants[map]) == distinct.end())
            distinct.push_back(wants[map]);
    }
    if (distinct.size() > kD4Bindings && solid)
        for (const i32 texture : distinct)
            if (const auto colour = solid(texture))
                for (u32 map = 0; map < kD4MapCount; ++map)
                    if (wants[map] == texture) {
                        SetMapEntry(d, map, -1, *colour);
                        wants[map] = -1;
                    }

    // Bindings, in map order: a needed map takes its texture's binding, shared
    // with an earlier map of the same texture. A map with no texture reads the
    // engine's default as a constant; one past the bindings reads the same.
    u32 used = 0;
    for (u32 map = 0; map < kD4MapCount; ++map) {
        const i32 texture = wants[map];
        if (texture < 0)
            continue;
        const Vector4f absent = d.absent[map];
        i32 binding = -1;
        for (u32 b = 0; b < used; ++b)
            if (out.textures[b] == texture)
                binding = static_cast<i32>(b);
        if (binding < 0) {
            if (used == kD4Bindings) {
                ++out.dropped;
                continue;
            }
            binding = static_cast<i32>(used++);
            out.textures[static_cast<u32>(binding)] = texture;
        }
        SetMapEntry(d, map, binding, absent);
    }
    return out;
}

} // namespace whiteout::flakes::renderer::profiles::diablo4

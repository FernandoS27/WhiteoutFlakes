// ============================================================================
// WhiteoutFlakes Renderer — an Overwatch surface lit or stored, whatever its material is.
//
// The entries are in ow_standard.slang and ow_gbuffer.slang, for the families, and in
// ow_graphs/ow_graph.slang for a graph.
// ============================================================================

import debug_view;
import ow_inputs;
import ow_light;
import ow_nodes;
import ow_own_light;
import ow_point;

// The debug entry only (DEBUG_VIEW_DESIGN.md).
[[vk::binding(3, 0)]] ConstantBuffer<DebugViewData> debugView : register(b3);

// What the surface reflects head on: its maps say, or a constant of the material's.
OwReflectance OwReflectanceHere<M : IOwMaterial>(OwPoint p)
{
    let kind = M::Kind();
    if (kind == kKindGlass)
        return OwReflectanceOf(material.values[0].rgb);
    if (kind == kKindShell)
        return OwReflectanceOf(material.options.yyy);
    if (p.headOn > 0.0)
        return OwReflectanceOf(float3(p.headOn, p.headOn, p.headOn));
    return OwReflectanceOf(p.surface);
}

OwLit OwLightPoint<M : IOwMaterial>(OwPoint p, float3 worldPos, OwReflectance r)
{
    let kind = M::Kind();
    if (kind == kKindUnlit)
        return OwUnlit();
    let s = p.surface;
    let v = OwToEye(worldPos);
    let l = pass.keyDir.xyz;
    let shadow = min(p.shine.shade, OwKeyShadow(worldPos, p.vertexNormal));
    OwLit o = OwUnlit();
    if (kind == kKindHair)
    {
        if (p.furGloss >= 0.0)
        {
            OwLightFur(s, r, p.fur, l, v, pass.keyColor.rgb * shadow, o);
            OwLightFurAround(s, r, p.fur, p.furGloss, v, o);
            return o;
        }
        OwLightHair(s, p.strands, l, v, pass.keyColor.rgb * shadow, o);
        OwLightHairAround(s, p.strands, v, o);
        return o;
    }
    if (kind == kKindEye)
        OwLightEye(s, r, p.eye, l, v, pass.keyColor.rgb * shadow, o);
    else if (s.model == kOwLightSkin && kind == kKindSkin) // A graph has another map there.
        OwLightSkin(s, r, texExtra2, l, v, pass.keyColor.rgb, shadow, o);
    else
        OwLightPlain(s, r, l, v, pass.keyColor.rgb, shadow, o);
    o.specular *= p.mirrors.x;
    if (p.wholeSun)
        o.diffuse = s.base * pass.keyColor.rgb * (shadow * saturate(dot(s.normal, l)) * s.occlusion);
    var around = OwUnlit();
    if (M::OwnLight() == kOwnBackdrop)
        OwLightBackdropAround(s, r, v, around);
    else
        OwLightAround(s, r, v, s.occlusion, around);
    o.diffuse += around.diffuse;
    o.specular += around.specular * p.mirrors.y;
    return o;
}

struct OwShaded
{
    float4 color;
    float3 normal;
}

// What the draw's blend state expects: every way over what is behind but the
// tint's is `color.rgb + behind * (1 - color.a)`, the tint's first draw
// `behind * color.rgb`.
OwShaded OwShade<M : IOwMaterial>(PSInput input)
{
    let kind = M::Kind();
    let p = M::Read(input);
    OwCut(p.opacity);
    let lit = OwLightPoint<M>(p, input.worldPos, OwReflectanceHere<M>(p));
    let light = lit.diffuse + lit.specular + p.surface.emission;

    OwShaded o;
    o.normal = p.surface.normal;
    let blend = int(draw.how.z);
    let fade = draw.how.y;
    let a = p.opacity * fade;
    if (blend == kBlendTintLight && M::OwnLight() == kOwnGlints)
    {
        // The light pass has done the rest.
        o.color = float4(OwGlintsMirrored(p.surface, OwReflectanceOf(p.surface), p.shine.mirrors,
                                          OwToEye(input.worldPos)), 0.0);
    }
    else if (blend == kBlendSolid)
    {
        o.color = float4(light, 1.0);
    }
    else if (kind == kKindShell)
    {
        o.color = float4(lit.specular * a, 0.0);
    }
    else if (kind == kKindGlass || ((kind == kKindDecal || M::Through()) && blend == kBlendTint) ||
             (M::Through() && blend == kBlendTintLight))
    {
        o.color = blend == kBlendTint ? float4(lerp(float3(1.0, 1.0, 1.0), p.through, fade), 1.0)
                                      : float4(light * fade, 0.0);
    }
    else
    {
        switch (blend)
        {
        case kBlendAdd:
            o.color = float4(light * a, 0.0);
            break;
        case kBlendPremultiplied:
            o.color = float4(light * fade, a);
            break;
        case kBlendTint:
            o.color = float4(lerp(float3(1.0, 1.0, 1.0), p.surface.base, a), 1.0);
            break;
        case kBlendTintLight:
            o.color = float4((lit.specular + p.surface.emission) * fade, 0.0);
            break;
        default:
            o.color = float4(light * a, a);
            break;
        }
    }
    return o;
}

struct MrtOut
{
    float4 color       : SV_Target0;
    float  linearDepth : SV_Target1; // view-space Z, scene units
    float4 normal      : SV_Target2; // OwSidecarNormal
}

MrtOut OwShadeMrt<M : IOwMaterial>(PSInput input)
{
    let s = OwShade<M>(input);
    MrtOut o;
    o.color = s.color;
    // Of a sky what the pass clears it to, or the air in its dome would be a corner to
    // the ambient occlusion.
    let unlit = M::Kind() == kKindUnlit;
    let sky = unlit && (int(material.options.z) & kSkyFarthest) != 0;
    o.linearDepth = sky ? 1.0e5 : OwLinearDepth(input.worldPos);
    // Nor is a flat sign one to itself, whatever its vertices' normals are.
    o.normal = unlit ? float4(0.5, 0.5, 0.0, 0.0) : OwSidecarNormal(s.normal);
    return o;
}

float4 OwShadeDebug<M : IOwMaterial>(PSInput input)
{
    let d = debugView;
    DebugSurface s = DebugSurfaceInit();
    uint w, h;
    texBase.GetDimensions(w, h);
    s.mipLevel = DebugMipLevel(M::Uv(input), float2(w, h));
    var p = M::Read(input);
    OwCut(p.opacity);
    s.present = kDbgHasMip | kDbgHasAlbedo | kDbgHasNormal | kDbgHasVertexNormal | kDbgHasRoughness |
                kDbgHasMetalness | kDbgHasMaterialAo | kDbgHasEmissive | kDbgHasLit | kDbgHasUv;
    s.albedo = M::Kind() == kKindGlass ? p.through : p.surface.base;
    s.normalWS = p.surface.normal;
    s.vertexNormalWS = p.vertexNormal;
    s.roughness = p.surface.roughness;
    OwReflectance reflectance = OwReflectanceHere<M>(p);
    s.metalness = reflectance.metal;
    s.materialAo = p.surface.occlusion;
    s.emissive = p.surface.emission;
    s.opacity = draw.how.z != 0.0 ? p.opacity : 1.0;
    s.uv = M::Uv(input);
    switch (DebugLightingOverride(d))
    {
    case 1:
    case 2:
        p.surface.base = DebugOverrideAlbedo(d, p.surface.base);
        reflectance = OwReflectanceOf(float3(0.04, 0.04, 0.04));
        break;
    case 4:
        p.surface.roughness = OwRoughness(0.5);
        p.surface.occlusion = 1.0;
        reflectance = OwReflectanceOf(float3(0.04, 0.04, 0.04));
        break;
    default:
        break;
    }
    let lit = OwLightPoint<M>(p, input.worldPos, reflectance);
    s.lit = DebugLightingOverride(d) == 3u ? lit.specular : lit.diffuse + lit.specular;
    return DebugPbr(s, d, input.position.xy);
}

// ---- Into the G-buffer (ow_gbuffer.slang) ------------------------------------------

struct OwTargets
{
    float4 color    : SV_Target0;
    float4 surface  : SV_Target1;
    float4 normal   : SV_Target2;
    float4 lighting : SV_Target3;
}

OwTargets OwFillGBuffer<M : IOwMaterial>(PSInput input)
{
    let p = M::Read(input);
    OwCut(p.opacity);
    let s = p.surface;
    OwTargets o;
    o.color = float4(s.base, 0.0);
    var more = float3(s.bend, 0.0, 0.0);
    if (s.model == kOwLightCloth || s.model == kOwLightLeaves)
        more = s.sheen;
    else if (s.model == kOwLightCoat)
        more = float3(s.coat, OwPackNormal(OwViewNormal(s.coatNormal)));
    else if (s.model == kOwLightGlint)
        more = float3(s.glint, 0.0);
    o.surface = float4(s.reflectance, p.glow, s.roughness, more.x);
    o.normal = float4(OwPackNormal(OwViewNormal(s.normal)), more.yz);
    o.lighting = float4(s.occlusion, OwPackLightModel(s.model), s.held, 0.0);
    return o;
}

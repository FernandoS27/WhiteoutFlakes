// The particle and trail pixel programs of d4_vfx_particle.slang behind the
// game's interpolants, for d4_retail_shaders_test.cpp's [.d4-vfx] check: each
// entry reads the game program's inputs and hands them to ours as the vertex
// program would, by the permutation's layout (below). The test renumbers this
// program's registers past the game's: b+6, s+8.
//
//   slangc d4_vfx_measure.slang -matrix-layout-column-major -I <src/renderer/shaders>
//          -target hlsl -entry psMeasureParticle -stage fragment -o particle.hlsl
//   (and psMeasureTrail -> trail.hlsl), into WDX_D4_VFX_DIR.

import d4_standard;
import d4_vfx;
import d4_vfx_particle;

// Where the game's program holds each value: a half h is TEXCOORD(7 + h / 2),
// its xy when h is even, else its zw; -1 for none.
cbuffer MeasureLayout : register(b4)
{
    // Particle: our uv01, uv23 and uv45 halves. Trail: each map's plain and
    // per-metre halves, distortion, noise 1, noise 2, colour, shape, dissolve.
    int4 halves[4];
    // .x the extra's register, .y the fresnel's (TEXCOORDn); .z the lit
    // program reads its back light from TEXCOORD6.
    int4 regs;
}

struct MeasureIn
{
    float4 position : SV_Position;
    float4 t0 : TEXCOORD0;
    float4 t1 : TEXCOORD1;
    float4 t2 : TEXCOORD2;
    float4 t3 : TEXCOORD3;
    float4 t4 : TEXCOORD4;
    float4 t6 : TEXCOORD6;
    float4 color : COLOR0;
    float4 t7 : TEXCOORD7;
    float4 t8 : TEXCOORD8;
    float4 t9 : TEXCOORD9;
    float4 t10 : TEXCOORD10;
    float4 t11 : TEXCOORD11;
    float4 t12 : TEXCOORD12;
    float4 t13 : TEXCOORD13;
    float4 t14 : TEXCOORD14; // a trail of seven maps
}

float4 Reg(MeasureIn i, int n)
{
    float4 r[8] = { i.t7, i.t8, i.t9, i.t10, i.t11, i.t12, i.t13, i.t14 };
    return n >= 7 && n <= 14 ? r[n - 7] : float4(0.0, 0.0, 0.0, 0.0);
}

float2 Half(MeasureIn i, int h)
{
    let r = Reg(i, 7 + (h >> 1));
    return h < 0 ? float2(0.0, 0.0) : ((h & 1) != 0 ? r.zw : r.xy);
}

int HalfAt(int k)
{
    return halves[k >> 2][k & 3];
}

[shader("fragment")]
float4 psMeasureParticle(MeasureIn i) : SV_Target0
{
    ParticlePSInput p;
    p.position = i.position;
    p.worldPos = i.t0.xyz;
    p.color = i.color;
    p.uv01 = float4(Half(i, HalfAt(0)), Half(i, HalfAt(1)));
    p.uv23 = float4(Half(i, HalfAt(2)), Half(i, HalfAt(3)));
    p.uv45 = float4(Half(i, HalfAt(4)), Half(i, HalfAt(5)));
    p.extra = Reg(i, regs.x);
    p.facing = float2(Reg(i, regs.y).x, i.t2.w);
    p.front = i.t4.xyz;
    p.back = regs.z != 0 ? i.t6.xyz : float3(0.0, 0.0, 0.0);
    return ParticleColor(p);
}

// Map k's UV: the game program's pick by its "Per Meter UV" switch.
float2 TrailPick(MeasureIn i, int k, float perMeter)
{
    return perMeter > 0.5 ? Half(i, HalfAt(6 + k)) : Half(i, HalfAt(k));
}

[shader("fragment")]
float4 psMeasureTrail(MeasureIn i) : SV_Target0
{
    TrailPSInput p;
    p.position = i.position;
    p.worldPos = i.t0.xyz;
    p.normal = i.t1.xyz;
    p.color = i.color;
    p.uvDistortNoise1 = float4(TrailPick(i, 0, T1(14).w), TrailPick(i, 1, T1(15).x));
    p.uvNoise2Color = float4(TrailPick(i, 2, T1(15).z), TrailPick(i, 3, T1(14).y));
    p.uvShapeDissolve = float4(TrailPick(i, 4, T1(15).w), TrailPick(i, 5, T1(14).z));
    p.extra = i.t7;
    p.dissolve = i.t3.x;
    return TrailColor(p);
}

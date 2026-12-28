// ============================================================================
// WhiteoutFlakes Renderer — StarCraft II's soft-shadow kernel (psshadow.fx
// ShadowIntensity), shared by the screen mask, the M3 material and the local
// lights: twelve fixed taps (0x103C2C1E8), turned by a random angle a pixel.
//
// The turn is the game's rotation texture, 32 texels of noise tiled over the
// screen, or over the map for a spot light. No blur follows it.
// ============================================================================

public static const int kSc2ShadowTapCount = 12;

public static const float2 kSc2ShadowTaps[12] = {
    float2(-0.3262, -0.4058), float2(-0.8401, -0.0736), float2(0.9623, -0.1950),  float2(0.4734, -0.4800),
    float2(-0.6959, 0.4571),  float2(-0.2033, 0.6207),  float2(0.5195, 0.7670),   float2(0.1855, -0.8931),
    float2(0.5074, 0.0644),   float2(0.8964, 0.4125),   float2(-0.3219, -0.9326), float2(-0.7916, -0.5977),
};

// The turn's cosine and sine at a texel of the tile.
public float2 Sc2ShadowTurn(float2 texel)
{
    let p = uint2(int2(floor(texel)) & 31);
    uint h = p.x * 374761393u + p.y * 668265263u + 362437u;
    h = (h ^ (h >> 13)) * 1274126177u;
    h = h ^ (h >> 16);
    let angle = float(h & 0xffffu) * (6.2831853 / 65536.0);
    return float2(cos(angle), sin(angle));
}

public float2 Sc2ShadowTap(int i, float2 turn)
{
    let k = kSc2ShadowTaps[i];
    return float2(k.x * turn.x - k.y * turn.y, k.x * turn.y + k.y * turn.x);
}

// b_iBiasAdjustment: the depth's slope across the receiver's plane in map UV,
// from the derivatives of (uv, depth), so a tap compares against the plane at
// its own offset. Held to a sane range where neighbours are different surfaces.
public float2 Sc2ShadowSlope(float3 dx, float3 dy)
{
    let det = dx.x * dy.y - dx.y * dy.x;
    if (abs(det) <= 1e-12)
        return float2(0.0, 0.0);
    return clamp(float2(dy.y * dx.z - dx.y * dy.z, dx.x * dy.z - dy.x * dx.z) / det, -4.0, 4.0);
}

// ============================================================================
// WhiteoutFlakes Renderer — Overwatch: suits and machines of heroes that glitter, stream,
// haunt or vanish.
// ============================================================================

import ow_graphs.gear_worn;
import ow_graphs.mixed_gear;
import ow_graphs.ow_graph;
import ow_inputs;

// ---- Tinted, and little else ---------------------------------------------------------------------

// @program 0610c2fdc2542a62
struct OwEchoVoidwalker : IOwGraph
{
    static const bool kLit = true;
    static const bool kDepth = false;
    static void Read(OwAt at, inout OwDrawn o)
    {
        var g = GearMaps<2, 3>(at, 0);
        g.Tint(M<4>(at.uv0).x, 1, 2, 3);
        g.Draw(o);
    }
}

// Genji's lamps, in one of two colours by how strongly they glow.
// @program 0610c7ae71d0ff60
struct OwGenjiRoyalGuard : IOwGraph
{
    static const bool kLit = true;
    static const bool kDepth = false;
    static void Read(OwAt at, inout OwDrawn o)
    {
        static const float3 kDice = float3(0.28569, 0.11201, 0.19938);
        var g = GearMaps<2, 3>(at, 0);
        GearPatterns<6>(at, K(1), 2, 1.0, g);
        g.Tints(M<4>(at.uv0).xy, 26);
        let one = Curve<5>(g.glow, 0.83333).xyz;
        let other = Curve<5>(g.glow, 0.16667).xyz + Curve<5>(g.glow, 0.5).xyz * kDice;
        g.color = lerp(g.color, lerp(one, other, Live(0)), g.lamp);
        g.Draw(o);
    }
}

// ---- D.Va ------------------------------------------------------------------------------------------

// Map 5 has the second coat over it.
// @program 0610dc8a75facfe5
struct OwDvaDazzling : IOwGraph
{
    static const bool kLit = true;
    static const bool kDepth = false;
    static void Read(OwAt at, inout OwDrawn o)
    {
        var g = GearMaps<2, 3>(at, 2);
        GearAddGlitter<6>(at, 5, g);
        g.coat = M<5>(at.uv0).x;
        g.glow = g.lamp * lerp(K(0).x, K(1).x, saturate(Live(0)));
        g.Draw(o);
    }
}

// @program 0610d266aa92ef30
struct OwDvaAntifragile : IOwGraph
{
    static const bool kLit = true;
    static const bool kDepth = false;
    static void Read(OwAt at, inout OwDrawn o)
    {
        var g = GearMaps<2, 3>(at, 0);
        GearPatterns<5>(at, K(1), 2, 1.0, g);
        g.Tints(M<4>(at.uv0).xy, 26);
        GearAddGlitter<6>(at, 32, g);
        g.Draw(o);
    }
}

// Her machine as it dances: colours run through its lamps.
// @program 0610d35aa6a82e27
struct OwDvaDancing : IOwGraph
{
    static const bool kLit = true;
    static const bool kDepth = false;
    static void Read(OwAt at, inout OwDrawn o)
    {
        if (M<6>(K(3).xy * at.uv0).x - Live(0) < 0.001)
            discard;
        var g = GearMaps<2, 3>(at, 6);
        GearPatterns<5>(at, K(7), 8, 1.0, g);
        g.color += Curve<4>(GearRunningAlong(at), 0.5).xyz * M<7>(GearRunningUv(at)).x * g.glow * K(4).xyz;
        g.Draw(o);
    }
}

// She and her machine as ghosts of light: their own colours are as bright as the game says, and in
// the shade they are drawn in light instead, which a noise stirs.
float DvaGhostLight(OwAt at, float3 normal, float noise, int rest)
{
    return noise + K(rest).x - GearFacing(at, normal, rest + 1);
}

// Its lamps, with the row of how they fade in the shade and that in the sun.
float DvaGhostGlow(OwAt at, float3 normal, float noise, float lamps, float ghost, int shade, int sun)
{
    return lerp(lamps * DvaGhostLight(at, normal, noise, shade) + ghost,
                lamps * DvaGhostLight(at, normal, noise, sun), HeroSunlit(at));
}

// Map 5 has the second coat over it.
// @program 0610f5628429b76a
struct OwDvaGhostMachine : IOwGraph
{
    static const bool kLit = true;
    static const bool kDepth = false;
    static void Read(OwAt at, inout OwDrawn o)
    {
        static const float3 kDice = float3(0.79663, 0.009302, 0.25819);
        if (M<9>(K(4).xy * at.uv0).x - Live(1) < 0.001)
            discard;
        var g = GearMaps<2, 3>(at, 13);
        g.coat = M<5>(at.uv0).x;
        let mask = M<7>(at.uv0).x;
        let noise = M<8>(K(0).xy * at.uv0 + at.time * K(1).xy).x;
        let along = mask * DvaGhostLight(at, g.normal, noise, 2);
        let light = Curve<6>(along, 0.25).xyz + Curve<6>(along, 0.75).xyz * kDice;
        let ghost = mask * DvaGhostLight(at, g.normal, noise, 7) * K(9).x;
        g.color = lerp(g.color * Live(0), light, mask * (1.0 - HeroSunlit(at)));
        g.glow = DvaGhostGlow(at, g.normal, noise, g.lamp * g.glow, ghost, 5, 10);
        g.Draw(o);
    }
}

// @program 0610da276fe3d5cd
struct OwDvaGhostPilot : IOwGraph
{
    static const bool kLit = true;
    static const bool kDepth = false;
    static void Read(OwAt at, inout OwDrawn o)
    {
        if (M<2>(GearUv(at, K(14).w)).x < 0.5 || M<8>(K(5).xy * at.uv0).x - Live(1) < 0.001)
            discard;
        var g = GearMaps<3, 4>(at, 14);
        g.Tints(M<5>(at.uv0).xy, 16);
        let mask = M<6>(at.uv0).x;
        let noise = M<7>(K(0).xy * at.uv0 + at.time * K(1).xy).x;
        let light = (saturate(mask * DvaGhostLight(at, g.normal, noise, 2)) - K(1).x) * K(4).xyz + K(3).xyz;
        let ghost = mask * DvaGhostLight(at, g.normal, noise, 8) * K(10).x;
        g.color = lerp(g.color * Live(0), light, mask * (1.0 - HeroSunlit(at)));
        g.glow = DvaGhostGlow(at, g.normal, noise, g.lamp * g.glow, ghost, 6, 11);
        g.Draw(o);
    }
}

// ---- What the game shows in some of its states alone -------------------------------------------------

// Lamps through which two noises run, over a rim of light. No model shows them at rest.
void DrawStateLamps(OwAt at, inout OwDrawn o)
{
    // The rim takes one bump map, the light another.
    let bent = at.Bend(Bump(M<2>(at.uv0)));
    let lamps = M<6>(at.uv0).x;
    let noise = M<7>(at.time * K(3).xy + K(2).xy * at.uv0).x * M<7>(K(0).xy * at.uv0 + at.time * K(1).xy).x;
    o.normal = at.Bend(Bump(M<5>(at.uv0)));
    o.color = M<4>(at.uv0).xyz;
    o.reflectance = K(4).w;
    o.gloss = K(4).w;
    o.occlusion = K(4).w;
    o.glow = Power(K(8).x - dot(K(9).xyz + at.v, bent), K(10).x) * K(11).x +
             lamps * (1.0 + noise * K(6).x * K(7).x);
}

// @program 0610b156608ffece
struct OwStateLampsLast : IOwGraph
{
    static const bool kLit = true;
    static const bool kDepth = false;
    static void Read(OwAt at, inout OwDrawn o)
    {
        let state = Live(0);
        let early = Same(state, K(4).z) + Same(state, K(0).x) + Same(state, K(4).y) != 0.0;
        if ((early ? K(5).x : Same(state, K(4).x) * K(0).x) < 0.001)
            discard;
        DrawStateLamps(at, o);
    }
}

// @program 06108361646a9adb
struct OwStateLampsLastTwo : IOwGraph
{
    static const bool kLit = true;
    static const bool kDepth = false;
    static void Read(OwAt at, inout OwDrawn o)
    {
        let state = Live(0);
        let early = Same(state, K(4).z) + Same(state, K(0).x) != 0.0;
        let late = Same(state, K(4).x) + Same(state, K(4).y) != 0.0;
        if ((early ? K(5).x : late ? K(0).x : 0.0) < 0.001)
            discard;
        DrawStateLamps(at, o);
    }
}

// ---- Streams ------------------------------------------------------------------------------------------

// Echo's circuits on a suit: @p paint says where they are and @p mask how strong. Veins and a noise
// glow in them, and a pulse that runs along, the brighter the brighter it is around her.
void EchoCircuits<let kLevel : int>(OwAt at, float veins, float noise, float mask, float paint, inout GearLook g)
{
    // One texel for all of it: only things of another kind have this map laid over them.
    let level = Curve<4>(M<kLevel>(K(4).xy).x, 0.5).x;
    let pulse = level * Curve<4>(frac(at.time * K(1).x + K(2).x * at.uv0.x), 0.16667).z;
    let around = at.Around().x;
    let along = (veins * K(12).x + noise * K(13).x + lerp(K(14).x, K(15).x, around) * pulse +
                 Power(mask, K(10).x) * K(11).x) * Power(mask, K(9).x);
    let masked = (veins * K(19).x + noise * K(20).x + lerp(K(21).x, K(22).x, around) * pulse +
                  Power(mask, K(17).x) * K(18).x) * Power(mask, K(16).x);
    let free = veins * K(23).x + noise * K(24).x + lerp(K(25).x, K(26).x, around) * pulse;
    g.color = lerp(g.color, Curve<4>(along, 0.83333).xyz, paint);
    g.reflectance = lerp(g.reflectance, level, paint);
    g.gloss = lerp(g.gloss, level, paint);
    g.glow = lerp(g.glow, masked + free, paint);
}

// @program 0610b3f02c79b4d7
struct OwEchoMothCircuits : IOwGraph
{
    static const bool kLit = true;
    static const bool kDepth = false;
    static void Read(OwAt at, inout OwDrawn o)
    {
        var g = GearMaps<2, 3>(at, 30);
        GearPlate<6, 7>(at, 31, g);
        let noise = M<9>(at.Moved(at.uv0, 7, 8) + K(6).xy).x;
        EchoCircuits<10>(at, M<8>(at.uv0).x, noise, M<12>(at.uv0).x, M<11>(at.uv0).x, g);
        g.Draw(o);
    }
}

// The same of Echo as herself and as a doll, with the maps in other places.
// @program 06108be3442e1616
struct OwEchoCircuits : IOwGraph
{
    static const bool kLit = true;
    static const bool kDepth = false;
    static void Read(OwAt at, inout OwDrawn o)
    {
        var g = GearMaps<2, 3>(at, 30);
        GearPatterns<6>(at, K(31), 32, 1.0 - GearPlated<7>(at, 56), g);
        GearPlate<7, 8>(at, 56, g);
        let noise = M<10>(at.Moved(at.uv0, 7, 8) + K(6).xy).x;
        EchoCircuits<11>(at, M<9>(at.uv0).x, noise, M<5>(at.uv0).x, M<12>(at.uv0).x, g);
        g.Draw(o);
    }
}

// Freja's bolt: a band of light, which breaks up in two noises when the game has it so.
// @program 061093406b05d5c9
struct OwFrejaArchangelBolt : IOwGraph
{
    static const bool kLit = true;
    static const bool kDepth = false;
    static void Read(OwAt at, inout OwDrawn o)
    {
        // How the game's dice fell, of where the noises may be.
        static const float2 kDiceOne = float2(0.902812, 0.211237);
        static const float2 kDiceTwo = float2(0.300886, 0.629064);
        let placeOne = Curve<4>(0.0, 0.75);
        let placeTwo = Curve<4>(0.0, 0.25);
        let band = MClamp<7>(at.uv0 * K(6).xy + K(4).xy).x;
        let noise = M<5>(at.uv0 * K(3).xy + placeOne.xy + kDiceOne * placeOne.zw).x *
                    M<6>(at.uv0 * K(1).xy + placeTwo.xy + kDiceTwo * placeTwo.zw).x;
        var g = GearMaps<2, 3>(at, 13);
        g.color = g.color * K(8).xyz + K(7).xyz;
        g.glow = (g.glow + band * lerp(K(9).x, noise * K(10).x, Live(1))) * Live(0);
        g.Draw(o);
    }
}

// ---- Emre haunted --------------------------------------------------------------------------------------

// A wave over and over, soft at both ends, of which only what is above row 4 counts.
float HauntedWave(float x, float width, float high)
{
    let at = frac(x);
    return smoothstep(0.0, 1.0, (at * (width - at) * high - K(4).x) / (K(2).x - K(4).x));
}

// A picture along one axis alone: nothing beside it.
float HauntedStrip<let n : int>(float2 uv)
{
    return MClamp<n>(uv).x * (uv.x >= 0.0 && uv.x <= 1.0 ? 1.0 : 0.0);
}

// Waves of light run up his body, through its lamps and circuits; the game has a ghost's colours
// for him, and burns him away along a strip.
// @program 0610c08ea703f706
struct OwEmreHaunted : IOwGraph
{
    static const bool kLit = true;
    static const bool kDepth = false;
    static void Read(OwAt at, inout OwDrawn o)
    {
        if (HauntedStrip<5>(Curve<4>(Live(1), 0.91667).xy + at.uv1) < 0.001)
            discard;
        var g = GearMaps<2, 3>(at, 40);
        let wave = HauntedWave(K(14).x * at.uv1.x + at.time * K(15).x, K(16).x, K(17).x);
        let lamps = g.lamp * M<7>(K(10).xy * at.uv1 + at.time * K(11).xy).x;

        let rim = Curve<4>(Power(K(18).x - GearFacing(at, g.normal, 19), K(20).x), 0.58333).xyz;
        let light = rim + Curve<4>(lamps + wave * K(12).x * K(13).x, 0.41667).xyz;
        let alive = lerp(K(21).xyz, K(22).xyz, wave * K(23).xyz) * g.color + light;
        let ghost = Curve<4>(alive.x, 0.75).xyz *
                    (lerp(K(35).xyz, K(36).xyz, wave * K(37).xyz) * g.color + light);

        let burning = HauntedStrip<6>(at.time * K(8).xy + K(7).xy * at.uv1 + Curve<4>(Live(1), 0.083333).yz);
        let embers = Curve<4>(Power(burning, K(9).x), 0.25).xyz;

        let running = HauntedWave(K(0).x * at.uv2.x + at.time * K(1).x, K(2).x, K(3).x);
        let steps = frac(M<9>(K(5).xy * at.uv2 + at.time * K(6).xy).x -
                         Curve<4>(fmod(at.time * K(4).x, K(2).x), 0.083333).x);
        let circuits = saturate(steps * wave * running * M<8>(at.uv0).x * K(25).x * K(26).x);

        g.color = lerp(lerp(alive, ghost, Live(0)), embers, saturate(Power(burning, K(38).xyz)));
        g.glow = (lamps * K(31).x + wave * K(28).x * K(29).x + K(30).x + circuits * K(24).x * K(27).x) *
                 g.occlusion * K(32).x * lerp(K(33).x, K(34).x, at.Around().x);
        g.Draw(o);
    }
}

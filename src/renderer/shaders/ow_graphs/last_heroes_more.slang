// ============================================================================
// WhiteoutFlakes Renderer — Overwatch: heroes that turn into something else, burn, fall apart
// into code or wear a team's colours.
// ============================================================================

import ow_graphs.gear_worn;
import ow_graphs.heroes_d_g;
import ow_graphs.last_props_more;
import ow_graphs.lit_heroes_k_r;
import ow_graphs.mixed_gear;
import ow_graphs.ow_graph;
import ow_graphs.plain_by_state;
import ow_inputs;
import ow_light;

// ---- Fire ----------------------------------------------------------------------------------------

// Moira's arms, burnt off from the hands by a noise that another shoves, twice over, and lit
// where the sun reaches.
// @program 0610861fb6c87918
struct OwMoiraBurningArms : IOwGraph
{
    static const bool kLit = true;
    static const bool kDepth = false;

    // The UV of a noise that leans, before it moves.
    static float2 Slanted(OwAt at, int row)
    {
        return float2((at.uv0.x + at.uv0.y * K(row + 2).x) * K(row + 3).x, at.uv0.y * K(row + 1).x);
    }

    static float Burnt(float edge, float noise, float up, int row)
    {
        return saturate(edge * K(row).x - noise - lerp(K(row + 1).x, K(row + 2).x, Power(up, K(row + 3).x)));
    }

    static void Read(OwAt at, inout OwDrawn o)
    {
        let shove = M<7>(Slanted(at, 1) + float2(K(5).x, K(1).x) * at.time).x;
        let noise = M<9>(Slanted(at, 6) + float2(K(10).x, K(6).x) * at.time + shove * K(11).xy).x;
        let up = smoothstep(K(0).y, K(0).x, at.uv0.y);
        let edge = Curve<5>(at.Facing(K(12).xyz), 0.25).w;
        let level = Burnt(edge, noise, up, 15) * Burnt(edge, noise, up, 19);
        if (level < 0.001)
            discard;
        o.normal = at.Bend(Bump(M<3>(PlainUv(at, 24))));
        o.color = lerp(Curve<5>(level, 0.75).xyz, Curve<5>(level, 0.25).xyz, M<8>(at.uv0).x);
        o.reflectance = K(5).x;
        o.gloss = K(0).z;
        o.occlusion = M<0>(PlainStill(at, 24)).x;
        o.glow = lerp(K(13).x, K(14).x, HeroSunlit(at));
    }
}

// A tail of flame along V, which two noises that whip from side to side make and a third,
// shoved by two more, eats at; the vertices say where in it each strand begins. Returns how
// hot it is, by the curves in row @p curve of the map, and @p along how the shoves go; @p dice
// is how much another number of the curve across counts.
float FlameTail(OwAt at, float curve, float along, float dice)
{
    let y = at.uv0.y;
    let strand = at.color.x;
    let ran = at.time * Live(1);
    let from = float2(at.uv0.x, Power(y, K(22).x) + strand);

    let whip = sin(K(12).x * at.time + (Power(y, K(9).x) + strand) * K(10).x * K(11).x) * K(13).x *
               (K(14).x - Power(y, K(15).x)) * (K(16).x - Power(y, K(17).x)) *
               (K(18).x - Power(y, K(19).x)) * (K(20).x - Power(y, K(21).x));
    let sway = sin(K(4).x * at.time + (Power(y, K(2).x) + strand) * K(3).x) * K(5).x;
    let first = M<9>((K(23).xy * ran + from) * K(24).xy + K(25).xy + float2(whip, 0.0)).x;
    let second = M<10>((K(6).xy * ran + from) * K(7).xy + float2(sway, K(1).x + K(8).y)).x * K(38).x;

    let strands = at.uv0 + float2(0.0, strand);
    let shove = M<7>((K(31).xy * ran + strands) * K(32).xy + K(33).xy).x +
                M<8>((K(28).xy * ran + strands) * K(29).xy + K(30).xy).x - K(34).x;
    let eaten = M<11>((K(35).xy * ran + at.uv0) * K(36).xy + K(37).xy +
                      float2(shove * Curve<5>(y, along).w, 0.0)).x * y;

    let tip = smoothstep(K(27).x, K(27).y, y);
    if (saturate(eaten - tip * K(41).x) < 0.001)
        discard;
    let across = Curve<5>(K(26).x + at.uv0.x, curve);
    let life = Curve<5>(K(0).x - tip, curve).xy;
    let flames = max(lerp(max(first, second), eaten, K(39).x), eaten);
    return (across.z + across.w * dice) * lerp(life.y * flames, K(40).x - tip, life.x);
}

void DrawFlameTail(OwAt at, float heat, float3 color, inout OwDrawn o)
{
    o.normal = at.Bend(Bump(M<3>(PlainUv(at, 43))));
    o.color = color * Live(0);
    o.reflectance = K(8).x;
    o.gloss = K(0).x;
    o.occlusion = heat;
    o.glow = heat;
}

// @program 0610e93f14fca3ac
struct OwFlameTail : IOwGraph
{
    static const bool kLit = true;
    static const bool kDepth = false;
    static void Read(OwAt at, inout OwDrawn o)
    {
        let heat = FlameTail(at, 0.25, 0.25, 0.0);
        DrawFlameTail(at, heat, Curve<5>(heat, 0.75).xyz, o);
    }
}

// @program 0610f02abbac79f5
struct OwFlameTailDiced : IOwGraph
{
    static const bool kLit = true;
    static const bool kDepth = false;
    static void Read(OwAt at, inout OwDrawn o)
    {
        static const float3 kDice = float3(0.61733, 0.30871, 0.48491);
        let heat = FlameTail(at, 1.0 / 6.0, 0.5, 0.34235);
        DrawFlameTail(at, heat, Curve<5>(heat, 0.5).xyz + Curve<5>(heat, 5.0 / 6.0).xyz * kDice, o);
    }
}

// ---- Pictures that jump and break ------------------------------------------------------------------

// A picture that shakes apart now and then, cut out by another. The game turns over the
// pictures of maps 7 and 10 as it plays; a graph has the first of each.
// @program 0610f993c01189f8
struct OwShakenPicture : IOwGraph
{
    static const bool kLit = true;
    static const bool kDepth = false;
    static void Read(OwAt at, inout OwDrawn o)
    {
        if (M<3>(K(6).xy * at.uv0 + K(6).zw).x < 0.5)
            discard;
        let shake = Curve<6>(fmod(K(0).x * at.time, K(2).x), 0.5).x;
        let torn = (K(3).xy - M<11>(at.uv0).x) * M<12>(K(1).xy * at.uv0).x - K(4).xy;
        let uv = at.uv0 + shake * torn;
        let picture = M<7>(uv);
        let packed = M<8>(uv);
        o.normal = at.Bend(Bump(M<9>(uv)));
        o.color = picture.xyz;
        o.occlusion = picture.w;
        o.reflectance = packed.x;
        o.gloss = packed.y;
        o.glow = M<10>(uv).x;
    }
}

// One of those pictures, lying still. The game turns them over here as well.
// @program 0610c74237b8239e
struct OwTurnedPicture : IOwGraph
{
    static const bool kLit = true;
    static const bool kDepth = false;
    static void Read(OwAt at, inout OwDrawn o)
    {
        if (M<4>(at.uv0).x < 0.001)
            discard;
        let packed = M<6>(at.uv0);
        o.normal = at.Bend(Bump(M<2>(at.uv0)));
        o.color = M<5>(at.uv0).xyz;
        o.reflectance = packed.x;
        o.gloss = packed.y;
        o.occlusion = M<0>(GearUv(at, K(2).y)).w;
        o.glow = M<7>(at.uv0).x;
    }
}

// Sombra's pistol as code that breaks up: every few seconds a noise shoves its lines aside,
// and red and blue come off the green.
// @program 0610b779827f7048
struct OwSombraCodePistol : IOwGraph
{
    static const bool kLit = true;
    static const bool kDepth = false;

    // Rows @p row and the next are how far red and blue are of the other place.
    static float3 Split(float3 here, float3 there, int row)
    {
        let share = K(row).xyz * K(row + 1).xyz;
        return lerp(here, there, float3(share.x, 0.0, share.z));
    }

    static void Read(OwAt at, inout OwDrawn o)
    {
        static const float2 kDice = float2(0.64457, 0.36385);
        let beat = fmod(at.time, K(8).x) - K(1).x;
        let jump = Curve<4>(beat * K(8).y, 0.25);
        let noise = M<5>(K(9).xy * at.uv0 + jump.xy + kDice * jump.zw).x;
        let strength = Curve<4>(beat * K(8).z, 0.75).x * K(14).x * K(15).x * K(16).x;
        let uv = K(10).xy * at.uv0 + K(11).xy + float2((noise * K(12).x - K(13).x) * strength, 0.0);
        let aside = uv - K(1).xy * K(2).xy;

        let left = MBorder<11>(lerp(K(17).xy * at.uv0 + K(18).xy, uv, K(19).xy)).x;
        let moved = MBorder<12>(lerp(K(3).xy * at.uv0 + K(4).xy, uv, K(5).xy) - K(6).xy * K(7).xy).x;
        if (Power(max(Power(left, 2.2), Power(moved, 2.2)), K(33).x) < 0.001)
            discard;

        var g = GearMaps<2, 3>(at, 35);
        let here = M<6>(uv).xyz;
        let there = M<7>(aside).xyz;
        g.color = lerp(Split(here, there, 27), dot(K(31).xyz, Split(here, there, 29)), K(32).xyz);
        let lit = M<8>(uv).x;
        let split = (M<9>(aside).x - lit) * K(22).x * K(23).x + lit * K(21).x;
        g.glow = lerp(lit * K(20).x, split * Power(M<10>(K(0).xy * at.uv0).x, K(24).x), K(25).x * K(26).x);
        g.Draw(o);
    }
}

// ---- Into something else -----------------------------------------------------------------------------

// Shion changes from one skin into another: from a point of the second UV set a ring with a
// ragged edge runs over the body, light at its front, and between the skins stands a pattern
// of lines along the third set. Map 10 has the parts that glow, and those one of the two
// skins alone has.
// @program 0610821be61f6759
struct OwShionChange : IOwGraph
{
    static const bool kLit = true;
    static const bool kDepth = false;

    // How much a number lets grow from @p reach on, by the nine rows from @p row on.
    static float3 Grown(float reach, int row)
    {
        let grown = (reach - K(row + 2).xyz + Power(Live(0), K(row).xyz) * K(row + 1).xyz) /
                    max(K(row + 3).xyz - K(row + 4).xyz, K(row + 5).xyz);
        return saturate(grown) * (K(row + 6).xyz - K(row + 7).xyz) + K(row + 8).xyz;
    }

    static float Reach(OwAt at)
    {
        let far = length(K(23).xy + at.uv1 - K(24).xy);
        let ring = Curve<4>(K(25).x - far * K(26).x, 0.7);
        let noise = lerp(K(12).x, saturate(M<6>(K(21).xy * at.uv1 + at.time * K(22).xy).x), K(15).y) * ring.y;
        return saturate(Curve<4>(ring.z, 0.7).x * noise + ring.z - noise);
    }

    static float Over(float x, float edge)
    {
        return x >= edge ? 1.0 : 0.0;
    }

    static void Read(OwAt at, inout OwDrawn o)
    {
        static const float kDice = 0.79525;
        let reach = Reach(at);
        let step = Grown(reach, 27).x;
        let changed = smoothstep(K(14).x, K(15).x, step);
        let late = smoothstep(K(14).x, K(1).x, step);
        let passed = smoothstep(K(0).w, K(0).z, step);

        // The lines, wider and wider: soft, as they are lit, as they cover, and as they are cut.
        let across = Curve<4>(at.uv2.x, 0.3).w + kDice * Curve<4>(at.uv2.x, 0.5).w;
        let down = Curve<4>(at.uv2.y, 0.9).x;
        let there = Curve<4>(across * down, 0.9).y;
        let stir = M<8>(K(16).xy * at.uv2 * K(17).xy).x;
        let run = Curve<4>(M<7>(at.time * K(19).xy + K(18).xy * at.uv2 + stir * K(20).xy).x, 0.7).w;
        let soft = smoothstep(K(0).y, K(0).x, (run * K(1).x + down) * there);
        let line = saturate((Over(there * (run * K(3).x + down), K(4).x) - soft) * K(2).x);

        let parts = M<10>(at.uv0);
        let cut = lerp(K(69).x, Over(there * (run * K(70).x + down), K(71).x) * K(72).x, K(73).x);
        let kept = K(61).x - Over(parts.y, K(62).x) - Over(parts.z, K(63).x) +
                   Over(parts.y, K(64).x) * (K(65).x - late) +
                   Over(parts.z, K(66).x) * (K(67).x - K(68).x + late) * cut;
        if (kept < 0.001)
            discard;

        var g = GearMaps<2, 3>(at, 75);
        GearPatterns<5>(at, K(76), 77, 1.0, g);
        let second = M<9>(at.uv0);
        g.occlusion = lerp(second.w, g.occlusion, K(36).x - late);

        let front = saturate(Over(Grown(reach, 5).x, K(14).x) - passed);
        let light = Curve<4>(front, 0.5).xyz;
        let shine = Curve<4>(front, 0.1);
        let body = lerp(g.color, second.xyz, changed);
        let runs = Ge(float4(Ge(float4(Grown(reach, 45), 0.0), K(54)).xyz - passed, 0.0), K(55)).xyz;
        let covered = (Ge(float4(there * (run * K(57).xyz + down), 0.0), K(58)).xyz - soft) * K(56).xyz;
        g.color = lerp(body + (light - body) * shine.w * runs, Curve<4>(line, 0.3).xyz, covered) *
                  (K(59).xyz - Ge(parts.xxxx, K(60)).xyz);

        let lineShine = Curve<4>(line, 0.1).y;
        let plain = lerp(parts.w * K(37).x, g.glow, K(38).x - late);
        let changing = (shine.z * K(39).x + lineShine * K(40).x) * (K(41).x - Over(parts.x, K(42).x));
        g.glow = lerp(plain, changing, (saturate(lineShine) + shine.x) * (K(43).x - Over(parts.x, K(44).x)));
        g.Draw(o);
    }
}

// The jetpack cat goes from one coat to another and back as Shion does, by eight rows a step,
// and in front of the change stands a pattern, laid on from three sides. Of its rows that are
// each 0 or 1 in the one material of either, and of those that say the same once more, there
// is nothing here.
struct CatChange
{
    float ring;
    float step;
    float changed; // How much of the second coat there is,
    float front;   // and how bright the edge between the two.
}

float CatGrown(float from, int row)
{
    let grown = (from + Power(Live(0), K(row).x) - K(row + 1).x) /
                max(K(row + 2).x - K(row + 3).x, K(row + 4).x);
    return saturate(grown) * (K(row + 5).x - K(row + 6).x) + K(row + 7).x;
}

float CatAngle(OwAt at, int row)
{
    return K(row).x * at.time + K(row + 1).x * K(row + 2).x;
}

// Map @p kNoise is what frays the ring; @p curve is the row of its curves.
CatChange CatChangeAt<let kNoise : int>(OwAt at, float curve)
{
    CatChange c;
    c.ring = Curve<5>(K(2).x - length(K(0).xy + at.uv2 - K(1).xy) * K(3).x, curve).x;
    let from = at.time * K(5).xy + K(4).xy * at.uv2 - K(6).xy;
    let turned = float2(cos(CatAngle(at, 7)) * from.x - sin(CatAngle(at, 10)) * from.y,
                        sin(CatAngle(at, 13)) * from.x + cos(CatAngle(at, 16)) * from.y);
    let noise = lerp(K(0).x, saturate(M<kNoise>(turned + K(19).xy).x), K(20).x);
    let reach = saturate(c.ring - noise + noise * Curve<5>(c.ring, curve).y);
    c.step = CatGrown(reach, 21);
    let second = smoothstep(K(20).y, K(20).z, c.step);
    c.changed = lerp(second, 1.0 - second, Live(1));
    let ahead = CatGrown(reach, 29) >= K(37).x ? 1.0 : 0.0;
    c.front = Curve<5>(smoothstep(K(20).w, K(20).z, c.step) - ahead, curve).z;
    return c;
}

// The UV of a picture laid on from the side the eye sees the most of. The game takes the
// place in the body before it moves; ours is where it stands, and the pattern stays there.
float2 CatLaidOn(OwAt at)
{
    let eye = OwGameWorld(at.v);
    if (eye.x >= eye.y && eye.x >= eye.z)
        return at.place.yz;
    return eye.y >= eye.z ? at.place.xz : at.place.xy;
}

// @p coat with the edge of the change over it, whose colour is row @p row, and with the
// pattern, whose two have the rows @p first and the next. In .w how much there is of both.
float4 CatChanging(OwAt at, CatChange c, float3 coat, int row, int first)
{
    let pattern = M<6>(CatLaidOn(at) * K(47).xy).xy;
    let grown = CatGrown(c.ring, 38);
    let band = smoothstep(K(46).x, K(20).z, grown) - (grown >= K(37).x ? 1.0 : 0.0);
    let marks = saturate((pattern.x + pattern.y) * band);
    let marked = pattern.x * K(first).xyz + pattern.y * K(first + 1).xyz;
    let light = lerp(c.front * K(row).xyz, marked * marks, marks);
    return float4(lerp(coat, light, c.front + marks), c.front + marks);
}

// @program 0610f8b6ddb46a72
struct OwJetpackCatChange : IOwGraph
{
    static const bool kLit = true;
    static const bool kDepth = false;
    static void Read(OwAt at, inout OwDrawn o)
    {
        let c = CatChangeAt<7>(at, 0.5);
        var g = GearMaps<2, 3>(at, 95);
        g.Tints(M<4>(at.uv0).xy, 96);
        let coat = lerp(g.color, M<8>(at.uv0).xyz, c.changed);
        let changing = CatChanging(at, c, coat, 50, 60);
        let rim = Curve<5>(GearFacing(at, g.normal, 48), 0.5).w;
        g.color = lerp(changing.xyz, rim * lerp(K(80).xyz, K(81).xyz, c.changed), saturate(rim));
        g.glow = rim * K(83).x + changing.w * K(93).x;
        g.reflectance = K(0).x;
        g.gloss = K(2).x;
        g.Draw(o);
    }
}

// The same with a glint that runs over the second coat now and then and a shine that runs
// over the first. Its tints are past the rows a graph has, and written out.
// @program 0610c83d38be990c
struct OwJetpackCatGlints : IOwGraph
{
    static const bool kLit = true;
    static const bool kDepth = false;

    static float3 Tinted(float3 color, float share, float3 tint, float power, float facing, float gloss)
    {
        return lerp(color, tint, share * saturate(1.0 - Power(facing, power * gloss)));
    }

    static float Beat(OwAt at, float every)
    {
        return fmod(at.time, every) - K(0).x;
    }

    static void Read(OwAt at, inout OwDrawn o)
    {
        let c = CatChangeAt<8>(at, 1.0 / 6.0);
        let packed = M<3>(at.uv0).xyz;
        let tints = M<4>(at.uv0).xy;
        let base = M<0>(at.uv0);
        o.normal = at.Bend(Bump(M<2>(at.uv0)));
        o.reflectance = packed.x;
        o.gloss = OwGloss(packed);
        o.occlusion = base.w;

        let facing = saturate(dot(at.v, o.normal));
        let first = Tinted(base.xyz, tints.x, float3(0.85499, 0.58408, 0.024158), 1.5, facing, o.gloss);
        let coat = Tinted(first, tints.y, float3(0.50289, 0.73791, 1.0), 2.0, facing, o.gloss);
        let changing = CatChanging(at, c, lerp(coat, M<9>(at.uv0).xyz, c.changed), 57, 67);

        let angle = GearFacing(at, o.normal, 48);
        let rim = lerp(Curve<5>(angle, 1.0 / 6.0).w, Curve<5>(angle, 0.5).x, c.changed);
        o.color = lerp(changing.xyz, lerp(K(87).xyz, K(88).xyz, c.changed), rim);
        let inside = 1.0 - saturate(rim);

        let slide = Curve<5>(Beat(at, K(46).w) * K(49).x, 0.5).zw;
        let there = M<11>(at.uv0).y >= K(49).y ? 1.0 : 0.0;
        let shown = Curve<5>(Beat(at, K(46).y) * K(46).z, 0.5).y * inside * there;
        let streak = Curve<5>(M<10>(slide + K(50).xy * at.uv0).x, 5.0 / 6.0).xy;
        let sparks = Curve<5>(M<12>(slide + K(51).xy * at.uv0).x, 5.0 / 6.0).z * streak.y;
        let glint = max(streak.x, K(101).x * sparks) * shown;
        o.color = lerp(o.color, glint * K(94).xyz, glint * c.changed);

        // The thirteenth map takes the place the program leaves empty.
        let running = K(52).xy * K(53).xy * (K(54).xy * at.time * K(55).xy + at.uv0);
        let shine = Power(Curve<5>(M<1>(running).x, 5.0 / 6.0).w * inside, K(118).x) * (1.0 - c.changed);
        o.color = lerp(o.color, K(115).xyz, shine);
        o.glow = changing.w + K(125).x * rim + shown * c.changed * (2.5 * streak.x + 3.0 * sparks) +
                 0.5 * shine;
    }
}

// ---- A sky within -------------------------------------------------------------------------------------

// Juno on a date: a sky deep under her surface that turns and is stirred by rings, dark where
// the sun is, with two sorts of glitter that stay where they are on the screen.
// @program 0610a0f8445e9656
struct OwJunoDateNight : IOwGraph
{
    static const bool kLit = true;
    static const bool kDepth = false;

    // Which way @p from lies, once around from 0 to 1.
    static float Around(float2 from)
    {
        let to = from / max(length(from), 1e-6);
        let below = K(16).x - acos(clamp(to.x, K(17).x, K(18).x)) / K(19).x;
        let above = acos(clamp(to.x, K(20).x, K(21).x)) / K(22).x;
        return K(23).x >= to.y ? above : below;
    }

    // Where the eye meets a floor under the surface.
    static float2 Deep(OwAt at)
    {
        let into = float2(dot(at.v, at.t), dot(at.v, at.b) * K(27).x) /
                   (dot(at.v, at.n) - float2(K(28).x, K(28).y));
        return (into * K(29).xy + at.uv0) * K(30).xy - K(31).xy;
    }

    static void Read(OwAt at, inout OwDrawn o)
    {
        let far = length(at.uv0 - K(26).xy - K(3).xy);
        let rings = Curve<4>(far, 0.75).xy;
        let stir = M<8>(at.time * K(25).xy + float2(Around(at.uv0 - K(14).xy), far * K(15).x) * K(24).xy).x;
        let sky = M<5>(rings * stir * K(45).xy + DoomfistTurned(at, Deep(at), 32) + K(44).xy).xyz;

        let edge = K(12).x - at.Facing(K(13).xyz);
        let unlit = dot(K(9).xyz - OwGameView(pass.keyDir.xyz), at.n);
        let shade = Curve<4>((unlit + K(10).x) / K(11).x, 0.25).xz;
        let rim = max(Curve<4>(edge, 0.25).w * K(47).x - shade.y, K(46).x);

        let facing = K(2).x - saturate(at.Facing(K(3).xyz));
        let place = PlaceOnScreen(at);
        let onScreen = float2(place.x + K(7).x, place.y * K(6).x);
        let drift = float2(K(5).x, K(4).x) * at.time;
        let fine = M<6>(drift + onScreen * K(8).xy).x * smoothstep(K(3).x, K(1).z, facing);
        let coarse = M<7>(drift + onScreen * K(0).xy).x >= K(51).x ? smoothstep(K(1).y, K(1).x, facing) : 0.0;
        let marks = M<7>(at.uv0).x;

        o.normal = at.Bend(Bump(M<2>(at.uv0)));
        o.color = lerp(sky, K(57).xyz, Curve<4>(edge, 0.75).w);
        o.reflectance = K(3).x;
        o.gloss = K(3).x;
        o.occlusion = M<0>(GearUv(at, K(59).y)).w;
        o.glow = Curve<4>(shade.x * sky.x, 0.25).y + rim + (marks >= K(48).x ? fine * K(49).x : 0.0) +
                 (marks >= K(52).x ? coarse * K(50).x : 0.0) +
                 (K(54).x - saturate(at.Facing(K(55).xyz)) >= K(56).x ? K(53).x : 0.0);
    }
}

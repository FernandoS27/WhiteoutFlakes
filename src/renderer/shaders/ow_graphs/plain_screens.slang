// ============================================================================
// WhiteoutFlakes Renderer — Overwatch: monitors, and windows with a room behind, in walls
// and furniture that are ordinary but for them.
// ============================================================================

import ow_graphs.ow_graph;
import ow_graphs.plain_by_state;
import ow_graphs.windows;

// ---- Monitors ------------------------------------------------------------------------
//
// All in the third UV set: a picture, lines over it where two patterns that run across it
// meet, and over both a mask that runs too. The game turns them off by a number.

float3 MonitorPicture(OwAt at)
{
    return MClamp<7>(K(8).xy * at.uv2).xyz;
}

float MonitorLines(OwAt at)
{
    return M<9>(at.Moved(at.uv2, 4, 3)).x * M<10>(at.Moved(at.uv2, 2, 1)).x;
}

float2 MonitorMaskUv(OwAt at)
{
    return at.Moved(at.uv2, 6, 7) + K(5).xy;
}

// How bright it is now, by the curve @p of.
float MonitorFlicker(OwAt at, float of)
{
    return Curve<5>(fmod(at.time, K(0).x), of).x;
}

// The rest of the surface, whose rows begin at @p row, with @p shown on top.
void DrawMonitor(OwAt at, int row, float2 shadeUv, float3 shown, inout OwDrawn o)
{
    DrawOrdinary(at, row, shadeUv, o);
    o.color = M<1>(PlainUv(at, row)).xyz + shown * (1.0 - Live(0));
}

// What glows through a pane is as strong as the pane is smooth. @p apart is how much of the
// glow is the surface's own, and so is all of it while the monitor is off.
float MonitorGlow(OwAt at, int row, float light, float apart, float gloss)
{
    let own = PlainGlow(at, row);
    return lerp(lerp(light, own, apart) * gloss, own, Live(0));
}

// The game goes through a row of pictures, or fades from each to the next. Ours stays at the
// first.
// @program 0610ec2c9e825e14 0610a4473350f18c 061087e7081175da
struct OwMonitor : IOwGraph
{
    static const bool kLit = true;
    static const bool kDepth = false;
    static void Read(OwAt at, inout OwDrawn o)
    {
        let picture = MonitorPicture(at);
        let lines = MonitorLines(at);
        let mask = M<8>(MonitorMaskUv(at)).x;
        let shown = (picture * K(10).xyz + lines * K(11).xyz * K(12).xyz) * mask;
        DrawMonitor(at, 14, PlainStill(at, 14), shown, o);
        o.glow = MonitorFlicker(at, 0.5) * (picture.x + lines * mask * K(9).x);
    }
}

// @program 06108dc1a4a48d29
struct OwMonitorBehindPane : IOwGraph
{
    static const bool kLit = true;
    static const bool kDepth = false;
    static void Read(OwAt at, inout OwDrawn o)
    {
        let picture = MonitorPicture(at);
        let lines = MonitorLines(at);
        let mask = M<8>(MonitorMaskUv(at)).x;
        let shown = (picture * K(11).xyz + lines * K(12).xyz * K(13).xyz) * mask;
        DrawMonitor(at, 15, PlainStill(at, 15), shown, o);
        o.glow = MonitorGlow(at, 15, MonitorFlicker(at, 0.5) * (picture.x + lines * mask * K(9).x),
                             K(10).x - mask, o.gloss);
    }
}

// The lines come up as it is turned on, and the mask is nothing past its edges.
void DrawStartingMonitor(OwAt at, float2 shadeUv, inout OwDrawn o)
{
    let picture = MonitorPicture(at);
    let lines = Curve<5>(at.time, 0.5).y * MonitorLines(at);
    let mask = MBorder<8>(MonitorMaskUv(at)).x;
    DrawMonitor(at, 13, shadeUv, (lines * K(11).xyz + picture * K(10).xyz) * mask, o);
    o.glow = MonitorGlow(at, 13, MonitorFlicker(at, 0.5) * (picture.x + lines * mask), K(9).x - mask,
                         o.gloss);
}

// @program 0610eeb5d6038d30
struct OwStartingMonitor : IOwGraph
{
    static const bool kLit = true;
    static const bool kDepth = false;
    static void Read(OwAt at, inout OwDrawn o)
    {
        DrawStartingMonitor(at, PlainStill(at, 13), o);
    }
}

// @program 0610dfaa9dd6290f
struct OwStartingMonitorShaded : IOwGraph
{
    static const bool kLit = true;
    static const bool kDepth = false;
    static void Read(OwAt at, inout OwDrawn o)
    {
        DrawStartingMonitor(at, at.uv1, o);
    }
}

// The lines are in a colour of dice.
// @program 0610bb6a8997194f 0610bc24871c7cbb 0610b455ab8166ad
struct OwMonitorOfDice : IOwGraph
{
    static const float3 kThrown = float3(0.28569, 0.11201, 0.19938);
    static const bool kLit = true;
    static const bool kDepth = false;
    static void Read(OwAt at, inout OwDrawn o)
    {
        let picture = MonitorPicture(at);
        let lines = Curve<5>(at.time, 0.16667).y * MonitorLines(at);
        let mask = MBorder<8>(MonitorMaskUv(at)).x;
        let tint = Curve<5>(0.0, 0.5).xyz + Curve<5>(0.0, 0.83333).xyz * kThrown;
        DrawMonitor(at, 12, at.uv1, (picture * K(10).xyz + lines * tint) * mask, o);
        o.glow = MonitorGlow(at, 12, MonitorFlicker(at, 0.16667) * (picture.x + lines * mask),
                             K(9).x - mask, o.gloss);
    }
}

// A kiosk's: two patterns run over it, the one in a band, each in its colour.
// @program 0610fb304da60389
struct OwKioskScreen : IOwGraph
{
    static const bool kLit = true;
    static const bool kDepth = false;
    static void Read(OwAt at, inout OwDrawn o)
    {
        let band = MBorderV<6>(at.Moved(at.uv0, 3, 2)).x;
        let pattern = M<7>(at.Moved(at.uv0, 1, 0)).x;
        DrawOrdinary(at, 7, at.uv1, o);
        o.color = M<1>(PlainUv(at, 7)).xyz + band * K(4).xyz + pattern * K(5).xyz;
        o.glow = PlainGlow(at, 7);
    }
}

// A picture that ripples over another, and what runs over both paints them where the
// pictures are clear.
// @program 0610955d53c2c9cf
struct OwRipplingScreen : IOwGraph
{
    static const bool kLit = true;
    static const bool kDepth = false;
    static void Read(OwAt at, inout OwDrawn o)
    {
        let ripple = M<7>(at.uv0).x * Bump(M<6>(K(3).xy * at.time + at.uv0)).xy * K(4).xy;
        let over = M<9>(ripple + at.uv0);
        let picture = lerp(M<8>(at.uv0), over, over.w);
        let painted = Overlay(picture.xyz, K(2).xyz);
        let paint = M<10>(K(0).xy * at.time + K(1).xy * at.uv0).x;
        DrawOrdinary(at, 7, PlainStill(at, 7), o);
        o.color = saturate(lerp(picture.xyz, painted, (K(5).xyz - picture.w) * paint));
        o.glow = K(2).w;
    }
}

// ---- Windows -------------------------------------------------------------------------

// As DrawWindow of windows.slang, whose maps come later here.
void DrawPlainWindow(OwAt at, float3 bump, float4 room, float4 curtain, inout OwDrawn o)
{
    let frame = M<9>(PaneUv(at));
    let packed = M<6>(PaneUv(at));
    let light = M<8>(RoomLightUv(at, bump)).x;
    let seen = lerp(room.xyz * K(34).xyz, curtain.xyz * K(35).xyz, curtain.w);
    let through = saturate(Power(at.Facing(K(36).xyz), K(37).xyz)) * (K(38).xyz - frame.w);
    o.normal = at.Bend(bump);
    o.color = lerp(frame.xyz, seen, through);
    o.reflectance = packed.x;
    o.gloss = packed.y;
    o.glow = light * (K(31).x - frame.w) * lerp(room.x * K(32).x, curtain.w * K(33).x, curtain.w) *
             saturate(Power(at.Facing(K(29).xyz), K(30).x));
}

// @program 0610adf576777ce0
struct OwWindowShaded : IOwGraph
{
    static const bool kLit = true;
    static const bool kDepth = false;
    static void Read(OwAt at, inout OwDrawn o)
    {
        let bump = Bump(M<7>(PaneUv(at)));
        DrawPlainWindow(at, bump, M<10>(RoomUv(at, bump)), M<11>(CurtainUv(at, bump)), o);
        o.occlusion = M<0>(PlainStill(at, 40)).x;
    }
}

// Its pictures of the room and the curtain end at their edges.
// @program 0610d80d60a847d5
struct OwWindowWithin : IOwGraph
{
    static const bool kLit = true;
    static const bool kDepth = false;
    static void Read(OwAt at, inout OwDrawn o)
    {
        let bump = Bump(M<7>(PaneUv(at)));
        DrawPlainWindow(at, bump, MClamp<10>(RoomUv(at, bump)), MClamp<11>(CurtainUv(at, bump)), o);
    }
}

// The plain kind, as OwWindowPlain.
// @program 0610d3888d4cc3f0
struct OwWindowPlainShaded : IOwGraph
{
    static const bool kLit = true;
    static const bool kDepth = false;
    static void Read(OwAt at, inout OwDrawn o)
    {
        let bump = Bump(M<7>(at.uv0));
        let aside = at.Aside();
        let roomUv = K(12).xy * at.uv0 + (aside + bump.xy * K(9).xy) * K(10).xy * K(8).xy * K(11).xy;
        let curtainUv = K(7).xy * at.uv0 + (aside + bump.xy * K(4).xy) * K(3).xy * K(5).xy * K(6).xy;
        let curtain = M<10>(curtainUv);
        let seen = lerp(M<9>(roomUv).xyz, curtain.xyz, curtain.w);
        let frame = M<11>(at.uv0);
        let packed = M<6>(at.uv0);
        o.normal = at.Bend(bump);
        o.color = lerp(frame.xyz, seen, Power(saturate(at.Facing(K(1).xyz)), K(2).xyz) * (1.0 - frame.w));
        o.reflectance = packed.x;
        o.gloss = packed.y;
        o.occlusion = M<0>(PlainStill(at, 15)).x;
        o.glow = M<8>(K(0).xy * at.uv0).x * K(13).x;
    }
}

// A tinted pane that shows a picture of its own now and then: it jumps about, a ghost of it
// comes with it, and both are bent by how the pane ripples.
// @program 0610f53d1a73c459
struct OwPaneWithGhost : IOwGraph
{
    static const float2 kStartDice = float2(0.36937, 0.69178);
    static const float kSpeedDice = 0.012199;
    static const float2 kJumpDice = float2(0.55779, 0.54532);
    static const float kRippleDice = 0.28569;

    static const bool kLit = true;
    static const bool kDepth = false;
    static void Read(OwAt at, inout OwDrawn o)
    {
        let frame = MBorder<1>(K(0).xy * at.uv2 + K(1).xy).x;
        let start = Curve<5>(0.0, 1.0 / 6.0);
        let speed = Curve<5>(0.0, 5.0 / 6.0);
        let turn = fmod(at.time / (speed.x + speed.y * kSpeedDice), K(4).x);
        let jump = Curve<5>(turn, 0.5);
        let strength = Curve<5>(turn, 5.0 / 6.0);

        let ripple = Bump(M<8>((K(12).xy * at.time * K(13).xy + at.uv2) * K(11).xy)) *
                     (strength.z + kRippleDice * strength.w);
        let picture = MBorder<10>(K(7).xy * at.uv2 + ripple.xy + K(8).xy);
        let shown = lerp(MClampU<9>(K(9).xy * at.uv2 + K(10).xy).xxx, picture.xyz, picture.w);

        let ghostMask = MBorder<12>(K(3).xy * K(4).xy * (start.xy + at.uv2 + start.zw * kStartDice)).x;
        let ghost = ghostMask *
                    MBorderU<11>((K(5).xy + at.uv2) * K(6).xy + jump.xy + ripple.xy + kJumpDice * jump.zw).x;
        let bent = lerp(K(20).xyz, ghostMask * (ghost - shown) * K(21).xyz + shown, frame);
        let straight = lerp(K(22).xyz, ghostMask * (ghost - shown) * K(23).xyz + shown, frame);
        let tint = M<7>((K(15).xy * at.time + at.uv2) * K(14).xy).x * K(19).xyz + K(17).xyz * K(18).xyz;

        DrawOrdinary(at, 25, PlainStill(at, 25), o);
        o.color = bent * ripple + tint + straight;
        o.glow = frame + K(16).x;
    }
}

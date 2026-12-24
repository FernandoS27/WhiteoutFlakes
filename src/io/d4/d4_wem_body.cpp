#include "io/d4/d4_wem_body.h"

#include "io/d4/d4_wem_maps.h"
#include "renderer/profiles/diablo4/d4_actor_appearance.h"
#include "renderer/profiles/diablo4/d4_game_constants.h"
#include "renderer/profiles/diablo4/d4_game_programs.h"
#include "renderer/profiles/diablo4/d4_persona.h"

#include <whiteout/sno/d4/game.h>
#include <whiteout/sno/d4/material.h>
#include <whiteout/sno/d4/shader.h>

#include <algorithm>
#include <array>
#include <cmath>
#include <cstring>
#include <initializer_list>
#include <string>
#include <string_view>

namespace whiteout::flakes::io::d4_export {

namespace sno = ::whiteout::sno;
namespace d4 = ::whiteout::sno::d4;
namespace d4p = ::whiteout::flakes::renderer::profiles::diablo4;

namespace {

// The programs' own registers (Wc3Shaders d4_shaders, bindings).
constexpr i32 kAlbedo = 1, kAo = 81, kRoughness = 62, kMetal = 63;
constexpr i32 kMarking = 228, kMakeup = 230, kSubsurface = 145, kCavity = 120;
constexpr i32 kOpacity = 19, kGradient = 96, kHairSets = 93;
constexpr i32 kSclera = 11, kScleraRed = 13, kIrisGradient = 44, kIrisShadow = 89, kEyeGlow = 233;

Vector3f Lerp(const Vector3f& a, const Vector3f& b, f32 t) {
    return a + (b - a) * t;
}
Vector3f Saturate3(const Vector3f& v) {
    return {Saturate(v.x), Saturate(v.y), Saturate(v.z)};
}
Vector3f Rgb(const Vector4f& v) {
    return {v.x, v.y, v.z};
}
Vector3f Times(const Vector3f& a, const Vector3f& b) {
    return {a.x * b.x, a.y * b.y, a.z * b.z};
}
f32 Smooth(f32 t) {
    return t * t * (3.0f - 2.0f * t);
}

/// `powExp2`: 0 to a positive power is 0.
f32 PowExp2(f32 base, f32 power) {
    return base > 0.0f ? std::exp2(std::log2(base) * power) : 0.0f;
}

/// A register as the program reads it: its map through its transform, or the
/// one value a map of a single colour (the engine's defaults) reads as.
struct Input {
    const Map8* map = nullptr;
    std::array<Vector3f, 2> uv{Vector3f{1, 0, 0}, Vector3f{0, 1, 0}};
    Vector4f value{0, 0, 0, 0};
    bool clamp = false;

    Vector4f At(Vector2f p) const {
        if (!map)
            return value;
        return Sample(*map, {uv[0].x * p.x + uv[0].y * p.y + uv[0].z, uv[1].x * p.x + uv[1].y * p.y + uv[1].z}, clamp);
    }
    bool Black() const {
        return !map && value.x <= 0.0f;
    }
};

/// A body material under its colour pass: its values, its rows and its maps.
class Program {
public:
    Program(const D4ModelAdapter& adapter, const D4ModelAdapter::MaterialEntry& entry, const d4::ShaderPass& pass,
            MapCache& maps)
        : game_(*adapter.SharedGame()), material_(*entry.material), pass_(pass), persona_(adapter.Persona().get()),
          maps_(maps) {
        d4p::FillD4GameActor(rows_, {});
        d4p::FillD4GameActorData(rows_, game_, pass_);
        if (persona_)
            persona_->Fill(rows_);
    }

    f32 Value(const char* name) const {
        return Vector(name).x;
    }
    Vector4f Vector(const char* name) const {
        const auto v = d4::valueFor(material_, pass_, name);
        return v ? Vector4f{v->x, v->y, v->z, v->w} : Vector4f{0, 0, 0, 0};
    }
    const Vector4f& Row(u32 row) const {
        return rows_[row];
    }
    /// Whether the sampler most of its maps take clamps.
    bool Clamps() const {
        const auto& samplers = pass_.perms.empty() ? std::vector<i32>{} : pass_.perms[0].programs[1].samplers;
        return !samplers.empty() && d4p::D4EngineSamplerOf(samplers[0]).clampU;
    }

    /// Slot @p slot; @p raw where the program reads it at the mesh's own UV.
    Input Read(i32 slot, bool raw = false) const {
        Input in;
        if (!raw)
            if (const d4::MaterialTexture* t = material_.texture(slot))
                in.uv = d4::uvMatrix(*t);
        const sno::TocEntry* e = Texture(slot);
        const auto path = e ? d4::Game::path(sno::SnoGroup::Texture, e->name) : std::nullopt;
        in.map = path ? maps_.Get(*path) : nullptr;
        if (in.map && OneColour(*in.map)) {
            in.value = Sample(*in.map, {0.5f, 0.5f});
            in.map = nullptr;
        }
        return in;
    }

private:
    /// As the view resolves it: the outfit's own, the skin base's colour, else
    /// the material's, the shader's or the engine's.
    const sno::TocEntry* Texture(i32 slot) const {
        const d4p::D4GameTexture game = d4p::D4GameTextureFor(game_, material_, pass_, slot);
        if (persona_ && game.persona != d4p::D4PersonaTexture::None)
            if (const i32 own = persona_->textures[static_cast<usize>(game.persona)]; own >= 0)
                return game_.find(own);
        if (persona_ && slot == kAlbedo)
            if (const d4::MaterialTexture* base = material_.texture(d4p::D4SkinBaseSlot(persona_->skinBase)))
                if (const sno::TocEntry* e = base->texture >= 0 ? game_.find(base->texture) : nullptr)
                    return e;
        return game.sno >= 0 ? game_.find(game.sno) : nullptr;
    }
    static bool OneColour(const Map8& map) {
        for (usize k = 4; k < map.texels.size(); ++k)
            if (map.texels[k] != map.texels[k - 4])
                return false;
        return true;
    }

    const d4::Game& game_;
    const d4::Material& material_;
    const d4::ShaderPass& pass_;
    const d4p::D4Persona* persona_;
    MapCache& maps_;
    d4p::D4CbActor rows_{};
};

struct Size {
    u32 width = 0, height = 0;
};
/// The largest of @p inputs' maps; none without one.
Size SizeOf(std::initializer_list<const Input*> inputs) {
    Size size;
    for (const Input* in : inputs)
        if (in->map)
            size = {std::max(size.width, in->map->width), std::max(size.height, in->map->height)};
    return size;
}

// ---------------------------------------------------------------------------
// Colour (math/color.slang)
// ---------------------------------------------------------------------------

Vector3f RgbToHsv(const Vector3f& c) {
    constexpr f32 kEpsilon = 1e-10f;
    const Vector4f p = c.y < c.z ? Vector4f{c.z, c.y, -1.0f, 0.6666667f} : Vector4f{c.y, c.z, 0.0f, -0.33333334f};
    const Vector4f q = c.x < p.x ? Vector4f{p.x, p.y, p.w, c.x} : Vector4f{c.x, p.y, p.z, p.x};
    const f32 chroma = q.x - std::min(q.w, q.y);
    return {std::fabs((q.w - q.y) / (6.0f * chroma + kEpsilon) + q.z), chroma / (q.x + kEpsilon), q.x};
}

Vector3f HsvToRgb(const Vector3f& hsv) {
    const f32 h = hsv.x * 6.0f;
    const auto channel = [&](f32 c) { return ((Saturate(c) - 1.0f) * hsv.y + 1.0f) * hsv.z; };
    return {channel(std::fabs(h - 3.0f) - 1.0f), channel(2.0f - std::fabs(h - 2.0f)),
            channel(2.0f - std::fabs(h - 4.0f))};
}

// ---------------------------------------------------------------------------
// Skin (graphs/actor/hero/skin.slang)
// ---------------------------------------------------------------------------

/// The skin tone's marking, the recoloured albedo, the makeup over both, and
/// their roughness and metal. Without the detail maps, and the states a still
/// view has none of: blood, wetness, frost, hit flash.
ComposedBody ComposeSkin(const Program& program) {
    const Input albedo = program.Read(kAlbedo), subsurface = program.Read(kSubsurface);
    const Input marking = program.Read(kMarking), makeup = program.Read(kMakeup, true);
    const Input rough = program.Read(kRoughness, true), cavity = program.Read(kCavity);
    const Input metal = program.Read(kMetal), ao = program.Read(kAo);
    const Vector4f recolor = program.Row(19), state = program.Row(20), surface = program.Row(24);
    const Vector3f tones[3] = {Rgb(program.Row(21)), Rgb(program.Row(22)), Rgb(program.Row(23))};
    const f32 makeupMetal = program.Row(25).x;
    const f32 makeupOver = program.Value("is Body Material") == 1.0f ? 0.0f : state.y;
    const f32 skinRough = program.Value("Skin Roughness"), cavityBlend = program.Value("Cavity Map Roughness Blend");
    const f32 aoAdd = program.Value("Skin AO Add"), aoScale = program.Value("AO Multiplier");

    ComposedBody out;
    if (const Size size = SizeOf({&albedo, &marking, &makeup}); size.width != 0)
        out.albedo = MakeImage(size.width, size.height, true, [&](Vector2f uv) {
            const Vector4f texel = albedo.At(uv);
            const f32 skin = subsurface.At(uv).x;
            const Vector4f mask = marking.At(uv);
            const f32 at = mask.y * skin, t = at * 2.0f;
            const Vector3f tone = at > 0.5f ? Lerp(tones[1], tones[2], t - 1.0f) : Lerp(tones[0], tones[1], t);
            Vector3f hsv = RgbToHsv(Rgb(texel));
            hsv = {recolor.x + hsv.x, Saturate(recolor.y + hsv.y), Saturate(recolor.z + hsv.z)};
            hsv.x -= std::floor(hsv.x);
            const Vector3f recolored = Saturate3(HsvToRgb(hsv) * recolor.w);
            const Vector3f base = Lerp(Rgb(texel), recolored, skin);
            const Vector3f color =
                ((tone - base) + (Times(recolored, tone) - tone) * state.x) * (mask.x * skin) + base;
            const Vector4f art = makeup.At(uv);
            const Vector3f made = Lerp(color, Rgb(art), makeupOver * art.w);
            return Vector4f{made.x, made.y, made.z, texel.w};
        });

    const auto surfaceAt = [&](Vector2f uv) {
        const Vector4f mask = marking.At(uv);
        const f32 area = mask.x * subsurface.At(uv).x;
        const f32 art = makeupOver * makeup.At(uv).w;
        const f32 metalMap = metal.At(uv).x;
        const f32 markingMetal = surface.z * ((mask.z - 1.0f) * state.w + 1.0f);
        const f32 metalSkin = (markingMetal - metalMap) * area + metalMap;
        const f32 metalness = (makeupMetal - metalSkin) * art + metalSkin;
        const f32 own = Saturate(skinRough + (1.0f - cavityBlend * cavity.At(uv).x) * Saturate(rough.At(uv).x));
        const f32 toMarking = (surface.y - own) * area;
        const f32 marked = (toMarking + own) - state.x * toMarking;
        const f32 roughness = (Saturate(surface.w * 2.0f - 1.0f + marked) - marked) * art + marked;
        return Vector4f{aoScale * Saturate(ao.At(uv).x + aoAdd), roughness, QuantisedMetal(metalness), 1.0f};
    };
    if (const Size size = SizeOf({&rough, &cavity, &metal, &ao, &marking, &makeup}); size.width != 0) {
        out.orm = MakeImage(size.width, size.height, false, surfaceAt);
    } else {
        const Vector4f flat = surfaceAt({0.5f, 0.5f});
        out.roughness = flat.y;
        out.metal = flat.z;
    }
    out.glows = state.z > 0.0f && !marking.Black();
    return out;
}

// ---------------------------------------------------------------------------
// Hair (graphs/actor/hair/strands.slang)
// ---------------------------------------------------------------------------

/// How a hair program colours and covers its strands.
struct HairKind {
    enum class Color : u8 {
        Hero,     ///< The outfit's dye
        Material, ///< The material's root, middle and tip
        Sourced,  ///< Either, or both, as "Hair Color Source" says
    };
    Color color = Color::Hero;
    bool twoSets = false;    ///< Two dyes mixed by a mask, and no albedo map
    bool opacityMap = false; ///< Its own map covers it, not the albedo's alpha
    bool brightened = false; ///< By "Alpha Brightness Global"
    bool ownAo = true;       ///< Scaled by "AO Multiplier"
};

/// The strands' colour from root to tip along the gradient, and their coverage
/// in the alpha (its vertex colour, 1 on whole strands, left out).
ComposedBody ComposeHair(const Program& program, const HairKind& kind) {
    const Input gradient = program.Read(kGradient, true);
    const Input albedo = program.Read(kAlbedo), ao = program.Read(kAo);
    const Input opacity = kind.opacityMap ? program.Read(kOpacity) : Input{};
    const Input sets = kind.twoSets ? program.Read(kHairSets) : Input{};
    const bool mapped = program.Value("Hair Roughness Source") == 1.0f;
    const Input rough = mapped ? program.Read(kRoughness) : Input{};
    const f32 bright = kind.brightened ? program.Value("Alpha Brightness Global") : 1.0f;
    const f32 aoScale = kind.ownAo ? program.Value("AO Multiplier") : 1.0f;

    // Rows 8 and 9: root, tip and middle, each an RGB8 in a lane's bits.
    std::array<std::array<Vector3f, 3>, 2> dye;
    for (u32 set = 0; set < 2; ++set)
        for (u32 lane = 0; lane < 3; ++lane) {
            u32 bits = 0;
            std::memcpy(&bits, &(&program.Row(8 + set).x)[lane], 4);
            dye[set][lane] = Vector3f{f32(bits & 255u), f32(bits >> 8 & 255u), f32(bits >> 16 & 255u)} * (1.0f / 255.0f);
        }
    const f32 source = program.Value("Hair Color Source");
    if (kind.color == HairKind::Color::Material || (kind.color == HairKind::Color::Sourced && source != 1.0f)) {
        const bool both = kind.color == HairKind::Color::Sourced && source == 2.0f;
        constexpr const char* kNames[] = {"Hair Root Color", "Hair Tip Color", "Hair Mid Color"};
        for (u32 lane = 0; lane < 3; ++lane) {
            const Vector3f own = Rgb(program.Vector(kNames[lane]));
            dye[0][lane] = both ? Times(own, dye[0][lane]) : own;
        }
    }
    const auto along = [&](u32 set, f32 toMid, f32 toTip) {
        return Lerp(Lerp(dye[set][0], dye[set][2], toMid), dye[set][1], toTip);
    };

    ComposedBody out;
    out.cut = true;
    if (const Size size = SizeOf({&gradient, &opacity, &albedo, &sets}); size.width != 0)
        out.albedo = MakeImage(size.width, size.height, true, [&](Vector2f uv) {
            const f32 g = gradient.At(uv).x;
            const f32 toMid = Smooth(Saturate(g * 2.0f)), toTip = Smooth(Saturate((g - 0.5f) * 2.0f));
            const Vector4f map = albedo.At(uv);
            Vector3f color = along(0, toMid, toTip);
            color = kind.twoSets ? Lerp(color, along(1, Smooth(Saturate(g)), toTip), sets.At(uv).x)
                                 : Times(color, Rgb(map));
            const f32 cover = kind.opacityMap ? opacity.At(uv).x : map.w;
            return Vector4f{color.x, color.y, color.z, Saturate(cover * bright)};
        });
    const f32 own = program.Value("Hair Roughness");
    const auto surfaceAt = [&](Vector2f uv) {
        return Vector4f{aoScale * ao.At(uv).x, mapped ? rough.At(uv).x : own, 0.0f, 1.0f};
    };
    if (const Size size = SizeOf({&ao, &rough}); size.width != 0)
        out.orm = MakeImage(size.width, size.height, false, surfaceAt);
    else
        out.roughness = surfaceAt({0.5f, 0.5f}).y;
    return out;
}

// ---------------------------------------------------------------------------
// Eyes (graphs/env/character/hero_eye.slang)
// ---------------------------------------------------------------------------

/// @p uv about its centre, turned by @p degrees (eye.slang's eyeTurn).
Vector2f Turn(Vector2f uv, f32 degrees) {
    const f32 radians = degrees * 0.017453294f, s = std::sin(radians), c = std::cos(radians);
    const f32 x = uv.x - 0.5f, y = uv.y - 0.5f;
    return {x * c - y * s + 0.5f, x * s + y * c + 0.5f};
}

/// The eye looked at straight on, where the cornea neither shifts nor bends the
/// iris: its dilated pupil, its two colours, the limbus and the sclera. The
/// right eye's, whose looks a hero's material gives both.
ComposedBody ComposeEye(const Program& program) {
    constexpr f32 kPupilScale = 1.6666667f, kIrisRadius = 0.45f, kCatSquash = 0.8f, kCatReach = 1.3f;
    constexpr f32 kDilateTop = 5.0f, kDilateRange = 4.8f, kDilatePivot = 4.0f, kIrisScale = 0.8f, kLimbusScale = 1.6f;
    constexpr f32 kBlindEdge = 0.3f, kBlindGain = 13.333333f;
    Input iris = program.Read(kAlbedo, true), gradient = program.Read(kIrisGradient, true);
    Input shadow = program.Read(kIrisShadow, true);
    iris.clamp = gradient.clamp = shadow.clamp = program.Clamps();
    const Input sclera = program.Read(kSclera, true), red = program.Read(kScleraRed, true);
    const Input glow = program.Read(kEyeGlow, true);
    const Vector3f inner = Rgb(program.Row(13)), outer = Rgb(program.Row(14));
    const Vector4f look = program.Row(15), shape = program.Row(16), ring = program.Row(17), rest = program.Row(18);
    const Vector3f tint = Rgb(program.Vector("Eye Sclera Tint Color"));
    const Vector4f blindColor = program.Vector("Eye Blind Color");
    const f32 cat = program.Value("Eye CatShape Right"), blindness = program.Value("Eye Blind Right");
    const f32 blindRadius = program.Value("Eye Blind Radius");
    const f32 size = shape.x, pupil = rest.z * kPupilScale, irisRadius = kIrisRadius / size;
    const f32 dilatePower = kDilateTop - Saturate(kDilateTop - pupil) * kDilateRange;

    struct Texel {
        Vector3f color;
        f32 iris = 0.0f; ///< How much of it is the iris
    };
    const auto shade = [&](Vector2f uv) {
        const Vector2f centred{uv.x - 0.5f, uv.y - 0.5f};
        const f32 radius = std::hypot(centred.x, centred.y);
        const f32 slit = std::fabs(centred.x) * kCatSquash + std::fabs(centred.y) * PowExp2(radius, kCatSquash);
        const f32 round = Smooth(Saturate(radius / irisRadius));
        const f32 mask = round + (Smooth(Saturate(slit * kCatReach / irisRadius)) - round) * cat;
        const f32 scale = (PowExp2(mask, dilatePower) * (pupil - kDilatePivot) + (kDilateTop - pupil)) * size;
        const Vector2f irisUv{scale * centred.x * kIrisScale + 0.5f,
                              (1.0f + (mask - 1.0f) * cat) * kIrisScale * scale * centred.y + 0.5f};
        const f32 limbusRadius = ring.x * size * kLimbusScale * radius;

        const Vector4f map = iris.At(Turn(irisUv, look.y));
        const Vector2f redUv = Turn(uv, ring.z);
        const Vector3f white = Lerp(Rgb(sclera.At(redUv)), Rgb(red.At(redUv)), ring.y);
        const f32 luma = map.x * 0.2126f + map.y * 0.7152f + map.z * 0.0722f;
        const Vector3f irisColor = Lerp(inner, outer, gradient.At(irisUv).x) * (luma * look.x);
        const f32 limbus = Smooth(Saturate((limbusRadius - shape.z) / (1.0f - shape.z)));
        const Vector3f whiteRing = Lerp(outer * shape.w, Saturate3(white * ring.w), limbus);
        const Vector3f lit = Saturate3(irisColor) * Saturate(look.w + shadow.At(irisUv).x);
        const Vector3f color = Lerp(Times(whiteRing, tint), lit, map.w);
        const f32 blind =
            Saturate(std::clamp(1.0f - radius - blindRadius, 0.0f, kBlindEdge) * kBlindGain) * blindness * blindColor.w;
        return Texel{Lerp(color, Rgb(blindColor), blind), map.w};
    };

    // The iris is a third of the way across, so twice its map's texels.
    Size texels = SizeOf({&iris, &sclera, &red});
    texels = {std::min(texels.width * 2, 2048u), std::min(texels.height * 2, 2048u)};
    ComposedBody out;
    out.roughness = rest.x;
    if (texels.width == 0)
        return out;
    out.albedo = MakeImage(texels.width, texels.height, true, [&](Vector2f uv) {
        const Texel t = shade(uv);
        return Vector4f{t.color.x, t.color.y, t.color.z, 1.0f};
    });
    if (look.z != rest.x)
        out.orm = MakeImage(texels.width / 2, texels.height / 2, false, [&](Vector2f uv) {
            return Vector4f{1.0f, rest.x + (look.z - rest.x) * shade(uv).iris, 0.0f, 1.0f};
        });
    out.glows = (shape.y > 0.0f || rest.y > 0.0f) && !glow.Black();
    return out;
}

// ---------------------------------------------------------------------------
// Eye shadow (graphs/vfx/actor_transparent.slang)
// ---------------------------------------------------------------------------

/// The lit sheet over the eyes: its maps, the alpha scaled.
ComposedBody ComposeSheet(const Program& program) {
    const Input albedo = program.Read(kAlbedo), rough = program.Read(kRoughness);
    const Input metal = program.Read(kMetal), ao = program.Read(kAo);
    const f32 bright = program.Value("Alpha Brightness Global"), scale = program.Value("Env Roughness Multiplier");
    ComposedBody out;
    if (const Size size = SizeOf({&albedo}); size.width != 0)
        out.albedo = MakeImage(size.width, size.height, true, [&](Vector2f uv) {
            const Vector4f v = albedo.At(uv);
            return Vector4f{v.x, v.y, v.z, Saturate(v.w * bright)};
        });
    if (const Size size = SizeOf({&rough, &metal, &ao}); size.width != 0)
        out.orm = MakeImage(size.width, size.height, false, [&](Vector2f uv) {
            return Vector4f{ao.At(uv).x, rough.At(uv).x * scale, metal.At(uv).x, 1.0f};
        });
    return out;
}

/// The hair programs whose colour is not a map's; none for the rest, the heroes'
/// armour hair among them, which is dyed as armour is.
std::optional<HairKind> HairOf(std::string_view name) {
    using Color = HairKind::Color;
    if (name == "hero_hair_high")
        return HairKind{.opacityMap = true, .brightened = true};
    if (name == "hero_hair_2uv")
        return HairKind{.twoSets = true, .opacityMap = true, .brightened = true};
    if (name == "hair_pbr_igc")
        return HairKind{.color = Color::Material, .brightened = true, .ownAo = false};
    if (name == "npc_hair_uv2Color" || name == "npc_hair_high_uv2Color")
        return HairKind{.color = Color::Sourced, .opacityMap = true};
    if (name == "npc_hair" || name == "npc_hair_high" || name == "monster_hair")
        return HairKind{.color = Color::Sourced};
    if (name.starts_with("mount_hair"))
        return HairKind{.color = Color::Material};
    return std::nullopt;
}

} // namespace

bool IsHair(const D4ModelAdapter::MaterialEntry& entry) {
    return entry.shader.find("hair") != std::string::npos || entry.shader.find("Hair") != std::string::npos;
}

std::optional<ComposedBody> ComposeBody(const D4ModelAdapter& adapter, const D4ModelAdapter::MaterialEntry& entry,
                                        MapCache& maps) {
    const std::string& name = entry.shader;
    const bool skin = name == "hero_opaque_skin" || name == "hero_opaque_alphatest_skin";
    const bool sheet = name == "actor_transparent_pbr";
    const std::optional<HairKind> hair = HairOf(name);
    if ((!skin && !sheet && !hair && name != "Hero_Eye") || !entry.material || !adapter.SharedGame())
        return std::nullopt;
    const auto shader = adapter.SharedGame()->shader(entry.shaderId);
    if (!shader || shader->passes.empty())
        return std::nullopt;
    const Program program(adapter, entry, shader->passes[0], maps);
    return skin    ? ComposeSkin(program)
           : hair  ? ComposeHair(program, *hair)
           : sheet ? ComposeSheet(program)
                   : ComposeEye(program);
}

} // namespace whiteout::flakes::io::d4_export

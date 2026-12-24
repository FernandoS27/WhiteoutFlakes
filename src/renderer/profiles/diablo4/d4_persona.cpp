#include "renderer/profiles/diablo4/d4_persona.h"

#include "io/d4/d4_player.h"

#include <whiteout/sno/d4/actor.h>
#include <whiteout/sno/d4/game.h>
#include <whiteout/sno/d4/player.h>
#include <whiteout/sno/d4/shader.h>

#include <cmath>
#include <cstring>

namespace whiteout::flakes::renderer::profiles::diablo4 {

namespace d4 = ::whiteout::sno::d4;

namespace {

constexpr i32 kSlotMarking = 228, kSlotMakeup = 230, kSlotEyeGlow = 233;

f32 FloatOfBits(u32 bits) {
    f32 f;
    std::memcpy(&f, &bits, 4);
    return f;
}

f32 Packed(const std::array<u8, 4>& c) {
    return FloatOfBits(u32(c[0]) | u32(c[1]) << 8 | u32(c[2]) << 16 | u32(c[3]) << 24);
}

// As CBActor_WriteActorParams writes an iris: the alpha stays as it is.
Vector4f Linear(const std::array<u8, 4>& c) {
    const auto unit = [](u8 b) { return f32(b) * 0.0039215689f; };
    const auto l = [&](u8 b) { return std::pow(unit(b), 2.2f); };
    return {l(c[0]), l(c[1]), l(c[2]), unit(c[3])};
}

template <class T, class Read> std::optional<T> Entry(const d4::Game& game, i32 id, Read read) {
    return id >= 0 ? read(game, game.parse(id), nullptr) : std::nullopt;
}

} // namespace

D4PersonaTexture D4PersonaTextureOf(const d4::Material& material, const d4::ShaderPass& pass, i32 slot) {
    switch (slot) {
    case kSlotMarking: {
        const auto body = d4::valueFor(material, pass, "is Body Material");
        return body && body->x == 1.0f ? D4PersonaTexture::MarkingBody : D4PersonaTexture::MarkingFace;
    }
    case kSlotMakeup:
        return D4PersonaTexture::Makeup;
    case kSlotEyeGlow:
        return D4PersonaTexture::EyeGlow;
    default:
        return D4PersonaTexture::None;
    }
}

void D4Persona::Set(u32 row, u32 lane, f32 value) {
    (&rows[row - kFirstRow].x)[lane] = value;
    lanes[row - kFirstRow] |= static_cast<u8>(1u << lane);
}

void D4Persona::Set(u32 row, const Vector4f& value) {
    rows[row - kFirstRow] = value;
    lanes[row - kFirstRow] = 0xF;
}

void D4Persona::Fill(D4CbActor& cb) const {
    for (u32 r = 0; r < kRows; ++r)
        for (u32 lane = 0; lane < 4; ++lane)
            if (lanes[r] >> lane & 1u)
                std::memcpy(&(&cb[kFirstRow + r].x)[lane], &(&rows[r].x)[lane], 4);
}

std::shared_ptr<const D4Persona> BuildD4Persona(const d4::Game& game, const d4::Actor& actor,
                                                const io::D4PlayerDesc& outfit) {
    if (actor.playerClass < 0)
        return nullptr;
    D4Persona p;
    const auto texture = [&](D4PersonaTexture t, i32 sno) { p.textures[static_cast<usize>(t)] = sno; };
    if (outfit.skin >= 0 && static_cast<usize>(outfit.skin) < actor.skinColors.size()) {
        const d4::SkinColor& s = actor.skinColors[static_cast<usize>(outfit.skin)];
        p.skinBase = s.base;
        p.Set(19, {s.hue, s.saturation, s.value, s.darken});
    }
    if (const auto h = Entry<d4::HairColor>(game, outfit.hairColor, d4::readHairColor)) {
        p.Set(8, {Packed(h->colors[0]), Packed(h->colors[1]), Packed(h->colors[2]), h->influence});
        p.Set(9, {Packed(h->colors2[0]), Packed(h->colors2[1]), Packed(h->colors2[2]), h->influence});
    }
    if (const auto entry = Entry<d4::EyeColor>(game, outfit.eyeColor, d4::readEyeColor)) {
        const d4::EyeLook& e = entry->look;
        p.Set(13, Linear(e.irisInner));
        p.Set(14, Linear(e.irisOuter));
        p.Set(15, {e.irisBrightness, e.irisRotation, e.irisRoughness, e.irisShadowIntensity});
        p.Set(16, {actor.irisSize, e.irisEmissiveStrength, e.limbusBlur, e.limbusBrightness});
        p.Set(17, {e.limbusThickness, e.scleraRednessAmount, e.scleraRednessRotation, e.scleraBrightness});
        p.Set(18, {e.scleraRoughness, e.scleraEmissiveStrength, e.pupilSize, 0.0f});
        texture(D4PersonaTexture::EyeGlow, entry->emissiveMask);
    }
    const auto shape = Entry<d4::MarkingShape>(game, outfit.marking, d4::readMarkingShape);
    if (shape) {
        p.Set(20, 2, shape->emissiveStrength);
        p.Set(20, 3, static_cast<f32>(shape->unk8da03ab));
        p.Set(24, 0, FloatOfBits(static_cast<u32>(shape->unk2ad0099) & 0xFFFFu));
        texture(D4PersonaTexture::MarkingFace, shape->maskFace);
        texture(D4PersonaTexture::MarkingBody, shape->maskBody);
    }
    const i32 paint = outfit.markingColor >= 0 ? outfit.markingColor : shape ? shape->defaultColor : -1;
    if (const auto c = Entry<d4::MarkingColor>(game, paint, d4::readMarkingColor)) {
        p.Set(20, 0, c->look.tattoo ? 1.0f : 0.0f);
        for (u32 k = 0; k < 3; ++k)
            p.Set(21 + k, c->look.paint[k]);
        p.Set(24, 1, c->look.roughness);
        p.Set(24, 2, c->look.metalness);
    }
    if (const auto m = Entry<d4::Makeup>(game, outfit.makeup, d4::readMakeup)) {
        p.Set(20, 1, m->intensity);
        p.Set(24, 3, m->roughness);
        p.Set(25, {m->metalness, 0.0f, 0.0f, 0.0f});
        texture(D4PersonaTexture::Makeup, m->texture);
    }
    for (const u8 lanes : p.lanes)
        if (lanes)
            return std::make_shared<const D4Persona>(p);
    return nullptr;
}

} // namespace whiteout::flakes::renderer::profiles::diablo4

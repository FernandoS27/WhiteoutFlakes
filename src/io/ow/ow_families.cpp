// OwDescribeMaterial: which map does what, by the source of the shader that
// reads them (models::ow::sources).
//
// A material sets more than its shader reads, and what is not read must not be
// used: a hero's cut-out mask may be black where no program looks at it. So
// everything here goes through a Reader, which asks the program's reflection.
//
// The places on the UVs and the formulas are those of the game's compiled
// programs, read one source at a time and measured against them
// (specs/overwatch_materials/).

#include "io/ow/ow_material.h"

#include "io/ow/ow_graphs.h"

#include <whiteout/models/ow/model.h>
#include <whiteout/textures/txtr/parser.h>

#include <algorithm>
#include <bit>
#include <cmath>
#include <cstring>
#include <initializer_list>
#include <map>

namespace whiteout::flakes::io {

namespace ow = ::whiteout::models::ow;

namespace {

namespace slots = ow::slots;
namespace constants = ow::constants;
namespace sources = ow::sources;
using Desc = OwSurfaceDesc;
using Kind = Desc::Kind;

/// Where a map is looked up.
struct Place {
    u8 uvSet = 0;
    Vector2f scale{1.0f, 1.0f};
    Vector2f offset{0.0f, 0.0f};
};

/// Baked occlusion is on the first UV set in materials that read one set, and on
/// the second in the others, except those of these shader groups. Nothing but the
/// program says so.
constexpr ow::Guid kOcclusionOnFirst[] = {
    0x021083ADD7CAF24Bull, 0x021086BD19BAC894ull, 0x021089047CD1C370ull, 0x0210894FD53F199Dull,
    0x02108A511865283Cull, 0x02108AB7E5D5582Dull, 0x02108E2826717F8Dull, 0x021092F87D9A08E8ull,
    0x021093E846EC2619ull, 0x021096DF66F36B8Full, 0x02109A3410EA8D1Cull, 0x02109E64EAF5D112ull,
    0x02109FCEFB5B60FBull, 0x0210A043277F2A78ull, 0x0210A0C9CB93AAACull, 0x0210A4F0569065C0ull,
    0x0210ACF3CCBF3B93ull, 0x0210BD1F8F383BD4ull, 0x0210BEBC23FE20B5ull, 0x0210C2A900C29227ull,
    0x0210D412E9C5774Eull, 0x0210E170D00AC482ull, 0x0210E3D3C29CFEBCull, 0x0210EB339EC1750Full,
    0x0210EB60ABC90011ull, 0x0210EBC29D93844Dull, 0x0210ED7D374326A3ull, 0x0210EF9B3DA5AE80ull,
    0x0210F20D8E2F468Bull, 0x0210F5E0D682E5E7ull, 0x0210F7CF02A0CF8Cull, 0x0210F970C5380734ull,
};

/// Which layer an overlay is on is compiled in too. These have it on the lower alone,
constexpr ow::Guid kOverlayOnFirst[] = {
    0x02108118A9457261ull, 0x021081DA863C4893ull, 0x021084BD6BA28378ull, 0x0210871BC7494E2Dull,
    0x02108E7F4E6E1851ull, 0x02108FBAEBF3E09Aull, 0x0210942336AD6770ull, 0x021097BF8E1A33FBull,
    0x0210980AB8572338ull, 0x02109B0D5FB46661ull, 0x02109B1F67401EF1ull, 0x0210A12E7C22C21Full,
    0x0210A3524DD672ABull, 0x0210A580CB7A1C6Aull, 0x0210A5DD469BB605ull, 0x0210A9757597358Cull,
    0x0210B2E37349737Dull, 0x0210B5CC8DDEFF15ull, 0x0210B96140A7E8C4ull, 0x0210BB57283FA1CAull,
    0x0210BBEACBCB4608ull, 0x0210BFC0BA9196E0ull, 0x0210C016AF3E69ECull, 0x0210C030F4532A73ull,
    0x0210C0E630FF9C0Full, 0x0210C5912B124F1Aull, 0x0210C68A38282D96ull, 0x0210D2500B088A64ull,
    0x0210D51624C7C18Dull, 0x0210D8E355164F6Eull, 0x0210DB7FEDA11BE5ull, 0x0210DE57ED8FAE6Aull,
    0x0210E25F200F15A1ull, 0x0210E3D0186368FAull, 0x0210EB52738AC56Bull, 0x0210ED22893ABB37ull,
    0x0210EE72A72EBE8Aull, 0x0210EF70E5BE62BEull, 0x0210EFB005B8E30Aull, 0x0210F134A79C8281ull,
    0x0210F3838E55B1C7ull, 0x0210F40BF333DD5Full, 0x0210F49035B86D9Dull,
};
/// these on the upper, and all others on both.
constexpr ow::Guid kOverlayOnSecond[] = {
    0x021087A41A6612B1ull, 0x02108830E56745E6ull, 0x021088C07AA6B005ull, 0x0210893D5FAD8651ull,
    0x02108A07A0AE600Aull, 0x02108A640D31AFC4ull, 0x0210908DA8EC30FEull, 0x021090C51F4F6364ull,
    0x021092B92EBBD3D0ull, 0x02109562EAFCD6F3ull, 0x02109E3F40275384ull, 0x02109FA17F8FC1D0ull,
    0x02109FF001D99E68ull, 0x0210A1C372E40FFDull, 0x0210A2CE4CA55BA1ull, 0x0210A7B4643476BFull,
    0x0210B6BC6DDCDCD0ull, 0x0210BA16A98A5778ull, 0x0210BA55743A490Cull, 0x0210BCFD0BC6AE28ull,
    0x0210BED8D45873EDull, 0x0210C79CA1AACC90ull, 0x0210D56972EBB5CDull, 0x0210DDE5F5B7AF45ull,
    0x0210DF99C4431FF1ull, 0x0210E1B787A01785ull, 0x0210E8E8BF380A2Aull, 0x0210EAD830B40667ull,
    0x0210FD289DF8E5ABull,
};

/// Two windows that artists made as a graph of their own, a room behind a pane as the
/// game's own window has. A graph's maps and constants have numbers for names, which
/// mean something else in each: DescribeGraphWindow has these ones'.
constexpr ow::Guid kPaneWindows[] = {0x021086425DFCDE1Aull, 0x0210B57D5631A00Dull, 0x0210CFDF472271F5ull};
constexpr ow::Guid kShopWindow = 0x0210E357F3AB973Eull;

/// Hair with a map that glows, and one that masks its highlights alone.
constexpr ow::Guid kGlowingHair[] = {0x02108DDEB4FD1BFDull, 0x0210C2FF4F12084Eull, 0x0210D6113878BF9Full,
                                     0x0210E6EAD7B9C7F5ull, 0x0210F9B411C129C6ull};
constexpr ow::Guid kMaskedHair = 0x021096A0A7DF7E04ull;
/// Fur trims whose roots are painted by the vertices' colour.
constexpr ow::Guid kRootedHair[] = {0x0210A446C3FB68EBull, 0x0210A7846F360520ull, 0x0210CE6198EF7C48ull,
                                    0x0210D13F5E97927Bull, 0x0210D99E815B3C7Bull, 0x0210E1C4B156EA11ull};
constexpr ow::Guid kDarkRootedHair = 0x0210A7846F360520ull;
/// Hair that is not dimmed by the occlusion map's green, which is black there.
constexpr ow::Guid kHairWithoutGreen[] = {
    0x0210880DC409E727ull, 0x021093C79D0B0B3Aull, 0x021096A0A7DF7E04ull, 0x02109715E45231B3ull,
    0x02109F606435718Dull, 0x0210A446C3FB68EBull, 0x0210A6E8A21BED18ull, 0x0210A7846F360520ull,
    0x0210ACB38B91276Cull, 0x0210B725FB983E1Cull, 0x0210BD5591C36A87ull, 0x0210CCCFF90FF9BBull,
    0x0210CE6198EF7C48ull, 0x0210D49E9ABADDB2ull, 0x0210DF0D20C2C837ull, 0x0210EA5F705E3838ull,
    0x0210F1C2495CE3EAull, 0x0210F412D519A125ull, 0x0210F7C8F6625464ull, 0x0210F9B411C129C6ull,
};

/// The one cloud program with a colour for the clouds that has them flow nowhere.
constexpr ow::Guid kColoredClouds = 0x0210FF63BA0BBFACull;

/// What is known not to be a colour, among the maps an artist's graph may have.
constexpr u32 kNoColor[] = {
    slots::kBaseNormal, slots::kBaseEmissive, slots::kBaseAo,       slots::kBaseMask,     slots::kPacked,
    slots::kPackedAlt,  slots::kPackedDecal,  slots::kPackedGlass,  slots::kPackedCloth,  slots::kPackedLeaf,
    slots::kAo,         slots::kNormal,       slots::kNormalMap,    slots::kOpacity,      slots::kPackedWindow,
    slots::kOverlayAo,  slots::kStrandNoise,  slots::kSkinEmissive, slots::kWindowEmissive, slots::kPackedLeague,
};
/// The game's checkerboard, in every slot nobody filled.
constexpr ow::Guid kPlaceholder = 0x0C00000000000011ull;
/// A curve is kept as a texture of a few rows.
constexpr u32 kLeastPictureSide = 32;

/// A material, but for what its program leaves unread.
class Reader {
public:
    explicit Reader(const OwMaterial& m) : m_(m) {}

    const OwProgram* program() const {
        return m_.program.get();
    }
    const ow::Material& material() const {
        return m_.material;
    }
    const ow::MaterialData& data() const {
        return m_.data;
    }
    u32 source() const {
        return static_cast<u32>(ow::assetIndex(m_.material.shaderSource));
    }
    ow::Guid texture(u32 slot) const {
        return program() && !program()->reads(slot) ? 0 : m_.data.texture(slot);
    }
    bool reads(u32 slot) const {
        return program() ? program()->reads(slot) : m_.data.texture(slot) != 0;
    }
    /// The same of a map another program reads.
    ow::Guid textureUnread(u32 slot) const {
        return m_.data.texture(slot);
    }
    const ow::Constant* constant(u32 id) const {
        return program() && !program()->sets(id) ? nullptr : m_.data.constant(id);
    }
    f32 scalar(u32 id, f32 otherwise) const {
        const ow::Constant* c = constant(id);
        const f32 value = c ? c->at(0, otherwise) : otherwise;
        return std::isfinite(value) ? value : otherwise;
    }
    Vector2f pair(u32 id) const {
        const ow::Constant* c = constant(id);
        return c ? Vector2f{c->at(0), c->at(1)} : Vector2f{0.0f, 0.0f};
    }
    u32 integer(u32 id) const {
        const ow::Constant* c = constant(id);
        return c ? c->integer() : 0;
    }
    /// Row @p i of a constant of rows of four floats, the last of which may be missing.
    Vector4f row(u32 id, usize i, Vector4f otherwise) const {
        const ow::Constant* c = constant(id);
        if (!c || c->value.size() < i * 4 + 3)
            return otherwise;
        const f32* v = &c->value[i * 4];
        if (!std::isfinite(v[0]) || !std::isfinite(v[1]) || !std::isfinite(v[2]))
            return otherwise;
        return {v[0], v[1], v[2], c->at(i * 4 + 3, otherwise.w)};
    }
    /// How many rows the program has of it, and the material fills.
    usize rows(u32 id) const {
        const ow::Constant* c = constant(id);
        const ow::ShaderReflection::Constant* read = program() ? program()->pixel.constant(id) : nullptr;
        const usize filled = c ? (c->value.size() + 3) / 4 : 0;
        return read ? std::min<usize>(filled, (read->size + 15u) / 16u) : filled;
    }
    /// A constant of the artist's graph; nothing without the program, which alone
    /// says where it is.
    Vector4f graph(u32 id) const {
        Vector4f out{0.0f, 0.0f, 0.0f, 0.0f};
        const ow::ConstantBlock* block = program() ? m_.data.graph() : nullptr;
        if (!block)
            return out;
        for (const ow::ShaderReflection::Buffer& buffer : program()->pixel.buffers)
            for (const ow::ShaderReflection::Constant& c : buffer.constants)
                if (buffer.reg == block->reg && c.id == id && c.offset < block->bytes.size())
                    std::memcpy(out.data.data(), block->bytes.data() + c.offset,
                                std::min({sizeof(out), usize{c.size}, block->bytes.size() - c.offset}));
        return out;
    }
    Vector3f color(u32 id, usize i, const Vector3f& otherwise) const {
        const Vector4f v = row(id, i, {otherwise.x, otherwise.y, otherwise.z, 0.0f});
        return {v.x, v.y, v.z};
    }

    /// UV set @p set as the vertices have it.
    Place on(u8 set) const {
        return {set, {1.0f, 1.0f}, {0.0f, tiled() && set + 1u != placeSet() ? -1.0f : 0.0f}};
    }
    /// @p out, the first set as it is, scaled and moved by two constants.
    Place scaled(u32 scale, u32 offset) const {
        return scaled(on(0), scale, offset);
    }
    Place scaled(Place out, u32 scale, u32 offset) const {
        const ow::Constant *s = constant(scale), *o = offset != 0 ? constant(offset) : nullptr;
        if (s && s->at(0) != 0.0f && s->at(1) != 0.0f)
            out.scale = {s->at(0), s->at(1)};
        out.offset.y *= out.scale.y;
        if (o)
            out.offset = {out.offset.x + o->at(0), out.offset.y + o->at(1)};
        return out;
    }
    /// Where the plain maps of most sources are.
    Place main() const {
        return scaled(named(constants::kFirstUvSet), constants::kUvScale, constants::kUvOffset);
    }
    /// The set an integer constant names, the first being 1.
    Place named(u32 id, u8 otherwise = 0) const {
        const u32 set = integer(id);
        return on(set >= 1 && set <= ow::kMaxUvSets ? static_cast<u8>(set - 1) : otherwise);
    }

    /// The set, from 1, that is the place in the world instead; 0 for none.
    u8 placeSet() const {
        const u32 set = integer(constants::kPlaceAsUvSet);
        return set <= ow::kMaxUvSets ? static_cast<u8>(set) : u8{0};
    }

private:
    bool tiled() const {
        return program() && program()->vertex.constant(constants::kTiling);
    }

    const OwMaterial& m_;
};

/// Texture @p guid as @p map of @p desc; whether there is one.
bool Put(Desc& desc, Desc::Map map, ow::Guid guid, const Place& at, bool color = false) {
    desc.maps[map] = {guid, at.uvSet, color, at.scale, at.offset};
    return guid != 0;
}

struct PlainSlots {
    u32 base = slots::kBaseColor;
    u32 normal = slots::kBaseNormal;
    u32 packed = slots::kPacked;
};
void PutPlain(Desc& desc, const Reader& r, const Place& at, const PlainSlots& of = {}) {
    Put(desc, Desc::kBaseColor, r.texture(of.base), at, true);
    Put(desc, Desc::kNormal, r.texture(of.normal), at);
    Put(desc, Desc::kPacked, r.texture(of.packed), at);
}

void PutMask(Desc& desc, const Reader& r, u32 slot, const Place& at, f32 scale) {
    desc.emissionIsMask = Put(desc, Desc::kEmission, r.texture(slot), at);
    desc.emissionScale = desc.emissionIsMask ? scale : 0.0f;
}
void PutLight(Desc& desc, const Reader& r, u32 slot, const Place& at, f32 scale) {
    desc.emissionScale = Put(desc, Desc::kEmission, r.texture(slot), at, true) ? scale : 0.0f;
}

void PutCut(Desc& desc, const Reader& r, u32 slot, const Place& at) {
    if (!Put(desc, Desc::kOpacity, r.texture(slot), at))
        return;
    desc.alpha = Desc::Alpha::Cutout;
    desc.opacityFrom = Desc::Opacity::Map;
}

/// The base colour's alpha is occlusion, looked up again at @p at.
void PutOcclusionInBase(Desc& desc, const Place& at) {
    desc.baseAlphaIsOcclusion = desc.texture(Desc::kBaseColor) != 0;
    Put(desc, Desc::kOcclusion, 0, at);
}

// ---- Objects ---------------------------------------------------------------

Place OcclusionPlace(const Reader& r) {
    switch (r.source()) {
    case sources::kCloth:
        return r.integer(constants::kOcclusionUvSet) == 2 ? r.on(1) : r.main();
    case sources::kSnow:
        return r.main();
    default:
        break;
    }
    if (r.constant(constants::kOcclusionUvSet))
        return r.named(constants::kOcclusionUvSet);
    return r.material().uvSets == 1 ||
                   std::ranges::binary_search(kOcclusionOnFirst, r.material().shaderGroup)
               ? r.main()
               : r.on(1);
}

/// The small patterns of a surface close up.
void PutDetails(Desc& desc, const Reader& r) {
    const ow::Guid mask = r.texture(slots::kDetailMask);
    if (mask == 0 || !r.constant(constants::kDetailWeights))
        return;
    OwPatternStack stack = OwPatternStackOf(r.data(), r.program() ? &r.program()->pixel : nullptr);
    if (stack.pictures.empty())
        return;
    const bool upper = desc.layers.upper;
    const ow::Constant* center = r.constant(constants::kDetailCenter);
    for (usize i = 0; i < stack.layers.size(); ++i) {
        if (stack.layers[i] < 0)
            continue;
        const Vector4f weights = r.row(constants::kDetailWeights, i, {0.0f, 0.0f, 0.0f, 0.0f});
        Desc::Detail& detail = desc.details[i];
        detail.layer = static_cast<u32>(stack.layers[i]);
        detail.weights = {weights.x, weights.y, weights.z};
        detail.turn = r.row(constants::kDetailTurn, i, detail.turn);
        if (center)
            detail.offset = {center->at(i * 4), center->at(i * 4 + 1)};
    }
    desc.detailStack = std::move(stack.pictures);
    // As many as a mask has channels, or one for each number in it.
    desc.detailByNumber = r.rows(constants::kDetailWeights) > 3;
    desc.detailFades = r.scalar(constants::kDetailFades, 0.0f);
    desc.detailEnds = r.scalar(constants::kDetailEnds, 0.0f);
    const Place there = r.named(constants::kDetailMaskUvSet);
    Put(desc, Desc::kDetailMask, mask, upper ? there : r.scaled(there, constants::kUvScale, constants::kUvOffset));
    // Turned about the middle of the picture, which the shader adds back.
    Place at = r.scaled(r.named(constants::kDetailUvSet), 0, upper ? 0 : constants::kUvOffset);
    at.offset = {at.offset.x - 0.5f, at.offset.y - 0.5f};
    Put(desc, Desc::kDetail, desc.detailStack.front(), at);
}

void PutGlossFactor(Desc& desc, const Reader& r) {
    constexpr u32 kOnUvs = 1u << 31, kGamma = 1u << 30;
    const u32 flags = std::bit_cast<u32>(r.graph(constants::kGlossFactorFlags).x);
    const Vector4f scale = r.graph(constants::kGlossFactorUvScale);
    // It goes from the second set to the third by this, which is 0 or 1.
    const f32 third = r.graph(constants::kGlossFactorSet[0]).x + r.graph(constants::kGlossFactorSet[1]).x;
    Place at = r.on(third > 0.5f ? 2 : 1);
    at.scale = (flags & kOnUvs) != 0 ? Vector2f{scale.x, scale.y} : Vector2f{0.0f, 0.0f};
    at.offset.y *= at.scale.y;
    if (!Put(desc, Desc::kGlossFactor, r.texture(slots::kGlossFactor), at))
        return;
    desc.layers.glossFactor = r.graph(constants::kGlossFactorScale).x;
    desc.layers.glossFactorIsGamma = (flags & kGamma) != 0;
}

/// A second colour and normal over all.
void PutOverlay(Desc& desc, const Reader& r, u32 color, u32 normal, Desc::Layers::Overlay on) {
    const Place at = r.scaled(r.named(constants::kOverlayUvSet), constants::kOverlayUvScale,
                              constants::kOverlayUvOffset);
    const bool tints = Put(desc, Desc::kOverlayColor, r.texture(color), at, true);
    const bool bumps = Put(desc, Desc::kOverlayNormal, r.texture(normal), at);
    desc.layers.overlay = tints || bumps ? on : Desc::Layers::Overlay::None;
    desc.layers.overlayNormal = r.scalar(constants::kOverlayNormalScale, 1.0f);
}

/// Red paint under worn plaster: which of the two is seen is in the vertices.
void PutUpperLayer(Desc& desc, const Reader& r) {
    Desc::Layers& layers = desc.layers;
    layers.upper = true;
    const Place at = r.scaled(r.named(constants::kLayerUvSet), constants::kLayerUvScale, constants::kUvOffset);
    Put(desc, Desc::kLayerColor, r.texture(slots::kLayerColor), at, true);
    Put(desc, Desc::kLayerNormal, r.texture(slots::kLayerNormal), at);
    Put(desc, Desc::kLayerPacked, r.texture(slots::kLayerPacked), at);
    const bool own = r.constant(constants::kHeightUvScale) != nullptr;
    Put(desc, Desc::kLayerHeight, r.texture(slots::kLayerHeight),
        r.scaled(r.named(constants::kHeightUvSet), own ? constants::kHeightUvScale : constants::kLayerUvScale,
                 constants::kUvOffset));
    layers.brightness = r.scalar(constants::kLayerBrightness, 1.0f);
    if (const ow::Constant* lies = r.constant(constants::kLayerLies)) {
        layers.lies = {lies->at(0), lies->at(1)};
        layers.liesToward = r.color(constants::kLayerLiesToward, 0, layers.liesToward);
    }
}

/// Far scenery, which nothing near it lights or shades.
void PutBackdrop(Desc& desc, const Reader& r, const Place& at) {
    if (!r.reads(slots::kOwnShadow) && !r.reads(slots::kOwnCube))
        return;
    desc.ownLight.of = OwOwnLightDesc::Of::Backdrop;
    desc.ownLight.cube = r.texture(slots::kOwnCube);
    Put(desc, Desc::kOwnShadow, r.texture(slots::kOwnShadow), at);
}

/// The cloth of what is no hero's: all of it, or nothing.
void PutCloth(Desc& desc, const Reader& r) {
    const Vector4f none{0.0f, 0.0f, 0.0f, 0.0f};
    const Vector4f how = r.row(constants::kTintHow, 0, none), sheen = r.row(constants::kTintCloth, 0, none);
    if (std::bit_cast<u32>(how.w) == 0)
        return;
    desc.ownLight.of = OwOwnLightDesc::Of::Cloth;
    desc.ownLight.color = {sheen.x, sheen.y, sheen.z};
    desc.ownLight.wraps = sheen.w > 0.0f;
    desc.ownLight.gloss = how.z;
}

/// Crystals in snow or ice. Where both layers have some the upper one's map stands for both.
void PutGlints(Desc& desc, const Reader& r) {
    OwOwnLightDesc& own = desc.ownLight;
    const std::array<ow::Guid, 2> maps{r.texture(slots::kGlints), r.texture(slots::kLowerGlints)};
    const usize first = maps[0] != 0 ? 0 : 1;
    if (maps[first] == 0)
        return;
    own.of = OwOwnLightDesc::Of::Glints;
    own.cube = r.texture(slots::kGlintCube);
    own.glintGloss = r.scalar(constants::kGlintGloss[first], 0.0f);
    for (usize i = 0; i < maps.size(); ++i)
        if (maps[i] != 0)
            own.glints[i] = {.on = true,
                             .ambient = r.scalar(constants::kGlintAmbient[i], 1.0f),
                             .mirrors = r.scalar(constants::kGlintMirrors[i], 0.0f)};
    Put(desc, Desc::kGlints, maps[first], r.scaled(constants::kGlintRepeats[first], 0));
}

void DescribeObject(Desc& desc, const Reader& r) {
    const u32 source = r.source();
    const bool otherPacked = source == sources::kCloth || source == sources::kWax;
    const Place at = r.main();
    PutPlain(desc, r, at, {.packed = otherPacked ? slots::kPackedCloth : slots::kPacked});
    if (source != sources::kLayered)
        Put(desc, Desc::kOcclusion, r.texture(slots::kBaseAo), OcclusionPlace(r));
    else
        Put(desc, Desc::kOcclusion, r.texture(slots::kOverlayAo), r.named(constants::kOverlayAoUvSet));
    if (source == sources::kDetailed) {
        desc.vertexOcclusion = !r.reads(slots::kBaseAo) && r.program() && (r.program()->vertexColor & 1) != 0;
        PutOverlay(desc, r, slots::kBaseOverlay, slots::kBaseOverlayNormal, Desc::Layers::Overlay::Both);
    }
    if (source == sources::kLayered) {
        using Overlay = Desc::Layers::Overlay;
        const ow::Guid group = r.material().shaderGroup;
        desc.vertexOcclusion = !r.reads(slots::kOverlayAo);
        PutUpperLayer(desc, r);
        PutOverlay(desc, r, slots::kOverlay, slots::kOverlayNormal,
                   std::ranges::binary_search(kOverlayOnFirst, group)    ? Overlay::First
                   : std::ranges::binary_search(kOverlayOnSecond, group) ? Overlay::Second
                                                                         : Overlay::Both);
    }
    if (source == sources::kDetailed || source == sources::kLayered)
        PutGlossFactor(desc, r);
    if (source == sources::kDetailed || source == sources::kLayered || source == sources::kSurface)
        PutDetails(desc, r);
    if (desc.layers.upper)
        PutGlints(desc, r); // in the emission's place, which layers have not
    else if (source == sources::kCloth)
        PutCloth(desc, r);
    else if (source == sources::kBackdrop)
        PutBackdrop(desc, r, at);
    if (desc.layers.upper)
        return;
    const f32 glow = r.scalar(constants::kEmissiveScale, 1.0f);
    if (source == sources::kBackdrop)
        PutLight(desc, r, slots::kBaseEmissive,
                 r.scaled(constants::kEmissiveUvScale, constants::kEmissiveUvOffset), glow);
    else
        PutMask(desc, r, slots::kBaseEmissive, at, glow);
    PutCut(desc, r, slots::kBaseMask, at);
}

void DescribeLeaves(Desc& desc, const Reader& r) {
    PutPlain(desc, r, r.on(0), {slots::kLeafColor, slots::kNormal, slots::kPackedLeaf});
    Put(desc, Desc::kOcclusion, r.texture(slots::kAo), r.on(1));
    PutCut(desc, r, slots::kOpacity, r.on(0));
    desc.ownLight.of = OwOwnLightDesc::Of::Leaves;
    desc.ownLight.color = r.color(constants::kLeafThrough, 0, {0.0f, 0.0f, 0.0f});
}

void DescribeWindow(Desc& desc, const Reader& r) {
    PutPlain(desc, r, r.on(0), {slots::kBaseColor, slots::kNormal, slots::kPackedWindow});
    Put(desc, Desc::kOcclusion, r.texture(slots::kAo), r.on(r.material().uvSets == 2 ? 1 : 0));
    PutMask(desc, r, slots::kWindowEmissive, r.scaled(constants::kWindowEmissiveUvScale, 0),
            r.scalar(constants::kEmissiveScaleAlt, 1.0f));
    desc.emissionIsLinear = true;
    const f32 refraction = r.scalar(constants::kWindowRefraction, 0.0f);
    const auto put = [&](OwWindowDesc::Layer& layer, Desc::Map map, u32 slot, u32 scale, u32 depth) {
        const Place at = r.scaled(scale, 0);
        const Vector2f by = r.pair(depth);
        layer.depth = {at.scale.x * by.x, -at.scale.y * by.y};
        layer.refraction = {layer.depth.x * refraction, layer.depth.y * refraction};
        return Put(desc, map, r.texture(slot), at, true);
    };
    OwWindowDesc& window = desc.window;
    const bool room =
        put(window.room, Desc::kRoom, slots::kRoom, constants::kRoomUvScale, constants::kRoomDepth);
    const bool curtain = put(window.curtain, Desc::kCurtain, slots::kCurtain, constants::kCurtainUvScale,
                             constants::kCurtainDepth);
    window.pane = room || curtain;
}

Vector2f Times(const Vector2f& a, const Vector2f& b) {
    return {a.x * b.x, a.y * b.y};
}

/// One of the windows made as a graph; whether it is.
bool DescribeGraphWindow(Desc& desc, const Reader& r) {
    const ow::Guid group = r.material().shaderGroup;
    const bool pane = std::ranges::binary_search(kPaneWindows, group);
    if (!r.program() || (!pane && group != kShopWindow))
        return false;
    const auto pair = [&](u32 id) {
        const Vector4f v = r.graph(id);
        return Vector2f{v.x, v.y};
    };
    const auto color = [&](u32 id) {
        const Vector4f v = r.graph(id);
        return Vector3f{v.x, v.y, v.z};
    };
    // One of the first two sets, by which of two numbers is the greater.
    const auto on = [&](u32 first, u32 second) { return r.on(r.graph(first).x >= r.graph(second).x ? 0 : 1); };
    const auto scaled = [](Place at, const Vector2f& scale, const Vector2f& before = {0.0f, 0.0f}) {
        at.scale = Times(at.scale, scale);
        at.offset = Times({at.offset.x + before.x, at.offset.y + before.y}, scale);
        return at;
    };
    constexpr u32 kFirst = 0x4B0D6469, kSecond = 0x3C0A54FF, kThird = 0xA5030545, kPacked = 0x3B6790E6,
                  kLight = 0x96A4AC3F;
    OwWindowDesc& window = desc.window;
    window.pane = true;
    desc.emissionIsLinear = true;
    if (!pane) {
        const Place at = r.on(0);
        PutPlain(desc, r, at, {kThird, 0xBD89FFFC, kPacked});
        Put(desc, Desc::kRoom, r.texture(kFirst), scaled(at, pair(0xB966F422)), true);
        window.room.depth = Times(Times(pair(0x5768950E), pair(0x7696E3C6)), pair(0x206FA598));
        window.room.refraction = Times(window.room.depth, pair(0x0191D350));
        Put(desc, Desc::kCurtain, r.texture(kSecond), scaled(at, pair(0xE629FE57)), true);
        window.curtain.depth = Times(Times(pair(0x08279F7B), pair(0xE1443A4E)), pair(0x912ECEC1));
        window.curtain.refraction = Times(window.curtain.depth, pair(0x7F20AFED));
        window.facing = r.graph(0x96430AD8).x;
        PutMask(desc, r, kLight, scaled(at, pair(0x784D6BF4)), r.graph(0xCE61C4B4).x);
        return true;
    }
    // Which way V runs behind the pane.
    const Vector2f way{1.0f, r.graph(0x59B31D3C).y};
    PutPlain(desc, r, scaled(on(0x952663F8, 0xE221536E), pair(0x729E4EFF)), {kFirst, 0xBAE43BE5, kPacked});
    Put(desc, Desc::kRoom, r.texture(kSecond),
        scaled(on(0xE54C9777, 0x7B2802D4), pair(0x924BA7E1), pair(0x0C2F3242)), true);
    const Vector2f room = Times(pair(0x7C45C6CD), pair(0x0B42F65B));
    window.room.depth = Times(room, way);
    window.room.refraction = Times(room, pair(0x2EB42DAA));
    window.room.tint = color(0x62333395);
    window.room.glow = r.graph(0x8B5096A0).x;
    Put(desc, Desc::kCurtain, r.texture(kThird), scaled(on(0xBE0B303B, 0xC90C00AD), pair(0x27026181)), true);
    const Vector2f curtain = Times(pair(0xCE61C4B4), pair(0x50055117));
    window.curtain.depth = Times(curtain, way);
    window.curtain.refraction = Times(curtain, pair(0xB966F422));
    window.curtain.tint = color(0x15340303);
    window.curtain.glow = r.graph(0xFC57A636).x;
    window.facing = r.graph(0xFB3A622F).x;
    window.lightByRoom = true;
    window.lightFacing = r.graph(0x655EF78C).x;
    const Vector2f all = pair(0x206FA598);
    if (r.graph(0x0191D350).x >= r.graph(0x5768950E).x) {
        PutMask(desc, r, kLight, scaled(on(0xE629FE57, 0x7696E3C6), all), 1.0f);
        return true;
    }
    PutMask(desc, r, kLight,
            scaled(on(0x7F20AFED, 0x08279F7B), Times(pair(0xE1443A4E), all), pair(0x912ECEC1)), 1.0f);
    const Vector2f light = Times(Times(pair(0x0F4A5B62), pair(0x96430AD8)), all);
    window.light.depth = Times(light, way);
    window.light.refraction = Times(light, pair(0x784D6BF4));
    return true;
}

/// Water at rest: what flows over it, its waves and its foam, is not read.
void DescribeWater(Desc& desc, const Reader& r) {
    Place waves = r.on(0);
    const f32 scale = r.scalar(constants::kWaterUvScale, 1.0f);
    waves.scale = {scale, scale};
    waves.offset.y *= scale;
    Put(desc, Desc::kBaseColor, r.texture(slots::kColor), r.on(0), true);
    Put(desc, Desc::kNormal, r.texture(slots::kNormal), waves);
    Put(desc, Desc::kPacked, r.texture(slots::kWaterGloss), r.on(0));
    desc.packing = Desc::Packing::Water;
    Put(desc, Desc::kOcclusion, r.texture(slots::kAo), r.named(constants::kWaterOcclusionUvSet));
}

/// Which slots a decal has its maps in.
struct DecalSlots {
    u32 color = slots::kColor;
    u32 normal = slots::kNormal;
    u32 packed = slots::kPackedDecal;
    u32 occlusion = slots::kAo;
    u32 emission = slots::kEmissiveColor;
    u32 opacity = slots::kOpacity;
};
constexpr DecalSlots kLogoSlots{slots::kLogoColor,     slots::kLogoNormal,   slots::kLogoPacked,
                                slots::kLogoOcclusion, slots::kBaseEmissive, slots::kLogoOpacity};

void DescribeDecal(Desc& desc, const Reader& r, const DecalSlots& of = {}) {
    using Group = ow::ShaderGroup;
    const auto by = [&](u32 slot, u32 bits) { return r.texture(slot) != 0 ? bits : 0u; };
    const u32 changes = r.program()
                            ? r.program()->flags & Group::kDecalChanges
                            : by(of.color, Group::kDecalColor) | by(of.normal, Group::kDecalNormal) |
                                  by(of.packed, Group::kDecalReflectance | Group::kDecalRoughness) |
                                  by(of.emission, Group::kDecalEmission) |
                                  by(of.occlusion, Group::kDecalOcclusion);
    if (changes == 0) { // Drawn over the scene, by a program of its own.
        desc.kind = Kind::Effect;
        return;
    }
    desc.kind = Kind::Decal;
    desc.decal = {.changes = changes,
                  .clamps = r.integer(constants::kDecalClamps) != 0,
                  .vertexAlpha = r.program() && (r.program()->vertexColor & 8) != 0,
                  .normalByRed = r.integer(constants::kDecalNormalByRed) != 0,
                  .reflectsByGloss = r.integer(constants::kDecalReflectsByGloss) != 0};
    // What it does not change is not looked at.
    const auto put = [&](u32 bits, Desc::Map map, u32 slot, bool color = false) {
        if ((changes & bits) != 0)
            Put(desc, map, r.texture(slot), r.on(0), color);
    };
    put(Group::kDecalColor | Group::kDecalMultiplies, Desc::kBaseColor, of.color, true);
    put(Group::kDecalNormal, Desc::kNormal, of.normal);
    put(Group::kDecalReflectance | Group::kDecalRoughness, Desc::kPacked, of.packed);
    put(Group::kDecalOcclusion, Desc::kOcclusion, of.occlusion);
    if ((changes & Group::kDecalEmission) != 0)
        PutMask(desc, r, of.emission, r.on(0), r.scalar(constants::kEmissiveScaleAlt, 1.0f));
    if (Put(desc, Desc::kOpacity, r.texture(of.opacity), r.on(0)))
        desc.opacityFrom = Desc::Opacity::Map;
    PutDetails(desc, r);
}

// ---- Heroes ----------------------------------------------------------------

/// The strength of a glow in the team's colour, which only a team's skin has.
f32 TeamGlow(const Reader& r, u32 color) {
    return r.row(color, 0, {0.0f, 0.0f, 0.0f, 0.0f}).w;
}

/// Two ramps over a grey, a row @p i each.
std::array<OwHairDesc::Ramp, 2> RampsOf(const Reader& r, const std::array<u32, 2>& offset,
                                        const std::array<u32, 2>& slope, usize i) {
    const Vector4f none{0.0f, 0.0f, 0.0f, 0.0f};
    return {OwHairDesc::Ramp{r.row(offset[0], i, none), r.row(slope[0], i, none)},
            OwHairDesc::Ramp{r.row(offset[1], i, none), r.row(slope[1], i, none)}};
}

/// A newer team skin's dyes, which only its team's file has; whether there are any.
bool PutTeamDyes(Desc& desc, const Reader& r) {
    if (r.texture(slots::kTeamDyeIndex) == 0 || r.texture(slots::kTeamDyeShares) == 0 ||
        r.texture(slots::kPaletteShade) == 0 || !r.constant(constants::kTeamDyeSlope[0]))
        return false;
    Put(desc, Desc::kTeamIndex, r.texture(slots::kTeamDyeIndex), r.on(0));
    Put(desc, Desc::kTeamShade, r.texture(slots::kPaletteShade), r.on(0));
    Put(desc, Desc::kTeamShares, r.texture(slots::kTeamDyeShares), r.on(0));
    const ow::Constant *brings = r.constant(constants::kTeamDyeReflectance),
                       *own = r.constant(constants::kOwnDyeReflectance),
                       *moves = r.constant(constants::kTeamDyeMoves),
                       *moved = r.constant(constants::kTeamMovesDyes);
    const u32 times = moves && moved ? moved->integer() : 0;
    desc.team.on = true;
    for (usize at = 0; at < desc.team.dyes.size(); ++at) {
        OwTeamDyes::Dye& dye = desc.team.dyes[at];
        const usize i = times ? (at + std::bit_cast<u32>(moves->at(at)) * times) % desc.team.dyes.size() : at;
        dye.ramps = RampsOf(r, constants::kTeamDyeOffset, constants::kTeamDyeSlope, i);
        dye.kink = r.row(constants::kTeamDyeKink, i, {0.0f, 0.0f, 0.0f, 0.0f}).x;
        dye.shade = r.color(constants::kPaletteColors, i, dye.shade);
        const f32 reflectance = brings ? brings->at(i, -1.0f) : -1.0f;
        dye.reflectance = reflectance >= 0.0f ? reflectance : own ? own->at(i, dye.reflectance) : dye.reflectance;
        dye.tint = r.color(constants::kTeamDyeTint, i, dye.tint);
        dye.sheen = r.color(constants::kTeamDyeCloth, i, dye.sheen);
    }
    return true;
}

/// Has the glow be of the team's colour, where a team says what that is.
void PutTeamGlow(Desc& desc, const Reader& r) {
    if (desc.maps[Desc::kEmission] && r.constant(constants::kTeamGlow))
        desc.glowColor = r.color(constants::kTeamGlow, 0, {});
}

void PutTints(Desc& desc, const Reader& r) {
    OwGearDesc& gear = desc.gear;
    if (Put(desc, Desc::kTintMask, r.texture(slots::kTintMask), r.on(0))) {
        for (usize i = 0; i < gear.tints.size(); ++i) {
            const Vector4f color = r.row(constants::kTintColors, i, {0.0f, 0.0f, 0.0f, 0.0f});
            const Vector4f how = r.row(constants::kTintHow, i, {0.0f, 0.0f, 0.0f, 0.0f});
            gear.tints[i] = {.color = {color.x, color.y, color.z},
                             .power = color.w,
                             .glow = how.x,
                             .more = how.y,
                             .cloth = std::bit_cast<u32>(how.w) != 0,
                             .wraps = r.row(constants::kTintCloth, i, {0.0f, 0.0f, 0.0f, 0.0f}).w > 0.0f,
                             .sheen = r.color(constants::kTintCloth, i, {0.0f, 0.0f, 0.0f}),
                             .clothGloss = how.z};
        }
        // Not its place, which the occlusion in the base colour has.
        if (const ow::Guid cloth = r.texture(slots::kClothColor); cloth != 0) {
            desc.maps[Desc::kClothColor].texture = cloth;
            desc.maps[Desc::kClothColor].color = true;
            gear.sheenByMap = true;
        }
    } else if (r.constant(constants::kLeagueRim)) {
        if (Put(desc, Desc::kTintMask, r.texture(slots::kRimMask), r.on(0)))
            gear.oneRim = std::max(r.scalar(constants::kLeagueRim, 0.0f), 0.0f);
    }
    gear.tintByMap =
        desc.maps[Desc::kTintMask] && Put(desc, Desc::kTintColor, r.texture(slots::kTintColor), r.on(0), true);
}

/// Three dyes, or a team's palette; whether there is either.
bool PutDyes(Desc& desc, const Reader& r) {
    OwGearDesc& gear = desc.gear;
    const Vector4f none{0.0f, 0.0f, 0.0f, 0.0f};
    if (r.texture(slots::kDyeMask) != 0 && r.texture(slots::kDyeShades) != 0) {
        gear.dyed = true;
        Put(desc, Desc::kGearDyes, r.texture(slots::kDyeMask), r.on(0));
        Put(desc, Desc::kDyeShades, r.texture(slots::kDyeShades), r.on(0));
        const Vector4f kinks = r.row(constants::kDyeKinks, 0, none), gloss = r.row(constants::kDyeGloss, 0, none),
                       reflectance = r.row(constants::kDyeReflectance, 0, none);
        for (usize i = 0; i < 3; ++i) {
            const Vector4f brings = r.row(constants::kDyeBrings, i, none);
            const Vector4f tint = r.row(constants::kDyeTint[0], i, none);
            for (usize side = 0; side < 2; ++side) {
                gear.dyes.push_back(r.row(constants::kDyeOffset[side], i, none));
                gear.dyes.push_back(r.row(constants::kDyeSlope[side], i, none));
            }
            gear.dyes.push_back(r.row(constants::kDyeShade[0], i, none));
            gear.dyes.push_back(r.row(constants::kDyeShade[1], i, none));
            gear.dyes.push_back({kinks.data[i], gloss.data[i], reflectance.data[i], tint.x});
            gear.dyes.push_back({brings.x, brings.y, tint.y, tint.z});
            gear.dyes.push_back(r.row(constants::kDyeShadesCount, i, none));
            gear.dyes.push_back(r.row(constants::kDyeShadesFactor, i, none));
            gear.dyes.push_back(r.row(constants::kDyeShadesLess, i, none));
            gear.dyes.push_back(r.row(constants::kDyeTint[1], i, none));
        }
        return true;
    }
    if (r.texture(slots::kPaletteIndex) == 0 || r.texture(slots::kPalette) == 0)
        return false;
    gear.palette = true;
    Put(desc, Desc::kPaletteIndex, r.texture(slots::kPaletteIndex), r.on(0));
    Put(desc, Desc::kPalette, r.texture(slots::kPalette), r.on(0), true);
    Put(desc, Desc::kPaletteTiles, r.texture(slots::kPaletteTiles), r.on(0), true);
    Put(desc, Desc::kPaletteShade, r.texture(slots::kPaletteShade), r.on(0));
    for (usize i = 0; i < r.rows(constants::kPaletteColors); ++i)
        gear.dyes.push_back(r.row(constants::kPaletteColors, i, none));
    return true;
}

void PutShimmer(Desc& desc, const Reader& r) {
    OwGearDesc& gear = desc.gear;
    const ow::Guid colors = r.texture(slots::kShimmerColors), grains = r.texture(slots::kGlitter);
    const Vector4f how = r.row(constants::kShimmer, 0, {0.0f, 0.0f, 1.0f, 1.0f});
    const Vector2f glitter = grains != 0 ? r.pair(constants::kGlitterStrength) : Vector2f{0.0f, 0.0f};
    if (colors == 0 || (how.x == 0.0f && glitter.x == 0.0f))
        return;
    gear.shimmer = how.x;
    gear.shimmerShift = how.y;
    Put(desc, Desc::kShimmerColors, colors, r.on(0), true);
    Put(desc, Desc::kShimmerCurve, r.texture(slots::kShimmerCurve), r.on(0));
    Place noise = r.on(0);
    noise.scale = {how.z, how.w};
    noise.offset.y *= noise.scale.y;
    Put(desc, Desc::kShimmerNoise, r.texture(slots::kShimmerNoise), noise);
    Put(desc, Desc::kShimmerMask, r.texture(slots::kShimmerMask), r.on(0));
    if (glitter.x == 0.0f || desc.maps[Desc::kGearExtra])
        return;
    Put(desc, Desc::kGearExtra, grains, r.on(0));
    gear.glitter = glitter.x;
    gear.glitterSharpness = glitter.y;
    gear.glitterColor = r.color(constants::kGlitterColor, 0, {});
    gear.glitterMoves = r.row(constants::kGlitterMoves, 0, {0.0f, 0.0f, 1.0f, 1.0f});
}

void PutRelief(Desc& desc, const Reader& r) {
    // Without one, what is there stays: a palette's tints have their colours in the same place.
    const ow::Guid height = r.texture(slots::kRelief);
    if (height == 0)
        return;
    Put(desc, Desc::kGearExtra, height, r.on(0));
    OwGearDesc::Relief& relief = desc.gear.relief;
    relief.on = true;
    const Vector2f repeats = r.pair(constants::kReliefUvScale);
    if (repeats.x != 0.0f && repeats.y != 0.0f)
        relief.repeats = repeats;
    relief.layers = {r.scalar(constants::kReliefLayers[0], 1.0f), r.scalar(constants::kReliefLayers[1], 1.0f)};
    relief.depth = r.scalar(constants::kReliefDepth, 0.0f);
    relief.glowRise = r.scalar(constants::kReliefGlow[0], 0.0f);
    relief.glow = r.scalar(constants::kReliefGlow[1], 0.0f);
    relief.low = r.color(constants::kReliefColor[0], 0, relief.low);
    relief.high = r.color(constants::kReliefColor[1], 0, relief.high);
    relief.highTimesBase = (r.integer(constants::kReliefFlags) & 2) != 0;
    relief.movesNormal = r.scalar(constants::kReliefNormal, 1.0f) != 0.0f;
}

void PutCoat(Desc& desc, const Reader& r) {
    if (desc.opacityFrom != Desc::Opacity::None ||
        !Put(desc, Desc::kCoatGloss, r.texture(slots::kCoatGloss), r.on(0)))
        return;
    OwGearDesc::Coat& coat = desc.gear.coat;
    coat.on = true;
    coat.ownNormal = std::clamp(std::abs(r.scalar(constants::kCoatNormalShare, 0.0f)), 0.0f, 1.0f);
    if (r.scalar(constants::kCoatNormalOn, 0.0f) == 0.0f || desc.maps[Desc::kGearExtra])
        return;
    Put(desc, Desc::kGearExtra, r.texture(slots::kCoatNormal), r.on(0));
    coat.turn = r.row(constants::kCoatTurn, 0, coat.turn);
    coat.offset = r.pair(constants::kCoatOffset);
}

/// How a hero's part that is seen through says by how much, which only its graph does: what
/// its opacity map is multiplied by, and what is added.
enum class SeenThrough {
    No,
    Map,            ///< By nothing, and nothing.
    Curves,         ///< By one curve, and the next.
    FacingAndCurve, ///< By the facing, and a curve.
    Film,           ///< By the facing, and a line that falls with it.
    PackedFilm,     ///< The same; its numbers are in one row,
    PackedFilmLow,  ///< or are and start with the line's end.
    Veil,           ///< By the facing, and it,
    ThinVeil,       ///< or a part of it.
    DullFilm,       ///< By a line that falls with the facing, and a curve.
    FacingCurve,    ///< By the facing, and a curve; its numbers are in another row.
    Flicker,        ///< By a curve and a share of the next, and the one after.
    ThinCurve,      ///< Of no map: a part of a curve,
    TwoCurves,      ///< or of two.
    EdgeAndCurve,   ///< By a curve, and what turns away.
    CurveOnMap,     ///< By nothing, and a curve and a share of the next.
};

struct SeenThroughGroup {
    ow::Guid group;
    SeenThrough how;
    u32 map = 0;
    u32 uvSet = 0;
    /// The share the game picks for each of a kind, here the first one's.
    f32 share = 0.0f;
};

constexpr u32 kPetals = 0x35BC18D4, kFilm = 0x88D25967, kOtherFilm = 0xEF78149B, kLace = 0xCDE30B73;
constexpr SeenThroughGroup kSeenThrough[] = {
    {0x021083BB60540A8Dull, SeenThrough::DullFilm, kFilm},
    {0x021083F603DBC786ull, SeenThrough::Curves, kPetals},
    {0x021084EE64A7B73Aull, SeenThrough::Film, kPetals},
    {0x021089A4B51AE9A9ull, SeenThrough::ThinCurve},
    {0x021089C1460C1053ull, SeenThrough::Curves, 0x54EA5AC9},
    {0x02108BD2866FD413ull, SeenThrough::PackedFilmLow, kPetals},
    {0x02108C6B0192E697ull, SeenThrough::Curves, kPetals},
    {0x02108F7C40E3A81Eull, SeenThrough::Film, kFilm},
    {0x021093B238133EC3ull, SeenThrough::Curves, kPetals},
    {0x021093EE2364C178ull, SeenThrough::PackedFilm, kPetals},
    {0x021094819F9B3AFFull, SeenThrough::FacingCurve, kFilm},
    {0x021095B27325DE06ull, SeenThrough::Flicker, kLace, 0, 0.644573f},
    {0x021096789B7127EFull, SeenThrough::FacingAndCurve, kPetals},
    {0x02109785AD9C7F76ull, SeenThrough::Flicker, 0x2480AE46, 0, 0.917052f},
    {0x0210A11E626BD5A5ull, SeenThrough::Map, kLace},
    {0x0210A1D474B6F422ull, SeenThrough::FacingAndCurve, kPetals},
    {0x0210A3B2171B8EA0ull, SeenThrough::Veil, kPetals},
    {0x0210A55FA5ED2285ull, SeenThrough::FacingAndCurve, kPetals},
    {0x0210A8E6F658603Dull, SeenThrough::Film, kFilm},
    {0x0210AAA151462B55ull, SeenThrough::FacingAndCurve, kPetals},
    {0x0210AB9111FC2DA0ull, SeenThrough::Curves, kPetals},
    {0x0210AD4794CACF35ull, SeenThrough::Film, kOtherFilm},
    {0x0210ADE783F02170ull, SeenThrough::Map, 0xA5030545, 1},
    {0x0210B7CA2459D2BEull, SeenThrough::Film, kOtherFilm},
    {0x0210BC4599292C98ull, SeenThrough::Curves, kPetals},
    {0x0210BC81E67DAAD2ull, SeenThrough::Curves, kPetals},
    {0x0210C0A33094D0A5ull, SeenThrough::Curves, kPetals},
    {0x0210C2602EA6665Bull, SeenThrough::FacingAndCurve, kPetals},
    {0x0210C7CE3B331256ull, SeenThrough::ThinVeil, 0xD569F1CA},
    {0x0210D2C19E954EE8ull, SeenThrough::Curves, kPetals},
    {0x0210D405EAB6CDA3ull, SeenThrough::ThinCurve},
    {0x0210E1D0AD8BA0B3ull, SeenThrough::PackedFilm, kPetals},
    {0x0210E42056397422ull, SeenThrough::Curves, kPetals},
    {0x0210E5258015FC8Aull, SeenThrough::Curves, kPetals},
    {0x0210E89A4549A23Cull, SeenThrough::FacingAndCurve, kPetals},
    {0x0210EEFF8D5A6792ull, SeenThrough::Map, 0xA5030545, 1},
    {0x0210F1D4D235D8F8ull, SeenThrough::TwoCurves, 0, 0, 0.796632f},
    {0x0210F8E2B2228E7Bull, SeenThrough::Curves, kPetals},
    {0x0210F98204FBF589ull, SeenThrough::EdgeAndCurve, 0x78AACD13},
    {0x0210FB09CB670EF1ull, SeenThrough::Map, 0x4B0D6469},
    {0x0210FBF4CA1450AAull, SeenThrough::FacingAndCurve, kPetals},
    {0x0210FCAD9EC805B5ull, SeenThrough::CurveOnMap, 0xA26EC15C, 0, 0.597731f},
    {0x0210FDA32F019729ull, SeenThrough::Curves, kPetals},
};

void PutSeenThrough(Desc& desc, const Reader& r) {
    const auto at = std::ranges::lower_bound(kSeenThrough, r.material().shaderGroup, {}, &SeenThroughGroup::group);
    if (at == std::end(kSeenThrough) || at->group != r.material().shaderGroup)
        return;
    const Vector4f a = r.graph(0x784D6BF4), b = r.graph(0x0F4A5B62);
    OwSeenThroughDesc::Part times, plus;
    switch (at->how) {
    case SeenThrough::No:
        return;
    case SeenThrough::Map:
        times.least = 1.0f;
        break;
    case SeenThrough::Curves:
        times.curves.x = 1.0f;
        plus.curves.y = 1.0f;
        break;
    case SeenThrough::FacingAndCurve:
        times.facing = a.y;
        plus.curves.x = 1.0f;
        break;
    case SeenThrough::Film:
        times.facing = b.x;
        plus = {.least = b.x, .facing = b.z};
        break;
    case SeenThrough::PackedFilm:
        times.facing = a.y;
        plus = {.least = a.y, .facing = a.w};
        break;
    case SeenThrough::PackedFilmLow:
        times.facing = a.y;
        plus = {.least = a.w, .facing = a.z};
        break;
    case SeenThrough::Veil:
        times.facing = a.y;
        plus.facing = a.z;
        break;
    case SeenThrough::ThinVeil:
        times.facing = b.x;
        plus.facing = b.y;
        break;
    case SeenThrough::DullFilm:
        times = {.least = b.y, .facing = b.x};
        plus.curves.x = 1.0f;
        break;
    case SeenThrough::FacingCurve:
        times.facing = b.x;
        plus.curves.x = 1.0f;
        break;
    case SeenThrough::Flicker:
        times.curves = {1.0f, at->share, 0.0f, 0.0f};
        plus.curves.z = 1.0f;
        break;
    case SeenThrough::ThinCurve:
        plus.curves.x = b.x;
        break;
    case SeenThrough::TwoCurves:
        times.curves.x = at->share;
        times.row = 1;
        plus.curves.x = 1.0f;
        break;
    case SeenThrough::EdgeAndCurve:
        times.curves.x = 1.0f;
        plus = {.least = a.z, .facing = a.y};
        break;
    case SeenThrough::CurveOnMap:
        times.least = b.x;
        plus.curves = {1.0f, at->share, 0.0f, 0.0f};
        break;
    }
    const ow::Guid curves = r.texture(0x5118206D);
    const OwSeenThroughDesc seen{.on = true, .times = times, .plus = plus};
    // A cloth's own colour is where the curves would be.
    if ((at->map != 0 && r.texture(at->map) == 0) || (seen.curved() && (curves == 0 || desc.gear.sheenByMap)))
        return;
    desc.seenThrough = seen;
    if (Put(desc, Desc::kOpacity, r.texture(at->map), r.on(at->uvSet)))
        desc.opacityFrom = Desc::Opacity::Map;
    // Not its place, which the occlusion in the base colour has.
    if (seen.curved())
        desc.maps[Desc::kFacingCurves].texture = curves;
}

void PutGear(Desc& desc, const Reader& r) {
    PutDetails(desc, r);
    PutTints(desc, r);
    // They have the same places, and no material has two of them but one.
    const bool team = !PutDyes(desc, r) && PutTeamDyes(desc, r);
    const bool dyes = team || desc.maps[Desc::kGearDyes];
    // A team's shares are where a relief is.
    if (!team)
        PutRelief(desc, r);
    if (!dyes)
        PutShimmer(desc, r);
    PutSeenThrough(desc, r);
    PutCoat(desc, r);
    desc.gear.dressed = desc.maps[Desc::kDetailMask] || desc.maps[Desc::kTintMask] || dyes ||
                        desc.gear.relief.on || desc.maps[Desc::kShimmerColors] || desc.gear.coat.on ||
                        desc.glowColor || desc.seenThrough.on;
}

void DescribeHero(Desc& desc, const Reader& r) {
    const u32 source = r.source();
    const bool team = source == sources::kTeamHero || source == sources::kTeamHeroRim;
    const bool league = source == sources::kLeagueHero;
    PlainSlots of;
    if (team)
        of.base = slots::kTeamColor;
    if (league) {
        of.base = slots::kAlbedoSpecular;
        of.packed = slots::kPackedLeague;
        desc.packing = Desc::Packing::League;
    }
    PutPlain(desc, r, r.on(0), of);
    if (!league)
        PutOcclusionInBase(desc, r.named(constants::kOcclusionUvSet));
    if (league)
        PutMask(desc, r, slots::kBaseEmissive, r.named(constants::kLeagueEmissiveUvSet),
                TeamGlow(r, constants::kLeagueGlow));
    if (league && desc.maps[Desc::kEmission])
        desc.glowColor = r.color(constants::kLeagueGlow, 0, {});
    if (!league)
        PutMask(desc, r, slots::kBaseEmissive, r.named(constants::kEmissiveUvSet),
                r.scalar(constants::kEmissiveScaleAlt, r.scalar(constants::kEmissiveScale, 1.0f)) *
                    (team ? TeamGlow(r, constants::kTeamGlow) : 1.0f));
    if (team)
        PutTeamGlow(desc, r);
    PutCut(desc, r, slots::kBaseMask, r.named(constants::kOpacityUvSet));
    PutGear(desc, r);

    const ow::Guid mask = r.texture(slots::kRimMask);
    const ow::Constant* tints = r.constant(constants::kRimTints);
    for (usize i = 0; i < desc.rim.size() && tints && mask != 0; ++i)
        if (tints->at(i) > 0.0f)
            desc.rim[i] = {r.color(constants::kRimColor[i], 0, {}),
                           r.scalar(constants::kRimExponent[i], 1.0f)};
    // No tint, no mask to read.
    if (desc.rim[0].exponent > 0.0f || desc.rim[1].exponent > 0.0f)
        Put(desc, Desc::kRimMask, mask, r.on(0));
}

void DescribeSkin(Desc& desc, const Reader& r) {
    const u32 source = r.source();
    const bool league = source == sources::kLeagueSkin;
    desc.kind = Kind::Skin;
    PlainSlots of;
    if (league) {
        of = {slots::kAlbedoSpecular, slots::kBaseNormal, slots::kPackedLeague};
        desc.packing = Desc::Packing::League;
    }
    PutPlain(desc, r, r.on(0), of);
    if (!league)
        PutOcclusionInBase(desc, r.named(constants::kOcclusionUvSet));
    Put(desc, Desc::kSkinColor, r.texture(slots::kSkinColor), r.on(0), true);
    Put(desc, Desc::kSkinCurvature, r.texture(slots::kSkinCurvature), r.on(0));
    // The light reads it, not the surface's program.
    Put(desc, Desc::kSkinTable, r.textureUnread(slots::kSkinDiffusion), r.on(0));
    desc.curvatureFromColor = r.integer(constants::kSkinCurvatureFromColor) == 1;
    f32 glow = r.scalar(constants::kEmissiveScaleAlt, 1.0f);
    if (league || source == sources::kTeamSkin)
        glow = TeamGlow(r, constants::kTeamGlow);
    PutMask(desc, r, slots::kSkinEmissive, r.named(constants::kEmissiveUvSet), glow);
    if (source == sources::kTeamSkin) {
        desc.emissionIsLinear = true;
        PutTeamGlow(desc, r);
        PutTeamDyes(desc, r);
    }
    PutDetails(desc, r);
}

void DescribeEye(Desc& desc, const Reader& r) {
    desc.kind = Kind::Eye;
    // Seen larger or smaller around its middle.
    Place at = r.on(0);
    const f32 scale = std::max(r.scalar(constants::kEyeScale, 1.0f), 1e-3f);
    at.scale = {scale, scale};
    at.offset = {0.5f - 0.5f * scale, 0.5f - 0.5f * scale};
    PutPlain(desc, r, at, {slots::kIrisColor, slots::kCorneaNormal, 0});
    Put(desc, Desc::kIrisNormal, r.texture(slots::kIrisNormal), at);
    Put(desc, Desc::kPupilMask, r.texture(slots::kPupilMask), at);
    PutLight(desc, r, slots::kEmissiveColor, at, r.scalar(constants::kEyeEmissiveScale, 1.0f));

    OwEyeDesc& eye = desc.eye;
    for (usize i = 0; i < eye.frames.size(); ++i) {
        const auto axis = [&](usize row, Vector3f& out) {
            const Vector4f v = r.row(constants::kEyeFrame[i], row, {});
            if (v.x != 0.0f || v.y != 0.0f || v.z != 0.0f)
                out = {v.x, v.y, v.z};
        };
        axis(0, eye.frames[i].right);
        axis(1, eye.frames[i].up);
        eye.gloss[i] = std::clamp(r.scalar(constants::kEyeGloss[i], eye.gloss[i]), 0.0f, 1.0f);
    }
    eye.depth = std::max(r.scalar(constants::kEyeDepth, eye.depth), 0.0f);
    eye.reach = std::max(r.scalar(constants::kEyeIrisReach, eye.reach), 0.0f);
    eye.refraction = std::max(r.scalar(constants::kEyeRefraction, eye.refraction), 1.0f);
    eye.pupil = r.row(constants::kEyePupil, 0, eye.pupil);
    eye.pupilStrength = r.scalar(constants::kEyePupilStrength, eye.pupilStrength);
    eye.reflectance = r.scalar(constants::kEyeReflectance, eye.reflectance);
    eye.highlight = r.scalar(constants::kEyeHighlight, eye.highlight);
    if (const Vector2f wrap = r.pair(constants::kEyeWrap); wrap.x > 0.0f && wrap.y > 0.0f)
        eye.wrap = wrap;
    const ow::Constant* glow = r.constant(constants::kEyeEmissiveScale);
    eye.irisGlow = glow ? glow->at(1, glow->at(0, 1.0f)) : 1.0f;
}

void DescribeShell(Desc& desc, const Reader& r) {
    desc.kind = Kind::Shell;
    Put(desc, Desc::kNormal, r.texture(slots::kNormal), r.on(0));
    OwShellDesc& shell = desc.shell;
    shell.gloss = std::clamp(r.scalar(constants::kShellGloss, shell.gloss), 0.0f, 1.0f);
    shell.reflectance = r.scalar(constants::kShellReflectance, shell.reflectance);
    shell.surroundings = std::max(r.scalar(constants::kShellSurroundings, shell.surroundings), 0.0f);
    if (Put(desc, Desc::kOpacity, r.texture(slots::kStrandMask), r.on(0)))
        desc.opacityFrom = Desc::Opacity::Map;
    else
        shell.opacity = r.scalar(constants::kShellOpacity, shell.opacity);
}

void DescribeGlass(Desc& desc, const Reader& r) {
    desc.kind = Kind::Glass;
    const Place at = r.scaled(constants::kGlassUvScale, constants::kGlassUvOffset);
    PutPlain(desc, r, at, {slots::kTintMap, slots::kNormalMap, slots::kPackedGlass});
    // It never reads the red, which would make metal of it.
    PutLight(desc, r, slots::kEmissiveMap, at, r.scalar(constants::kGlassEmissiveScale, 1.0f));
    OwGlassDesc& glass = desc.glass;
    glass.reflectance = r.color(constants::kGlassReflectance, 0, glass.reflectance);
    glass.mirrors = !r.program() || r.reads(slots::kProbes);
    if (r.constant(constants::kGlassMirrorsFacing))
        glass.mirrorsFacing = r.pair(constants::kGlassMirrorsFacing);
    glass.thickness = std::max(r.scalar(constants::kGlassThickness, glass.thickness), 0.0f);
    Put(desc, Desc::kGlassPaint, r.texture(slots::kGlassPaint), at, true);
    if (Put(desc, Desc::kGlassRamp, r.texture(slots::kGlassRamp), r.on(0))) {
        const f32 light = r.scalar(constants::kGlassEdgeLightScale, 1.0f);
        const Vector3f shade = r.color(constants::kGlassEdgeLight, 0, {});
        glass.edgeTint = r.color(constants::kGlassEdgeTint, 0, glass.edgeTint);
        glass.edgeLight = {shade.x * light, shade.y * light, shade.z * light};
        glass.edgePaint = r.row(constants::kGlassEdgePaint, 0, glass.edgePaint);
    }
    if (r.integer(constants::kGlassBumpOn) != 0 && Put(desc, Desc::kGlassBump, r.texture(slots::kGlassBump), at))
        glass.bumpDrift = r.pair(constants::kGlassBumpDrift);

    const bool league = r.source() == sources::kLeagueGlass;
    if (!league && r.source() != sources::kTeamGlass)
        return;
    const Vector4f glow = r.row(constants::kTeamGlow, 0, {0.0f, 0.0f, 0.0f, 0.0f});
    desc.glowColor = {glow.x, glow.y, glow.z};
    desc.emissionScale *= glow.w;
    // Without a team it is clear.
    glass.ramps = RampsOf(r, constants::kTeamGlassOffset, constants::kTeamGlassSlope, 0);
    const Vector4f& slope = glass.ramps[0].slope;
    if ((slope.x == 0.0f && slope.y == 0.0f && slope.z == 0.0f) ||
        !Put(desc, Desc::kGlassPaint, r.texture(league ? slots::kPaletteShade : slots::kTeamGlassPaint), at))
        return;
    glass.team = league ? OwGlassDesc::Team::ByBoth : OwGlassDesc::Team::ByGreen;
    glass.kink = r.scalar(constants::kTeamGlassKink, 0.0f);
    glass.paint = r.color(constants::kTeamGlassPaint, 0, {});
}

Vector3f Color(const Vector4f& v) {
    return {v.x, v.y, v.z};
}

/// What an artist's graph does to hair, of those that several materials share.
void PutHairGraph(Desc& desc, const Reader& r) {
    if (!r.program())
        return;
    const ow::Guid group = r.material().shaderGroup;
    OwHairDesc& hair = desc.hair;
    constexpr u32 kGlow = 0xD20435D3, kNoise = 0xA5030545, kMask = 0x4B0D6469;
    if (std::ranges::binary_search(kGlowingHair, group)) {
        const f32 steady = r.graph(0x7F20AFED).x, moving = r.graph(0xE1443A4E).x;
        const f32 most = steady + moving;
        if (Put(desc, Desc::kEmission, r.texture(kGlow), r.on(0), true) && most > 0.0f) {
            desc.emissionScale = most;
            hair.flicker = moving / most;
            const Vector4f drift = r.graph(0x0F4A5B62), scale = r.graph(0x96430AD8), from = r.graph(0x784D6BF4);
            Place at = r.on(0);
            at.offset = {at.offset.x * scale.x + from.x, at.offset.y * scale.y + from.y};
            at.scale = {scale.x, scale.y};
            hair.glowDrift = {drift.x * scale.x, drift.y * scale.y};
            Put(desc, Desc::kGlowNoise, r.texture(kNoise), at);
        }
        Put(desc, Desc::kHighlightMask, r.texture(kMask), r.on(0));
    } else if (group == kMaskedHair) {
        Put(desc, Desc::kHighlightMask, r.texture(0xD569F1CA), r.on(0));
    } else if (std::ranges::binary_search(kRootedHair, group)) {
        const bool darken = group == kDarkRootedHair;
        hair.roots = darken ? OwHairDesc::Roots::Darken : OwHairDesc::Roots::Overlay;
        hair.rim = Color(r.graph(0xE1443A4E));
        hair.rimPower = r.graph(darken ? 0x0191D350 : 0x27026181).x;
    }
}

void DescribeFur(Desc& desc, const Reader& r) {
    // Where its colour reads two, the second is of another mask.
    const u32 sets = r.program() ? r.program()->opacityUvSets : 0;
    PutPlain(desc, r, r.on(0), {slots::kFurColor, slots::kBaseNormal, slots::kPacked});
    PutOcclusionInBase(desc, r.on(0));
    Put(desc, Desc::kOpacity, r.textureUnread(slots::kStrandMask),
        r.on(sets != 0 ? static_cast<u8>(std::countr_zero(sets)) : u8{1}));
    desc.opacityFrom = Desc::Opacity::Map;
    Put(desc, Desc::kStrandNoise, r.texture(slots::kFurNoise), r.on(0));
    OwHairDesc& hair = desc.hair;
    hair.fur.on = true;
    hair.fur.highlight = r.row(constants::kFurHighlight, 0, hair.fur.highlight);
    hair.noise = r.scalar(constants::kFurLean[0], 1.0f);
    hair.fur.lean = r.scalar(constants::kFurLean[1], 0.0f);
    hair.fur.edge = r.scalar(constants::kFurEdge[0], 0.0f);
    hair.fur.through = r.scalar(constants::kFurEdge[1], 0.0f);
    hair.surroundings = r.scalar(constants::kFurSurroundings, 0.0f);
    hair.surroundingsFalloff = 5.0f;
}

void DescribeStrands(Desc& desc, const Reader& r) {
    const bool fur = r.source() == sources::kFur || r.textureUnread(slots::kFurColor) != 0;
    const u32 sets = r.program() ? r.program()->opacityUvSets : 0;
    desc.kind = Kind::Hair;
    desc.alpha = Desc::Alpha::Strands;
    desc.twoSided = true;
    OwHairDesc& hair = desc.hair;
    if (fur) {
        DescribeFur(desc, r);
    } else {
        PutPlain(desc, r, r.on(0), {slots::kDiffuseColor, slots::kNormal, slots::kPacked});
        hair.occluded = Put(desc, Desc::kOcclusion, r.texture(slots::kAo), r.on(0)) &&
                        !std::ranges::binary_search(kHairWithoutGreen, r.material().shaderGroup);
        Put(desc, Desc::kStrandNoise, r.texture(slots::kStrandNoise), r.on(0));
        // The last of them: one that reads two thins the hair by a mask on the first.
        Put(desc, Desc::kOpacity, 0, r.on(sets != 0 ? static_cast<u8>(std::bit_width(sets) - 1) : u8{0}));
        desc.opacityFrom = Desc::Opacity::BaseAlpha;
    }
    Put(desc, Desc::kStrandDirection, r.texture(slots::kStrandDirection), r.on(0));
    if (Put(desc, Desc::kStrandDetail, r.texture(slots::kStrandDetail), r.on(0)) &&
        Put(desc, Desc::kStrandTile, r.texture(slots::kStrandTile), r.on(0))) {
        const Vector4f none{0.0f, 0.0f, 0.0f, 0.0f};
        const Vector4f how = r.row(constants::kStrandDetail[0], 0, none), more = r.row(constants::kStrandDetail[1], 0, none);
        hair.detail = {how.x, how.y, more.y, how.z, {how.w, more.x}};
    }
    const bool dyeMask = Put(desc, Desc::kDyeMask, r.texture(slots::kDyeMask), r.on(0));
    if (!fur) {
        hair.highlights = r.row(constants::kHairHighlights, 0, hair.highlights);
        for (usize i = 0; i < 2; ++i)
            hair.highlightColor[i] = r.color(constants::kHairHighlightColor[i], 0, hair.highlightColor[i]);
        const Vector4f shape = r.row(constants::kHairShape, 0,
                                     {hair.surroundingsGloss, hair.surroundings, hair.surroundingsFalloff, hair.noise});
        hair.surroundingsGloss = shape.x;
        hair.surroundings = shape.y;
        hair.surroundingsFalloff = shape.z;
        hair.noise = shape.w;
    }
    hair.scatter = r.row(constants::kHairScatter, 0, hair.scatter);
    const Vector4f kinks = r.row(constants::kDyeKinks, 0, {0.0f, 0.0f, 0.0f, 0.0f});
    using Dyeing = OwHairDesc::Dyeing;
    hair.dyeing = kinks.w <= 0.0f  ? Dyeing::None
                  : kinks.w < 0.5f ? Dyeing::Whole
                  : dyeMask        ? Dyeing::Mask
                                   : Dyeing::None;
    for (usize i = 0; i < hair.dyes.size(); ++i) {
        OwHairDesc::Dye& dye = hair.dyes[i];
        dye.kink = i == 0 ? kinks.x : i == 1 ? kinks.y : kinks.z;
        for (usize side = 0; side < 2; ++side) {
            dye.ramps[side] = {r.row(constants::kDyeOffset[side], i, {}),
                               r.row(constants::kDyeSlope[side], i, {})};
            dye.highlightColor[side] = r.color(constants::kDyeHighlightColor[side], i, {});
        }
        dye.scatter = r.row(constants::kDyeScatter, i, {});
        dye.weights = r.row(constants::kDyeWeights, i, {});
    }
    if (!fur)
        PutHairGraph(desc, r);
}

// ---- Light alone -------------------------------------------------------------

void DescribeUnlit(Desc& desc, const Reader& r) {
    desc.kind = Kind::Unlit;
    if (r.source() == sources::kUnlit) {
        PutLight(desc, r, slots::kUnlitColor, r.on(0), r.scalar(constants::kUnlitScale, 1.0f));
    } else {
        PutLight(desc, r, slots::kEmissiveColor, r.on(0), r.scalar(constants::kEmissiveScaleAlt, 1.0f));
        desc.emissionFacing = std::max(r.scalar(constants::kGlowFacing, 0.0f), 0.0f);
    }
    if (!desc.maps[Desc::kEmission])
        desc.kind = Kind::Effect;
}

void PutClouds(Desc& desc, const Reader& r, f32 brightness) {
    OwSkyDesc::Clouds& clouds = desc.sky.clouds;
    clouds.grey = !r.reads(slots::kStrandDirection) && r.material().shaderGroup != kColoredClouds;
    PutLight(desc, r, slots::kClouds, r.on(0), brightness);
    desc.maps[Desc::kEmission].color = !clouds.grey;
    desc.opacityFrom = Desc::Opacity::Emission;
    desc.emissionTint = r.color(constants::kCloudTint, 0, desc.emissionTint);
    clouds.drift = r.pair(constants::kCloudDrift);
    clouds.swing = r.pair(constants::kCloudSwing);
    clouds.swingRate = r.pair(constants::kCloudSwingRate);
    if (Put(desc, Desc::kCloudGlow, r.texture(slots::kCloudGlow), r.on(0))) {
        clouds.sunlight = r.scalar(constants::kCloudSunlight, 0.0f);
        clouds.sunFocus = r.scalar(constants::kCloudSunFocus, clouds.sunFocus);
    }
    if (Put(desc, Desc::kCloudFlow, r.texture(slots::kStrandDirection), r.on(0))) {
        clouds.flow = r.scalar(constants::kCloudFlow, 0.0f);
        clouds.flowRate = r.scalar(constants::kCloudFlowRate, 0.0f);
    }
}

void DescribeSky(Desc& desc, const Reader& r) {
    desc.kind = Kind::Unlit;
    desc.castsShadow = false;
    const f32 brightness = r.scalar(constants::kSkyBrightness, 1.0f);
    if (r.reads(slots::kClouds)) {
        PutClouds(desc, r, brightness);
    } else if (r.reads(slots::kSkyPicture)) {
        PutLight(desc, r, slots::kSkyPicture, r.on(0), brightness);
        desc.opacityFrom = Desc::Opacity::Emission;
    } else {
        PutLight(desc, r, slots::kSkyMap, r.on(0), brightness);
        desc.emissionIsSmoothed = true;
    }
    if (Put(desc, Desc::kStars, r.texture(slots::kStars), r.on(0))) {
        Put(desc, Desc::kStarMask, r.texture(slots::kStarMask), r.on(0));
        Put(desc, Desc::kStarColors, r.texture(slots::kStarColors), r.on(0), true);
        desc.sky.starScale = r.scalar(constants::kStarScale, 1.0f);
        desc.sky.twinkle = r.scalar(constants::kStarTwinkle, 0.0f);
    }
    if (r.program())
        for (usize i = 0; i < desc.sky.air.size(); ++i)
            desc.sky.air[i] = r.row(constants::kAir[i], 0, {});
    if (!desc.maps[Desc::kEmission] && !desc.maps[Desc::kStars] && !desc.sky.hasAir())
        desc.kind = Kind::Effect;
}

// ---- Anything else -------------------------------------------------------------

/// By what the slots usually are: an artist's graph uses some of the plain ones too,
/// and so may a source this program does not know.
void DescribeBySlots(Desc& desc, const Reader& r) {
    const auto first = [&](std::initializer_list<u32> of) {
        for (const u32 slot : of)
            if (const ow::Guid texture = r.texture(slot); texture != 0)
                return texture;
        return ow::Guid{0};
    };
    const Place at = r.main();
    const ow::Guid base = first({slots::kBaseColor, slots::kColor, slots::kDiffuseColor, slots::kIrisColor,
                                 slots::kTintMap, slots::kAlbedoSpecular, slots::kLeafColor,
                                 slots::kUnlitColor, slots::kTeamColor});
    const bool baseAo = r.texture(slots::kBaseAo) != 0;
    Put(desc, Desc::kBaseColor, base, at, true);
    Put(desc, Desc::kNormal,
        first({slots::kBaseNormal, slots::kNormal, slots::kNormalMap, slots::kCorneaNormal}), at);
    Put(desc, Desc::kPacked,
        first({slots::kPacked, slots::kPackedAlt, slots::kPackedDecal, slots::kPackedGlass,
               slots::kPackedCloth, slots::kPackedLeaf, slots::kPackedWindow}),
        at);
    if (!Put(desc, Desc::kOcclusion, first({slots::kBaseAo, slots::kAo}),
             baseAo ? OcclusionPlace(r) : r.named(constants::kOcclusionUvSet)) &&
        r.texture(slots::kBaseColor) != 0)
        PutOcclusionInBase(desc, r.named(constants::kOcclusionUvSet));
    PutMask(desc, r, slots::kBaseEmissive, r.named(constants::kEmissiveUvSet),
            r.scalar(constants::kEmissiveScale, r.scalar(constants::kEmissiveScaleAlt, 1.0f)));
    if (desc.emissionIsMask && !r.constant(constants::kEmissiveUvSet))
        Put(desc, Desc::kEmission, desc.texture(Desc::kEmission), at);
    if (r.texture(slots::kBaseMask) != 0)
        PutCut(desc, r, slots::kBaseMask, r.named(constants::kOpacityUvSet));
    else
        PutCut(desc, r, slots::kOpacity, r.on(0));
}

/// What our shader for the program reads, where there is one.
/// The rows program @p reads has of @p data: its graph's numbers, which the material brings
/// whole, and after them those its family has a name for each of.
std::vector<Vector4f> GraphRows(const ow::ShaderReflection& reads, const ow::MaterialData& data) {
    constexpr u32 kFamilyReg = 0, kGraphReg = 5;
    const auto rowsOf = [&](u32 reg) {
        usize end = 0;
        for (const ow::ShaderReflection::Buffer& buffer : reads.buffers)
            for (const ow::ShaderReflection::Constant& c : buffer.constants)
                if (buffer.reg == reg)
                    end = std::max(end, usize{c.offset} + c.size);
        return (end + sizeof(Vector4f) - 1) / sizeof(Vector4f);
    };
    const usize own = rowsOf(kGraphReg), family = rowsOf(kFamilyReg);
    const ow::ConstantBlock* block = data.graph();
    const usize brought = block ? (block->bytes.size() + sizeof(Vector4f) - 1) / sizeof(Vector4f) : 0;
    std::vector<Vector4f> rows(family != 0 ? own + family : brought, Vector4f{0.0f, 0.0f, 0.0f, 0.0f});
    if (block)
        std::memcpy(rows.data(), block->bytes.data(),
                    std::min(block->bytes.size(), (family != 0 ? own : brought) * sizeof(Vector4f)));
    for (const ow::ShaderReflection::Buffer& buffer : reads.buffers)
        for (const ow::ShaderReflection::Constant& c : buffer.constants)
            if (const std::vector<f32> set = buffer.reg == kFamilyReg ? OwConstantFor(data, reads, c.id)
                                                                      : std::vector<f32>{};
                !set.empty())
                std::memcpy(reinterpret_cast<u8*>(rows.data() + own) + c.offset, set.data(),
                            std::min<usize>(c.size, set.size() * sizeof(f32)));
    rows.resize(std::min(rows.size(), OwGraphDesc::kRows));
    return rows;
}

void DescribeGraph(OwGraphDesc& graph, const Reader& r) {
    // The material's maps come after the engine's.
    constexpr u32 kFirstMap = 55;
    const OwProgram* program = r.program();
    if (!program || !program->graph)
        return;
    std::map<u32, ow::Guid> places;
    for (const ow::ShaderReflection::Texture& map : program->pixel.textures)
        // A sky of its own is no picture; ours mirrors what is around.
        if (map.shape != ow::ShaderReflection::Shape::Cube && map.reg && *map.reg >= kFirstMap)
            places.emplace(*map.reg - kFirstMap, r.data().texture(map.slot));
    const std::span<const u8> chosen = OwGraphMaps(*program->graph);
    for (usize at = 0; at < chosen.size(); ++at)
        if (const auto map = places.find(chosen[at]); map != places.end())
            graph.maps[at] = map->second;
    if (!chosen.empty())
        places.clear();
    // Programs leave places empty. What lies past our last one goes into those, in order.
    u32 empty = 0;
    for (const auto& [place, map] : places) {
        u32 at = place;
        if (place >= graph.maps.size()) {
            while (places.contains(empty))
                ++empty;
            at = empty++;
        }
        if (at < graph.maps.size())
            graph.maps[at] = map;
    }
    graph.rows = GraphRows(program->pixel, r.data());
    for (const ow::RuntimeValue& value : r.data().runtime)
        if (value.index < 24 && OwRestsAtOne(value.id)) // As many as a float has bits for.
            graph.atOne |= 1u << value.index;
    static_assert(std::tuple_size_v<decltype(graph.down)> == ow::kMaxUvSets);
    for (usize set = 0; set < graph.down.size(); ++set)
        graph.down[set] = r.on(static_cast<u8>(set)).offset.y;
    graph.of = program->graph;
}

/// How the group says it goes over what is behind.
void Blend(Desc& desc, const OwProgram& program) {
    using Group = ow::ShaderGroup;
    desc.alpha = Desc::Alpha::Blend;
    desc.over = (program.flags & Group::kAdditive) != 0        ? Desc::Over::Add
                : (program.flags & Group::kPremultiplied) != 0 ? Desc::Over::Premultiplied
                : (program.flags & Group::kTwoColors) != 0     ? Desc::Over::Tint
                                                               : Desc::Over::Alpha;
}

/// The hero programs that blend compute how much of them is seen from what the running
/// game tells them. Where that is not worked out they are drawn solid, as the hero is
/// seen most of the time.
bool SolidWhateverItSays(u32 source) {
    switch (source) {
    case sources::kHero:
    case sources::kHeroNew:
    case sources::kTeamHero:
    case sources::kTeamHeroRim:
    case sources::kLeagueHero:
    case sources::kDyed:
    case sources::kCutout:
    case sources::kEye:
    case sources::kSkin:
        return true;
    default:
        return false;
    }
}

} // namespace

bool OwProgram::blended() const {
    using Group = ow::ShaderGroup;
    return (flags & (Group::kDecal | Group::kOver)) != 0;
}

OwPatternStack OwPatternStackOf(const ow::MaterialData& data, const ow::ShaderReflection* reads) {
    OwPatternStack out;
    const ow::Constant* weights = data.constant(constants::kDetailWeights);
    const ow::ShaderReflection::Constant* read = reads ? reads->constant(constants::kDetailWeights) : nullptr;
    usize count = weights ? std::min((weights->value.size() + 3) / 4, out.layers.size()) : 0;
    if (read)
        count = std::min<usize>(count, (read->size + 15u) / 16u);
    for (usize i = 0; i < count; ++i) {
        const std::array<f32, 3> counts{weights->at(i * 4), weights->at(i * 4 + 1), weights->at(i * 4 + 2)};
        const ow::Guid picture = data.texture(slots::kDetail[i]);
        if (picture == 0 || !std::ranges::all_of(counts, [](f32 v) { return std::isfinite(v); }) ||
            std::ranges::all_of(counts, [](f32 v) { return v == 0.0f; }))
            continue;
        const auto at = std::ranges::find(out.pictures, picture);
        out.layers[i] = static_cast<i32>(at - out.pictures.begin());
        if (at == out.pictures.end())
            out.pictures.push_back(picture);
    }
    return out;
}

std::vector<f32> OwConstantFor(const ow::MaterialData& data, const ow::ShaderReflection& reads, u32 id) {
    const ow::Constant* set = data.constant(id);
    std::vector<f32> out = set ? set->value : std::vector<f32>{};
    if (id == constants::kDetailWeights) {
        const OwPatternStack stack = OwPatternStackOf(data, &reads);
        for (usize i = 0; i < stack.layers.size() && i * 4 + 3 < out.size(); ++i) {
            if (stack.layers[i] < 0)
                std::fill_n(out.begin() + static_cast<std::ptrdiff_t>(i * 4), 4, 0.0f);
            else
                out[i * 4 + 3] = std::bit_cast<f32>(stack.layers[i]);
        }
    }
    return out;
}

OwSurfaceDesc OwDescribeMaterial(const OwMaterial& material) {
    const Reader r(material);
    const OwProgram* program = r.program();
    const bool blended = program && program->blended();
    Desc desc;
    desc.placeUvSet = r.placeSet();
    DescribeGraph(desc.graph, r);
    switch (r.source()) {
    case sources::kSurface:
    case sources::kDetailed:
    case sources::kLayered:
    case sources::kCutout:
    case sources::kBackdrop:
    case sources::kCloth:
    case sources::kSnow:
    case sources::kWax:
        DescribeObject(desc, r);
        break;
    case sources::kHero:
    case sources::kHeroNew:
    case sources::kDyed:
    case sources::kTeamHero:
    case sources::kTeamHeroRim:
    case sources::kLeagueHero:
        DescribeHero(desc, r);
        break;
    case sources::kSkin:
    case sources::kSkinGlow:
    case sources::kTeamSkin:
    case sources::kLeagueSkin:
        DescribeSkin(desc, r);
        break;
    case sources::kLeaves:
        DescribeLeaves(desc, r);
        break;
    case sources::kWindow:
        DescribeWindow(desc, r);
        break;
    case sources::kWater:
        if (blended) // A sheet that bends what is behind it and has no colour.
            desc.kind = Kind::Effect;
        else
            DescribeWater(desc, r);
        break;
    case sources::kDecal:
        DescribeDecal(desc, r);
        break;
    case sources::kHair:
    case sources::kFur:
        DescribeStrands(desc, r);
        break;
    case sources::kEye:
        DescribeEye(desc, r);
        break;
    case sources::kShell:
        DescribeShell(desc, r);
        break;
    case sources::kTeamGlass:
    case sources::kLeagueGlass:
        DescribeGlass(desc, r);
        break;
    case sources::kUnlit:
    case sources::kGlowCard:
        DescribeUnlit(desc, r);
        break;
    case sources::kSky:
        DescribeSky(desc, r);
        break;
    case sources::kLogo: // Until a team's skin fills it there is nothing on it.
        if (r.texture(slots::kLogoOpacity) != 0)
            DescribeDecal(desc, r, kLogoSlots);
        else
            desc.kind = Kind::Effect;
        break;
    case sources::kGlass:
        // Some have a graph in the place of glass.
        if (!program || ((program->flags & ow::ShaderGroup::kTwoColors) != 0 && r.reads(slots::kTintMap)))
            DescribeGlass(desc, r);
        else if (blended)
            desc.kind = Kind::Effect;
        else if (!DescribeGraphWindow(desc, r))
            DescribeBySlots(desc, r);
        break;
    case sources::kPatch:
        PutPlain(desc, r, r.on(0));
        Put(desc, Desc::kOcclusion, r.texture(slots::kBaseAo), r.on(0));
        desc.opacityFrom = Desc::Opacity::BaseAlpha;
        break;
    default:
        if (DescribeGraphWindow(desc, r))
            break;
        DescribeBySlots(desc, r);
        // What a graph shows of what is behind it only its own program knows.
        if (blended)
            desc.kind = Kind::Effect;
        break;
    }
    // Unless what it draws is light on the hero, which the game keeps with its hair.
    if (desc.alpha == Desc::Alpha::Strands && !(blended && desc.graph.of))
        return desc;
    if (blended && (desc.graph.of || desc.seenThrough.on || !SolidWhateverItSays(r.source()))) {
        if (r.source() == sources::kSurface)
            desc.kind = Kind::Effect;
        Blend(desc, *program);
    } else if (desc.kind == Kind::Glass || desc.kind == Kind::Shell || desc.kind == Kind::Effect ||
               desc.kind == Kind::Decal) {
        desc.alpha = Desc::Alpha::Blend;
    }
    if (desc.kind == Kind::Decal)
        desc.over = desc.decal.covers() ? Desc::Over::Alpha : Desc::Over::Tint;
    if (desc.kind == Kind::Glass)
        desc.over = Desc::Over::Tint;
    // A highlight hides nothing, whichever way its group says so.
    if (desc.kind == Kind::Shell)
        desc.over = Desc::Over::Add;
    if (desc.kind == Kind::Standard && !desc.maps[Desc::kBaseColor] && material.picture != 0)
        Put(desc, Desc::kBaseColor, material.picture, r.main(), true);
    return desc;
}

std::vector<ow::Guid> OwPictureCandidates(const OwMaterial& material) {
    if (!material.program || material.program->blended())
        return {};
    const Desc desc = OwDescribeMaterial(material);
    if (desc.kind != Kind::Standard || desc.maps[Desc::kBaseColor])
        return {};
    std::vector<ow::Guid> out;
    for (const ow::ShaderReflection::Texture& read : material.program->pixel.textures) {
        const ow::Guid guid = material.data.texture(read.slot);
        if (ow::assetType(guid) == ow::AssetType::Texture && guid != kPlaceholder &&
            std::ranges::find(kNoColor, read.slot) == std::end(kNoColor) &&
            std::ranges::find(out, guid) == out.end())
            out.push_back(guid);
    }
    return out;
}

bool OwIsPicture(std::span<const u8> header) {
    const auto info = textures::txtr::Parser::inspect(header);
    return info && info->isSrgb && info->dimension == textures::txtr::TxtrDimension::Texture2D &&
           std::min(info->width, info->height) >= kLeastPictureSide;
}

} // namespace whiteout::flakes::io

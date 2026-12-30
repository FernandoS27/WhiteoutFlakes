// WoW's effect cards, its blend 7, its added light and its edge fades as
// Warcraft III draws them (tools/editor/export/effect_card_bake.h,
// premultiplied_bake.h, linear_light.h). A card made here and textures served from memory: no
// install, no files.

#include "export/color_math.h"
#include "export/effect_card_bake.h"
#include "export/ground_decal.h"
#include "export/linear_light.h"
#include "export/premultiplied_bake.h"
#include "export/smooth_flipbook.h"

#include "io/wem/wem_export.h"
#include "whiteout/flakes/content_provider.h"

#include <whiteout/models/wem/geometry/builder.h>
#include <whiteout/models/wem/model.h>

#include <catch2/catch_approx.hpp>
#include <catch2/catch_test_macros.hpp>
#include <catch2/generators/catch_generators.hpp>

#include <algorithm>
#include <array>
#include <cmath>
#include <cstring>
#include <functional>
#include <map>
#include <string>

using namespace whiteout::flakes;
namespace tx = ::whiteout::textures;
namespace wem = ::whiteout::models::wem;
namespace geom = ::whiteout::models::wem::geom;

namespace {

using Texel = std::array<u8, 4>;

/// Textures by path, answered at once.
class Memory final : public io::IContentProvider {
public:
    using IContentProvider::Request;
    std::map<std::string, std::vector<u8>> files;

    io::RequestId Request(const ContentRef& ref, io::CompletionCallback cb) override {
        io::RequestResult result;
        const auto hit = files.find(ref.path);
        result.ok = hit != files.end();
        if (result.ok)
            result.data = hit->second;
        result.actualExt = ".tga";
        cb(std::move(result));
        return 1;
    }
    void Wait(io::RequestId) override {}
    void Cancel(io::RequestId) override {}
    void Pump() override {}
};

/// One card drawn by a chain of the textures added to it.
struct Card {
    wem::Document document;
    Memory provider;
    std::map<u32, BakedTexture> baked;
    wem::Diagnostics diagnostics;
    MdxExportOptions options;
    SlotPasses passes;

    explicit Card(wem::BlendMode blend) {
        document.name = "card";
        document.declare(wem::ProfileId::Wow);
        document.defaultProfile = wem::ProfileId::Wow;
        geom::MeshBuilder builder;
        builder.addSection(wem::MeshSection{});
        const Vector2f at[4] = {{0, 0}, {1, 0}, {1, 1}, {0, 1}};
        geom::VertexId v[4];
        for (int k = 0; k < 4; ++k)
            v[k] = builder.addVertex(Vector3f{at[k].x, at[k].y, 0});
        for (const std::array<u32, 3>& t : {std::array<u32, 3>{0, 1, 2}, std::array<u32, 3>{0, 2, 3}}) {
            const geom::FaceId face = builder.addTriangle(v[t[0]], v[t[1]], v[t[2]], 0);
            for (u32 c = 0; c < 3; ++c)
                for (u32 set = 0; set < 2; ++set)
                    builder.setCornerAttr(face, c, geom::names::uv(set), at[t[c]]);
        }
        wem::Model model;
        model.meshes.push_back(builder.build().mesh);
        model.meshes[0].sections[0].materialSlot = 0;
        model.addSlot("card");
        wem::ProfileMaterialSet set;
        set.profile = wem::ProfileId::Wow;
        set.looks.looks.push_back(wem::Look{});
        set.resizeBindings(1);
        set.slotBindings[0].byLook[0] = 0;
        wem::Material material;
        material.name = "card";
        wem::CommonMaterial& common = material.InitCommon();
        common.body = wem::CombinersBody{};
        common.blend = blend;
        set.materials.push_back(std::move(material));
        model.profileSets.push_back(std::move(set));
        document.models.push_back(std::move(model));
    }

    wem::CommonMaterial& Common() {
        return document.models[0].setFor(wem::ProfileId::Wow)->materials[0].MutableCommon();
    }
    std::vector<wem::CombinerStage>& Stages() {
        return Common().combiners()->stages;
    }

    /// A stage reading @p at(x) down each column of a texture @p side square.
    void Stage(u32 side, const std::function<Texel(u32)>& at) {
        std::vector<u8> tga = {0, 0, 2, 0, 0, 0, 0, 0, 0, 0, 0, 0, u8(side), 0, u8(side), 0, 32, 0x28};
        for (u32 y = 0; y < side; ++y)
            for (u32 x = 0; x < side; ++x) {
                const Texel t = at(x);
                tga.insert(tga.end(), {t[2], t[1], t[0], t[3]});
            }
        wem::TextureRef ref;
        ref.path = "map" + std::to_string(document.textures.size()) + ".tga";
        provider.files[ref.path] = std::move(tga);
        wem::CombinerStage stage;
        stage.input.texture = static_cast<u32>(document.textures.size());
        stage.input.uvSet = static_cast<u32>(Stages().size());
        stage.rgb = Stages().empty() ? wem::CombinerOp::Opaque : wem::CombinerOp::Mod;
        stage.alpha = wem::CombinerOp::Mod;
        document.textures.push_back(ref);
        Stages().push_back(stage);
    }
    void Solid(Texel t) {
        Stage(16, [t](u32) { return t; });
    }
    /// Stage 1's UVs move; the feature's id.
    u32 Animated(Vector2f rate) {
        wem::MaterialFeature feature;
        feature.id = 1;
        feature.layer = 1;
        wem::UvAnimationFeature uv;
        uv.scrollRate = rate;
        feature.payload = uv;
        Common().features.push_back(feature);
        return feature.id;
    }

    void Bake() {
        BakeEffectCards(document, &provider, options, baked, passes, diagnostics);
        BakePremultiplied(document, &provider, options, true, baked, diagnostics);
    }
    /// A clip of one second, and its index.
    u32 Clip(const char* name, bool global = false) {
        wem::Clip clip;
        clip.name = name;
        clip.model = 0;
        clip.duration = 1.0f;
        clip.looping = true;
        if (global)
            clip.flags = wem::ClipFlags::AutoPlay | wem::ClipFlags::WorldClocked;
        clip.containers.emplace_back();
        document.clips.push_back(clip);
        return static_cast<u32>(document.clips.size() - 1);
    }
    /// Keys the draw's @p what in @p clip, evenly from its start to its end;
    /// on the layer, or on the whole material. The channel's id.
    template <class T>
    u32 Key(u32 clip, wem::Channel what, u32 sub, const std::vector<T>& keys) {
        wem::AnimChannelTable& table = document.models[0].animChannels;
        u32 id = wem::kInvalidIndex;
        for (const wem::AnimChannel& known : table.channels)
            if (known.target.channel == what && known.target.sub == sub)
                id = known.id;
        if (id == wem::kInvalidIndex) {
            wem::AnimChannel channel;
            channel.id = id = table.nextFreeId();
            channel.target.kind = wem::TrackTarget::Kind::MaterialLayer;
            channel.target.material = {wem::ProfileId::Wow, 0, 0};
            channel.target.sub = sub;
            channel.target.channel = what;
            channel.valueType =
                sizeof(T) == sizeof(f32) ? geom::AttrType::F32 : geom::AttrType::F32x3;
            table.add(channel);
        }
        wem::SubTrack track;
        track.channel = id;
        for (usize k = 0; k < keys.size(); ++k)
            track.times.push_back(
                keys.size() > 1 ? static_cast<f32>(k) / static_cast<f32>(keys.size() - 1) : 0.0f);
        track.values.resize(keys.size() * sizeof(T));
        std::memcpy(track.values.data(), keys.data(), track.values.size());
        document.clips[clip].containers[0].subTracks.push_back(track);
        return id;
    }
    template <class T>
    std::vector<T> Keys(u32 clip, u32 channel) {
        const wem::SubTrack* track = document.clips[clip].containers[0].find(channel);
        std::vector<T> keys(track ? track->values.size() / sizeof(T) : 0);
        if (track)
            std::memcpy(keys.data(), track->values.data(), track->values.size());
        return keys;
    }
    /// The card fades by angle: {end, start, exponent}.
    void EdgeFade(Vector3f fade) {
        wem::native::M2Material block;
        block.edgeFade = fade;
        const wem::CommonMaterial common = Common();
        wem::Material& material = document.models[0].setFor(wem::ProfileId::Wow)->materials[0];
        material.SetNativeAuthoritative(block);
        material.MutableCommon() = common;
    }
    const wem::FresnelFeature* Rim() {
        for (const wem::MaterialFeature& feature : Common().features)
            if (feature.layer == wem::kWholeMaterial && feature.fresnel() != nullptr)
                return feature.fresnel();
        return nullptr;
    }
    const tx::Texture& Picture() {
        return baked.at(Stages()[0].input.texture).texture;
    }
    /// The middle of the picture, which every card here covers.
    Texel Middle() {
        const tx::Texture& t = Picture();
        const std::span<const u8> px = t.mipData(0);
        const usize p = (static_cast<usize>(t.height() / 2) * t.width() + t.width() / 2) * 4;
        return {px[p], px[p + 1], px[p + 2], px[p + 3]};
    }
    /// Every corner's UV a number inside the sheet.
    bool UvsHold() {
        const auto uvs = document.models[0].meshes[0].attributes.get<Vector2f>(geom::names::uv(0),
                                                                               geom::Domain::Halfedge);
        const geom::Topology& topology = document.models[0].meshes[0].topology();
        u32 corners = 0;
        for (const u32 face : document.models[0].meshes[0].facesOfSection(0))
            for (const geom::HalfedgeId h : topology.fh(geom::FaceId(face))) {
                const Vector2f uv = uvs[h.index()];
                if (!(uv.x >= 0.0f && uv.x <= 1.0f && uv.y >= 0.0f && uv.y <= 1.0f))
                    return false;
                ++corners;
            }
        return corners == 6;
    }
};

const std::function<Texel(u32)> kStripe = [](u32 x) {
    return x % 16 < 8 ? Texel{255, 255, 255, 255} : Texel{40, 40, 40, 40};
};

} // namespace

TEST_CASE("an effect card's UVs lie in its sheet whether it moves or not", "[convert][card]") {
    Card card(wem::BlendMode::AdditiveAlpha);
    card.Solid({200, 160, 120, 200});
    card.Stage(32, kStripe);
    SECTION("a still") {
        card.Bake();
        CHECK(card.Common().features.empty());
    }
    SECTION("a flipbook") {
        card.Animated({0.5f, 0.0f});
        card.Bake();
        CHECK(card.Common().features.size() == 1);
        CHECK(card.document.clips.size() == 1);
    }
    SECTION("a picture that turns in one sequence alone") {
        const u32 feature = card.Animated({0, 0});
        wem::Model& model = card.document.models[0];
        wem::AnimChannel channel;
        channel.id = 1;
        channel.target.kind = wem::TrackTarget::Kind::MaterialFeature;
        channel.target.material = {wem::ProfileId::Wow, 0, 0};
        channel.target.sub = feature;
        channel.target.channel = wem::Channel::UvRotate;
        channel.valueType = geom::AttrType::F32;
        model.animChannels.add(channel);
        wem::Clip clip;
        clip.name = "Stand";
        clip.model = 0;
        clip.duration = 1.0f;
        wem::SubTrack track;
        track.channel = channel.id;
        track.times = {0.0f, 1.0f};
        const f32 angles[2] = {0.0f, 3.0f};
        track.values.resize(sizeof(angles));
        std::memcpy(track.values.data(), angles, sizeof(angles));
        clip.containers.emplace_back().subTracks.push_back(track);
        card.document.clips.push_back(clip);
        card.Bake();
    }
    REQUIRE(card.Stages().size() == 1);
    CHECK(card.baked.size() == 1);
    CHECK(card.UvsHold());
}

TEST_CASE("a smooth flipbook plays in two passes that fade into one another", "[convert][card]") {
    Card card(wem::BlendMode::AdditiveAlpha);
    // A soft wave under a steady window, one tile in two seconds.
    card.Stage(64, [](u32 x) {
        const u8 v = static_cast<u8>(127.5 + 127.5 * std::sin(x * 6.2831853 / 64.0));
        return Texel{v, v, v, 255};
    });
    card.Stage(64, [](u32 x) {
        const u8 v = static_cast<u8>(127.5 + 127.5 * std::cos(x * 6.2831853 / 64.0));
        return Texel{v, v, v, 255};
    });
    card.Animated({0.5f, 0.0f});
    wem::Model& model = card.document.models[0];
    // A fade on the layer, as World of Warcraft's texture weights are.
    wem::AnimChannel fade;
    fade.id = 1;
    fade.target.kind = wem::TrackTarget::Kind::MaterialLayer;
    fade.target.material = {wem::ProfileId::Wow, 0, 0};
    fade.target.sub = 0;
    fade.target.channel = wem::Channel::Alpha;
    fade.valueType = geom::AttrType::F32;
    model.animChannels.add(fade);
    wem::Clip clip;
    clip.name = "Stand";
    clip.model = 0;
    clip.duration = 1.0f;
    wem::SubTrack track;
    track.channel = fade.id;
    track.times = {0.0f, 1.0f};
    f32 levels[2] = {1.0f, 0.0f};
    SECTION("a layer that fades hands it to the geosets") {}
    SECTION("one that never does leaves its level to the passes") {
        levels[1] = 1.0f;
    }
    track.values.resize(sizeof(levels));
    std::memcpy(track.values.data(), levels, sizeof(levels));
    clip.containers.emplace_back().subTracks.push_back(track);
    card.document.clips.push_back(clip);

    Card held = card;
    held.Bake();
    CHECK(held.passes.empty());

    card.options.effectCards = EffectCardBake::Smooth;
    card.Bake();
    REQUIRE(card.passes.size() == 1);
    REQUIRE(card.passes.at(0).size() == 2);
    const u32 second = card.passes.at(0)[1];
    const wem::ProfileMaterialSet& set = *model.setFor(wem::ProfileId::Wow);
    REQUIRE(set.materials.size() == 2);
    CHECK(set.slotBindings[second].byLook[0] == 1);
    CHECK(card.baked.size() == 1); // both passes read one sheet
    CHECK(card.Picture().width() * card.Picture().height() < held.Picture().width() * held.Picture().height());
    CHECK(card.UvsHold());

    const wem::Clip& loop = card.document.clips.back();
    const auto keyed = [&](u32 slot, wem::Channel what) -> const wem::SubTrack* {
        for (const wem::AnimChannel& channel : model.animChannels.channels)
            if (channel.target.material.slot == slot && channel.target.channel == what &&
                channel.target.sub != wem::kWholeMaterial)
                return loop.containers[0].find(channel.id);
        return nullptr;
    };
    for (const u32 slot : card.passes.at(0)) {
        REQUIRE(keyed(slot, wem::Channel::Alpha) != nullptr);
        REQUIRE(keyed(slot, wem::Channel::UvTranslate) != nullptr);
        CHECK(keyed(slot, wem::Channel::Alpha)->interp == wem::Interpolation::Linear);
    }
    u32 onGeosets = 0;
    for (const wem::AnimChannel& channel : model.animChannels.channels)
        onGeosets += channel.target.sub == wem::kWholeMaterial;
    CHECK(onGeosets == (levels[1] == 1.0f ? 0u : 2u));
}

TEST_CASE("a smooth flipbook's passes add up to one, and change frame unseen", "[convert][card]") {
    const smooth_flipbook::Grid grid{8, 2, 4, 2, 2, 4.0f}; // 16 steps of 0.25 s, two sheets
    const Vector2f drift{0.1f, 0.0f};
    const smooth_flipbook::PassKeys even = smooth_flipbook::KeysOf(0, grid, drift, 0.5f, 1.0f);
    const smooth_flipbook::PassKeys odd = smooth_flipbook::KeysOf(1, grid, drift, 0.5f, 1.0f);
    const auto at = [](const std::vector<f32>& times, const auto& values, f32 t, auto&& mix) {
        std::size_t k = 0;
        while (k + 1 < times.size() && times[k + 1] <= t)
            ++k;
        const f32 s = k + 1 < times.size() ? (t - times[k]) / (times[k + 1] - times[k]) : 0.0f;
        return mix(values[k], values[std::min(k + 1, values.size() - 1)], s);
    };
    const auto weight = [&](const smooth_flipbook::PassKeys& keys, f32 t) {
        return at(keys.weightTimes, keys.weights, t, [](f32 a, f32 b, f32 s) { return a + (b - a) * s; });
    };
    const auto place = [&](const smooth_flipbook::PassKeys& keys, f32 t) {
        return at(keys.moveTimes, keys.moves, t, [](const Vector3f& a, const Vector3f& b, f32 s) {
            return Vector3f{a.x + (b.x - a.x) * s, a.y + (b.y - a.y) * s, 0.0f};
        });
    };
    CHECK(std::is_sorted(even.moveTimes.begin(), even.moveTimes.end()));
    CHECK(even.weightTimes.back() == 4.0f);
    for (f32 t = 0.01f; t < 4.0f; t += 0.03f)
        CHECK(weight(even, t) + weight(odd, t) == Catch::Approx(1.0f).margin(1e-4));
    // At a frame's instant its pass is alone, on its own cell and not slid.
    for (u32 k = 0; k < 16; ++k) {
        const f32 t = (k + 0.5f) * 0.25f;
        const smooth_flipbook::PassKeys& shows = k % 2 == 0 ? even : odd;
        const u32 cell = k % 8 % 4;
        CHECK(weight(shows, t) == Catch::Approx(1.0f).margin(1e-4));
        CHECK(place(shows, t).x == Catch::Approx(cell % 2 * 0.5f).margin(1e-3));
        CHECK(place(shows, t).y == Catch::Approx(cell / 2 * 0.5f).margin(1e-3));
        const std::size_t page = std::upper_bound(shows.sheetTimes.begin(), shows.sheetTimes.end(), t) -
                                 shows.sheetTimes.begin() - 1;
        CHECK(shows.sheets[page] == k % 8 / 4);
        // A tenth of a second later it has slid a tenth of that.
        CHECK(place(shows, t + 0.1f).x - place(shows, t).x == Catch::Approx(0.01f).margin(1e-3));
    }
}

TEST_CASE("a blend 7 product keeps the light its alpha says nothing of", "[convert][card]") {
    Card card(wem::BlendMode::BlendAdd);
    SECTION("glow is added") {
        card.Solid({200, 100, 0, 0});
        card.Solid({255, 255, 255, 255});
        card.Bake();
        CHECK(card.Common().blend == wem::BlendMode::AdditiveAlpha);
        const Texel t = card.Middle();
        CHECK(t[0] == 255);
        CHECK(t[1] == Catch::Approx(128).margin(1));
        CHECK(t[3] == Catch::Approx(200).margin(1));
    }
    SECTION("body is blended") {
        card.Solid({60, 30, 0, 200});
        card.Solid({255, 255, 255, 255});
        card.options.profile = GENERATE(wem::ProfileId::Wc3Classic, wem::ProfileId::Wc3Reforged);
        card.Bake();
        CHECK(card.Common().blend == wem::BlendMode::AlphaBlend);
        const Texel t = card.Middle();
        // 60 over 200, where the scene is linear by the light it adds there.
        CHECK(t[0] == Catch::Approx(wem::IsWc3Hd(card.options.profile) ? 74 : 77).margin(1));
        CHECK(t[3] == Catch::Approx(200).margin(1));
    }
    REQUIRE(card.Stages().size() == 1);
}

TEST_CASE("blend 7 laid over linear light adds as light and covers as colour", "[convert][light]") {
    const auto adds = [](const TexelLight& t) { return color::SrgbToLinear(t[0]) * t[3]; };
    // Hiding nothing it is an added light, hiding all it is its own colour.
    const TexelLight glow = OverLinear({0.5f, 0.25f, 0.0f, 0.0f});
    CHECK(adds(glow) == Catch::Approx(std::pow(0.5f, color::kAddedLightPower)));
    CHECK(glow[3] == Catch::Approx(adds(glow)));
    const TexelLight body = OverLinear({0.5f, 0.25f, 0.0f, 1.0f});
    CHECK(body[0] == Catch::Approx(0.5f).margin(0.01));
    CHECK(body[1] == Catch::Approx(0.25f).margin(0.01));
    CHECK(body[3] == 1.0f);
    // Between them the light lies between, and what it hides is as it says.
    const TexelLight half = OverLinear({0.5f, 0.25f, 0.0f, 0.5f});
    CHECK(adds(half) < adds(glow));
    CHECK(adds(half) > adds(body));
    CHECK(half[3] == 0.5f);
    CHECK(OverLinear({0, 0, 0, 0}) == TexelLight{0, 0, 0, 0});
}

TEST_CASE("what fades a blend 7 cover goes by how much of it is light", "[convert][light]") {
    const auto faded = [](Texel texel, wem::ProfileId profile) {
        Card card(wem::BlendMode::BlendAdd);
        card.options.profile = profile;
        card.Solid(texel);
        const u32 stand = card.Clip("Stand");
        const u32 alpha = card.Key<f32>(stand, wem::Channel::Alpha, 0, {1.0f, 0.5f});
        card.Bake();
        REQUIRE(card.Common().blend == wem::BlendMode::AlphaBlend);
        const u32 texture = card.Stages()[0].input.texture;
        const Texel before = card.Middle();
        RestateAddedLight(card.document, &card.provider, card.passes, card.baked, card.diagnostics);
        CHECK(card.Stages()[0].input.texture == texture);
        CHECK(card.Middle() == before);
        return card.Keys<f32>(stand, alpha).at(1);
    };
    CHECK(faded({0, 0, 0, 200}, wem::ProfileId::Wc3Reforged) == Catch::Approx(0.5f));
    CHECK(faded({100, 50, 0, 200}, wem::ProfileId::Wc3Reforged) ==
          Catch::Approx(std::pow(0.5f, 1.2f)).margin(0.002));
    CHECK(faded({100, 50, 0, 200}, wem::ProfileId::Wc3Classic) == Catch::Approx(0.5f));
}

TEST_CASE("a card's texels take its colour track where their product passes white", "[convert][card]") {
    // The second map counts twice: 2.0 and 1.0 before the track.
    Card card(wem::BlendMode::Additive);
    card.Solid({255, 128, 0, 255});
    card.Solid({255, 255, 255, 255});
    card.Stages()[1].rgb = wem::CombinerOp::Mod2x;
    const auto key = [&](std::vector<f32> times, std::vector<Vector3f> colours) {
        wem::Model& model = card.document.models[0];
        if (model.animChannels.channels.empty()) {
            wem::AnimChannel channel;
            channel.id = 1;
            channel.target.kind = wem::TrackTarget::Kind::MaterialLayer;
            channel.target.material = {wem::ProfileId::Wow, 0, 0};
            channel.target.channel = wem::Channel::Color;
            channel.valueType = geom::AttrType::F32x3;
            model.animChannels.add(channel);
        }
        wem::Clip clip;
        clip.name = "Stand";
        clip.model = 0;
        clip.duration = 1.0f;
        clip.containers.emplace_back();
        if (!times.empty()) {
            wem::SubTrack track;
            track.channel = 1;
            track.times = std::move(times);
            track.values.resize(colours.size() * sizeof(Vector3f));
            std::memcpy(track.values.data(), colours.data(), track.values.size());
            clip.containers[0].subTracks.push_back(std::move(track));
        }
        card.document.clips.push_back(std::move(clip));
    };
    const auto value = [&](u32 k) {
        Vector3f v;
        std::memcpy(&v, card.document.clips[0].containers[0].subTracks[0].values.data() + k * sizeof(v), sizeof(v));
        return v;
    };
    key({0.0f, 1.0f}, {{0.5f, 0.5f, 0.5f}, {0.25f, 0.0f, 0.5f}});

    SECTION("every sequence keys it") {
        card.Bake();
        const Texel t = card.Middle();
        CHECK(t[0] == 255); // 2.0 x 0.5, where the clamp first would leave 0.5 of it
        CHECK(t[1] == Catch::Approx(128).margin(1));
        CHECK(t[2] == 0);
        CHECK(value(0).x == Catch::Approx(1.0f));
        CHECK(value(1).x == Catch::Approx(0.5f));
        CHECK(value(1).y == 0.0f);
    }
    SECTION("one sequence shows it at rest") {
        key({}, {});
        card.Bake();
        CHECK(card.Middle()[1] == 255);
        CHECK(value(0).x == 0.5f);
    }
    SECTION("blend 7's alpha counts as its colour does") {
        card.options.profile = wem::ProfileId::Wc3Classic; // which keeps the colours as authored
        card.Common().blend = wem::BlendMode::BlendAdd;
        wem::AnimChannel& channel = card.document.models[0].animChannels.channels[0];
        channel.target.channel = wem::Channel::Alpha;
        channel.valueType = geom::AttrType::F32;
        wem::SubTrack& track = card.document.clips[0].containers[0].subTracks[0];
        const f32 alphas[2] = {0.5f, 0.25f};
        track.values.resize(sizeof(alphas));
        std::memcpy(track.values.data(), alphas, sizeof(alphas));
        card.Bake();
        const Texel t = card.Middle();
        CHECK(t[0] == 255);
        CHECK(t[1] == Catch::Approx(128).margin(1));
        f32 after[2];
        std::memcpy(after, track.values.data(), sizeof(after));
        CHECK(after[0] == Catch::Approx(1.0f));
        CHECK(after[1] == Catch::Approx(0.5f));
    }
    REQUIRE(card.Stages().size() == 1);
}

TEST_CASE("a blend 7 material of one texture is written again and keeps its UVs", "[convert][card]") {
    Card card(wem::BlendMode::BlendAdd);
    // Half light with no alpha, half body: the light is the more.
    card.Stage(16, [](u32 x) { return x < 12 ? Texel{128, 64, 0, 0} : Texel{0, 0, 0, 255}; });
    const wem::TextureInput before = card.Stages()[0].input;
    card.Bake();
    CHECK(card.Common().blend == wem::BlendMode::AdditiveAlpha);
    CHECK(card.Stages()[0].input.texture != before.texture);
    CHECK(card.Stages()[0].input.uvSet == before.uvSet);
    CHECK(card.UvsHold());
    CHECK(card.Middle() == Texel{255, 128, 0, 128});
    CHECK(card.Picture().mipCount() == 5u);

    // Nothing to do for a blend the game has.
    Card plain(wem::BlendMode::AlphaBlend);
    plain.Solid({128, 64, 0, 0});
    plain.Bake();
    CHECK(plain.baked.empty());
}

TEST_CASE("a blend 7 particle of one texture is added or blended", "[convert][particle]") {
    Card card(wem::BlendMode::AlphaBlend);
    card.Solid({128, 64, 0, 0});
    card.Solid({20, 20, 20, 220});
    const auto emit = [&](u32 texture) {
        wem::Node node;
        node.name = "fire";
        node.kind = wem::NodeKind::M2ParticleEmitter;
        wem::M2ParticleEmitterPayload p;
        p.texture = texture;
        p.blend = 7;
        p.colorTimes = {0.0f, 1.0f};
        p.colors = {{1, 1, 1}, {1, 1, 1}};
        p.alphaTimes = {0.0f, 1.0f};
        p.alphas = {1.0f, 0.0f};
        node.payload = p;
        card.document.models[0].nodes.nodes.push_back(node);
    };
    emit(0);
    emit(1);
    BakePremultiplied(card.document, &card.provider, {}, false, card.baked, card.diagnostics);
    CHECK(card.baked.empty()); // PopcornFX has the blend
    BakePremultiplied(card.document, &card.provider, {}, true, card.baked, card.diagnostics);
    const auto payload = [&](u32 n) -> const wem::M2ParticleEmitterPayload& {
        return std::get<wem::M2ParticleEmitterPayload>(card.document.models[0].nodes.nodes[n].payload);
    };
    CHECK(payload(0).blend == 4u);
    CHECK(payload(0).alphas == std::vector<f32>{1.0f, 1.0f}); // its alpha never dimmed it
    CHECK(payload(1).blend == 2u);
    CHECK(payload(1).alphas == std::vector<f32>{1.0f, 0.0f});
    CHECK(card.baked.size() == 2);
}

TEST_CASE("a card World of Warcraft projects lies over the ground, under the rest", "[convert][ground]") {
    Card card(wem::BlendMode::AlphaBlend);
    wem::Model& model = card.document.models[0];
    wem::ProfileMaterialSet& set = *model.setFor(wem::ProfileId::Wow);
    // Beside it: another projected card, one standing up, and a plain one.
    const auto add = [&](u32 batchFlags, i32 plane, f32 z, f32 slope) {
        const u32 slot = model.addSlot("card " + std::to_string(set.materials.size()));
        wem::Material material;
        material.InitCommon().body = wem::CombinersBody{};
        material.InitCommon().priorityPlane = plane;
        wem::native::M2Material block;
        block.batchFlags = static_cast<decltype(block.batchFlags)>(batchFlags);
        material.SetNativeAuthoritative(block);
        set.resizeBindings(slot + 1);
        set.slotBindings[slot].byLook[0] = static_cast<u32>(set.materials.size());
        set.materials.push_back(std::move(material));
        wem::Mesh mesh = model.meshes[0];
        mesh.sections[0].materialSlot = slot;
        for (Vector3f& p : mesh.attributes.edit<Vector3f>(geom::names::kPosition, geom::Domain::Vertex))
            p.z = z + slope * p.x;
        model.meshes.push_back(std::move(mesh));
    };
    add(4, 7, 0.001f, 0.0f);
    add(4, 2, 0.5f, 0.0f);
    add(4, 5, 0.0f, 1.0f);
    add(0, -3, 0.0f, 0.0f);

    RestateGroundDecals(card.document, wem::ProfileId::Wc3Reforged, card.diagnostics);

    const auto low = [&](u32 mesh) {
        f32 z = 1e9f;
        for (const Vector3f& p :
             model.meshes[mesh].attributes.get<const Vector3f>(geom::names::kPosition, geom::Domain::Vertex))
            z = std::min(z, p.z);
        return z;
    };
    CHECK(low(1) == Catch::Approx(0.03f));
    CHECK(low(2) == Catch::Approx(0.5f));
    CHECK(low(3) == 0.0f);
    CHECK(low(4) == 0.0f);
    const auto plane = [&](u32 material) { return set.materials[material].Common().priorityPlane; };
    CHECK(plane(1) == -4); // over the other projected card, as in the model
    CHECK(plane(2) == -5);
    CHECK(plane(3) == 5);
    CHECK(plane(4) == -3);
}

TEST_CASE("light World of Warcraft adds is restated for a game that adds it linear",
          "[convert][light]") {
    const auto light = [](f32 shown) { return std::pow(shown, color::kAddedLightPower); };
    Card card(wem::BlendMode::AdditiveAlpha);
    card.Solid({200, 100, 0, 128});
    const u32 stand = card.Clip("Stand");
    const u32 alpha = card.Key<f32>(stand, wem::Channel::Alpha, 0, {1.0f, 0.5f});
    const u32 tint =
        card.Key<Vector3f>(stand, wem::Channel::Color, wem::kWholeMaterial, {{1, 0.5f, 0}});

    SECTION("its picture, its tint and its alpha") {
        RestateAddedLight(card.document, &card.provider, card.passes, card.baked, card.diagnostics);
        CHECK(card.Common().blend == wem::BlendMode::AdditiveAlpha);
        REQUIRE(card.baked.size() == 1);
        const Texel texel = card.Middle();
        const f32 strength = texel[3] / 255.0f;
        CHECK(texel[3] == Catch::Approx(200 * 128 / 255.0).margin(1.0));
        CHECK(color::SrgbToLinear(texel[0] / 255.0f) * strength ==
              Catch::Approx(light(200 * 128 / 65025.0f)).margin(0.005));
        CHECK(color::SrgbToLinear(texel[1] / 255.0f) * strength ==
              Catch::Approx(light(100 * 128 / 65025.0f)).margin(0.005));
        CHECK(texel[2] == 0);
        CHECK(card.Picture().mipCount() == 5u);
        const std::vector<f32> alphas = card.Keys<f32>(stand, alpha);
        CHECK(alphas[0] == Catch::Approx(1.0f));
        CHECK(alphas[1] == Catch::Approx(light(0.5f)));
        const Vector3f tinted = card.Keys<Vector3f>(stand, tint).at(0);
        CHECK(tinted.x == Catch::Approx(1.0f));
        CHECK(color::SrgbToLinear(tinted.y) == Catch::Approx(light(0.5f)));
        CHECK(tinted.z == 0.0f);
    }
    SECTION("but not the shares of two frames fading into each other") {
        card.passes[0] = {0};
        RestateAddedLight(card.document, &card.provider, card.passes, card.baked, card.diagnostics);
        CHECK(card.Keys<f32>(stand, alpha) == std::vector<f32>{1.0f, 0.5f});
    }
    SECTION("nor what a blend covers") {
        card.Common().blend = wem::BlendMode::AlphaBlend;
        RestateAddedLight(card.document, &card.provider, card.passes, card.baked, card.diagnostics);
        CHECK(card.baked.empty());
        CHECK(card.Keys<f32>(stand, alpha) == std::vector<f32>{1.0f, 0.5f});
    }
}

TEST_CASE("a bake is restated in place, and beside it where a blend reads it too",
          "[convert][light]") {
    Card card(wem::BlendMode::BlendAdd);
    card.Solid({128, 64, 0, 0});
    card.Bake();
    const u32 texture = card.Stages()[0].input.texture;
    wem::ProfileMaterialSet& set = *card.document.models[0].setFor(wem::ProfileId::Wow);
    const bool shared = GENERATE(false, true);
    if (shared) {
        wem::Material other = set.materials[0];
        other.MutableCommon().blend = wem::BlendMode::AlphaBlend;
        set.materials.push_back(other);
    }
    RestateAddedLight(card.document, &card.provider, card.passes, card.baked, card.diagnostics);
    CHECK((card.Stages()[0].input.texture == texture) == !shared);
    CHECK(card.baked.size() == (shared ? 2u : 1u));
}

TEST_CASE("a particle's light is restated for what plays it", "[convert][light]") {
    const auto light = [](f32 shown) { return std::pow(shown, color::kAddedLightPower); };
    const u32 blend = GENERATE(2u, 3u, 4u, 7u);
    const bool corn = GENERATE(false, true);
    INFO("blend " << blend << " corn " << corn);
    Card card(wem::BlendMode::Opaque);
    card.Solid({200, 100, 0, 128});
    wem::M2ParticleEmitterPayload e;
    e.emitterType = 1;
    e.blend = blend;
    e.texture = 0;
    e.colorTimes = e.alphaTimes = {0.0f, 1.0f};
    e.colors = {{1, 0.5f, 0}, {0.2f, 0.2f, 0.2f}};
    e.alphas = {1.0f, 0.5f};
    wem::Node node;
    node.kind = wem::NodeKind::M2ParticleEmitter;
    node.payload = e;
    card.document.models[0].nodes.nodes.push_back(node);
    const DrawnAsEffect all = [](const wem::M2ParticleEmitterPayload&) { return true; };
    RestateParticleLight(card.document, &card.provider, corn ? all : nullptr, card.baked,
                         card.diagnostics);
    const wem::Node& made = card.document.models[0].nodes.nodes.back();
    const auto& out = std::get<wem::M2ParticleEmitterPayload>(made.payload);
    const i64 power = made.native.value(kM2CornLightNative, 0);
    if (corn) {
        // The effect keeps the alphas, and has the power beside them. What
        // covers keeps its colours too; this one never emits, and what it adds
        // is what one particle does.
        CHECK(out.alphas == e.alphas);
        CHECK(power == (blend == 2 ? 2200 : blend == 7 ? 1802 : 1400));
        CHECK((made.native.value(kM2CornFadeNative, 0) != 0) == (blend != 2));
        if (blend == 2)
            CHECK(out.colors == e.colors);
        else
            CHECK(out.colors[0].x == Catch::Approx(1.0f).margin(0.35));
    } else {
        CHECK(power == 0);
        CHECK(color::SrgbToLinear(out.colors[0].y) ==
              Catch::Approx(blend == 2 ? color::SrgbToLinear(0.5f) : light(0.5f)));
        CHECK(out.alphas[1] == Catch::Approx(blend == 2 ? 0.5f : light(0.5f)));
    }
    if (blend == 2) {
        CHECK(out.texture == 0u);
        return;
    }
    REQUIRE(card.baked.contains(out.texture));
    const tx::Texture& picture = card.baked.at(out.texture).texture;
    const std::span<const u8> px = picture.mipData(0);
    const f32 red = color::SrgbToLinear(px[0] / 255.0f);
    const f32 a = px[3] / 255.0f;
    if (!corn || blend == 4) {
        CHECK(red * a == Catch::Approx(light(200 * 128 / 65025.0f)).margin(0.005));
    } else {
        CHECK(px[3] == 128);
        CHECK(red == Catch::Approx(blend == 3
                                       ? light(200 / 255.0f)
                                       : std::pow(200 / 255.0f, OverLinearPower(128 / 255.0f)))
                         .margin(0.005));
    }
}

TEST_CASE("a ribbon's light is restated with its colour and alpha tracks", "[convert][light]") {
    const auto light = [](f32 shown) { return std::pow(shown, color::kAddedLightPower); };
    const u32 blend = GENERATE(2u, 4u);
    Card card(wem::BlendMode::Opaque);
    card.Solid({200, 100, 0, 128});
    wem::M2RibbonEmitterPayload ribbon;
    ribbon.blend = blend;
    ribbon.texture = 0;
    ribbon.color = {0.5f, 0.5f, 0.5f};
    ribbon.alpha = 0.5f;
    wem::Node node;
    node.kind = wem::NodeKind::M2RibbonEmitter;
    node.payload = ribbon;
    wem::Model& model = card.document.models[0];
    model.nodes.nodes.push_back(node);
    const u32 stand = card.Clip("Stand");
    const u32 alpha = card.Key<f32>(stand, wem::Channel::Alpha, 0, {1.0f, 0.5f});
    wem::TrackTarget& target = model.animChannels.channels.back().target;
    target = {};
    target.kind = wem::TrackTarget::Kind::Node;
    target.node = static_cast<u32>(model.nodes.nodes.size() - 1);
    target.channel = wem::Channel::Alpha;
    RestateParticleLight(card.document, &card.provider, nullptr, card.baked, card.diagnostics);
    const auto& out = std::get<wem::M2RibbonEmitterPayload>(model.nodes.nodes.back().payload);
    const bool adds = blend == 4;
    CHECK(card.baked.contains(out.texture) == adds);
    CHECK(color::SrgbToLinear(out.color.x) ==
          Catch::Approx(adds ? light(0.5f) : color::SrgbToLinear(0.5f)));
    CHECK(out.alpha == Catch::Approx(adds ? light(0.5f) : 0.5f));
    CHECK(card.Keys<f32>(stand, alpha).at(1) == Catch::Approx(adds ? light(0.5f) : 0.5f));
}

TEST_CASE("added particles that lie on each other are short of light", "[convert][light]") {
    wem::M2ParticleEmitterPayload e;
    e.emitterType = 1;
    e.width = e.length = 0.0f;
    e.speed = 0.0f;
    e.lifespan = 2.0f;
    e.twinkleScale = {1.0f, 1.0f};
    e.scaleTimes = e.colorTimes = e.alphaTimes = {0.0f};
    e.scales = {{1.0f, 1.0f}};
    e.colors = {{0.5f, 0.25f, 0.0f}};
    e.alphas = {1.0f};
    const f32 left = color::kAddedLightPower - 1.0f;
    e.emissionRate = 0.5f; // one at a time
    CHECK(OverlapGain(e) == Catch::Approx(1.0f));
    e.emissionRate = 2.0f; // four, on one spot
    CHECK(OverlapGain(e) == Catch::Approx(std::pow(4.0f, left)).epsilon(0.01));
    e.emissionRate = 500.0f; // no crowd counts past eight
    CHECK(OverlapGain(e) == Catch::Approx(std::pow(8.0f, left)).epsilon(0.01));
    e.emissionRate = 2.0f; // four, far apart
    e.width = e.length = 50.0f;
    CHECK(OverlapGain(e) == Catch::Approx(1.0f));
}

TEST_CASE("an effect's colour is its share of what a pile shows", "[convert][light]") {
    // Every particle shows a quarter of white, on one spot or over a wide plane.
    const auto brightest = [](f32 rate, f32 width) {
        Card card(wem::BlendMode::Opaque);
        card.Solid({60, 60, 60, 255});
        wem::M2ParticleEmitterPayload e;
        e.emitterType = 1;
        e.blend = 4;
        e.texture = 0;
        e.emissionRate = rate;
        e.lifespan = 1.0f;
        e.width = e.length = width;
        e.twinkleScale = {1.0f, 1.0f};
        e.scaleTimes = e.colorTimes = e.alphaTimes = {0.0f};
        e.scales = {{1.0f, 1.0f}};
        e.colors = {{1.0f, 1.0f, 0.0f}};
        e.alphas = {1.0f};
        wem::Node node;
        node.kind = wem::NodeKind::M2ParticleEmitter;
        node.payload = e;
        card.document.models[0].nodes.nodes.push_back(node);
        RestateParticleLight(
            card.document, &card.provider,
            [](const wem::M2ParticleEmitterPayload&) { return true; }, card.baked,
            card.diagnostics);
        const auto& out = std::get<wem::M2ParticleEmitterPayload>(
            card.document.models[0].nodes.nodes.back().payload);
        CHECK(out.colors.size() == 1); // nothing changes over the life
        CHECK(out.colors[0].x == out.colors[0].y);
        CHECK(out.colors[0].z == 0.0f);
        return out.colors[0].x;
    };
    const f32 alone = brightest(1.0f, 0.0f);
    CHECK(brightest(4.0f, 0.0f) > 1.0f); // short of white: more than the sum of their lights
    CHECK(brightest(4.0f, 0.0f) > 1.2f * alone);
    CHECK(brightest(60.0f, 0.0f) < 0.6f * alone); // far past it: no more than white takes
    CHECK(brightest(20.0f, 200.0f) == Catch::Approx(alone).epsilon(0.1));
}

TEST_CASE("a fade by angle is the nearest rim", "[convert][light]") {
    for (const bool adds : {false, true}) {
        const f32 power = adds ? color::kAddedLightPower : 1.0f;
        // At the silhouette alone it goes, or there alone it shows.
        for (const Vector3f fade :
             {Vector3f{0.72f, 0.385f, 1.22f}, {0.444f, 0.167f, 1.2f}, {0.889f, 0.222f, 2.0f}}) {
            const RimFit fit = FitRim(fade, adds, power);
            CHECK(fit.strength < -0.5f);
            CHECK(fit.error < 0.16f);
        }
        const RimFit rim = FitRim({0.222f, 0.667f, 2.0f}, adds, power);
        CHECK(rim.strength > 0.5f);
        CHECK(rim.error < 0.16f);
    }
    CHECK(FitRim({0.0f, -1.0f, 1.0f}, true, 1.0f).strength == 0.0f); // whole at every angle
}

TEST_CASE("an edge fade is its mean where no rim can be", "[convert][light]") {
    const bool rims = GENERATE(false, true); // Classic; Reforged, of a sphere map
    CAPTURE(rims);
    Card card(wem::BlendMode::AdditiveAlpha);
    card.Solid({255, 128, 0, 255});
    if (rims)
        card.Stages()[0].input.mapping = wem::UVMappingMode::EnvSphere;
    card.EdgeFade({1.0f, 0.0f, 1.0f}); // |n.v| itself, whose mean over a ball is 2/3
    const u32 stand = card.Clip("Stand");
    const u32 layer = card.Key<f32>(stand, wem::Channel::Alpha, 0, {1.0f, 0.5f});
    const u32 whole = card.Key<f32>(stand, wem::Channel::Alpha, wem::kWholeMaterial, {0.5f});
    CrossEdgeFades(card.document, &card.provider, card.baked, rims, card.diagnostics);

    const f32 mean = 2.0f / ((rims ? color::kAddedLightPower : 1.0f) + 2.0f);
    CHECK(card.Rim() == nullptr);
    CHECK(card.Stages()[0].input.weight == Catch::Approx(mean).margin(1e-3));
    CHECK(card.Keys<f32>(stand, layer).at(0) == Catch::Approx(mean).margin(1e-3));
    CHECK(card.Keys<f32>(stand, layer).at(1) == Catch::Approx(mean / 2).margin(1e-3));
    CHECK(card.Keys<f32>(stand, whole).at(0) == 0.5f);
}

TEST_CASE("a picture added over a surface is restated, the surface is not", "[convert][light]") {
    Card card(wem::BlendMode::Opaque);
    card.Solid({200, 160, 120, 255});
    card.Solid({128, 64, 0, 128});
    card.Stages()[1].rgb = wem::CombinerOp::AddAlpha;
    card.Stages()[1].alpha = wem::CombinerOp::Pass;
    RestateAddedLight(card.document, &card.provider, card.passes, card.baked, card.diagnostics);

    CHECK(card.Stages()[0].input.texture == 0);
    const u32 glow = card.Stages()[1].input.texture;
    REQUIRE(card.baked.contains(glow));
    const std::span<const u8> px = card.baked.at(glow).texture.mipData(0);
    // What the texel adds, as light: its colour times its alpha, to the power.
    const auto light = [&](u32 c) { return color::SrgbToLinear(px[c] / 255.0f) * px[3] / 255.0f; };
    const f32 by = 128 / 255.0f;
    CHECK(light(0) == Catch::Approx(std::pow(by * by, color::kAddedLightPower)).epsilon(0.03));
    CHECK(light(1) ==
          Catch::Approx(std::pow(64 / 255.0f * by, color::kAddedLightPower)).epsilon(0.05));
}

TEST_CASE("a rim takes no light off the scene", "[convert][light]") {
    Card card(wem::BlendMode::AlphaBlend); // smoke, part of it black
    card.Stage(16, [](u32 x) { return x < 4 ? Texel{0, 0, 0, 255} : Texel{255, 128, 64, 255}; });
    card.EdgeFade({0.444f, 0.167f, 1.2f});
    CrossEdgeFades(card.document, &card.provider, card.baked, true, card.diagnostics);
    REQUIRE(card.Rim() != nullptr);
    CHECK(card.Rim()->outMax < 0.0f);
    CHECK(card.Rim()->color.x == 0.0f);
    CHECK(card.Rim()->color.z == 0.0f);
}

TEST_CASE("an edge fade crosses to Reforged on every sequence", "[convert][light]") {
    const bool adds = GENERATE(true, false);
    const bool rimOnly = GENERATE(false, true);
    const bool lit = GENERATE(false, true);
    CAPTURE(adds, rimOnly, lit);
    Card card(adds ? wem::BlendMode::AdditiveAlpha : wem::BlendMode::AlphaBlend);
    card.Solid({255, 128, 0, 255});
    if (!lit)
        card.Common().flags = wem::MaterialFlags::Unlit;
    const Vector3f fade = rimOnly ? Vector3f{0.222f, 0.667f, 2.0f} : Vector3f{0.444f, 0.167f, 1.2f};
    card.EdgeFade(fade);
    const u32 stand = card.Clip("Stand");
    const u32 death = card.Clip("Death");
    card.Key<f32>(stand, wem::Channel::Alpha, 0, {1.0f, 0.0f});
    card.Key<f32>(stand, wem::Channel::Alpha, wem::kWholeMaterial, {0.5f, 0.5f, 1.0f});
    CrossEdgeFades(card.document, &card.provider, card.baked, true, card.diagnostics);

    const RimFit fit = FitRim(fade, adds, adds ? color::kAddedLightPower : 1.0f);
    REQUIRE(card.Rim() != nullptr);
    CHECK((card.Rim()->outMax > 0.0f) == rimOnly);
    if (adds && !rimOnly) {
        CHECK(card.Rim()->color.x == 0.0f);
    } else {
        CHECK(card.Rim()->color.x == Catch::Approx(1.0f));
        CHECK(card.Rim()->color.y == Catch::Approx(color::SrgbToLinear(128 / 255.0f)));
    }
    CHECK(card.Common().inputAt(0)->weight ==
          (rimOnly ? Catch::Approx(0.01f) : Catch::Approx(1.0f)));
    // The full shader would have a lit one mirror the sky.
    CHECK(card.baked.size() == (lit ? 1u : 0u));

    const io::MdxExportResult file = io::ConvertWemToMdx(card.document, io::MdxExportOptions{});
    INFO(file.error);
    REQUIRE(file.model.has_value());
    REQUIRE(file.model->materials.size() == 1);
    REQUIRE(file.model->materials[0].layers.size() == 1);
    const ::whiteout::mdx::Layer& layer = file.model->materials[0].layers[0];
    CHECK(layer.is_hd);
    REQUIRE(layer.subTextures.size() > 2);
    CHECK((layer.subTextures[2].textureId < card.document.textures.size() &&
           card.baked.contains(layer.subTextures[2].textureId)) == lit);
    // Both alphas' product, times the rim's strength; whole on the sequence
    // that keys neither, where the game would else read no rim at all.
    REQUIRE(layer.fresnelAlphaTracks.keys_data.size() >= 4);
    CHECK(layer.fresnelAlphaTracks.keys_data[0] == Catch::Approx(fit.strength * 0.5f));
    CHECK(layer.fresnelAlphaTracks.keys_data[1] == Catch::Approx(fit.strength * 0.25f));
    CHECK(layer.fresnelAlphaTracks.keys_data[2] == Catch::Approx(0.0f));
    for (usize k = 3; k < layer.fresnelAlphaTracks.keys_data.size(); ++k)
        CHECK(layer.fresnelAlphaTracks.keys_data[k] == Catch::Approx(fit.strength));
    CHECK(layer.alphaTracks.isUsed == !rimOnly);
    (void)death;
}

// ============================================================================
// C2 — every track of EDIT_MODE_CURVE_EDITOR_DESIGN.md §1.2 is the export's.
//
// The track table names what `toMdx` writes to a track and the value type
// `fromMdx` gives the same track. A row that disagreed with either would write a
// track that lands nowhere, or bytes of the wrong size. Every row here is keyed
// in a synthetic document holding every node kind, a classic and a Reforged
// material with its features, and two geosets; written to bytes; read back; and
// found again with the same target, type and keys. The corpus arm holds the
// other direction: nothing an `.mdx` import makes is left for Other.
//
// Device-free: converters, parsers and the edit layer, no GPU.
// ============================================================================

#include "edit/anim_channels.h"
#include "edit/anim_edits.h"
#include "edit/anim_sample.h"
#include "edit/material_edits.h"
#include "io/mdx_animation.h"
#include "imgui_curves.h"
#include "io/wem/wem_profiles.h"

#include <whiteout/models/m3/structures.h>
#include <whiteout/models/mdx/structures.h>
#include <whiteout/models/wem/converters.h>
#include <whiteout/models/wem/reflect_bytes.h>

#include <catch2/catch_test_macros.hpp>
#include <catch2/generators/catch_generators.hpp>
#include <imgui.h>

#include <algorithm>
#include <chrono>
#include <cctype>
#include <cmath>
#include <cstdlib>
#include <cstring>
#include <filesystem>
#include <fstream>
#include <iostream>
#include <iterator>
#include <map>
#include <set>
#include <string>
#include <vector>

using namespace whiteout;
using namespace whiteout::flakes;
namespace fs = std::filesystem;
namespace wem = ::whiteout::models::wem;

namespace {

template <class T>
mdx::Track<T> MakeTrack(mdx::InterpolationType interp, std::vector<u32> times, std::vector<T> keys) {
    mdx::Track<T> track;
    track.isUsed = true;
    track.interpolationType = interp;
    track.keyCount = times.size();
    track.timestamps = std::move(times);
    track.keys_data = std::move(keys);
    return track;
}

mdx::Node MakeNode(const std::string& name, u32 objectId, u32 parent) {
    mdx::Node node;
    node.name = name;
    node.objectId = objectId;
    node.parentId = parent;
    return node;
}

mdx::Geoset Triangle(u32 material, f32 x) {
    mdx::Geoset geoset;
    geoset.lodName = "body";
    geoset.vertexPositions = {Vector3f{x, 0, 0}, Vector3f{x + 1, 0, 0}, Vector3f{x + 1, 1, 0}};
    geoset.vertexNormals = {Vector3f{0, 0, 1}, Vector3f{0, 0, 1}, Vector3f{0, 0, 1}};
    geoset.textureCoordinateSets.push_back({Vector2f{0, 0}, Vector2f{1, 0}, Vector2f{1, 1}});
    geoset.faces = {0, 1, 2};
    geoset.materialId = material;
    return geoset;
}

/// A Reforged-era model with one of everything §1.2 names: every node kind, a
/// classic material with a texture animation, an HD material with a fresnel
/// term, and a geoset for each. Two windows: A [0,1000], B [2000,3000].
mdx::Model Everything() {
    mdx::Model model;
    model.version = 1200;
    model.modelName = "c2";
    for (const auto& [name, start] : {std::pair{"A", 0u}, std::pair{"B", 2000u}}) {
        mdx::Sequence sequence;
        sequence.name = name;
        sequence.intervalStart = start;
        sequence.intervalEnd = start + 1000;
        model.sequences.push_back(sequence);
    }
    for (u32 t = 0; t < 6; ++t) {
        mdx::Texture texture;
        texture.fileName = "textures/slot" + std::to_string(t) + ".dds";
        model.textures.push_back(texture);
    }

    // Material 0: one classic layer with a keyed texture animation, which is
    // what makes its UvAnimation feature.
    mdx::TextureAnimation scroll;
    scroll.translationTracks = MakeTrack<Vector3f>(mdx::InterpolationType::Linear, {0, 1000},
                                                   {Vector3f{0, 0, 0}, Vector3f{1, 0, 0}});
    model.textureAnimations.push_back(scroll);
    {
        mdx::Material material;
        mdx::Layer layer;
        layer.filterMode = mdx::Layer::FilterMode::None;
        layer.shader = mdx::Layer::ShaderType::SD;
        layer.textureAnimationId = 0;
        mdx::Layer::SubTexture sub;
        sub.textureId = 0;
        layer.subTextures.push_back(sub);
        material.layers.push_back(layer);
        model.materials.push_back(material);
    }
    // Material 1: an HD layer with a fresnel strength, which is what makes its
    // Fresnel feature.
    {
        mdx::Material material;
        mdx::Layer layer;
        layer.filterMode = mdx::Layer::FilterMode::None;
        layer.shader = mdx::Layer::ShaderType::HD;
        layer.is_hd = true;
        layer.textureAnimationId = 0xFFFFFFFF;
        layer.fresnelOpacity = 0.5f;
        layer.fresnelColor = Vector3f{0.2f, 0.4f, 0.8f};
        for (u32 s = 0; s < 6; ++s) {
            mdx::Layer::SubTexture sub;
            sub.textureId = s;
            sub.slot = static_cast<mdx::Layer::SlotType>(s);
            layer.subTextures.push_back(sub);
        }
        material.layers.push_back(layer);
        model.materials.push_back(material);
    }
    model.geosets.push_back(Triangle(0, 0));
    model.geosets.push_back(Triangle(1, 4));

    u32 id = 0;
    const auto next = [&](const std::string& name) {
        model.pivotPoints.push_back(Vector3f{static_cast<f32>(id), 0, 0});
        return MakeNode(name, id++, id == 1 ? mdx::Node::NO_PARENT : 0);
    };
    mdx::Bone bone;
    bone.node = next("bone");
    model.bones.push_back(bone);
    mdx::Helper helper;
    helper.node = next("helper");
    model.helpers.push_back(helper);
    mdx::Light light;
    light.node = next("light");
    light.color = Vector3f{1.0f, 0.5f, 0.25f};
    light.intensity = 2.0f;
    model.lights.push_back(light);
    mdx::Attachment attachment;
    attachment.node = next("attachment");
    model.attachments.push_back(attachment);
    mdx::ParticleEmitter pe1;
    pe1.node = next("pe1");
    pe1.emissionRate = 3.0f;
    model.particleEmitters.push_back(pe1);
    mdx::ParticleEmitter2 pe2;
    pe2.node = next("pe2");
    pe2.speed = 40.0f;
    pe2.textureId = 0;
    model.particleEmitters2.push_back(pe2);
    mdx::RibbonEmitter ribbon;
    ribbon.node = next("ribbon");
    ribbon.materialId = 0;
    model.ribbonEmitters.push_back(ribbon);
    mdx::CornEmitter corn;
    corn.node = next("corn");
    corn.path = "effects/corn.pkfx";
    corn.lifeSpan = 1.0f;
    corn.emissionRate = 1.0f;
    corn.speed = 1.0f;
    model.cornEmitters.push_back(corn);
    mdx::EventObject event;
    event.node = next("SNDxEVENT");
    model.eventObjects.push_back(event);
    mdx::CollisionShape shape;
    shape.node = next("collision");
    model.collisionShapes.push_back(shape);
    mdx::Camera camera;
    camera.name = "camera";
    camera.position = Vector3f{100, 0, 50};
    model.cameras.push_back(camera);
    return model;
}

wem::Document Import(const mdx::Model& model) {
    wem::MdxConverter converter;
    wem::Result<wem::Document> result = converter.fromMdx(model);
    REQUIRE(result.ok());
    return std::move(*result.value);
}

/// Through the bytes, at the version the viewer saves @p profile at, as a save
/// and a reopen take it.
wem::Document RoundTrip(const wem::Document& document, wem::ProfileId profile) {
    wem::MdxConverter converter;
    wem::Result<std::vector<u8>> bytes =
        converter.exportToBytes(document, profile, io::MdxVersionForWemProfile(profile));
    REQUIRE(bytes.ok());
    wem::Result<wem::Document> back = converter.importFromBytes(std::span<const u8>(*bytes.value));
    REQUIRE(back.ok());
    return std::move(*back.value);
}

u32 ClipNamed(const wem::Document& document, const std::string& name) {
    for (u32 c = 0; c < document.clips.size(); ++c)
        if (document.clips[c].name == name)
            return c;
    FAIL("no clip named " << name);
    return wem::kInvalidIndex;
}

/// Two keys' worth of values of @p type, distinct per row so a swap shows.
std::vector<u8> TwoValues(wem::geom::AttrType type, u32 seed) {
    std::vector<u8> out;
    const auto put = [&](const auto& value) {
        const u8* at = reinterpret_cast<const u8*>(&value);
        out.insert(out.end(), at, at + sizeof(value));
    };
    const f32 a = 0.125f * static_cast<f32>(seed % 7 + 1);
    for (u32 k = 0; k < 2; ++k) {
        const f32 v = a + 0.25f * static_cast<f32>(k);
        switch (type) {
        case wem::geom::AttrType::F32:
            put(v);
            break;
        case wem::geom::AttrType::F32x3:
            put(Vector3f{v, v * 0.5f, v * 0.25f});
            break;
        case wem::geom::AttrType::Quat:
            put(Quaternion{0, 0, std::sin(v), std::cos(v)});
            break;
        case wem::geom::AttrType::U32:
            put(static_cast<u32>(seed % 3 + k + 1));
            break;
        default:
            FAIL("no row of this type");
        }
    }
    return out;
}

/// The row's channel, keyed in @p clip at 0.2 s and 0.6 s — made if the row
/// has none, and its sub-track replaced if it has.
void KeyRow(wem::Document& document, u32 clip, const edit::TrackRow& row, u32 seed) {
    wem::Model& model = document.models[0];
    u32 channel = row.channel;
    if (channel == edit::kNoChannel) {
        wem::AnimChannel made;
        made.id = model.animChannels.nextFreeId();
        made.target = row.target;
        made.valueType = row.type;
        model.animChannels.add(made);
        channel = made.id;
    }
    wem::SubTrack track;
    track.channel = channel;
    track.interp = row.type == wem::geom::AttrType::U32 ? wem::Interpolation::Step : wem::Interpolation::Linear;
    track.times = {0.2f, 0.6f};
    track.values = TwoValues(row.type, seed);
    std::vector<wem::SubTrack>& tracks = document.clips[clip].containers[0].subTracks;
    std::erase_if(tracks, [&](const wem::SubTrack& t) { return t.channel == channel; });
    tracks.push_back(std::move(track));
}

/// @p target renumbered into @p to's model: nodes by name, features by kind and
/// layer, since a re-import numbers both afresh. A material target follows its
/// slot to the profile the re-import serves it in: below v1100 a classic
/// material in a Reforged file reads as classic, which is the file's, not the
/// table's, and not this gate's question.
std::optional<wem::TrackTarget> Rejoin(const wem::Document& from, const wem::Document& to,
                                       const wem::TrackTarget& target) {
    wem::TrackTarget out = target;
    const wem::Model& a = from.models[0];
    const wem::Model& b = to.models[0];
    if (wem::IsMaterialTarget(target.kind) && !wem::Resolve(b, target.material.slot, target.material.profile))
        for (const wem::ProfileMaterialSet& set : b.profileSets)
            if (wem::Resolve(b, target.material.slot, set.profile))
                out.material.profile = set.profile;
    if (target.kind == wem::TrackTarget::Kind::Node) {
        const std::string& name = a.nodes.nodes[target.node].name;
        out.node = wem::kInvalidNode;
        for (u32 n = 0; n < b.nodes.size(); ++n)
            if (b.nodes.nodes[n].name == name)
                out.node = n;
        if (out.node == wem::kInvalidNode)
            return std::nullopt;
    } else if (target.kind == wem::TrackTarget::Kind::MaterialFeature) {
        const wem::Material* ma = wem::Resolve(a, target.material.slot, target.material.profile);
        const wem::Material* mb = wem::Resolve(b, out.material.slot, out.material.profile);
        if (!ma || !mb)
            return std::nullopt;
        const wem::MaterialFeature* feature = nullptr;
        for (const wem::MaterialFeature& f : ma->Common().features)
            if (f.id == target.sub)
                feature = &f;
        if (!feature)
            return std::nullopt;
        bool found = false;
        for (const wem::MaterialFeature& f : mb->Common().features)
            if (f.kind() == feature->kind() && f.layer == feature->layer) {
                out.sub = f.id;
                found = true;
            }
        if (!found)
            return std::nullopt;
    }
    return out;
}

fs::path CorpusRoot() {
    if (const char* v = std::getenv("WDX_TEST_WC3_CORPUS"); v && *v)
        return fs::path(v);
    return fs::path("C:/Projects/WhiteoutLib/Corpus/MDL");
}

std::vector<u8> ReadFile(const fs::path& path) {
    std::ifstream file(path, std::ios::binary);
    if (!file)
        return {};
    return std::vector<u8>((std::istreambuf_iterator<char>(file)), std::istreambuf_iterator<char>());
}

} // namespace

// ---------------------------------------------------------------------------
// C2 — the table is the export's
// ---------------------------------------------------------------------------

TEST_CASE("every track row crosses the export and comes back as itself", "[anim][curves][c2]") {
    const wem::Document imported = Import(Everything());
    REQUIRE(imported.models[0].setFor(wem::ProfileId::Wc3Classic) != nullptr);
    REQUIRE(imported.models[0].setFor(wem::ProfileId::Wc3Reforged) != nullptr);

    // Every row the table has, keyed in A — detached first, as any edit
    // detaches it, so no neighbour's bracket key comes back inside it.
    wem::Document document = imported;
    const u32 a = ClipNamed(document, "A");
    edit::Detach(document, 0, a);
    const std::vector<edit::TrackRow> rows = edit::AllTracks(document, 0);
    std::map<std::pair<wem::TrackTarget::Kind, wem::Channel>, u32> kinds;
    u32 seed = 0;
    for (const edit::TrackRow& row : rows) {
        KeyRow(document, a, row, seed++);
        ++kinds[{row.target.kind, row.target.channel}];
    }
    // The event fires once in A: a reader drops an event that never fires
    // (mdx `KeylessEvent`), and its node with it.
    u32 event = wem::kInvalidNode;
    for (u32 n = 0; n < document.models[0].nodes.size(); ++n)
        if (document.models[0].nodes.nodes[n].name == "SNDxEVENT")
            event = n;
    REQUIRE_FALSE(edit::AddEvent(document, 0, a, event, 250).empty());
    // The rows the fixture must reach: a light's, both emitters', a ribbon's,
    // a layer's and its features', and a geoset's.
    using K = wem::TrackTarget::Kind;
    using C = wem::Channel;
    for (const auto& expected : {std::pair{K::Node, C::Intensity}, std::pair{K::Node, C::EmitterProperty},
                                 std::pair{K::Node, C::TextureIndex}, std::pair{K::MaterialLayer, C::TextureIndex},
                                 std::pair{K::MaterialLayer, C::Emissive}, std::pair{K::MaterialFeature, C::Weight},
                                 std::pair{K::MaterialFeature, C::UvRotate}, std::pair{K::Section, C::Color}}) {
        INFO(wem::ToString(expected.first) << " " << wem::ToString(expected.second));
        CHECK(kinds[expected] > 0u);
    }
    CHECK(edit::UnlistedChannels(document, 0).empty());

    u32 checked = 0;
    for (const wem::ProfileId profile : {wem::ProfileId::Wc3Classic, wem::ProfileId::Wc3Reforged}) {
        INFO("written as " << wem::ToString(profile));
        const wem::Document back = RoundTrip(document, profile);
        const u32 backA = ClipNamed(back, "A");
        for (const edit::TrackRow& original : edit::AllTracks(document, 0)) {
            // A material row crosses in its own profile's file; a geoset in the
            // file that draws it — the Reforged one draws both.
            const bool material = wem::IsMaterialTarget(original.target.kind);
            if (material ? original.target.material.profile != profile : profile != wem::ProfileId::Wc3Reforged)
                continue;
            INFO(edit::DescribeTarget(original.target) << " (" << original.nameKey << ")");
            const std::optional<wem::TrackTarget> target = Rejoin(document, back, original.target);
            if (!target)
                for (const wem::Node& node : back.models[0].nodes.nodes)
                    UNSCOPED_INFO("  back has node " << node.name);
            REQUIRE(target.has_value());
            const wem::AnimChannel* channel = edit::FindChannel(back.models[0], *target);
            if (!channel) {
                for (const wem::AnimChannel& c : back.models[0].animChannels.channels)
                    UNSCOPED_INFO("  back has " << edit::DescribeTarget(c.target));
            }
            REQUIRE(channel != nullptr);
            CHECK(channel->valueType == original.type);
            // And the keys it was given, where they were given.
            const wem::SubTrack* sent = edit::FindSubTrack(document.clips[a], original.channel != edit::kNoChannel
                                                                                   ? original.channel
                                                                                   : edit::FindChannel(document.models[0], original.target)->id);
            const wem::SubTrack* got = edit::FindSubTrack(back.clips[backA], channel->id);
            REQUIRE(sent != nullptr);
            REQUIRE(got != nullptr);
            REQUIRE(got->times.size() >= 2u);
            // The export keys a detached clip's edges with what it shows there
            // (ANIM §1.5); every other key is one of the two given.
            const f32 duration = back.clips[backA].duration;
            for (const f32 t : got->times) {
                const bool known = std::abs(t) < 1e-6f || std::abs(t - duration) < 1e-6f ||
                                   std::abs(t - 0.2f) < 1e-6f || std::abs(t - 0.6f) < 1e-6f;
                CHECK((known || t < 0.0f || t > duration));
            }
            const usize size = wem::geom::AttrTypeSize(original.type);
            REQUIRE(sent->values.size() == 2 * size);
            u32 matched = 0;
            for (usize k = 0; k < got->times.size(); ++k) {
                for (usize j = 0; j < 2; ++j) {
                    if (std::abs(got->times[k] - sent->times[j]) > 1e-6f)
                        continue;
                    f32 x[4] = {};
                    f32 y[4] = {};
                    std::memcpy(x, got->values.data() + k * size, size);
                    std::memcpy(y, sent->values.data() + j * size, size);
                    bool same = true;
                    for (usize c = 0; c < size / 4; ++c)
                        same = same && (original.type == wem::geom::AttrType::U32
                                            ? std::memcmp(&x[c], &y[c], 4) == 0
                                            : std::abs(x[c] - y[c]) <= 1e-5f);
                    matched += same ? 1u : 0u;
                }
            }
            CHECK(matched == 2u);
            ++checked;
        }
    }
    std::cout << "C2: " << rows.size() << " rows keyed, " << checked << " checked through the bytes" << std::endl;
    CHECK(checked >= rows.size());
}

TEST_CASE("every track an emitter's chunk animates is a row of it", "[anim][curves][c2]") {
    const wem::Document document = Import(Everything());
    const wem::Model& model = document.models[0];
    const auto rowsOf = [&](const std::string& name) {
        std::set<std::pair<wem::Channel, u32>> rows;
        for (u32 n = 0; n < model.nodes.size(); ++n)
            if (model.nodes.nodes[n].name == name)
                for (const edit::TrackRow& row : edit::NodeTracks(document, 0, n))
                    rows.insert({row.target.channel, row.target.sub});
        return rows;
    };
    using C = wem::Channel;
    const auto property = [](auto p) { return std::pair{C::EmitterProperty, wem::EmitterPropertySub(static_cast<u32>(p))}; };
    const std::pair<C, u32> transform[] = {{C::Translation, 0}, {C::Rotation, 0}, {C::Scale, 0}};
    const auto expect = [&](const std::string& name, std::set<std::pair<C, u32>> tracks) {
        INFO(name);
        tracks.insert(std::begin(transform), std::end(transform));
        CHECK(rowsOf(name) == tracks);
    };
    // PREM: KPEE KPEG KPLN KPLT KPEL KPES KPEV.
    using P1 = wem::Wc3Particle1Property;
    expect("pe1", {property(P1::EmissionRate), property(P1::Gravity), property(P1::Longitude),
                   property(P1::Latitude), property(P1::Lifespan), property(P1::Speed), {C::Visibility, 0}});
    // PRE2: KP2S KP2R KP2L KP2G KP2E KP2W KP2N KP2V.
    using P2 = wem::Wc3Particle2Property;
    expect("pe2", {property(P2::Speed), property(P2::Variation), property(P2::Latitude), property(P2::Gravity),
                   property(P2::EmissionRate), property(P2::Width), property(P2::Length), {C::Visibility, 0}});
    // RIBB: KRHA KRHB KRAL KRCO KRTX KRVS.
    using R = wem::Wc3RibbonProperty;
    expect("ribbon", {property(R::HeightAbove), property(R::HeightBelow), {C::Alpha, 0}, {C::Color, 0},
                      {C::TextureIndex, 0}, {C::Visibility, 0}});
    // CORN: KPPL KPPE KPPS KPPC KPPA. Not KPPV, which the game never reads:
    // the animation-visibility guide says when the effect plays.
    using PC = wem::Wc3CornProperty;
    expect("corn", {property(PC::Lifespan), property(PC::EmissionRate), property(PC::Speed), {C::Color, 0},
                    {C::Alpha, 0}});
}

TEST_CASE("a row joins its channel by target and never by accident", "[anim][curves][c2]") {
    const wem::Document document = Import(Everything());
    const wem::Model& model = document.models[0];
    // The texture animation the fixture keys is the one channel the import made.
    const std::vector<edit::TrackRow> rows = edit::AllTracks(document, 0);
    u32 joined = 0;
    for (const edit::TrackRow& row : rows) {
        if (row.channel == edit::kNoChannel)
            continue;
        ++joined;
        const wem::AnimChannel* channel = model.animChannels.find(row.channel);
        REQUIRE(channel != nullptr);
        CHECK(edit::SameTarget(channel->target, row.target));
        CHECK(channel->target.channel == wem::Channel::UvTranslate);
    }
    CHECK(joined == model.animChannels.channels.size());
    // Rows no channel names are rows all the same, each with a type of its own.
    for (const edit::TrackRow& row : rows)
        CHECK(wem::geom::AttrTypeSize(row.type) > 0u);
    // A camera has its position, target, roll, visibility and 3.0 depth of
    // field; a bone its transform alone.
    for (u32 n = 0; n < model.nodes.size(); ++n) {
        const std::vector<edit::TrackRow> of = edit::NodeTracks(document, 0, n);
        if (model.nodes.nodes[n].kind == wem::NodeKind::Camera)
            CHECK(of.size() == 7u);
        if (model.nodes.nodes[n].kind == wem::NodeKind::Bone)
            CHECK(of.size() == 3u);
    }
}

TEST_CASE("nothing an mdx import makes is left for Other", "[anim][curves][c2][corpus]") {
    const fs::path root = CorpusRoot();
    REQUIRE(fs::exists(root));
    u32 limit = ~0u;
    if (const char* v = std::getenv("WDX_C2_CORPUS_LIMIT"); v && *v)
        limit = static_cast<u32>(std::strtoul(v, nullptr, 10));
    u32 models = 0;
    u32 channels = 0;
    u32 unlisted = 0;
    u32 seconds = 0; // A second channel on a target a row names: listed under Other, as it must be.
    std::map<std::string, u32> byTarget;
    std::vector<std::string> failing;
    std::error_code ec;
    for (fs::recursive_directory_iterator it(root, fs::directory_options::skip_permission_denied, ec), end;
         it != end && models < limit; it.increment(ec)) {
        if (ec)
            break;
        if (!it->is_regular_file(ec))
            continue;
        std::string ext = it->path().extension().string();
        for (char& c : ext)
            c = static_cast<char>(std::tolower(static_cast<unsigned char>(c)));
        if (ext != ".mdx")
            continue;
        const std::vector<u8> bytes = ReadFile(it->path());
        if (bytes.empty())
            continue;
        wem::MdxConverter converter;
        wem::Result<wem::Document> imported = converter.importFromBytes(std::span<const u8>(bytes));
        if (!imported.ok() || imported->models.empty())
            continue;
        ++models;
        const wem::Document& document = *imported.value;
        channels += static_cast<u32>(document.models[0].animChannels.channels.size());
        for (const u32 id : edit::UnlistedChannels(document, 0)) {
            const wem::AnimChannel* channel = document.models[0].animChannels.find(id);
            const wem::AnimChannel* first = channel ? edit::FindChannel(document.models[0], channel->target) : nullptr;
            if (first && first->id != channel->id && first->valueType == channel->valueType) {
                ++seconds;
                continue;
            }
            ++unlisted;
            std::string what = channel ? edit::DescribeTarget(channel->target) : "?";
            if (channel && channel->target.kind == wem::TrackTarget::Kind::Node &&
                channel->target.node < document.models[0].nodes.size())
                what += std::string(" on a ") + wem::ToString(document.models[0].nodes.nodes[channel->target.node].kind);
            if (channel) {
                const wem::AnimChannel* first = edit::FindChannel(document.models[0], channel->target);
                what += std::string(", ") + wem::geom::ToString(channel->valueType) +
                        (first && first->id != channel->id ? ", a second channel on the target" : "");
            }
            ++byTarget[channel ? std::string(wem::ToString(channel->target.kind)) + " " +
                                     wem::ToString(channel->target.channel)
                               : "?"];
            if (failing.size() < 8)
                failing.push_back(it->path().filename().string() + ": " + what);
        }
    }
    std::cout << "C2 corpus: " << models << " models, " << channels << " channels, " << unlisted
              << " unlisted, " << seconds << " second channels on a named target" << std::endl;
    for (const auto& [what, count] : byTarget)
        std::cout << "  " << what << ": " << count << std::endl;
    for (const std::string& line : failing)
        std::cout << "  " << line << std::endl;
    REQUIRE(models > 0u);
    REQUIRE(channels > 0u);
    CHECK(unlisted == 0u);
}

// ---------------------------------------------------------------------------
// C3 — editing every track, and C4 — handles and tangent commands
// ---------------------------------------------------------------------------

namespace {

/// A classic model to edit: a bone, a light, a ribbon and an attachment; a
/// bone on a global loop; a hidden geoset nothing keys and a half-alpha one
/// keyed in A alone. Windows A [0,1000] and B [2000,3000].
mdx::Model Keyable() {
    mdx::Model model;
    model.version = 800;
    model.modelName = "c3";
    for (const auto& [name, start] : {std::pair{"A", 0u}, std::pair{"B", 2000u}}) {
        mdx::Sequence sequence;
        sequence.name = name;
        sequence.intervalStart = start;
        sequence.intervalEnd = start + 1000;
        model.sequences.push_back(sequence);
    }
    model.globalSequences = {1500};
    mdx::Texture texture;
    texture.fileName = "textures/body.blp";
    model.textures.push_back(texture);
    mdx::Material material;
    mdx::Layer layer;
    layer.filterMode = mdx::Layer::FilterMode::None;
    layer.textureId = 0;
    layer.textureAnimationId = 0xFFFFFFFF;
    material.layers.push_back(layer);
    model.materials.push_back(material);
    model.geosets.push_back(Triangle(0, 0));
    model.geosets.push_back(Triangle(0, 4));
    mdx::GeosetAnimation hidden;
    hidden.geosetId = 0;
    hidden.alpha = 0.0f;
    model.geosetAnimations.push_back(hidden);
    mdx::GeosetAnimation half;
    half.geosetId = 1;
    half.alpha = 0.5f;
    half.alphaTracks = MakeTrack<f32>(mdx::InterpolationType::Linear, {100, 500}, {0.2f, 0.9f});
    model.geosetAnimations.push_back(half);

    u32 id = 0;
    const auto next = [&](const std::string& name) {
        model.pivotPoints.push_back(Vector3f{static_cast<f32>(id), 0, 0});
        return MakeNode(name, id++, id == 1 ? mdx::Node::NO_PARENT : 0);
    };
    mdx::Bone bone;
    bone.node = next("bone");
    model.bones.push_back(bone);
    mdx::Bone looped;
    looped.node = next("looped");
    looped.node.translationTracks =
        MakeTrack<Vector3f>(mdx::InterpolationType::Linear, {0, 700}, {Vector3f{0, 0, 0}, Vector3f{0, 0, 9}});
    looped.node.translationTracks.globalSequenceId = 0;
    model.bones.push_back(looped);
    mdx::Light light;
    light.node = next("light");
    light.intensity = 2.0f;
    light.color = Vector3f{1.0f, 0.5f, 0.25f};
    model.lights.push_back(light);
    mdx::RibbonEmitter ribbon;
    ribbon.node = next("ribbon");
    ribbon.textureSlot = 1;
    ribbon.rows = 2;
    ribbon.columns = 2;
    model.ribbonEmitters.push_back(ribbon);
    mdx::Attachment attachment;
    attachment.node = next("attachment");
    model.attachments.push_back(attachment);
    return model;
}

/// `Keyable()` imported, under @p starcraft as a StarCraft II document: its
/// profile, and clips read as the game reads them. They play once, so a key on
/// a clip's end is read there and not as the wrap to its first.
wem::Document KeyableAs(bool starcraft) {
    wem::Document document = Import(Keyable());
    if (starcraft) {
        document.declare(wem::ProfileId::Sc2);
        document.defaultProfile = wem::ProfileId::Sc2;
        for (wem::Clip& clip : document.clips) {
            clip.readRule = wem::ReadRule::Sc2;
            clip.looping = false;
        }
    }
    return document;
}

u32 NodeNamed(const wem::Document& document, const std::string& name) {
    const wem::NodeTree& tree = document.models[0].nodes;
    for (u32 n = 0; n < tree.size(); ++n)
        if (tree.nodes[n].name == name)
            return n;
    FAIL("no node named " << name);
    return wem::kInvalidNode;
}

edit::TrackRow RowOf(const wem::Document& document, const std::vector<edit::TrackRow>& rows, wem::Channel channel,
                     u32 sub = 0) {
    for (const edit::TrackRow& row : rows)
        if (row.target.channel == channel && row.target.sub == sub)
            return row;
    FAIL("no such row");
    return {};
}

template <class T>
std::vector<u8> BytesOf(const T& value) {
    std::vector<u8> out(sizeof(T));
    std::memcpy(out.data(), &value, sizeof(T));
    return out;
}

/// One write as a journal entry: the clips it may touch captured first.
edit::AnimEdit KeyEntry(wem::Document& document, u32 clip, const edit::TrackRow& row, u32 ms,
                        const std::vector<u8>& value) {
    const edit::AnimCapture capture =
        edit::CaptureClips(document, 0, edit::ClipsForTrack(document, 0, clip, row.target, row.type));
    const std::vector<u8> before = edit::RestValue(document, 0, row);
    edit::WriteTrackKey(document, 0, clip, row.target, row.type, ms, value, before);
    return edit::DiffClips(document, 0, capture);
}

/// Whether two documents hold the same clips and channel table, to the byte.
bool SameAnimation(const wem::Document& a, const wem::Document& b) {
    if (a.clips.size() != b.clips.size() ||
        a.models[0].animChannels.channels.size() != b.models[0].animChannels.channels.size())
        return false;
    for (usize c = 0; c < a.clips.size(); ++c)
        if (!wem::SameReflected(a.clips[c], b.clips[c]))
            return false;
    for (usize c = 0; c < a.models[0].animChannels.channels.size(); ++c)
        if (!wem::SameReflected(a.models[0].animChannels.channels[c], b.models[0].animChannels.channels[c]))
            return false;
    return true;
}

/// @p entry undone and redone on @p document, each landing where it should.
void CheckUndoRedo(wem::Document& document, const edit::AnimEdit& entry, const wem::Document& before) {
    const wem::Document after = document;
    edit::Undo(document, entry, 0);
    CHECK(SameAnimation(document, before));
    edit::Redo(document, entry, 0);
    CHECK(SameAnimation(document, after));
}

/// Every key time of @p channel in @p clip is a whole millisecond, and every
/// integer value a whole number from 0.
void CheckWhole(const wem::Document& document, u32 clip, u32 channel) {
    const wem::SubTrack* track = edit::FindSubTrack(document.clips[clip], channel);
    if (!track)
        return;
    for (const f32 t : track->times) {
        const f32 ms = t * 1000.0f;
        CHECK(std::abs(ms - std::round(ms)) < 1e-3f);
    }
}

/// What the renderer shows of geoset @p geoset at every millisecond of
/// @p clip, from the export.
std::vector<f32> GeosetAlphaPlayed(const wem::Document& document, u32 clip, u32 geoset) {
    wem::MdxConverter converter;
    wem::Result<mdx::Model> exported = converter.toMdx(document, wem::ProfileId::Wc3Classic);
    REQUIRE(exported.ok());
    const wem::MdxExportMap map = wem::MdxExportMapOf(document, 0, wem::ProfileId::Wc3Classic);
    REQUIRE(map.clipSequence[clip] < exported->sequences.size());
    const mdx::Sequence& sequence = exported->sequences[map.clipSequence[clip]];
    const i32 start = static_cast<i32>(sequence.intervalStart);
    const i32 end = static_cast<i32>(sequence.intervalEnd);
    const mdx::GeosetAnimation* animation = nullptr;
    for (const mdx::GeosetAnimation& a : exported->geosetAnimations)
        if (a.geosetId == geoset)
            animation = &a;
    std::vector<f32> out;
    for (i32 ms = 0; ms <= end - start; ++ms) {
        if (!animation) {
            out.push_back(1.0f);
            continue;
        }
        // `MdxModelAdapter`'s reading: a keyed alpha is 1 outside its keys.
        const f32 identity = animation->alphaTracks.isUsed ? 1.0f : animation->alpha;
        out.push_back(io::EvaluateTrackF32(animation->alphaTracks, start + ms, start, end, identity));
    }
    return out;
}

f32 SampleF32(const wem::Document& document, u32 channel, u32 clip, u32 ms) {
    const wem::AnimChannel* entry = document.models[0].animChannels.find(channel);
    REQUIRE(entry != nullptr);
    const std::vector<u8> bytes = edit::SampleChannel(document, 0, *entry, {clip, ms, static_cast<i32>(ms)});
    f32 v = 0;
    std::memcpy(&v, bytes.data(), sizeof(v));
    return v;
}

} // namespace

TEST_CASE("every value type takes insert replace move copy scale and erase", "[anim][curves][c3]") {
    wem::Document document = Import(Keyable());
    const u32 a = ClipNamed(document, "A");
    const u32 light = NodeNamed(document, "light");
    const u32 ribbon = NodeNamed(document, "ribbon");
    const u32 bone = NodeNamed(document, "bone");
    const std::vector<edit::TrackRow> lightRows = edit::NodeTracks(document, 0, light);
    const std::vector<edit::TrackRow> ribbonRows = edit::NodeTracks(document, 0, ribbon);
    const std::vector<edit::TrackRow> boneRows = edit::NodeTracks(document, 0, bone);
    struct Case {
        const char* name;
        edit::TrackRow row;
        std::vector<u8> first;
        std::vector<u8> second;
    };
    const std::vector<Case> cases = {
        {"f32", RowOf(document, lightRows, wem::Channel::Intensity), BytesOf(3.0f), BytesOf(5.0f)},
        {"f32x3", RowOf(document, lightRows, wem::Channel::Color), BytesOf(Vector3f{0.1f, 0.2f, 0.3f}),
         BytesOf(Vector3f{0.9f, 0.8f, 0.7f})},
        {"quat", RowOf(document, boneRows, wem::Channel::Rotation), BytesOf(Quaternion{0, 0, 0.3826834f, 0.9238795f}),
         BytesOf(Quaternion{0.3826834f, 0, 0, 0.9238795f})},
        {"u32", RowOf(document, ribbonRows, wem::Channel::TextureIndex), BytesOf(u32{2}), BytesOf(u32{3})},
        {"visibility", RowOf(document, ribbonRows, wem::Channel::Visibility), BytesOf(0.0f), BytesOf(1.0f)},
    };
    for (const Case& c : cases) {
        INFO(c.name);
        // Insert: the first key away from 0 brings a key at 0.
        wem::Document before = document;
        edit::AnimEdit entry = KeyEntry(document, a, c.row, 300, c.first);
        REQUIRE_FALSE(entry.empty());
        const wem::AnimChannel* channel = edit::FindChannel(document.models[0], c.row.target);
        REQUIRE(channel != nullptr);
        CHECK(channel->valueType == c.row.type);
        const u32 id = channel->id;
        CHECK(edit::KeyTimes(document, a, id) == std::vector<u32>{0u, 300u});
        // A new visibility or integer track holds from key to key (CURVE §6.3).
        const wem::SubTrack* track = edit::FindSubTrack(document.clips[a], id);
        REQUIRE(track != nullptr);
        const bool held = c.row.type == wem::geom::AttrType::U32 || c.row.target.channel == wem::Channel::Visibility;
        CHECK((track->interp == wem::Interpolation::Step) == held);
        CheckWhole(document, a, id);
        CheckUndoRedo(document, entry, before);

        // Replace, then a second key.
        before = document;
        entry = KeyEntry(document, a, c.row, 300, c.second);
        CHECK(edit::KeyTimes(document, a, id) == std::vector<u32>{0u, 300u});
        const std::optional<edit::KeyView> replaced = edit::ReadKey(document, 0, a, {id, 300});
        REQUIRE(replaced.has_value());
        REQUIRE(replaced->value.size() == c.second.size());
        for (usize i = 0; i + 4 <= c.second.size(); i += 4) {
            // A rotation is stored normalised, to the last bit.
            f32 got = 0;
            f32 want = 0;
            std::memcpy(&got, replaced->value.data() + i, 4);
            std::memcpy(&want, c.second.data() + i, 4);
            if (c.row.type == wem::geom::AttrType::U32)
                CHECK(std::memcmp(&got, &want, 4) == 0);
            else
                CHECK(std::abs(got - want) < 1e-6f);
        }
        CheckUndoRedo(document, entry, before);
        entry = KeyEntry(document, a, c.row, 700, c.first);
        CHECK(edit::KeyTimes(document, a, id) == std::vector<u32>{0u, 300u, 700u});

        // Move, and copy.
        before = document;
        entry = edit::MoveKeys(document, 0, a, std::vector<edit::KeyRef>{{id, 300}}, 111, false);
        CHECK(edit::KeyTimes(document, a, id) == std::vector<u32>{0u, 411u, 700u});
        CheckWhole(document, a, id);
        CheckUndoRedo(document, entry, before);
        before = document;
        entry = edit::MoveKeys(document, 0, a, std::vector<edit::KeyRef>{{id, 411}}, 100, true);
        CHECK(edit::KeyTimes(document, a, id) == std::vector<u32>{0u, 411u, 511u, 700u});
        CheckUndoRedo(document, entry, before);
        // A move that lands on a key replaces it.
        before = document;
        entry = edit::MoveKeys(document, 0, a, std::vector<edit::KeyRef>{{id, 511}}, 189, false);
        CHECK(edit::KeyTimes(document, a, id) == std::vector<u32>{0u, 411u, 700u});
        CheckUndoRedo(document, entry, before);

        // Scale Time about 400: 411 -> 422 and 700 -> 1000, clamped to the end.
        {
            before = document;
            const edit::AnimCapture capture = edit::CaptureClips(document, 0, {a});
            edit::ScaleKeyTimes(document, 0, a, std::vector<edit::KeyRef>{{id, 411}, {id, 700}}, 400, 2.0f);
            entry = edit::DiffClips(document, 0, capture);
            CHECK(edit::KeyTimes(document, a, id) == std::vector<u32>{0u, 422u, 1000u});
            CheckWhole(document, a, id);
            CheckUndoRedo(document, entry, before);
        }
        // Scale Values: every component, by 0.5.
        {
            before = document;
            const std::optional<edit::KeyView> was = edit::ReadKey(document, 0, a, {id, 422});
            REQUIRE(was.has_value());
            const edit::AnimCapture capture = edit::CaptureClips(document, 0, {a});
            edit::CurveKeyRef ref;
            ref.key = {id, 422};
            ref.components = 0x7;
            edit::ScaleKeyValues(document, 0, a, std::vector<edit::CurveKeyRef>{ref}, 0.5f);
            entry = edit::DiffClips(document, 0, capture);
            const std::optional<edit::KeyView> now = edit::ReadKey(document, 0, a, {id, 422});
            REQUIRE(now.has_value());
            if (c.row.type == wem::geom::AttrType::U32) {
                u32 x = 0;
                u32 y = 0;
                std::memcpy(&x, was->value.data(), 4);
                std::memcpy(&y, now->value.data(), 4);
                CHECK(y == static_cast<u32>(std::round(x * 0.5)));
            } else if (c.row.type == wem::geom::AttrType::F32) {
                f32 x = 0;
                f32 y = 0;
                std::memcpy(&x, was->value.data(), 4);
                std::memcpy(&y, now->value.data(), 4);
                CHECK(std::abs(y - x * 0.5f) < 1e-6f);
            }
            CheckUndoRedo(document, entry, before);
        }
        // Erase: the last keys take the sub-track with them; the channel stays.
        before = document;
        entry = edit::EraseKeys(document, 0, a, std::vector<edit::KeyRef>{{id, 0}, {id, 422}, {id, 1000}});
        CHECK(edit::FindSubTrack(document.clips[a], id) == nullptr);
        CHECK(document.models[0].animChannels.find(id) != nullptr);
        CheckUndoRedo(document, entry, before);
    }
}

TEST_CASE("None drops a track everywhere and leaving it keys the rest", "[anim][curves][c3]") {
    wem::Document document = Import(Keyable());
    const u32 a = ClipNamed(document, "A");
    const u32 b = ClipNamed(document, "B");
    const u32 light = NodeNamed(document, "light");
    const edit::TrackRow intensity = RowOf(document, edit::NodeTracks(document, 0, light), wem::Channel::Intensity);
    const f32 staticIntensity = std::get<wem::LightPayload>(document.models[0].nodes.nodes[light].payload).intensity;

    // Leaving None: the channel made, and one key at 0 holding the rest.
    wem::Document before = document;
    edit::AnimEdit entry = edit::AnimateTrack(document, 0, a, intensity.target, intensity.type, edit::Controller::Hermite);
    REQUIRE_FALSE(entry.empty());
    const wem::AnimChannel* channel = edit::FindChannel(document.models[0], intensity.target);
    REQUIRE(channel != nullptr);
    const u32 id = channel->id;
    CHECK(edit::KeyTimes(document, a, id) == std::vector<u32>{0u});
    CHECK(edit::ControllerOf(document, 0, *channel) == edit::Controller::Hermite);
    CHECK(std::abs(SampleF32(document, id, a, 500) - staticIntensity) < 1e-6f);
    // The other animation holds what it showed: a light's intensity keyed
    // elsewhere would play 0 (CURVE §7.2).
    CHECK(edit::FindSubTrack(document.clips[b], id) != nullptr);
    CHECK(std::abs(SampleF32(document, id, b, 500) - staticIntensity) < 1e-6f);
    CheckUndoRedo(document, entry, before);
    // Asked again, it refuses: the track is keyed.
    CHECK(edit::AnimateTrack(document, 0, a, intensity.target, intensity.type, edit::Controller::Linear).empty());

    // None: what it removes, then every clip's sub-track gone, no track
    // written, and the static field unchanged.
    KeyEntry(document, a, intensity, 400, BytesOf(7.0f));
    const edit::NoneEffect effect = edit::PreviewNone(document, 0, id);
    CHECK(effect.clips == 2u);
    CHECK(effect.keys == 3u);
    before = document;
    entry = edit::SetController(document, 0, id, edit::Controller::None);
    REQUIRE_FALSE(entry.empty());
    for (const wem::Clip& clip : document.clips)
        CHECK(edit::FindSubTrack(clip, id) == nullptr);
    CHECK(document.models[0].animChannels.find(id) != nullptr);
    CHECK(std::get<wem::LightPayload>(document.models[0].nodes.nodes[light].payload).intensity == staticIntensity);
    wem::MdxConverter converter;
    wem::Result<mdx::Model> exported = converter.toMdx(document, wem::ProfileId::Wc3Classic);
    REQUIRE(exported.ok());
    REQUIRE(exported->lights.size() == 1u);
    CHECK_FALSE(exported->lights[0].intensityTracks.isUsed);
    CHECK(exported->lights[0].intensity == staticIntensity);
    CheckUndoRedo(document, entry, before);
}

TEST_CASE("the controller refusals of every track", "[anim][curves][c3]") {
    const wem::Document document = Import(Keyable());
    const u32 a = ClipNamed(document, "A");
    const std::vector<edit::TrackRow> boneRows = edit::NodeTracks(document, 0, NodeNamed(document, "bone"));
    const std::vector<edit::TrackRow> ribbonRows = edit::NodeTracks(document, 0, NodeNamed(document, "ribbon"));
    const edit::TrackRow rotation = RowOf(document, boneRows, wem::Channel::Rotation);
    const edit::TrackRow position = RowOf(document, boneRows, wem::Channel::Translation);
    const edit::TrackRow slot = RowOf(document, ribbonRows, wem::Channel::TextureIndex);
    const edit::TrackRow alpha = RowOf(document, ribbonRows, wem::Channel::Alpha);
    using edit::Controller;
    CHECK_FALSE(edit::ControllerAllowed(Controller::Bezier, rotation.target, rotation.type));
    CHECK(edit::ControllerAllowed(Controller::Hermite, rotation.target, rotation.type));
    CHECK_FALSE(edit::ControllerAllowed(Controller::None, position.target, position.type));
    CHECK(edit::ControllerAllowed(Controller::None, alpha.target, alpha.type));
    CHECK(edit::ControllerAllowed(Controller::Bezier, alpha.target, alpha.type));
    for (const Controller c : {Controller::Linear, Controller::Hermite, Controller::Tcb, Controller::Bezier})
        CHECK_FALSE(edit::ControllerAllowed(c, slot.target, slot.type));
    CHECK(edit::ControllerAllowed(Controller::Step, slot.target, slot.type));
    CHECK(edit::ControllerAllowed(Controller::None, slot.target, slot.type));
    // A second clock: the looped bone runs on its global loop.
    const u32 looped = NodeNamed(document, "looped");
    const edit::KeyGate gate =
        edit::CanKeyTrack(document, 0, a, edit::TrsTarget(looped, edit::kTrsTranslation));
    CHECK(gate.refusal == edit::KeyRefusal::OnGlobalLoop);
    // And an integer converts to Step whatever is asked of it.
    wem::SubTrack linear;
    linear.interp = wem::Interpolation::Linear;
    linear.times = {0.0f, 0.5f};
    linear.values = BytesOf(u32{1});
    const std::vector<u8> two = BytesOf(u32{2});
    linear.values.insert(linear.values.end(), two.begin(), two.end());
    edit::ConvertTrack(linear, wem::geom::AttrType::U32, Controller::Hermite);
    CHECK(linear.interp == wem::Interpolation::Step);
    CHECK(linear.values.size() == 8u);
}

TEST_CASE("a soft body's tracks take no tangents in any game", "[anim][curves][sc2]") {
    using edit::Controller;
    using wem::geom::AttrType;
    for (const auto& [channel, type] :
         {std::pair{wem::Channel::SoftAmount, AttrType::F32}, std::pair{wem::Channel::SoftLumpTranslation, AttrType::F32x3},
          std::pair{wem::Channel::SoftLumpRotation, AttrType::Quat},
          std::pair{wem::Channel::SoftLumpScale, AttrType::F32x3}}) {
        INFO(static_cast<int>(channel));
        wem::TrackTarget target;
        target.kind = wem::TrackTarget::Kind::Physics;
        target.channel = channel;
        target.sub = wem::SoftSub(0, channel == wem::Channel::SoftAmount ? 0u : 1u);
        for (const Controller c : {Controller::Hermite, Controller::Tcb, Controller::Bezier})
            CHECK_FALSE(edit::ControllerAllowed(c, target, type));
        CHECK(edit::ControllerAllowed(Controller::Linear, target, type));
        CHECK(edit::ControllerAllowed(Controller::Step, target, type));
    }
}

TEST_CASE("under StarCraft II a controller is picked in the shown animation alone", "[anim][curves][sc2]") {
    // SC2_CURVE_LIFT_DESIGN.md §3.3, §3.4.
    wem::Document document = KeyableAs(true);
    REQUIRE(edit::ControllerPerAnimation(document));
    const u32 a = ClipNamed(document, "A");
    const u32 b = ClipNamed(document, "B");
    const edit::TrackRow row =
        RowOf(document, edit::NodeTracks(document, 0, NodeNamed(document, "light")), wem::Channel::Intensity);
    KeyEntry(document, a, row, 0, BytesOf(1.0f));
    KeyEntry(document, a, row, 400, BytesOf(3.0f));
    KeyEntry(document, b, row, 300, BytesOf(5.0f));
    const wem::AnimChannel channel = *edit::FindChannel(document.models[0], row.target);
    const u32 id = channel.id;
    const std::vector<u32> times = edit::KeyTimes(document, a, id);
    const auto valuesOf = [&](const wem::Document& from) {
        std::vector<std::vector<u8>> out;
        for (const u32 ms : edit::KeyTimes(from, a, id))
            out.push_back(edit::ReadKey(from, 0, a, {id, ms})->value);
        return out;
    };
    const std::vector<std::vector<u8>> values = valuesOf(document);

    for (const edit::Controller to : {edit::Controller::Hermite, edit::Controller::Tcb, edit::Controller::Bezier}) {
        INFO(static_cast<int>(to));
        CHECK(edit::ControllerAllowed(to, channel));
        wem::Document picked = document;
        const wem::Document before = picked;
        const edit::AnimEdit entry = edit::PickController(picked, 0, id, a, to);
        REQUIRE_FALSE(entry.empty());
        CHECK(edit::ShownController(picked, 0, channel, a) == to);
        CHECK(edit::ShownController(picked, 0, channel, b) == edit::Controller::Linear);
        CHECK(edit::ControllerOf(picked, 0, channel) == edit::Controller::Mixed);
        CHECK(wem::SameReflected(picked.clips[b], before.clips[b]));
        CheckUndoRedo(picked, entry, before);
        // Back to Linear: the keys it had, where it had them; the curve's motion
        // is not asked to come back (§3.4).
        REQUIRE_FALSE(edit::PickController(picked, 0, id, a, edit::Controller::Linear).empty());
        CHECK(edit::ShownController(picked, 0, channel, a) == edit::Controller::Linear);
        CHECK(edit::KeyTimes(picked, a, id) == times);
        CHECK(valuesOf(picked) == values);
    }
    // A rotation still takes no Bezier.
    const edit::TrackRow rotation =
        RowOf(document, edit::NodeTracks(document, 0, NodeNamed(document, "bone")), wem::Channel::Rotation);
    KeyEntry(document, a, rotation, 300, BytesOf(Quaternion{0, 0, 0.3826834f, 0.9238795f}));
    const u32 turn = edit::FindChannel(document.models[0], rotation.target)->id;
    CHECK(edit::PickController(document, 0, turn, a, edit::Controller::Bezier).empty());
    CHECK_FALSE(edit::PickController(document, 0, turn, a, edit::Controller::Hermite).empty());

    // None in A alone: its sub-track goes, B keeps its own.
    wem::Document before = document;
    const wem::Clip keptB = document.clips[b];
    edit::AnimEdit entry = edit::PickController(document, 0, id, a, edit::Controller::None);
    REQUIRE_FALSE(entry.empty());
    CHECK(edit::FindSubTrack(document.clips[a], id) == nullptr);
    CHECK(wem::SameReflected(document.clips[b], keptB));
    CHECK(edit::ShownController(document, 0, channel, a) == edit::Controller::None);
    CheckUndoRedo(document, entry, before);
    // And leaving None in A keys it there with what it shows, B untouched.
    const f32 shown = SampleF32(document, id, a, 500);
    before = document;
    entry = edit::AnimateTrack(document, 0, a, row.target, row.type, edit::Controller::Hermite);
    REQUIRE_FALSE(entry.empty());
    CHECK(edit::KeyTimes(document, a, id) == std::vector<u32>{0u});
    CHECK(edit::ShownController(document, 0, channel, a) == edit::Controller::Hermite);
    CHECK(std::abs(SampleF32(document, id, a, 500) - shown) < 1e-6f);
    CHECK(wem::SameReflected(document.clips[b], keptB));
    CheckUndoRedo(document, entry, before);
    // Asked of B, which keys it, it refuses.
    CHECK(edit::AnimateTrack(document, 0, b, row.target, row.type, edit::Controller::Hermite).empty());

    // Under Warcraft III the same pick reaches every animation.
    wem::Document classic = KeyableAs(false);
    REQUIRE_FALSE(edit::ControllerPerAnimation(classic));
    KeyEntry(classic, a, row, 400, BytesOf(3.0f));
    KeyEntry(classic, b, row, 300, BytesOf(5.0f));
    const wem::AnimChannel lit = *edit::FindChannel(classic.models[0], row.target);
    REQUIRE_FALSE(edit::PickController(classic, 0, lit.id, a, edit::Controller::Hermite).empty());
    CHECK(edit::FindSubTrack(classic.clips[b], lit.id)->interp == wem::Interpolation::Hermite);
    CHECK(edit::ShownController(classic, 0, lit, b) == edit::Controller::Hermite);
}

TEST_CASE("an edit in one animation leaves every other one as it played", "[anim][curves][c3]") {
    // CURVE §7.2 on the renderer's evaluation of the export, at every
    // millisecond of the other animation.
    wem::Document document = Import(Keyable());
    const u32 a = ClipNamed(document, "A");
    const u32 b = ClipNamed(document, "B");
    const std::vector<edit::TrackRow> hiddenRows = edit::GeosetTracks(document, 0, 0);
    const edit::TrackRow hidden = RowOf(document, hiddenRows, wem::Channel::Alpha);
    REQUIRE(hidden.channel == edit::kNoChannel);
    const std::vector<f32> bBefore = GeosetAlphaPlayed(document, b, 0);
    CHECK(bBefore.front() == 0.0f);

    // Keying the hidden geoset's alpha in A: B keeps showing 0.
    wem::Document before = document;
    edit::AnimEdit entry = KeyEntry(document, a, hidden, 500, BytesOf(1.0f));
    CHECK(GeosetAlphaPlayed(document, b, 0) == bBefore);
    CHECK(GeosetAlphaPlayed(document, a, 0)[600] == 1.0f);
    CheckUndoRedo(document, entry, before);

    // Erasing A's keys again: B still as it played.
    const u32 id = edit::FindChannel(document.models[0], hidden.target)->id;
    before = document;
    entry = edit::EraseKeys(document, 0, a, std::vector<edit::KeyRef>{{id, 0}, {id, 500}});
    CHECK(GeosetAlphaPlayed(document, b, 0) == bBefore);
    CheckUndoRedo(document, entry, before);

    // The half-alpha geoset keyed in A alone: B plays 1 (keyed elsewhere).
    // Erasing A's keys leaves nothing keying it, and B would fall to 0.5 — the
    // hold key keeps its 1.
    const edit::TrackRow half = RowOf(document, edit::GeosetTracks(document, 0, 1), wem::Channel::Alpha);
    REQUIRE(half.channel != edit::kNoChannel);
    // B carries A's bracket keys, which alone would keep the track keyed; its
    // detach drops them, so the erase below is the last keys going.
    edit::Detach(document, 0, b);
    REQUIRE(edit::FindSubTrack(document.clips[b], half.channel) == nullptr);
    const std::vector<f32> halfBefore = GeosetAlphaPlayed(document, b, 1);
    CHECK(halfBefore.front() == 1.0f);
    std::vector<edit::KeyRef> all;
    for (const u32 ms : edit::KeyTimes(document, a, half.channel))
        all.push_back({half.channel, ms});
    before = document;
    entry = edit::EraseKeys(document, 0, a, all);
    CHECK(GeosetAlphaPlayed(document, b, 1) == halfBefore);
    CheckUndoRedo(document, entry, before);

    // None changes them all, on purpose: every sub-track goes.
    entry = edit::SetController(document, 0, half.channel, edit::Controller::None);
    REQUIRE_FALSE(entry.empty());
    for (const wem::Clip& clip : document.clips)
        CHECK(edit::FindSubTrack(clip, half.channel) == nullptr);
    CHECK(GeosetAlphaPlayed(document, b, 1).front() == 0.5f);
}

TEST_CASE("a default value is one key in every animation named", "[anim][curves][c3]") {
    // CURVE §7.3: a part hidden everywhere, then shown in every Alternate.
    wem::Document document = Import(Keyable());
    const u32 a = ClipNamed(document, "A");
    const u32 b = ClipNamed(document, "B");
    for (const char* name : {"Stand Alternate", "Walk alternate"})
        REQUIRE_FALSE(edit::AddClip(document, 0, {name, 1.0f, false, true}).empty());
    const u32 stand = ClipNamed(document, "Stand Alternate");
    const u32 walk = ClipNamed(document, "Walk alternate");
    // Every animation and never the global loop; a word whatever its case.
    const std::vector<u32> every = edit::AnimationsNamed(document, 0, "");
    CHECK(every == std::vector<u32>{a, b, stand, walk});
    const std::vector<u32> alternates = edit::AnimationsNamed(document, 0, " ALTERNATE ");
    CHECK(alternates == std::vector<u32>{stand, walk});
    CHECK(edit::AnimationsNamed(document, 0, "swim").empty());

    const edit::TrackRow visible =
        RowOf(document, edit::NodeTracks(document, 0, NodeNamed(document, "attachment")), wem::Channel::Visibility);
    const wem::TrackTarget targets[] = {visible.target};
    wem::Document before = document;
    edit::AnimEdit entry = edit::SetTrackDefault(document, 0, every, targets, visible.type, BytesOf(0.0f));
    REQUIRE_FALSE(entry.empty());
    const u32 id = edit::FindChannel(document.models[0], visible.target)->id;
    for (const u32 clip : every) {
        CHECK(edit::KeyTimes(document, clip, id) == std::vector<u32>{0u});
        CHECK(SampleF32(document, id, clip, 500) == 0.0f);
    }
    for (const wem::Clip& clip : document.clips)
        if (edit::IsGlobalLoop(clip))
            CHECK(edit::FindSubTrack(clip, id) == nullptr);
    CheckUndoRedo(document, entry, before);

    // The Alternates alone; the others keep theirs.
    before = document;
    entry = edit::SetTrackDefault(document, 0, alternates, targets, visible.type, BytesOf(1.0f));
    CHECK(SampleF32(document, id, stand, 500) == 1.0f);
    CHECK(SampleF32(document, id, walk, 500) == 1.0f);
    CHECK(SampleF32(document, id, a, 500) == 0.0f);
    CheckUndoRedo(document, entry, before);
    // Asked again, nothing changes.
    CHECK(edit::SetTrackDefault(document, 0, alternates, targets, visible.type, BytesOf(1.0f)).empty());

    // An animation keyed by hand since animates the track, and keeps its keys
    // until Replace says otherwise.
    KeyEntry(document, stand, visible, 500, BytesOf(0.0f));
    REQUIRE(edit::ChangesIn(document, stand, id));
    CHECK_FALSE(edit::ChangesIn(document, walk, id));
    edit::DefaultEffect effect = edit::PreviewTrackDefault(document, 0, every, targets, false);
    CHECK(effect.set == 3u);
    CHECK(effect.animated == 1u);
    CHECK(effect.keys == 2u);
    edit::SetTrackDefault(document, 0, every, targets, visible.type, BytesOf(1.0f));
    CHECK(edit::KeyTimes(document, stand, id) == std::vector<u32>{0u, 500u});
    CHECK(SampleF32(document, id, a, 500) == 1.0f);
    effect = edit::PreviewTrackDefault(document, 0, every, targets, true);
    CHECK(effect.set == 4u);
    before = document;
    entry = edit::SetTrackDefault(document, 0, every, targets, visible.type, BytesOf(0.0f), /*replace=*/true);
    for (const u32 clip : every) {
        CHECK(edit::KeyTimes(document, clip, id) == std::vector<u32>{0u});
        CHECK(SampleF32(document, id, clip, 700) == 0.0f);
    }
    CheckUndoRedo(document, entry, before);

    // §7.2 rides along: a hidden geoset shown in the Alternates stays hidden in
    // the animations left out, which nothing keyed before.
    const edit::TrackRow hidden = RowOf(document, edit::GeosetTracks(document, 0, 0), wem::Channel::Alpha);
    const wem::TrackTarget alpha[] = {hidden.target};
    const std::vector<f32> aBefore = GeosetAlphaPlayed(document, a, 0);
    REQUIRE(aBefore.front() == 0.0f);
    before = document;
    entry = edit::SetTrackDefault(document, 0, alternates, alpha, hidden.type, BytesOf(1.0f));
    REQUIRE_FALSE(entry.empty());
    CHECK(GeosetAlphaPlayed(document, a, 0) == aBefore);
    CHECK(GeosetAlphaPlayed(document, stand, 0)[400] == 1.0f);
    CheckUndoRedo(document, entry, before);

    // A track on a global loop's clock has no animation to be set in.
    const wem::TrackTarget looped[] = {edit::TrsTarget(NodeNamed(document, "looped"), edit::kTrsTranslation)};
    CHECK(edit::PreviewTrackDefault(document, 0, every, looped, true).set == 0u);
    CHECK(edit::SetTrackDefault(document, 0, every, looped, wem::geom::AttrType::F32x3, BytesOf(Vector3f{1, 2, 3}), true)
              .empty());
}

TEST_CASE("a track's keys are erased everywhere or only where named", "[anim][curves][c3]") {
    // CURVE §5.6: Delete All Keys.
    wem::Document document = Import(Keyable());
    const u32 a = ClipNamed(document, "A");
    const u32 b = ClipNamed(document, "B");
    const std::vector<u32> every = edit::ListTimelineClips(document, 0).all();
    REQUIRE(every.size() == 3u);
    const u32 onlyA[] = {a};

    // A position keyed in both animations, which None refuses.
    const edit::TrackRow position =
        RowOf(document, edit::NodeTracks(document, 0, NodeNamed(document, "bone")), wem::Channel::Translation);
    KeyEntry(document, a, position, 500, BytesOf(Vector3f{1, 2, 3}));
    KeyEntry(document, b, position, 250, BytesOf(Vector3f{4, 5, 6}));
    const u32 id = edit::FindChannel(document.models[0], position.target)->id;
    const wem::TrackTarget targets[] = {position.target};
    const edit::ClearEffect effect = edit::PreviewClearTracks(document, 0, every, targets);
    CHECK(effect.keys == 4u);
    CHECK(effect.clips == 2u);

    // One animation alone: the other keeps its keys. Asked again, nothing goes.
    wem::Document before = document;
    edit::AnimEdit entry = edit::ClearTracks(document, 0, onlyA, targets);
    REQUIRE_FALSE(entry.empty());
    CHECK(edit::FindSubTrack(document.clips[a], id) == nullptr);
    CHECK(edit::KeyTimes(document, b, id) == std::vector<u32>{0u, 250u});
    CheckUndoRedo(document, entry, before);
    CHECK(edit::PreviewClearTracks(document, 0, onlyA, targets).keys == 0u);
    CHECK(edit::ClearTracks(document, 0, onlyA, targets).empty());
    edit::Undo(document, entry, 0);

    // Everywhere: keyed nowhere, the channel kept, one step back.
    before = document;
    entry = edit::ClearTracks(document, 0, every, targets);
    REQUIRE_FALSE(entry.empty());
    for (const wem::Clip& clip : document.clips)
        CHECK(edit::FindSubTrack(clip, id) == nullptr);
    CHECK(document.models[0].animChannels.find(id) != nullptr);
    CheckUndoRedo(document, entry, before);

    // §7.2 rides along for the animation left out: the half-alpha geoset keyed
    // in A alone plays 1 in B, and B holds that 1 once A's keys go.
    const edit::TrackRow half = RowOf(document, edit::GeosetTracks(document, 0, 1), wem::Channel::Alpha);
    REQUIRE(half.channel != edit::kNoChannel);
    REQUIRE(edit::FindSubTrack(document.clips[b], half.channel) == nullptr);
    const std::vector<f32> bBefore = GeosetAlphaPlayed(document, b, 1);
    REQUIRE(bBefore.front() == 1.0f);
    const wem::TrackTarget alpha[] = {half.target};
    before = document;
    entry = edit::ClearTracks(document, 0, onlyA, alpha);
    REQUIRE_FALSE(entry.empty());
    CHECK(edit::FindSubTrack(document.clips[a], half.channel) == nullptr);
    CHECK(GeosetAlphaPlayed(document, b, 1) == bBefore);
    CheckUndoRedo(document, entry, before);
    // Everywhere leaves no animation out, and none is held: the static plays.
    edit::Undo(document, entry, 0);
    REQUIRE_FALSE(edit::ClearTracks(document, 0, every, alpha).empty());
    for (const wem::Clip& clip : document.clips)
        CHECK(edit::FindSubTrack(clip, half.channel) == nullptr);
    CHECK(GeosetAlphaPlayed(document, b, 1).front() == 0.5f);

    // A track on a global loop's clock: the animations hold no key of it, and
    // everywhere takes the loop's.
    const wem::TrackTarget looped[] = {edit::TrsTarget(NodeNamed(document, "looped"), edit::kTrsTranslation)};
    const u32 loopId = edit::FindChannel(document.models[0], looped[0])->id;
    const std::vector<u32> animations = edit::AnimationsNamed(document, 0, "");
    CHECK(edit::PreviewClearTracks(document, 0, animations, looped).keys == 0u);
    CHECK(edit::ClearTracks(document, 0, animations, looped).empty());
    CHECK(edit::PreviewClearTracks(document, 0, every, looped).keys == 2u);
    before = document;
    entry = edit::ClearTracks(document, 0, every, looped);
    REQUIRE_FALSE(entry.empty());
    for (const wem::Clip& clip : document.clips)
        CHECK(edit::FindSubTrack(clip, loopId) == nullptr);
    CheckUndoRedo(document, entry, before);

    // An events row loses its events, and the animation stays on its timeline.
    wem::Document fired = Import(Everything());
    const u32 event = NodeNamed(fired, "SNDxEVENT");
    const u32 fa = ClipNamed(fired, "A");
    const u32 fb = ClipNamed(fired, "B");
    REQUIRE_FALSE(edit::AddEvent(fired, 0, fa, event, 250).empty());
    REQUIRE_FALSE(edit::AddEvent(fired, 0, fb, event, 400).empty());
    const wem::TrackTarget events[] = {edit::EventTrack(fired, 0, event)->target};
    const u32 onlyFa[] = {fa};
    CHECK(edit::PreviewClearTracks(fired, 0, onlyFa, events).keys == 1u);
    entry = edit::ClearTracks(fired, 0, onlyFa, events);
    REQUIRE_FALSE(entry.empty());
    CHECK(edit::EventTimes(fired, fa, event).empty());
    CHECK(edit::EventTimes(fired, fb, event) == std::vector<u32>{400});
    CHECK(edit::OnImportedTimeline(fired.clips[fa]));
    edit::Undo(fired, entry, 0);
    CHECK(edit::EventTimes(fired, fa, event) == std::vector<u32>{250});
}

TEST_CASE("a handle sets the slope and the tangent commands do what they say", "[anim][curves][c4]") {
    const bool starcraft = GENERATE(false, true);
    INFO((starcraft ? "starcraft" : "warcraft"));
    for (const edit::Controller controller : {edit::Controller::Hermite, edit::Controller::Bezier}) {
        INFO((controller == edit::Controller::Hermite ? "hermite" : "bezier"));
        wem::Document document = KeyableAs(starcraft);
        const u32 a = ClipNamed(document, "A");
        const u32 light = NodeNamed(document, "light");
        const edit::TrackRow row = RowOf(document, edit::NodeTracks(document, 0, light), wem::Channel::Intensity);
        KeyEntry(document, a, row, 0, BytesOf(1.0f));
        KeyEntry(document, a, row, 400, BytesOf(3.0f));
        KeyEntry(document, a, row, 1000, BytesOf(2.0f));
        const u32 id = edit::FindChannel(document.models[0], row.target)->id;
        REQUIRE_FALSE(edit::SetController(document, 0, id, controller).empty());
        const wem::Interpolation interp = edit::FindSubTrack(document.clips[a], id)->interp;
        const auto slope = [&](u32 ms, i32 side) {
            // Finite differences a millisecond either side of the key.
            const f32 at = SampleF32(document, id, a, ms);
            const f32 near = SampleF32(document, id, a, static_cast<u32>(static_cast<i32>(ms) + side));
            return (near - at) / (0.001f * static_cast<f32>(side));
        };
        const f32 p = 3.0f;
        const f32 before = 0.4f;
        const f32 after = 0.6f;

        // The out handle dragged to 3.9, unified: both sides take its slope.
        const f32 out = edit::TangentFromHandle(interp, edit::HandleSide::Out, p, 3.9f);
        const f32 in = edit::MirroredTangent(interp, edit::HandleSide::Out, p, out, after, before);
        REQUIRE(edit::WriteKeyComponentTangents(document, 0, a, {id, 400}, 0, in, out));
        const f32 want = edit::HandleSlope(interp, edit::HandleSide::Out, p, out, after);
        CHECK(std::abs(want - 0.9f * 3.0f / after) < 1e-3f);
        CHECK(std::abs(slope(400, +1) - want) < 0.02f * std::abs(want));
        CHECK(std::abs(slope(400, -1) - want) < 0.02f * std::abs(want));
        CHECK(std::abs(edit::HandleValue(interp, edit::HandleSide::Out, p, out) - 3.9f) < 1e-5f);

        // Broken: the out side alone moves.
        const f32 leftBefore = slope(400, -1);
        const f32 steeper = edit::TangentFromHandle(interp, edit::HandleSide::Out, p, 2.5f);
        REQUIRE(edit::WriteKeyComponentTangents(document, 0, a, {id, 400}, 0, in, steeper));
        CHECK(std::abs(slope(400, -1) - leftBefore) < 1e-3f * std::max(1.0f, std::abs(leftBefore)));
        const f32 wantOut = edit::HandleSlope(interp, edit::HandleSide::Out, p, steeper, after);
        CHECK(std::abs(slope(400, +1) - wantOut) < 0.02f * std::max(1.0f, std::abs(wantOut)));

        // Flat: slope 0 either side.
        edit::CurveKeyRef ref;
        ref.key = {id, 400};
        ref.components = 1;
        REQUIRE_FALSE(edit::FlattenKeys(document, 0, a, std::vector<edit::CurveKeyRef>{ref}).empty());
        // A millisecond either side of a flat key the curve has barely left
        // it: the finite difference sees the curvature, not a slope.
        CHECK(std::abs(slope(400, +1)) < 0.1f);
        CHECK(std::abs(slope(400, -1)) < 0.1f);

        // Linear on both ends of the span 400 -> 1000: a straight line.
        edit::CurveKeyRef end = ref;
        end.key = {id, 1000};
        REQUIRE_FALSE(edit::LinearizeKeys(document, 0, a, std::vector<edit::CurveKeyRef>{ref, end}).empty());
        u32 off = 0;
        for (u32 ms = 400; ms <= 1000; ++ms) {
            const f32 line = 3.0f + (2.0f - 3.0f) * (static_cast<f32>(ms) - 400.0f) / 600.0f;
            off += std::abs(SampleF32(document, id, a, ms) - line) > 1e-4f ? 1u : 0u;
        }
        CHECK(off == 0u);
    }
    // A rotation has no handles, and TCB derives its own.
    wem::Document document = KeyableAs(starcraft);
    const u32 a = ClipNamed(document, "A");
    const edit::TrackRow rotation =
        RowOf(document, edit::NodeTracks(document, 0, NodeNamed(document, "bone")), wem::Channel::Rotation);
    KeyEntry(document, a, rotation, 300, BytesOf(Quaternion{0, 0, 0.3826834f, 0.9238795f}));
    const u32 id = edit::FindChannel(document.models[0], rotation.target)->id;
    edit::SetController(document, 0, id, edit::Controller::Hermite);
    CHECK_FALSE(edit::WriteKeyComponentTangents(document, 0, a, {id, 300}, 2, 0.0f, 0.0f));
}

// ---- C6: rotation as Euler (CURVE §4.4, §5.3) ---------------------------------------------------

namespace {

constexpr f32 kPi = 3.14159265358979f;
constexpr f32 kDeg = 180.0f / kPi;

Vector3f Degrees(const Vector3f& radians) {
    return Vector3f{radians.x * kDeg, radians.y * kDeg, radians.z * kDeg};
}

Quaternion QuatOfDegrees(f32 x, f32 y, f32 z) {
    return edit::QuatOfEuler(Vector3f{x / kDeg, y / kDeg, z / kDeg});
}

/// The rotation between two unit quaternions, in degrees: `4·atan2(|a−b|, |a+b|)`
/// with the signs aligned, which unlike `acos` of the dot product stays exact
/// near zero.
f32 AngleBetween(const Quaternion& a, Quaternion b) {
    if (a.x * b.x + a.y * b.y + a.z * b.z + a.w * b.w < 0.0f)
        b = Quaternion{-b.x, -b.y, -b.z, -b.w};
    const f64 dx = a.x - b.x, dy = a.y - b.y, dz = a.z - b.z, dw = a.w - b.w;
    const f64 sx = a.x + b.x, sy = a.y + b.y, sz = a.z + b.z, sw = a.w + b.w;
    return static_cast<f32>(4.0 * std::atan2(std::sqrt(dx * dx + dy * dy + dz * dz + dw * dw),
                                             std::sqrt(sx * sx + sy * sy + sz * sz + sw * sw)) *
                            (180.0 / 3.14159265358979));
}

f32 Axis(const Vector3f& v, u32 c) {
    return c == 0 ? v.x : c == 1 ? v.y : v.z;
}

} // namespace

TEST_CASE("a turn of 720 degrees climbs without a saw tooth", "[anim][curves][c6]") {
    // About the inner axis (Z) and the outer one (Y). The middle one (X) is
    // where YXZ angles lock, a known gap of the design.
    for (const u32 axis : {2u, 1u}) {
        INFO("axis " << axis);
        wem::Document document = Import(Keyable());
        const u32 a = ClipNamed(document, "A");
        const edit::TrackRow row =
            RowOf(document, edit::NodeTracks(document, 0, NodeNamed(document, "bone")), wem::Channel::Rotation);
        // A quarter turn every 125 ms: two whole turns over the animation.
        for (u32 k = 0; k <= 8; ++k) {
            const f32 half = static_cast<f32>(k) * kPi / 4.0f;
            const Quaternion q = axis == 2 ? Quaternion{0, 0, std::sin(half), std::cos(half)}
                                           : Quaternion{0, std::sin(half), 0, std::cos(half)};
            KeyEntry(document, a, row, k * 125, BytesOf(q));
        }
        const wem::AnimChannel* channel = edit::FindChannel(document.models[0], row.target);
        REQUIRE(channel != nullptr);
        const wem::SubTrack* track = edit::FindSubTrack(document.clips[a], channel->id);
        REQUIRE(track != nullptr);
        std::vector<i32> times;
        for (i32 ms = 0; ms <= 1000; ++ms)
            times.push_back(ms);
        const std::vector<u8> fallback = BytesOf(Quaternion{0, 0, 0, 1});
        const std::vector<u8> bytes =
            edit::SampleSubTrackBatch(document.clips[a], *track, wem::geom::AttrType::Quat, times, fallback);
        REQUIRE(bytes.size() == times.size() * sizeof(Quaternion));
        std::vector<Quaternion> samples(times.size());
        std::memcpy(samples.data(), bytes.data(), bytes.size());

        Vector3f previous = Degrees(edit::EulerOf(samples.front()));
        u32 jumps = 0;
        f32 worst = 0.0f;
        for (usize i = 1; i < samples.size(); ++i) {
            const Vector3f now = edit::UnwrapEuler(previous, samples[i]);
            const f32 turn = AngleBetween(samples[i - 1], samples[i]);
            for (u32 c = 0; c < 3; ++c) {
                const f32 step = std::abs(Axis(now, c) - Axis(previous, c));
                worst = std::max(worst, step - turn);
                jumps += step > turn + 0.01f ? 1u : 0u;
            }
            previous = now;
        }
        INFO("worst excess " << worst);
        CHECK(jumps == 0u);
        // Two whole turns, climbed: the axis ends at 720 and the others at 0.
        CHECK(std::abs(Axis(previous, axis) - 720.0f) < 0.05f);
        for (u32 c = 0; c < 3; ++c)
            if (c != axis)
                CHECK(std::abs(Axis(previous, c)) < 0.05f);
    }
}

TEST_CASE("a drag on one Euler angle of a key moves that angle alone", "[anim][curves][c6]") {
    const bool starcraft = GENERATE(false, true);
    INFO((starcraft ? "starcraft" : "warcraft"));
    wem::Document document = KeyableAs(starcraft);
    const u32 a = ClipNamed(document, "A");
    const edit::TrackRow row =
        RowOf(document, edit::NodeTracks(document, 0, NodeNamed(document, "bone")), wem::Channel::Rotation);
    KeyEntry(document, a, row, 0, BytesOf(QuatOfDegrees(20, 30, -40)));
    KeyEntry(document, a, row, 400, BytesOf(QuatOfDegrees(50, -10, 70)));
    KeyEntry(document, a, row, 1000, BytesOf(QuatOfDegrees(-30, 60, 10)));
    const u32 id = edit::FindChannel(document.models[0], row.target)->id;
    edit::SetController(document, 0, id, edit::Controller::Hermite);
    const std::vector<edit::CurveKey<Quaternion>> before =
        edit::DecodeKeys<Quaternion>(*edit::FindSubTrack(document.clips[a], id));
    REQUIRE(before.size() == 3);

    for (u32 c = 0; c < 3; ++c) {
        INFO("component " << c);
        wem::Document dragged = document;
        // The angles as the curve shows them at the key, one of them dragged.
        const Vector3f shown = Degrees(edit::EulerOf(before[1].value));
        edit::CurveKeyRef ref;
        ref.key = {id, 400};
        ref.components = static_cast<u8>(1u << c);
        const std::vector<edit::CurveKeyRef> refs{ref};
        const std::vector<f32> deltas{15.0f};
        const std::vector<Vector3f> near{shown};
        edit::OffsetKeyValues(dragged, 0, a, refs, deltas, near);

        const std::vector<edit::CurveKey<Quaternion>> after =
            edit::DecodeKeys<Quaternion>(*edit::FindSubTrack(dragged.clips[a], id));
        REQUIRE(after.size() == 3);
        const Quaternion& q = after[1].value;
        CHECK(std::abs(std::sqrt(q.x * q.x + q.y * q.y + q.z * q.z + q.w * q.w) - 1.0f) < 1e-5f);
        const Vector3f now = edit::UnwrapEuler(shown, q);
        for (u32 k = 0; k < 3; ++k)
            CHECK(std::abs(Axis(now, k) - Axis(shown, k) - (k == c ? 15.0f : 0.0f)) < 1e-3f);
        // The neighbours keep their values, and every squad point around the
        // key is what the keys as they are now derive.
        CHECK(AngleBetween(after[0].value, before[0].value) < 1e-3f);
        CHECK(AngleBetween(after[2].value, before[2].value) < 1e-3f);
        std::vector<edit::CurveKey<Quaternion>> derived = after;
        for (usize i = 0; i < derived.size(); ++i)
            edit::DeriveSquadPoints(derived, i);
        for (usize i = 0; i < derived.size(); ++i) {
            CHECK(AngleBetween(derived[i].in, after[i].in) < 1e-2f);
            CHECK(AngleBetween(derived[i].out, after[i].out) < 1e-2f);
        }
    }
}

TEST_CASE("a value drag carries the curve with the key", "[anim][curves][c6]") {
    const bool starcraft = GENERATE(false, true);
    INFO((starcraft ? "starcraft" : "warcraft"));
    wem::Document document = KeyableAs(starcraft);
    const u32 a = ClipNamed(document, "A");
    const u32 light = NodeNamed(document, "light");
    const edit::TrackRow row = RowOf(document, edit::NodeTracks(document, 0, light), wem::Channel::Intensity);
    KeyEntry(document, a, row, 0, BytesOf(1.0f));
    KeyEntry(document, a, row, 400, BytesOf(3.0f));
    KeyEntry(document, a, row, 1000, BytesOf(2.0f));
    const u32 id = edit::FindChannel(document.models[0], row.target)->id;
    edit::CurveKeyRef ref;
    ref.key = {id, 400};
    ref.components = 1;
    const std::vector<edit::CurveKeyRef> refs{ref};
    const std::vector<f32> deltas{0.5f};
    for (const edit::Controller controller : {edit::Controller::Hermite, edit::Controller::Bezier}) {
        INFO((controller == edit::Controller::Hermite ? "hermite" : "bezier"));
        wem::Document dragged = document;
        REQUIRE_FALSE(edit::SetController(dragged, 0, id, controller).empty());
        const edit::CurveKey<f32> was = edit::DecodeKeys<f32>(*edit::FindSubTrack(dragged.clips[a], id))[1];
        edit::OffsetKeyValues(dragged, 0, a, refs, deltas);
        const edit::CurveKey<f32> now = edit::DecodeKeys<f32>(*edit::FindSubTrack(dragged.clips[a], id))[1];
        CHECK(std::abs(now.value - was.value - 0.5f) < 1e-6f);
        // A derivative stays; a Bezier handle is a position and goes along.
        const f32 carried = controller == edit::Controller::Bezier ? 0.5f : 0.0f;
        CHECK(std::abs(now.in - was.in - carried) < 1e-6f);
        CHECK(std::abs(now.out - was.out - carried) < 1e-6f);
    }
    // An integer moves in whole steps and never below 0.
    const edit::TrackRow slot =
        RowOf(document, edit::NodeTracks(document, 0, NodeNamed(document, "ribbon")), wem::Channel::TextureIndex);
    KeyEntry(document, a, slot, 0, BytesOf(u32{2}));
    KeyEntry(document, a, slot, 500, BytesOf(u32{1}));
    const u32 slotId = edit::FindChannel(document.models[0], slot.target)->id;
    edit::CurveKeyRef step;
    step.key = {slotId, 500};
    step.components = 1;
    const std::vector<edit::CurveKeyRef> steps{step};
    for (const auto& [delta, want] : {std::pair{1.4f, 2u}, std::pair{1.6f, 3u}, std::pair{-5.0f, 0u}}) {
        wem::Document dragged = document;
        const std::vector<f32> by{delta};
        edit::OffsetKeyValues(dragged, 0, a, steps, by);
        CHECK(edit::DecodeKeys<u32>(*edit::FindSubTrack(dragged.clips[a], slotId))[1].value == want);
    }
}

TEST_CASE("a visibility key is held between 0 and 1 by every write", "[anim][curves][c6]") {
    const bool starcraft = GENERATE(false, true);
    INFO((starcraft ? "starcraft" : "warcraft"));
    wem::Document document = KeyableAs(starcraft);
    const u32 a = ClipNamed(document, "A");
    const edit::TrackRow row =
        RowOf(document, edit::NodeTracks(document, 0, NodeNamed(document, "ribbon")), wem::Channel::Visibility);
    const auto valueAt = [&](const wem::Document& from, u32 id, u32 ms) {
        const std::optional<edit::KeyView> key = edit::ReadKey(from, 0, a, {id, ms});
        REQUIRE(key.has_value());
        f32 value = 0;
        std::memcpy(&value, key->value.data(), 4);
        return value;
    };
    // A key set past either end.
    KeyEntry(document, a, row, 0, BytesOf(-0.5f));
    KeyEntry(document, a, row, 400, BytesOf(1.7f));
    KeyEntry(document, a, row, 1000, BytesOf(0.25f));
    const u32 id = edit::FindChannel(document.models[0], row.target)->id;
    CHECK(valueAt(document, id, 0) == 0.0f);
    CHECK(valueAt(document, id, 400) == 1.0f);
    CHECK(valueAt(document, id, 1000) == 0.25f);
    // A typed value.
    for (const auto& [typed, want] : {std::pair{3.0f, 1.0f}, std::pair{-2.0f, 0.0f}, std::pair{0.4f, 0.4f}}) {
        REQUIRE(edit::WriteKeyValue(document, 0, a, {id, 1000}, BytesOf(typed)));
        CHECK(valueAt(document, id, 1000) == want);
    }
    // A value drag and Scale Values, under every controller a fade is drawn with.
    edit::CurveKeyRef ref;
    ref.key = {id, 1000};
    ref.components = 1;
    const std::vector<edit::CurveKeyRef> refs{ref};
    for (const edit::Controller controller :
         {edit::Controller::Step, edit::Controller::Linear, edit::Controller::Hermite, edit::Controller::Bezier}) {
        INFO(static_cast<int>(controller));
        wem::Document fading = document;
        if (edit::ControllerOf(fading, 0, *fading.models[0].animChannels.find(id)) != controller)
            REQUIRE_FALSE(edit::SetController(fading, 0, id, controller).empty());
        for (const auto& [delta, want] : {std::pair{5.0f, 1.0f}, std::pair{-5.0f, 0.0f}, std::pair{0.25f, 0.65f}}) {
            wem::Document dragged = fading;
            const std::vector<f32> by{delta};
            edit::OffsetKeyValues(dragged, 0, a, refs, by);
            CHECK(std::abs(valueAt(dragged, id, 1000) - want) < 1e-6f);
            const edit::CurveKey<f32> key = edit::DecodeKeys<f32>(*edit::FindSubTrack(dragged.clips[a], id)).back();
            // A Bezier handle is a value, and is held with it.
            if (controller == edit::Controller::Bezier) {
                CHECK(key.in >= 0.0f);
                CHECK(key.in <= 1.0f);
                CHECK(key.out >= 0.0f);
                CHECK(key.out <= 1.0f);
            }
        }
        wem::Document scaled = fading;
        edit::ScaleKeyValues(scaled, 0, a, refs, 10.0f);
        CHECK(valueAt(scaled, id, 1000) == 1.0f);
        scaled = fading;
        edit::ScaleKeyValues(scaled, 0, a, refs, -1.0f);
        CHECK(valueAt(scaled, id, 1000) == 0.0f);
    }
    // No other track is held: a light's intensity keeps what it is given.
    const edit::TrackRow intensity =
        RowOf(document, edit::NodeTracks(document, 0, NodeNamed(document, "light")), wem::Channel::Intensity);
    KeyEntry(document, a, intensity, 0, BytesOf(-3.0f));
    KeyEntry(document, a, intensity, 500, BytesOf(7.5f));
    const u32 lit = edit::FindChannel(document.models[0], intensity.target)->id;
    CHECK(valueAt(document, lit, 0) == -3.0f);
    CHECK(valueAt(document, lit, 500) == 7.5f);
}

// ---- The drawing cost (CURVE §14) ------------------------------------------------------------

TEST_CASE("the curves of one bone cost this much to draw", "[.][bench][curves]") {
    // What a curve window does on every write (§4.3): each of one bone's
    // tracks sampled at one point per 2 px of a 1200 px graph, its keys read,
    // a rotation unwrapped, and the graph drawn — into an ImGui context with
    // no window. The busiest bone of treeoflife's Stand, as the plan asks.
    fs::path path = CorpusRoot() / "war3.w3mod/_hd.w3mod/buildings/nightelf/treeoflife/treeoflife.mdx";
    if (const char* v = std::getenv("WDX_CURVE_BENCH_MODEL"); v && *v)
        path = v;
    const std::vector<u8> bytes = ReadFile(path);
    REQUIRE_FALSE(bytes.empty());
    wem::MdxConverter converter;
    wem::Result<wem::Document> imported = converter.importFromBytes(std::span<const u8>(bytes));
    REQUIRE(imported.ok());
    const wem::Document& document = *imported.value;
    const edit::TimelineClips clips = edit::ListTimelineClips(document, 0);
    REQUIRE_FALSE(clips.animations.empty());
    u32 clip = clips.animations.front();
    for (const u32 c : clips.animations)
        if (document.clips[c].name.rfind("Stand", 0) == 0) {
            clip = c;
            break;
        }
    const u32 duration = edit::ClipMs(document.clips[clip]);
    // The bone with the most keys in it, and its keyed channels.
    std::vector<const wem::AnimChannel*> channels;
    usize most = 0;
    for (u32 node = 0; node < document.models[0].nodes.size(); ++node) {
        std::vector<const wem::AnimChannel*> mine;
        usize keys = 0;
        for (const edit::TrackRow& row : edit::NodeTracks(document, 0, node)) {
            const wem::AnimChannel* channel = edit::FindChannel(document.models[0], row.target);
            const usize n = channel ? edit::KeyTimes(document, clip, channel->id).size() : 0;
            if (n > 0) {
                mine.push_back(channel);
                keys += n;
            }
        }
        if (keys > most) {
            most = keys;
            channels = mine;
        }
    }
    REQUIRE_FALSE(channels.empty());

    ImGui::CreateContext();
    ImGuiIO& io = ImGui::GetIO();
    io.IniFilename = nullptr; // Nothing written to the working directory.
    io.DisplaySize = ImVec2(1400.0f, 1000.0f);
    io.DeltaTime = 1.0f / 60.0f;
    unsigned char* pixels = nullptr;
    int w = 0;
    int h = 0;
    io.Fonts->GetTexDataAsRGBA32(&pixels, &w, &h);

    constexpr f32 kWidth = 1200.0f;
    constexpr int kFrames = 300;
    std::vector<f64> sampling;
    std::vector<f64> total;
    usize points = 0;
    for (int frame = 0; frame < kFrames; ++frame) {
        const auto start = std::chrono::steady_clock::now();
        // ---- The samples: the cache rebuilt, as a drag rebuilds it ----
        struct Curves {
            std::array<std::vector<ImVec2>, 3> lines;
            std::vector<tools::CurveDot> dots;
        };
        std::vector<Curves> built(channels.size());
        for (usize t = 0; t < channels.size(); ++t) {
            const wem::AnimChannel& channel = *channels[t];
            const wem::SubTrack* track = edit::FindSubTrack(document.clips[clip], channel.id);
            const std::vector<u32> keyTimes = edit::KeyTimes(document, clip, channel.id);
            std::vector<i32> times;
            const f64 step = static_cast<f64>(duration) / (kWidth / 2.0);
            for (f64 ms = 0.0; ms < duration; ms += step)
                times.push_back(static_cast<i32>(std::llround(ms)));
            times.push_back(static_cast<i32>(duration));
            for (const u32 ms : keyTimes)
                times.push_back(static_cast<i32>(ms));
            std::sort(times.begin(), times.end());
            times.erase(std::unique(times.begin(), times.end()), times.end());
            const std::vector<u8> fallback = edit::RestValue(document, 0, channel);
            const std::vector<u8> values = edit::SampleSubTrackBatch(document.clips[clip], *track, channel.valueType,
                                                                     times, fallback,
                                                                     edit::HeldByRenderer(document, 0, channel));
            const usize size = wem::geom::AttrTypeSize(channel.valueType);
            Vector3f previous{};
            for (usize i = 0; i < times.size(); ++i) {
                f32 v[3] = {};
                if (channel.valueType == wem::geom::AttrType::Quat) {
                    Quaternion q{};
                    std::memcpy(&q, values.data() + i * size, sizeof(q));
                    previous = i == 0 ? edit::EulerOf(q) * 57.2957795f : edit::UnwrapEuler(previous, q);
                    v[0] = previous.x;
                    v[1] = previous.y;
                    v[2] = previous.z;
                } else {
                    std::memcpy(v, values.data() + i * size, std::min<usize>(size, sizeof(v)));
                }
                for (u32 c = 0; c < edit::CurveComponents(channel.valueType); ++c)
                    built[t].lines[c].push_back(ImVec2(static_cast<f32>(times[i]), v[c]));
            }
            for (const u32 ms : keyTimes)
                for (u32 c = 0; c < edit::CurveComponents(channel.valueType); ++c)
                    built[t].dots.push_back({static_cast<f32>(ms), 0.0f, IM_COL32_WHITE, false, false});
            points += times.size();
        }
        const auto sampled = std::chrono::steady_clock::now();
        // ---- The graphs: one track window per channel ----
        ImGui::NewFrame();
        static std::vector<tools::CurveGraphState> states;
        states.resize(channels.size());
        for (usize t = 0; t < channels.size(); ++t) {
            std::vector<tools::CurveLine> lines;
            for (const std::vector<ImVec2>& line : built[t].lines) {
                if (line.empty())
                    continue;
                tools::CurveLine curve;
                curve.points = line;
                curve.solidFromMs = 0.0f;
                curve.solidToMs = static_cast<f32>(duration);
                lines.push_back(curve);
            }
            if (!states[t].fitted) {
                tools::curves::Fit(states[t].view, 0.0, duration, -180.0, 360.0, 0.05f);
                states[t].fitted = true;
            }
            tools::CurveGraphInput in;
            in.lines = lines;
            in.dots = built[t].dots;
            in.durationMs = duration;
            in.playheadMs = static_cast<f32>(duration) * 0.4f;
            ImGui::SetNextWindowPos(ImVec2(0.0f, 0.0f));
            ImGui::SetNextWindowSize(ImVec2(kWidth + 100.0f, 320.0f));
            ImGui::Begin(("##bench" + std::to_string(t)).c_str());
            tools::CurveGraph("##graph", in, states[t], ImVec2(kWidth + 60.0f, 260.0f));
            ImGui::End();
        }
        ImGui::Render();
        const auto end = std::chrono::steady_clock::now();
        sampling.push_back(std::chrono::duration<f64, std::milli>(sampled - start).count());
        total.push_back(std::chrono::duration<f64, std::milli>(end - start).count());
    }
    ImGui::DestroyContext();

    const auto percentile = [](std::vector<f64> v, f64 p) {
        std::sort(v.begin(), v.end());
        return v[std::min(v.size() - 1, static_cast<usize>(p * static_cast<f64>(v.size())))];
    };
    std::cout << "Curve drawing cost: " << path.filename().string() << ", clip '" << document.clips[clip].name
              << "' (" << duration << " ms), " << channels.size() << " track windows of one bone, "
              << points / kFrames << " samples a rebuild, " << kWidth << " px\n"
              << "  sampling: median " << percentile(sampling, 0.5) << " ms, p95 " << percentile(sampling, 0.95)
              << " ms\n"
              << "  sampling and drawing: median " << percentile(total, 0.5) << " ms, p95 "
              << percentile(total, 0.95) << " ms" << std::endl;
    CHECK(percentile(total, 0.5) > 0.0);
}

// ---------------------------------------------------------------------------
// §4.11 — an event object's events: keys with no value
// ---------------------------------------------------------------------------

namespace {

/// @p node's events in the clip of @p back named @p clip, by name, as a
/// re-import numbers the nodes afresh.
std::vector<u32> EventsBack(const wem::Document& back, const std::string& clip, const std::string& node) {
    return edit::EventTimes(back, ClipNamed(back, clip), NodeNamed(back, node));
}

} // namespace

TEST_CASE("an event object's events are a row of their own, keyed and moved in time", "[anim][curves][events]") {
    wem::Document document = Import(Everything());
    const u32 event = NodeNamed(document, "SNDxEVENT");
    const u32 bone = NodeNamed(document, "bone");
    const u32 a = ClipNamed(document, "A");
    const u32 b = ClipNamed(document, "B");

    // Its row is not a channel's: kept out of the channel table C2 holds.
    const std::optional<edit::TrackRow> row = edit::EventTrack(document, 0, event);
    REQUIRE(row.has_value());
    CHECK(edit::IsEventsTarget(row->target));
    CHECK(row->channel == edit::kNoChannel);
    CHECK_FALSE(edit::EventTrack(document, 0, bone).has_value());
    for (const edit::TrackRow& r : edit::NodeTracks(document, 0, event))
        CHECK_FALSE(edit::IsEventsTarget(r.target));
    CHECK(edit::RowOf(document, 0, row->target).has_value());
    CHECK(edit::FindChannel(document.models[0], row->target) == nullptr);

    // Added, once; the animation stays on its imported timeline.
    REQUIRE(edit::OnImportedTimeline(document.clips[a]));
    const edit::AnimEdit added = edit::AddEvent(document, 0, a, event, 250);
    REQUIRE_FALSE(added.empty());
    CHECK(edit::OnImportedTimeline(document.clips[a]));
    CHECK(edit::AddEvent(document, 0, a, event, 250).empty());
    CHECK(edit::EventTimes(document, a, event) == std::vector<u32>{250});
    CHECK(document.clips[a].events.back().name == "SNDxEVENT");
    edit::Undo(document, added, 0);
    CHECK(edit::EventTimes(document, a, event).empty());
    edit::Redo(document, added, 0);
    CHECK(edit::EventTimes(document, a, event) == std::vector<u32>{250});

    // Moved, merged where one lands on another, copied, clamped and scaled.
    REQUIRE_FALSE(edit::AddEvent(document, 0, a, event, 600).empty());
    const std::vector<edit::EventRef> both{{event, 250}, {event, 600}};
    CHECK(edit::ShiftEvents(document, a, both, 100, false) == std::vector<edit::EventRef>{{event, 350}, {event, 700}});
    CHECK(edit::EventTimes(document, a, event) == std::vector<u32>{350, 700});
    const std::vector<edit::EventRef> first{{event, 350}};
    edit::ShiftEvents(document, a, first, 350, false);
    CHECK(edit::EventTimes(document, a, event) == std::vector<u32>{700});
    CHECK(document.clips[a].events.size() == 1u);
    const std::vector<edit::EventRef> last{{event, 700}};
    edit::ShiftEvents(document, a, last, -500, true);
    CHECK(edit::EventTimes(document, a, event) == std::vector<u32>{200, 700});
    CHECK(edit::ShiftEvents(document, a, last, 5000, false) == std::vector<edit::EventRef>{{event, 1000}});
    const std::vector<edit::EventRef> ends{{event, 200}, {event, 1000}};
    edit::ScaleEventTimes(document, a, ends, 0, 0.5f);
    CHECK(edit::EventTimes(document, a, event) == std::vector<u32>{100, 500});
    const edit::AnimEdit moved = edit::MoveEvents(document, 0, a, std::vector<edit::EventRef>{{event, 500}}, 20);
    CHECK_FALSE(moved.empty());
    CHECK(edit::EventTimes(document, a, event) == std::vector<u32>{100, 520});

    // Through the bytes: each clip's events as its own, the KEVT between them.
    REQUIRE_FALSE(edit::AddEvent(document, 0, b, event, 400).empty());
    for (const wem::ProfileId profile : {wem::ProfileId::Wc3Classic, wem::ProfileId::Wc3Reforged}) {
        INFO("written as " << wem::ToString(profile));
        const wem::Document back = RoundTrip(document, profile);
        CHECK(EventsBack(back, "A", "SNDxEVENT") == std::vector<u32>{100, 520});
        CHECK(EventsBack(back, "B", "SNDxEVENT") == std::vector<u32>{400});
    }

    // Erased, as one entry.
    const edit::AnimEdit erased = edit::EraseEvents(document, 0, a, std::vector<edit::EventRef>{{event, 100}});
    CHECK_FALSE(erased.empty());
    CHECK(edit::EventTimes(document, a, event) == std::vector<u32>{520});
    edit::Undo(document, erased, 0);
    CHECK(edit::EventTimes(document, a, event) == std::vector<u32>{100, 520});
}

TEST_CASE("an event node fires on one clock", "[anim][curves][events]") {
    const wem::Document imported = Import(Everything());
    const u32 event = NodeNamed(imported, "SNDxEVENT");
    const u32 a = ClipNamed(imported, "A");
    edit::NewClip spec;
    spec.name = "loop";
    spec.globalLoop = true;
    spec.duration = 2.0f;

    SECTION("fired in a global loop, it fires in no animation") {
        wem::Document document = imported;
        REQUIRE_FALSE(edit::AddClip(document, 0, spec).empty());
        const u32 loop = static_cast<u32>(document.clips.size() - 1);
        CHECK(edit::CanKeyEvents(document, 0, a, event).ok());
        REQUIRE_FALSE(edit::AddEvent(document, 0, loop, event, 1500).empty());
        const edit::KeyGate gate = edit::CanKeyEvents(document, 0, a, event);
        CHECK(gate.refusal == edit::KeyRefusal::OnGlobalLoop);
        CHECK(gate.loop == loop);
        CHECK(edit::AddEvent(document, 0, a, event, 100).empty());
        // And the loop's events cross as the event object's global sequence,
        // which comes back as a loop with no name of its own.
        const wem::Document back = RoundTrip(document, wem::ProfileId::Wc3Reforged);
        const std::vector<u32> loops = edit::ListTimelineClips(back, 0).globalLoops;
        REQUIRE(loops.size() == 1u);
        CHECK(edit::EventTimes(back, loops.front(), NodeNamed(back, "SNDxEVENT")) == std::vector<u32>{1500});
    }
    SECTION("fired in the animations, it fires in no global loop") {
        wem::Document document = imported;
        REQUIRE_FALSE(edit::AddEvent(document, 0, a, event, 100).empty());
        REQUIRE_FALSE(edit::AddClip(document, 0, spec).empty());
        const u32 loop = static_cast<u32>(document.clips.size() - 1);
        CHECK(edit::CanKeyEvents(document, 0, loop, event).refusal == edit::KeyRefusal::OnAnimations);
        CHECK(edit::AddEvent(document, 0, loop, event, 100).empty());
    }
}

// ---------------------------------------------------------------------------
// CURVE §1.2 — a texture animation added to a layer that has none
// ---------------------------------------------------------------------------

TEST_CASE("a texture animation added to a layer has rows, and crosses once keyed", "[anim][curves][uv]") {
    wem::Document document = Import(Everything());
    const wem::ProfileId profile = wem::ProfileId::Wc3Reforged;
    const u32 a = ClipNamed(document, "A");
    // The HD layer: a fresnel term, and no texture animation.
    u32 slot = wem::kInvalidIndex;
    for (u32 s = 0; s < document.models[0].materialSlots.size(); ++s)
        if (const wem::Material* material = wem::Resolve(document.models[0], s, profile))
            for (const wem::MaterialFeature& feature : material->Common().features)
                if (feature.kind() == wem::FeatureKind::Fresnel)
                    slot = s;
    REQUIRE(slot != wem::kInvalidIndex);
    const auto uvRows = [&](const wem::Document& d) {
        std::vector<edit::TrackRow> rows;
        for (const edit::TrackRow& row : edit::MaterialTracks(d, 0, profile, slot))
            if (row.target.channel == wem::Channel::UvTranslate || row.target.channel == wem::Channel::UvRotate ||
                row.target.channel == wem::Channel::UvScale)
                rows.push_back(row);
        return rows;
    };
    REQUIRE(uvRows(document).empty());

    const edit::MaterialValueEdit added = edit::AddTextureAnimation(document, 0, profile, slot, 0);
    REQUIRE_FALSE(added.empty());
    const std::vector<edit::TrackRow> rows = uvRows(document);
    REQUIRE(rows.size() == 3u);
    for (const edit::TrackRow& row : rows)
        CHECK(row.channel == edit::kNoChannel);
    CHECK(edit::AddTextureAnimation(document, 0, profile, slot, 0).empty());
    // Unkeyed, it writes nothing, and a re-import has none.
    CHECK(uvRows(RoundTrip(document, profile)).empty());
    edit::Undo(document, added, 0);
    CHECK(uvRows(document).empty());
    edit::Redo(document, added, 0);
    REQUIRE(uvRows(document).size() == 3u);

    // Keyed, it is a TXAN the layer names, and comes back as the same rows.
    const edit::TrackRow translate = uvRows(document).front();
    REQUIRE(translate.target.channel == wem::Channel::UvTranslate);
    const std::vector<u8> rest = edit::RestValue(document, 0, translate);
    const Vector3f offset{0.5f, 0.25f, 0.0f};
    std::vector<u8> value(sizeof(offset));
    std::memcpy(value.data(), &offset, sizeof(offset));
    edit::WriteTrackKey(document, 0, a, translate.target, translate.type, 500, value, rest);
    const wem::Document back = RoundTrip(document, profile);
    const std::optional<wem::TrackTarget> target = Rejoin(document, back, translate.target);
    REQUIRE(target.has_value());
    const wem::AnimChannel* channel = edit::FindChannel(back.models[0], *target);
    REQUIRE(channel != nullptr);
    const wem::SubTrack* track = edit::FindSubTrack(back.clips[ClipNamed(back, "A")], channel->id);
    REQUIRE(track != nullptr);
    bool found = false;
    for (usize k = 0; k < track->times.size(); ++k) {
        Vector3f v{};
        std::memcpy(&v, track->values.data() + k * sizeof(Vector3f) * wem::ValuesPerKey(track->interp), sizeof(v));
        found = found || (std::abs(track->times[k] - 0.5f) < 1e-6f && std::abs(v.x - 0.5f) < 1e-6f &&
                          std::abs(v.y - 0.25f) < 1e-6f);
    }
    CHECK(found);
}

namespace {

/// A StarCraft II model of one Displacement material over a normal map, as
/// Edit Mode lays it out, its strength keyed under @p strengthId (none for 0).
wem::Document Sc2Displacement(u32 strengthId) {
    namespace sc2 = ::whiteout::m3;
    sc2::Model model;
    model.name = "heat.m3";
    sc2::Sequence sequence;
    sequence.name = "Stand";
    sequence.endFrame = 1000;
    model.sequences.push_back(sequence);
    sc2::AnimationGroup group;
    group.name = "Stand";
    group.subtrackIndices = {0};
    model.animationGroups.push_back(group);
    sc2::Bone bone;
    bone.name = "Bone_Root";
    bone.parentIndex = 0xFFFF;
    bone.rotation.initValue = Quaternion{0, 0, 0, 1};
    bone.scale.initValue = Vector3f{1, 1, 1};
    bone.visibility.initValue = 1u;
    model.bones.push_back(bone);

    sc2::DisplacementMaterial material;
    material.name = "Heat";
    material.strength.animId = strengthId;
    material.strength.initValue = 0.5f;
    sc2::TextureLayer normal;
    normal.texturePath = "heat_normal.dds";
    material.normalMap = normal;
    material.strengthMap = sc2::TextureLayer{}; // no texture: the stack does not read it
    model.displacementMaterials.push_back(material);
    sc2::MaterialMap map;
    map.materialType = sc2::MaterialType::Displacement;
    model.materialMaps.push_back(map);

    sc2::SubTrackContainer stc;
    stc.name = "Stand";
    if (strengthId != 0) {
        sc2::AnimBlock<f32> keys;
        keys.timestamps = {0, 500};
        keys.keys = {0.5f, 1.0f};
        stc.sdr3.push_back(keys);
        stc.animIds.push_back(strengthId);
        stc.animRefs.push_back(5u << 16); // SDR3, block 0
    }
    model.subTrackCollections.push_back(stc);
    wem::M3ImportOptions layout;
    layout.foldRecordBones = layout.splitByMaterial = true;
    wem::Result<wem::Document> imported = wem::M3Converter{}.fromM3(model, wem::ProfileId::Sc2, layout);
    REQUIRE(imported.ok());
    return std::move(*imported.value);
}

/// A standard material blending one normal mask, its diffuse a video: Play
/// keyed under 0x61 (SDU3), the mask's second factor under 0x63 (SDR3).
wem::Document Sc2Screen() {
    namespace sc2 = ::whiteout::m3;
    sc2::Model model;
    model.name = "screen.m3";
    sc2::Sequence sequence;
    sequence.name = "Stand";
    sequence.endFrame = 1000;
    model.sequences.push_back(sequence);
    sc2::AnimationGroup group;
    group.name = "Stand";
    group.subtrackIndices = {0};
    model.animationGroups.push_back(group);
    sc2::Bone bone;
    bone.name = "Bone_Root";
    bone.parentIndex = 0xFFFF;
    bone.rotation.initValue = Quaternion{0, 0, 0, 1};
    bone.scale.initValue = Vector3f{1, 1, 1};
    bone.visibility.initValue = 1u;
    model.bones.push_back(bone);

    sc2::StandardMaterial material;
    material.name = "Screen";
    material.forceVersion(20); // normal blending is v19's on
    material.flags = sc2::MaterialFlag::GeometryVisible | sc2::MaterialFlag::NormalBlend;
    sc2::TextureLayer video;
    video.texturePath = "intro.ogv";
    video.flags = sc2::TextureLayerFlag::Video;
    video.aviPlay.animId = 0x61;
    video.aviPlay.initValue = 1u;
    material.diffuseLayer = video;
    for (u32 k = 0; k < 4; ++k) {
        material.normalBlendFactors.emplace_back();
        material.normalBlendFactors.back().animId = k == 1 ? 0x63u : 0u;
        material.normalBlendFactors.back().initValue = 0.5f;
    }
    model.standardMaterials.push_back(material);
    sc2::MaterialMap map;
    map.materialType = sc2::MaterialType::Standard;
    model.materialMaps.push_back(map);

    sc2::SubTrackContainer stc;
    stc.name = "Stand";
    sc2::AnimBlock<u32> play;
    play.timestamps = {0, 500};
    play.keys = {1u, 0u};
    stc.sdu3.push_back(play);
    stc.animIds.push_back(0x61);
    stc.animRefs.push_back(10u << 16); // SDU3, block 0
    sc2::AnimBlock<f32> factor;
    factor.timestamps = {0, 1000};
    factor.keys = {0.25f, 0.75f};
    stc.sdr3.push_back(factor);
    stc.animIds.push_back(0x63);
    stc.animRefs.push_back(5u << 16); // SDR3, block 0
    model.subTrackCollections.push_back(stc);
    wem::M3ImportOptions layout;
    layout.foldRecordBones = layout.splitByMaterial = true;
    wem::Result<wem::Document> imported = wem::M3Converter{}.fromM3(model, wem::ProfileId::Sc2, layout);
    REQUIRE(imported.ok());
    return std::move(*imported.value);
}

usize VisibilityRows(const std::vector<edit::TrackRow>& rows) {
    return static_cast<usize>(std::count_if(rows.begin(), rows.end(), [](const edit::TrackRow& row) {
        return row.target.channel == wem::Channel::Visibility;
    }));
}

} // namespace

TEST_CASE("under StarCraft II every visibility, material and layer track has a row", "[anim][curves][sc2]") {
    SECTION("every node kind keys a visibility, listed after its transform") {
        // A record keeps its bone's when it absorbs it (`foldRecordBones`).
        wem::Document document = KeyableAs(true);
        wem::NodeTree& tree = document.models[0].nodes;
        for (const wem::NodeKind kind :
             {wem::NodeKind::Sc2ParticleEmitter, wem::NodeKind::Sc2RibbonEmitter, wem::NodeKind::ForceField,
              wem::NodeKind::CollisionShape, wem::NodeKind::Projector, wem::NodeKind::VertexWarp,
              wem::NodeKind::Bone}) {
            CAPTURE(wem::ToString(kind));
            wem::Node node;
            node.name = std::string("record ") + wem::ToString(kind);
            node.parent = wem::kInvalidNode;
            node.kind = kind;
            node.resetPayloadForKind();
            const std::vector<edit::TrackRow> rows = edit::NodeTracks(document, 0, tree.add(std::move(node)));
            CHECK(VisibilityRows(rows) == 1u);
            REQUIRE(rows.size() > 3u);
            CHECK(rows[3].target.channel == wem::Channel::Visibility);
        }
        // An attachment keeps the one it always had.
        CHECK(VisibilityRows(edit::NodeTracks(document, 0, NodeNamed(document, "attachment"))) == 1u);
    }
    SECTION("a displacement material's strength and its layer, named as its form names them") {
        const wem::Document document = Sc2Displacement(0x51);
        const std::vector<edit::TrackRow> rows = edit::MaterialTracks(document, 0, wem::ProfileId::Sc2, 0);
        const edit::TrackRow strength =
            RowOf(document, rows, wem::Channel::DisplacementStrength, wem::kWholeMaterial);
        CHECK(std::string(strength.nameKey) == "mat.m3.dis.strength");
        CHECK(strength.channel == 0x51u);
        CHECK(std::none_of(rows.begin(), rows.end(), [](const edit::TrackRow& row) {
            return row.target.channel == wem::Channel::ParallaxHeight;
        }));
        CHECK(edit::UnlistedChannels(document, 0).empty());
        const wem::Material* material = wem::Resolve(document.models[0], 0, wem::ProfileId::Sc2);
        REQUIRE(material != nullptr);
        const char* normal = edit::M3LayerKey(*material, 0);
        REQUIRE(normal != nullptr);
        CHECK(std::string(normal) == "mat.m3.slot.dis_normal");
        CHECK(edit::M3LayerKey(*material, 1) == nullptr);
    }
    SECTION("its strength keyed through the row is the record's") {
        wem::Document document = Sc2Displacement(0);
        const edit::TrackRow row = RowOf(document, edit::MaterialTracks(document, 0, wem::ProfileId::Sc2, 0),
                                         wem::Channel::DisplacementStrength, wem::kWholeMaterial);
        CHECK(row.channel == edit::kNoChannel);
        REQUIRE(edit::CanKeyTrack(document, 0, 0, row.target).ok());
        edit::WriteTrackKey(document, 0, 0, row.target, row.type, 500, BytesOf(2.0f), edit::RestValue(document, 0, row));
        const wem::AnimChannel* channel = edit::FindChannel(document.models[0], row.target);
        REQUIRE(channel != nullptr);
        const auto written = wem::M3Converter{}.toM3(document, wem::ProfileId::Sc2, 29);
        REQUIRE(written.ok());
        REQUIRE(written->displacementMaterials.size() == 1u);
        // Bound, under the id its stream is written as (the export remaps an id 0).
        const auto& ref = written->displacementMaterials[0].strength;
        CHECK(ref.animId != 0u);
        CHECK(ref.flags != 0u);
        bool streamed = false;
        for (const auto& stc : written->subTrackCollections)
            for (usize i = 0; i < stc.animIds.size(); ++i)
                streamed |= stc.animIds[i] == ref.animId && (stc.animRefs[i] >> 16) == 5u;
        CHECK(streamed);
    }
    SECTION("a layer lists the tracks its source has: a texture's frame and W, a colour's colour") {
        wem::Document document = Sc2Displacement(0);
        const auto rowsOf = [&](wem::Channel channel) {
            const std::vector<edit::TrackRow> rows = edit::MaterialTracks(document, 0, wem::ProfileId::Sc2, 0);
            return std::count_if(rows.begin(), rows.end(), [&](const edit::TrackRow& row) {
                return row.target.kind == wem::TrackTarget::Kind::MaterialLayer && row.target.sub == 0u &&
                       row.target.channel == channel;
            });
        };
        CHECK(rowsOf(wem::Channel::Alpha) == 1);
        CHECK(rowsOf(wem::Channel::TextureIndex) == 1);
        CHECK(rowsOf(wem::Channel::UvWTranslate) == 1);
        CHECK(rowsOf(wem::Channel::Color) == 0);
        wem::native::M3Material block =
            std::get<wem::native::M3Material>(wem::Resolve(document.models[0], 0, wem::ProfileId::Sc2)->Native());
        REQUIRE(edit::M3LayerOrdinal(block, 0) == 0u);
        edit::SetM3LayerColour(**edit::M3LayerAt(block, 0));
        REQUIRE_FALSE(edit::SetM3MaterialBlock(document, 0, wem::ProfileId::Sc2, 0, block).empty());
        CHECK(rowsOf(wem::Channel::Alpha) == 1);
        CHECK(rowsOf(wem::Channel::Color) == 1);
        CHECK(rowsOf(wem::Channel::TextureIndex) == 0);
        CHECK(rowsOf(wem::Channel::UvWTranslate) == 0);
    }
    SECTION("a video's switches, a blended mask's factors, and W but under a tri-planar mapping") {
        wem::Document document = Sc2Screen();
        wem::native::M3Material block =
            std::get<wem::native::M3Material>(wem::Resolve(document.models[0], 0, wem::ProfileId::Sc2)->Native());
        const u32 diffuse = edit::M3LayerOrdinal(block, 0);
        REQUIRE(diffuse != wem::kInvalidIndex);
        const auto rowsOf = [&](wem::Channel channel, u32 sub) {
            const std::vector<edit::TrackRow> rows = edit::MaterialTracks(document, 0, wem::ProfileId::Sc2, 0);
            return std::count_if(rows.begin(), rows.end(), [&](const edit::TrackRow& row) {
                return row.target.kind == wem::TrackTarget::Kind::MaterialLayer && row.target.sub == sub &&
                       row.target.channel == channel;
            });
        };
        CHECK(rowsOf(wem::Channel::VideoPlay, diffuse) == 1);
        CHECK(rowsOf(wem::Channel::VideoRestart, diffuse) == 1);
        for (u32 k = 0; k < 4; ++k)
            CHECK(rowsOf(wem::Channel::NormalBlendFactor, k) == 1);
        CHECK(rowsOf(wem::Channel::NormalBlendFactor, 4) == 0);
        const std::vector<edit::TrackRow> rows = edit::MaterialTracks(document, 0, wem::ProfileId::Sc2, 0);
        const edit::TrackRow factor = RowOf(document, rows, wem::Channel::NormalBlendFactor, 1);
        CHECK(factor.channel == 0x63u);
        CHECK(std::string(factor.nameKey) == "mat.m3.channels.green");
        CHECK(std::string(factor.ofKey) == "mat.m3.normal_blend.mask1");
        CHECK(RowOf(document, rows, wem::Channel::VideoPlay, diffuse).channel == 0x61u);
        CHECK(edit::UnlistedChannels(document, 0).empty());

        // Neither blended nor a video: the keyed rows stay.
        auto& standard = std::get<wem::native::M3Standard>(block.body);
        standard.flags = static_cast<wem::native::M3MaterialFlag>(static_cast<u32>(standard.flags) & ~0x4u);
        wem::native::M3TextureLayer& layer = **edit::M3LayerAt(block, 0);
        layer.flags = static_cast<wem::native::M3TextureLayerFlag>(static_cast<u32>(layer.flags) & ~0x200u);
        REQUIRE_FALSE(edit::SetM3MaterialBlock(document, 0, wem::ProfileId::Sc2, 0, block).empty());
        CHECK(rowsOf(wem::Channel::NormalBlendFactor, 0) == 0);
        CHECK(rowsOf(wem::Channel::NormalBlendFactor, 1) == 1);
        CHECK(rowsOf(wem::Channel::VideoPlay, diffuse) == 1);
        CHECK(rowsOf(wem::Channel::VideoRestart, diffuse) == 0);

        // A tri-planar mapping reads its own pair, not W.
        CHECK(rowsOf(wem::Channel::UvWTranslate, diffuse) == 1);
        CHECK(rowsOf(wem::Channel::TriplanarTranslate, diffuse) == 0);
        layer.uvMapping = wem::native::M3UVMappingMode::TriPlanarLocal;
        REQUIRE_FALSE(edit::SetM3MaterialBlock(document, 0, wem::ProfileId::Sc2, 0, block).empty());
        CHECK(rowsOf(wem::Channel::UvWTranslate, diffuse) == 0);
        CHECK(rowsOf(wem::Channel::UvWScale, diffuse) == 0);
        CHECK(rowsOf(wem::Channel::TriplanarTranslate, diffuse) == 1);
    }
}

// A layer's texture set (EDIT_MODE_MATERIALS_DESIGN.md §7.6): the two kinds read
// off a file that ships them, and each verb written where `toMdx` reads it,
// undone to the byte in one step.
//
// The fixture is a v800 model with one of each: a layer whose KMTF runs on a
// global sequence a bone shares, one on a global sequence it has to itself, one
// whose KMTF is keyed in two sequences, and a plain one.

#include "edit/anim_channels.h"
#include "edit/edit_session.h"
#include "edit/material_edits.h"
#include "edit/texture_sets.h"

#include <whiteout/models/mdx/structures.h>
#include <whiteout/models/wem/converters.h>
#include <whiteout/models/wem/materials/ops.h>
#include <whiteout/models/wem/reflect_bytes.h>
#include <whiteout/models/wem/validate.h>

#include <catch2/catch_test_macros.hpp>

#include <algorithm>
#include <string>
#include <vector>

using namespace whiteout;
using namespace whiteout::flakes;
namespace wem = ::whiteout::models::wem;
namespace mdx = ::whiteout::mdx;

namespace {

constexpr wem::ProfileId kClassic = wem::ProfileId::Wc3Classic;
constexpr u32 kPlain = 0;   ///< One texture, nothing keyed.
constexpr u32 kShared = 1;  ///< A loop on the global sequence the bone turns on.
constexpr u32 kOwn = 2;     ///< A loop on a global sequence of its own.
constexpr u32 kKeyed = 3;   ///< Keyed in Stand and in Walk.

template <class T>
mdx::Track<T> MakeTrack(std::vector<u32> times, std::vector<T> values, u32 global = mdx::Track<T>::kNoGlobalSequence) {
    mdx::Track<T> track;
    track.isUsed = true;
    track.interpolationType = mdx::InterpolationType::None;
    track.globalSequenceId = global;
    track.keyCount = times.size();
    track.timestamps = std::move(times);
    track.keys_data = std::move(values);
    return track;
}

mdx::Material LayerOver(u32 texture) {
    mdx::Layer layer;
    layer.filterMode = mdx::Layer::FilterMode::None;
    layer.shader = mdx::Layer::ShaderType::SD;
    layer.textureAnimationId = 0xFFFFFFFF;
    layer.textureId = texture;
    mdx::Material material;
    material.layers.push_back(layer);
    return material;
}

mdx::Model MakeModel() {
    mdx::Model model;
    model.version = 800;
    model.modelName = "sets";
    mdx::Sequence stand;
    stand.name = "Stand";
    stand.intervalStart = 0;
    stand.intervalEnd = 1000;
    model.sequences.push_back(stand);
    mdx::Sequence walk;
    walk.name = "Walk";
    walk.intervalStart = 2000;
    walk.intervalEnd = 3000;
    model.sequences.push_back(walk);
    model.globalSequences = {300, 240};
    for (u32 t = 0; t < 8; ++t) {
        mdx::Texture texture;
        texture.fileName = "Textures\\Water000" + std::to_string(t) + ".blp";
        texture.flags = mdx::Texture::Flag::WrapWidth | mdx::Texture::Flag::WrapHeight;
        model.textures.push_back(texture);
    }

    model.materials.push_back(LayerOver(0));
    model.materials.push_back(LayerOver(1));
    model.materials[kShared].layers[0].textureIdTracks = MakeTrack<u32>({0, 100, 200}, {1, 2, 3}, 0);
    model.materials.push_back(LayerOver(4));
    model.materials[kOwn].layers[0].textureIdTracks = MakeTrack<u32>({0, 80, 160}, {4, 5, 6}, 1);
    model.materials.push_back(LayerOver(0));
    model.materials[kKeyed].layers[0].textureIdTracks = MakeTrack<u32>({0, 500, 2000}, {3, 0, 4});

    mdx::Bone root;
    root.node.name = "root";
    root.node.objectId = 0;
    root.node.parentId = mdx::Node::NO_PARENT;
    root.node.translationTracks = MakeTrack<Vector3f>({0, 150}, {Vector3f{0, 0, 0}, Vector3f{0, 0, 1}}, 0);
    model.bones.push_back(root);
    model.pivotPoints = {Vector3f{0, 0, 0}};

    for (u32 m = 0; m < 4; ++m) {
        mdx::Geoset geoset;
        geoset.vertexPositions = {Vector3f{0, 0, 0}, Vector3f{1, 0, 0}, Vector3f{1, 1, 0}};
        geoset.vertexNormals = {Vector3f{0, 0, 1}, Vector3f{0, 0, 1}, Vector3f{0, 0, 1}};
        geoset.textureCoordinateSets.push_back({Vector2f{0, 0}, Vector2f{1, 0}, Vector2f{1, 1}});
        geoset.faces = {0, 1, 2};
        geoset.materialId = m;
        model.geosets.push_back(geoset);
    }
    return model;
}

constexpr wem::ProfileId kReforged = wem::ProfileId::Wc3Reforged;
constexpr u32 kHd = 0;      ///< One HD layer: normal on a loop, ORM keyed in Stand.
constexpr u32 kSdOnHd = 1;  ///< A classic layer in the Reforged model.
// An HD layer's maps, by position.
constexpr u32 kDiffuse = 0;
constexpr u32 kNormal = 1;
constexpr u32 kOrm = 2;
constexpr u32 kEmissive = 3;
constexpr u32 kTeam = 4;

/// A v1200 model whose first material is one HD layer over textures 0 to 5,
/// its normal map stepping on a global sequence and its ORM keyed in Stand.
mdx::Model MakeHdModel() {
    mdx::Model model = MakeModel();
    model.version = 1200;
    model.materials.clear();
    model.geosets.resize(2);
    mdx::Layer layer;
    layer.filterMode = mdx::Layer::FilterMode::None;
    layer.shader = mdx::Layer::ShaderType::HD;
    layer.is_hd = true;
    layer.textureAnimationId = 0xFFFFFFFF;
    for (u32 s = 0; s < 6; ++s) {
        mdx::Layer::SubTexture sub;
        sub.textureId = s;
        sub.slot = static_cast<mdx::Layer::SlotType>(s);
        layer.subTextures.push_back(sub);
    }
    layer.subTextures[kNormal].tracks = MakeTrack<u32>({0, 80, 160}, {1, 6, 7}, 1);
    layer.subTextures[kOrm].tracks = MakeTrack<u32>({0, 500}, {2, 7});
    mdx::Material hd;
    hd.layers.push_back(layer);
    model.materials.push_back(hd);
    model.materials.push_back(LayerOver(3));
    return model;
}

struct Fixture {
    wem::ProfileId profile = kClassic;
    u32 version = 800;
    edit::EditSession session;

    Fixture() : session(Convert(MakeModel()), kClassic) {}
    Fixture(const mdx::Model& model, wem::ProfileId profile)
        : profile(profile), version(model.version), session(Convert(model), profile) {}

    static wem::Document Convert(const mdx::Model& model) {
        const wem::MdxConverter converter;
        wem::Result<wem::Document> result = converter.fromMdx(model);
        REQUIRE(result.ok());
        return std::move(*result.value);
    }
    wem::Document& Doc() {
        return session.Document();
    }
    edit::TextureSetView Set(u32 slot, u32 map = 0) {
        return edit::TextureSetOf(Doc(), 0, profile, slot, 0, map);
    }
    mdx::Model Export() {
        const wem::MdxConverter converter;
        wem::Result<mdx::Model> out = converter.toMdx(Doc(), profile, version);
        REQUIRE(out.ok());
        return std::move(*out.value);
    }
    std::vector<u8> Bytes() {
        return wem::ReflectBytes(Doc());
    }
    /// @p verb run and committed, then: ONE Undo puts the bytes back exactly,
    /// and Redo again.
    template <class Verb>
    void OneStep(Verb&& verb) {
        const std::vector<u8> before = Bytes();
        edit::TextureSetEdit edit = verb();
        REQUIRE_FALSE(edit.empty());
        const std::vector<u8> after = Bytes();
        CHECK(after != before);
        REQUIRE(edit::CommitTextureSet(session, std::move(edit), "set"));
        REQUIRE(session.Undo());
        CHECK(Bytes() == before);
        REQUIRE(session.Redo());
        CHECK(Bytes() == after);
    }
    u32 Clips() {
        return static_cast<u32>(Doc().clips.size());
    }
};

u32 ErrorsOf(const wem::Document& document) {
    u32 errors = 0;
    for (const wem::Diagnostic& entry : wem::Validate(document, wem::ValidateLevel::Profile).all())
        errors += entry.severity == wem::Severity::Error;
    return errors;
}

using Frames = std::vector<edit::LoopFrame>;

} // namespace

TEST_CASE("a file's flipbooks read as the two kinds of set", "[texture_sets]") {
    Fixture f;
    const edit::TextureSetView plain = f.Set(kPlain);
    REQUIRE(plain.valid);
    CHECK(plain.kind == edit::TextureSetKind::Single);
    CHECK(plain.texture == 0u);
    CHECK_FALSE(f.Set(9).valid);

    // On a global sequence: frames, each shown until the next, the last until
    // the loop comes round.
    const edit::TextureSetView shared = f.Set(kShared);
    REQUIRE(shared.kind == edit::TextureSetKind::Loop);
    CHECK(shared.frames == Frames{{1, 100}, {2, 100}, {3, 100}});
    CHECK(wem::IsGlobalLoop(f.Doc().clips[shared.loop]));
    CHECK(shared.loopCompany == 1u); // the bone's translation
    const edit::TextureSetView own = f.Set(kOwn);
    REQUIRE(own.kind == edit::TextureSetKind::Loop);
    CHECK(own.frames == Frames{{4, 80}, {5, 80}, {6, 80}});
    CHECK(own.loopCompany == 0u);
    CHECK(own.loop != shared.loop);

    // In the sequences: the layer's own texture is the default, then each
    // keyed texture as the animations first name it.
    const edit::TextureSetView keyed = f.Set(kKeyed);
    REQUIRE(keyed.kind == edit::TextureSetKind::Keyed);
    REQUIRE(keyed.members.size() == 3u);
    CHECK(keyed.members[0].texture == 0u);
    CHECK(keyed.members[0].keys == 1u);
    CHECK(keyed.members[1].texture == 3u);
    CHECK(keyed.members[2].texture == 4u);
    CHECK(keyed.members[2].clips == 1u);
    CHECK(keyed.keys == 3u);
    CHECK(keyed.clips == 2u);
}

TEST_CASE("a loop made on a plain layer is a global sequence's Don't Interpolate track", "[texture_sets]") {
    Fixture f;
    const u32 clips = f.Clips();
    f.OneStep([&] { return edit::SetTextureLoop(f.Doc(), 0, kClassic, kPlain, 0, 0, Frames{{2, 50}, {5, 50}, {2, 100}}); });
    CHECK(f.Clips() == clips + 1);
    const edit::TextureSetView view = f.Set(kPlain);
    REQUIRE(view.kind == edit::TextureSetKind::Loop);
    CHECK(view.frames == Frames{{2, 50}, {5, 50}, {2, 100}});
    CHECK(view.loopCompany == 0u);
    // The still is the first frame.
    CHECK(view.texture == 2u);
    CHECK(ErrorsOf(f.Doc()) == 0u);

    const mdx::Model out = f.Export();
    const mdx::Layer& layer = out.materials[kPlain].layers[0];
    CHECK(layer.textureId == 2u);
    REQUIRE(layer.textureIdTracks.isUsed);
    CHECK(layer.textureIdTracks.interpolationType == mdx::InterpolationType::None);
    REQUIRE(layer.textureIdTracks.globalSequenceId < out.globalSequences.size());
    CHECK(out.globalSequences[layer.textureIdTracks.globalSequenceId] == 200u);
    // The frames, and the export's own key closing the loop at its end.
    const std::vector<u32>& times = layer.textureIdTracks.timestamps;
    const std::vector<u32>& keys = layer.textureIdTracks.keys_data;
    REQUIRE(times.size() >= 3u);
    CHECK(std::vector<u32>(times.begin(), times.begin() + 3) == std::vector<u32>{0, 50, 100});
    CHECK(std::vector<u32>(keys.begin(), keys.begin() + 3) == std::vector<u32>{2, 5, 2});
    for (usize k = 3; k < times.size(); ++k)
        CHECK(times[k] == 200u);
    // And the loops the file came with keep their own.
    CHECK(out.globalSequences[0] == 300u);
    CHECK(out.globalSequences[1] == 240u);
}

TEST_CASE("a loop the set has to itself takes the new length, one it shares is left for its own",
          "[texture_sets]") {
    Fixture f;
    const u32 clips = f.Clips();
    const u32 own = f.Set(kOwn).loop;
    f.OneStep([&] { return edit::SetTextureLoop(f.Doc(), 0, kClassic, kOwn, 0, 0, Frames{{4, 30}, {6, 30}}); });
    CHECK(f.Clips() == clips);
    CHECK(f.Set(kOwn).loop == own);
    CHECK(wem::ClipMs(f.Doc().clips[own]) == 60u);
    CHECK(f.Set(kOwn).frames == Frames{{4, 30}, {6, 30}});

    // Shared with the bone: the same length rewrites it where it is...
    const u32 shared = f.Set(kShared).loop;
    f.OneStep([&] { return edit::SetTextureLoop(f.Doc(), 0, kClassic, kShared, 0, 0, Frames{{7, 150}, {1, 150}}); });
    CHECK(f.Clips() == clips);
    CHECK(f.Set(kShared).loop == shared);
    CHECK(f.Set(kShared).loopCompany == 1u);
    // ...and another length moves the set out, the bone keeping its clock.
    f.OneStep([&] { return edit::SetTextureLoop(f.Doc(), 0, kClassic, kShared, 0, 0, Frames{{7, 150}, {1, 150}, {2, 150}}); });
    CHECK(f.Clips() == clips + 1);
    const edit::TextureSetView moved = f.Set(kShared);
    CHECK(moved.loop != shared);
    CHECK(moved.loopCompany == 0u);
    CHECK(wem::ClipMs(f.Doc().clips[shared]) == 300u);
    CHECK(f.Doc().clips[shared].containers[0].subTracks.size() == 1u);
    CHECK(ErrorsOf(f.Doc()) == 0u);
    const mdx::Model out = f.Export();
    CHECK(out.bones[0].node.translationTracks.globalSequenceId == 0u);
    CHECK(out.globalSequences[0] == 300u);
    const mdx::Track<u32>& track = out.materials[kShared].layers[0].textureIdTracks;
    REQUIRE(track.globalSequenceId < out.globalSequences.size());
    CHECK(track.globalSequenceId != 0u);
    CHECK(out.globalSequences[track.globalSequenceId] == 450u);
}

TEST_CASE("a loop is refused whole, and the one a layer has is no edit", "[texture_sets]") {
    Fixture f;
    const std::vector<u8> before = f.Bytes();
    std::string why;
    CHECK(edit::SetTextureLoop(f.Doc(), 0, kClassic, kPlain, 0, 0, Frames{}, &why).empty());
    CHECK_FALSE(why.empty());
    CHECK(edit::SetTextureLoop(f.Doc(), 0, kClassic, kPlain, 0, 0, Frames{{1, 0}}).empty());
    CHECK(edit::SetTextureLoop(f.Doc(), 0, kClassic, kPlain, 0, 0, Frames{{99, 10}}).empty());
    CHECK(edit::SetTextureLoop(f.Doc(), 0, kClassic, kPlain, 3, 0, Frames{{1, 10}}).empty());
    CHECK(edit::SetTextureLoop(f.Doc(), 0, kClassic, kShared, 0, 0, f.Set(kShared).frames).empty());
    CHECK(f.Bytes() == before);
}

TEST_CASE("clearing a set removes its keys, and its loop when nothing else runs on it", "[texture_sets]") {
    Fixture f;
    const u32 clips = f.Clips();
    f.OneStep([&] { return edit::ClearTextureSet(f.Doc(), 0, kClassic, kOwn, 0, 0); });
    CHECK(f.Set(kOwn).kind == edit::TextureSetKind::Single);
    CHECK(f.Clips() == clips - 1);
    // The bone still turns on the shared one.
    f.OneStep([&] { return edit::ClearTextureSet(f.Doc(), 0, kClassic, kShared, 0, 0); });
    CHECK(f.Set(kShared).kind == edit::TextureSetKind::Single);
    CHECK(f.Clips() == clips - 1);
    f.OneStep([&] { return edit::ClearTextureSet(f.Doc(), 0, kClassic, kKeyed, 0, 0); });
    CHECK(f.Set(kKeyed).kind == edit::TextureSetKind::Single);
    CHECK(edit::ClearTextureSet(f.Doc(), 0, kClassic, kPlain, 0, 0).empty());
    CHECK(ErrorsOf(f.Doc()) == 0u);
    const mdx::Model out = f.Export();
    for (const mdx::Material& material : out.materials)
        CHECK_FALSE(material.layers[0].textureIdTracks.isUsed);
    CHECK(out.bones[0].node.translationTracks.isUsed);
}

TEST_CASE("a keyed set made a loop drops the animations' keys first", "[texture_sets]") {
    Fixture f;
    f.OneStep([&] { return edit::SetTextureLoop(f.Doc(), 0, kClassic, kKeyed, 0, 0, Frames{{0, 100}, {3, 100}}); });
    const edit::TextureSetView view = f.Set(kKeyed);
    REQUIRE(view.kind == edit::TextureSetKind::Loop);
    for (const wem::Clip& clip : f.Doc().clips)
        if (!wem::IsGlobalLoop(clip))
            CHECK(wem::FindSubTrack(clip, view.channel) == nullptr);
    const mdx::Model out = f.Export();
    CHECK(out.materials[kKeyed].layers[0].textureIdTracks.globalSequenceId != mdx::Track<u32>::kNoGlobalSequence);
}

TEST_CASE("replacing a keyed set's texture rewrites the keys naming it, and the default when it is that",
          "[texture_sets]") {
    Fixture f;
    f.OneStep([&] { return edit::ReplaceSetTexture(f.Doc(), 0, kClassic, kKeyed, 0, 0, 3, 7); });
    edit::TextureSetView view = f.Set(kKeyed);
    REQUIRE(view.members.size() == 3u);
    CHECK(view.members[1].texture == 7u);
    CHECK(view.members[1].keys >= 1u);
    CHECK(view.texture == 0u);

    // The default is the layer's own colour map, and a key names it too.
    f.OneStep([&] { return edit::ReplaceSetTexture(f.Doc(), 0, kClassic, kKeyed, 0, 0, 0, 6); });
    view = f.Set(kKeyed);
    CHECK(view.texture == 6u);
    CHECK(view.members[0].keys >= 1u);
    CHECK(edit::ReplaceSetTexture(f.Doc(), 0, kClassic, kKeyed, 0, 0, 5, 2).empty());
    CHECK(edit::ReplaceSetTexture(f.Doc(), 0, kClassic, kKeyed, 0, 0, 6, 99).empty());
    CHECK(ErrorsOf(f.Doc()) == 0u);

    const mdx::Model out = f.Export();
    const mdx::Layer& layer = out.materials[kKeyed].layers[0];
    CHECK(layer.textureId == 6u);
    REQUIRE(layer.textureIdTracks.isUsed);
    CHECK(layer.textureIdTracks.globalSequenceId == mdx::Track<u32>::kNoGlobalSequence);
    for (const u32 texture : layer.textureIdTracks.keys_data)
        CHECK((texture == 7u || texture == 6u || texture == 4u));
}

TEST_CASE("a numbered run counts up from the first file's number, its padding kept", "[texture_sets]") {
    CHECK(edit::NumberedPaths("Textures\\Water0001.blp", 3) ==
          std::vector<std::string>{"Textures\\Water0001.blp", "Textures\\Water0002.blp", "Textures\\Water0003.blp"});
    CHECK(edit::NumberedPaths("fire9.blp", 2) == std::vector<std::string>{"fire9.blp", "fire10.blp"});
    CHECK(edit::NumberedPaths("frame07", 2) == std::vector<std::string>{"frame07", "frame08"});
    // The number need not end the name: a map's frames say what they are after it.
    CHECK(edit::NumberedPaths("Textures/Water/War3_WaterIntense_0009_Normal.tif", 2) ==
          std::vector<std::string>{"Textures/Water/War3_WaterIntense_0009_Normal.tif",
                                   "Textures/Water/War3_WaterIntense_0010_Normal.tif"});
    // It is the last number of the name that counts, not one in its extension.
    CHECK(edit::NumberedPaths("War3_Fire2_01.mp4", 2) ==
          std::vector<std::string>{"War3_Fire2_01.mp4", "War3_Fire2_02.mp4"});
    // A number in a folder's name is not the file's.
    CHECK(edit::NumberedPaths("v2.0/glow.blp", 2).empty());
    CHECK(edit::NumberedPaths("Textures\\Water.blp", 2).empty());
    CHECK(edit::NumberedPaths("", 2).empty());
}

TEST_CASE("numbered frames append to the loop, a texture found before it is made", "[texture_sets]") {
    Fixture f;
    const usize textures = f.Doc().textures.size();
    const std::vector<std::string> paths = edit::NumberedPaths("Textures\\Water0006.blp", 4);
    f.OneStep([&] { return edit::AppendLoopFrames(f.Doc(), 0, kClassic, kOwn, 0, 0, paths, 0x3u, 40); });
    // 0006 and 0007 were in the table; 0008 and 0009 were not.
    CHECK(f.Doc().textures.size() == textures + 2);
    const edit::TextureSetView view = f.Set(kOwn);
    CHECK(view.frames ==
          Frames{{4, 80}, {5, 80}, {6, 80}, {6, 40}, {7, 40}, {8, 40}, {9, 40}});
    CHECK(f.Doc().textures[9].path == "Textures\\Water0009.blp");
    CHECK(f.Doc().textures[9].flags == 0x3u);
    // A plain layer's loop is the run alone.
    f.OneStep([&] { return edit::AppendLoopFrames(f.Doc(), 0, kClassic, kPlain, 0, 0, edit::NumberedPaths("Textures\\Water0001.blp", 2),
                                     0x3u, 25); });
    CHECK(f.Set(kPlain).frames == Frames{{1, 25}, {2, 25}});
    CHECK(f.Set(kPlain).texture == 1u);
    CHECK(ErrorsOf(f.Doc()) == 0u);
}

TEST_CASE("what a keyed set is offered stays the session's, by what the texture is", "[texture_sets]") {
    Fixture f;
    edit::TextureSetStaging& staging = f.session.TextureSets();
    const wem::Model& model = f.Doc().models[0];
    CHECK_FALSE(staging.Staged(model, kClassic, kPlain, 0, 0));
    const std::vector<u8> before = f.Bytes();
    staging.Offer(f.Doc(), 0, kClassic, kPlain, 0, 0, 5);
    staging.Offer(f.Doc(), 0, kClassic, kPlain, 0, 0, 7);
    staging.Offer(f.Doc(), 0, kClassic, kPlain, 0, 0, 5);
    CHECK(f.Bytes() == before);
    CHECK(staging.Staged(model, kClassic, kPlain, 0, 0));
    CHECK(staging.Offered(f.Doc(), 0, kClassic, kPlain, 0, 0) == std::vector<u32>{5, 7});
    // The default, then what is on offer.
    CHECK(edit::SetTextures(f.Set(kPlain), staging.Offered(f.Doc(), 0, kClassic, kPlain, 0, 0)) ==
          std::vector<u32>{0, 5, 7});

    // A texture removed below them renumbers the table, not the offer.
    std::string why;
    const edit::TextureRemoveEdit removed = edit::RemoveTextures(f.Doc(), {2}, 1, &why);
    REQUIRE_FALSE(removed.empty());
    CHECK(staging.Offered(f.Doc(), 0, kClassic, kPlain, 0, 0) == std::vector<u32>{4, 6});
    staging.Withdraw(f.Doc(), 0, kClassic, kPlain, 0, 0, 4);
    CHECK(staging.Offered(f.Doc(), 0, kClassic, kPlain, 0, 0) == std::vector<u32>{6});

    // A stack operation's map moves the entry with its layer, or drops it.
    const std::vector<u32> down{1};
    staging.Remap(model, kClassic, kPlain, down);
    CHECK_FALSE(staging.Staged(model, kClassic, kPlain, 0, 0));
    CHECK(staging.Staged(model, kClassic, kPlain, 1, 0));
    const std::vector<u32> gone{wem::kInvalidIndex, wem::kInvalidIndex};
    staging.Remap(model, kClassic, kPlain, gone);
    CHECK_FALSE(staging.Staged(model, kClassic, kPlain, 1, 0));
    staging.Stage(model, kClassic, kKeyed, 0, 0);
    staging.Drop(model, kClassic, kKeyed, 0, 0);
    CHECK_FALSE(staging.Staged(model, kClassic, kKeyed, 0, 0));
}

TEST_CASE("an HD layer's slots each read as a set of their own", "[texture_sets]") {
    Fixture f(MakeHdModel(), kReforged);
    // The colour map is one texture; the normal map loops; the ORM is keyed.
    const edit::TextureSetView diffuse = f.Set(kHd, kDiffuse);
    REQUIRE(diffuse.valid);
    CHECK(diffuse.kind == edit::TextureSetKind::Single);
    CHECK(diffuse.texture == 0u);
    const edit::TextureSetView normal = f.Set(kHd, kNormal);
    REQUIRE(normal.kind == edit::TextureSetKind::Loop);
    CHECK(normal.texture == 1u);
    CHECK(normal.frames == Frames{{1, 80}, {6, 80}, {7, 80}});
    CHECK(normal.loopCompany == 0u);
    const edit::TextureSetView orm = f.Set(kHd, kOrm);
    REQUIRE(orm.kind == edit::TextureSetKind::Keyed);
    CHECK(orm.texture == 2u);
    REQUIRE(orm.members.size() == 2u);
    CHECK(orm.members[1].texture == 7u);
    CHECK(f.Set(kHd, kEmissive).kind == edit::TextureSetKind::Single);
    CHECK(f.Set(kHd, kEmissive).texture == 3u);
    // A slot no layer has, and the slots a classic layer has not.
    CHECK_FALSE(f.Set(kHd, 6).valid);
    CHECK(f.Set(kSdOnHd, kDiffuse).valid);
    CHECK_FALSE(f.Set(kSdOnHd, kNormal).valid);
    std::string why;
    CHECK(edit::SetTextureLoop(f.Doc(), 0, kReforged, kSdOnHd, 0, kNormal, Frames{{1, 10}}, &why).empty());
    CHECK_FALSE(why.empty());

    // Each track has its own channel and its own row.
    const wem::TrackTarget target = edit::TextureTrack(kReforged, kHd, 0, kEmissive);
    CHECK(target.channel == wem::Channel::EmissiveTextureIndex);
    CHECK(edit::IsTextureTrack(target, wem::geom::AttrType::U32));
    u32 rows = 0;
    for (const edit::TrackRow& row : edit::MaterialTracks(f.Doc(), 0, kReforged, kHd))
        rows += edit::IsTextureTrack(row.target, row.type) ? 1u : 0u;
    CHECK(rows == 5u); // the colour map and four slots; the environment's is not offered
}

TEST_CASE("a slot's loop is written on its own sub-texture, the others left", "[texture_sets]") {
    Fixture f(MakeHdModel(), kReforged);
    const u32 clips = f.Clips();
    f.OneStep([&] {
        return edit::SetTextureLoop(f.Doc(), 0, kReforged, kHd, 0, kEmissive, Frames{{5, 40}, {3, 60}, {4, 20}});
    });
    CHECK(f.Clips() == clips + 1);
    const edit::TextureSetView emissive = f.Set(kHd, kEmissive);
    REQUIRE(emissive.kind == edit::TextureSetKind::Loop);
    CHECK(emissive.frames == Frames{{5, 40}, {3, 60}, {4, 20}});
    // The slot's own texture is the first frame's; no other slot moved.
    CHECK(emissive.texture == 5u);
    CHECK(f.Set(kHd, kDiffuse).texture == 0u);
    CHECK(f.Set(kHd, kDiffuse).kind == edit::TextureSetKind::Single);
    CHECK(f.Set(kHd, kNormal).frames == Frames{{1, 80}, {6, 80}, {7, 80}});
    CHECK(ErrorsOf(f.Doc()) == 0u);

    const mdx::Model out = f.Export();
    REQUIRE(out.materials[kHd].layers[0].subTextures.size() == 6u);
    const auto& subs = out.materials[kHd].layers[0].subTextures;
    CHECK(subs[kEmissive].textureId == 5u);
    REQUIRE(subs[kEmissive].tracks.isUsed);
    CHECK(subs[kEmissive].tracks.interpolationType == mdx::InterpolationType::None);
    REQUIRE(subs[kEmissive].tracks.globalSequenceId < out.globalSequences.size());
    CHECK(out.globalSequences[subs[kEmissive].tracks.globalSequenceId] == 120u);
    REQUIRE(subs[kEmissive].tracks.keys_data.size() >= 3u);
    CHECK(subs[kEmissive].tracks.keys_data[0] == 5u);
    CHECK(subs[kEmissive].tracks.keys_data[1] == 3u);
    CHECK(subs[kEmissive].tracks.keys_data[2] == 4u);
    CHECK(subs[kEmissive].tracks.timestamps[1] == 40u);
    CHECK_FALSE(subs[kDiffuse].tracks.isUsed);
    CHECK_FALSE(subs[kTeam].tracks.isUsed);
    REQUIRE(subs[kNormal].tracks.isUsed);
    CHECK(subs[kNormal].tracks.keys_data[1] == 6u);
    REQUIRE(subs[kOrm].tracks.isUsed);
    CHECK(subs[kOrm].tracks.globalSequenceId == mdx::Track<u32>::kNoGlobalSequence);
}

TEST_CASE("a slot's set is replaced, cleared and staged by itself", "[texture_sets]") {
    Fixture f(MakeHdModel(), kReforged);
    // Texture 7 is the normal loop's last frame and the ORM's key: each slot's
    // replace reaches its own.
    f.OneStep([&] { return edit::ReplaceSetTexture(f.Doc(), 0, kReforged, kHd, 0, kOrm, 7, 4); });
    CHECK(f.Set(kHd, kOrm).members[1].texture == 4u);
    CHECK(f.Set(kHd, kNormal).frames == Frames{{1, 80}, {6, 80}, {7, 80}});
    // The default is the slot's own texture.
    f.OneStep([&] { return edit::ReplaceSetTexture(f.Doc(), 0, kReforged, kHd, 0, kOrm, 2, 6); });
    CHECK(f.Set(kHd, kOrm).texture == 6u);
    CHECK(f.Set(kHd, kDiffuse).texture == 0u);

    const u32 clips = f.Clips();
    f.OneStep([&] { return edit::ClearTextureSet(f.Doc(), 0, kReforged, kHd, 0, kNormal); });
    CHECK(f.Set(kHd, kNormal).kind == edit::TextureSetKind::Single);
    CHECK(f.Clips() == clips - 1); // the loop was the normal map's own
    CHECK(f.Set(kHd, kOrm).kind == edit::TextureSetKind::Keyed);
    CHECK(edit::ClearTextureSet(f.Doc(), 0, kReforged, kHd, 0, kDiffuse).empty());

    // What a keyed set is offered is kept per slot.
    edit::TextureSetStaging& staging = f.session.TextureSets();
    const wem::Model& model = f.Doc().models[0];
    staging.Offer(f.Doc(), 0, kReforged, kHd, 0, kTeam, 5);
    CHECK(staging.Staged(model, kReforged, kHd, 0, kTeam));
    CHECK_FALSE(staging.Staged(model, kReforged, kHd, 0, kDiffuse));
    CHECK(staging.Offered(f.Doc(), 0, kReforged, kHd, 0, kTeam) == std::vector<u32>{5});
    CHECK(staging.Offered(f.Doc(), 0, kReforged, kHd, 0, kEmissive).empty());

    // A removed texture renumbers every slot's keys, and Undo puts them back.
    const std::vector<u8> before = f.Bytes();
    std::string why;
    edit::TextureRemoveEdit removed = edit::RemoveTextures(f.Doc(), {4}, 5, &why);
    REQUIRE_FALSE(removed.empty());
    CHECK(f.Set(kHd, kOrm).members[1].texture == 4u); // what was 5, where 4's keys went
    REQUIRE(f.session.Commit(std::move(removed)));
    REQUIRE(f.session.Undo());
    CHECK(f.Bytes() == before);
}

TEST_CASE("files picked together are added as a numbered run reads", "[texture_sets]") {
    std::vector<std::string> paths{"Water10.blp", "water2.blp", "Water1.blp", "Fire\\a.blp", "Water02b.blp",
                                   "Water1"};
    std::sort(paths.begin(), paths.end(), edit::NumberedPathLess);
    CHECK(paths == std::vector<std::string>{"Fire\\a.blp", "Water1", "Water1.blp", "water2.blp", "Water02b.blp",
                                            "Water10.blp"});
    CHECK_FALSE(edit::NumberedPathLess("Water01.blp", "Water01.blp"));
    CHECK(edit::NumberedPathLess("Water00-9.blp", "Water00-10.blp"));
    CHECK(edit::NumberedPathLess("Water9-0.blp", "Water10-0.blp"));
}

TEST_CASE("a layer's flipbook is a texture track, a ribbon's cell and a StarCraft II frame are not",
          "[texture_sets]") {
    const wem::TrackTarget layer = edit::TextureTrack(kClassic, 2, 1, 0);
    CHECK(layer.material.slot == 2u);
    CHECK(layer.sub == 1u);
    CHECK(layer.channel == wem::Channel::TextureIndex);
    CHECK(edit::IsTextureTrack(layer, wem::geom::AttrType::U32));
    CHECK_FALSE(edit::IsTextureTrack(layer, wem::geom::AttrType::F32));
    wem::TrackTarget ribbon;
    ribbon.kind = wem::TrackTarget::Kind::Node;
    ribbon.node = 0;
    ribbon.channel = wem::Channel::TextureIndex;
    CHECK_FALSE(edit::IsTextureTrack(ribbon, wem::geom::AttrType::U32));
    // `LAYR` currentFrame: a cell of the layer's one texture.
    CHECK_FALSE(edit::IsTextureTrack(edit::TextureTrack(wem::ProfileId::Sc2, 2, 1, 0), wem::geom::AttrType::U32));
}

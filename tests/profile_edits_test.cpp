// The Profiles workspace's edits (edit/profile_edits.h).
//
// Driven through `EditSession`, the way the panel and the ribbon drive them, and
// every undo checked with `SameReflected` over the whole `wem::Document`.
//
// The fixture is a v1100 file with one SD material, which lands in both Warcraft
// III sets and keys its alpha, and one HD material, which lands in Reforged alone
// and keys its fresnel. So the two sets differ, each animates, and one section
// is drawn by Reforged only.

#include "edit/edit_scope.h"
#include "edit/edit_session.h"
#include "edit/profile_edits.h"

#include <whiteout/models/mdx/structures.h>
#include <whiteout/models/wem/converters.h>
#include <whiteout/models/wem/native/m3_material.h>
#include <whiteout/models/wem/reflect_bytes.h>
#include <whiteout/models/wem/retarget.h>
#include <whiteout/models/wem/validate.h>

#include <catch2/catch_test_macros.hpp>

#include <algorithm>
#include <cmath>
#include <string>
#include <unordered_set>
#include <variant>
#include <vector>

using namespace whiteout;
using namespace whiteout::flakes;
namespace wem = ::whiteout::models::wem;
namespace mdx = ::whiteout::mdx;

namespace {

constexpr wem::ProfileId kClassic = wem::ProfileId::Wc3Classic;
constexpr wem::ProfileId kReforged = wem::ProfileId::Wc3Reforged;
constexpr wem::ProfileId kDefinitive = wem::ProfileId::Wc3Definitive;
constexpr wem::ProfileId kGeneric = wem::ProfileId::Generic;

template <class T>
mdx::Track<T> MakeTrack(std::vector<u32> times, std::vector<T> values) {
    mdx::Track<T> track;
    track.isUsed = true;
    track.interpolationType = mdx::InterpolationType::Linear;
    track.keyCount = times.size();
    track.timestamps = std::move(times);
    track.keys_data = std::move(values);
    return track;
}

mdx::Geoset GeosetOn(u32 material) {
    mdx::Geoset geoset;
    geoset.lodName = "geoset" + std::to_string(material);
    geoset.vertexPositions = {Vector3f{0, 0, 0}, Vector3f{1, 0, 0}, Vector3f{1, 1, 0}};
    geoset.vertexNormals = {Vector3f{0, 0, 1}, Vector3f{0, 0, 1}, Vector3f{0, 0, 1}};
    geoset.textureCoordinateSets.push_back({Vector2f{0, 0}, Vector2f{1, 0}, Vector2f{1, 1}});
    geoset.faces = {0, 1, 2};
    geoset.materialId = material;
    return geoset;
}

mdx::Model MakeModel() {
    mdx::Model model;
    model.version = 1100;
    model.modelName = "profiles";
    mdx::Sequence stand;
    stand.name = "Stand";
    stand.intervalStart = 0;
    stand.intervalEnd = 1000;
    model.sequences.push_back(stand);
    for (u32 t = 0; t < 6; ++t) {
        mdx::Texture texture;
        texture.fileName = "textures/t" + std::to_string(t) + ".blp";
        model.textures.push_back(texture);
    }

    mdx::Material sd;
    mdx::Layer layer;
    layer.filterMode = mdx::Layer::FilterMode::Blend;
    layer.shader = mdx::Layer::ShaderType::SD;
    layer.textureAnimationId = 0xFFFFFFFF;
    mdx::Layer::SubTexture sub;
    sub.textureId = 0;
    layer.subTextures.push_back(sub);
    layer.alphaTracks = MakeTrack<f32>({0, 1000}, {1.0f, 0.25f});
    sd.layers.push_back(layer);
    model.materials.push_back(sd);

    mdx::Material hd;
    mdx::Layer hdLayer;
    hdLayer.filterMode = mdx::Layer::FilterMode::None;
    hdLayer.shader = mdx::Layer::ShaderType::HD;
    hdLayer.is_hd = true;
    hdLayer.textureAnimationId = 0xFFFFFFFF;
    for (u32 s = 0; s < 6; ++s) {
        mdx::Layer::SubTexture slot;
        slot.textureId = s;
        slot.slot = static_cast<mdx::Layer::SlotType>(s);
        hdLayer.subTextures.push_back(slot);
    }
    hdLayer.fresnelOpacity = 0.5f;
    hdLayer.fresnelAlphaTracks = MakeTrack<f32>({0, 1000}, {0.5f, 1.0f});
    hd.layers.push_back(hdLayer);
    model.materials.push_back(hd);

    mdx::Bone root;
    root.node.name = "root";
    root.node.objectId = 0;
    root.node.parentId = mdx::Node::NO_PARENT;
    model.bones.push_back(root);
    model.pivotPoints = {Vector3f{0, 0, 0}};
    for (u32 m = 0; m < 2; ++m)
        model.geosets.push_back(GeosetOn(m));
    return model;
}

wem::Document Convert() {
    const wem::MdxConverter converter;
    wem::Result<wem::Document> result = converter.fromMdx(MakeModel());
    REQUIRE(result.ok());
    return std::move(*result.value);
}

struct Fixture {
    edit::EditSession session{Convert(), kReforged};

    wem::Document& Doc() {
        return session.Document();
    }
    wem::Model& Model() {
        return session.Document().models[0];
    }
    bool Add(wem::ProfileId profile, wem::ProfileId from, wem::Diagnostics* report = nullptr) {
        return session.Commit(edit::AddProfile(Doc(), profile, from, session.Profile(), report));
    }
    bool Remove(wem::ProfileId profile) {
        return session.Commit(edit::RemoveProfile(Doc(), profile, session.Profile()));
    }
    bool Activate(wem::ProfileId profile) {
        return session.Commit(edit::ActivateProfile(Doc(), profile, session.Profile()));
    }
};

u32 ErrorsOf(const wem::Document& document) {
    u32 errors = 0;
    for (const wem::Diagnostic& entry : wem::Validate(document, wem::ValidateLevel::Profile).all())
        errors += entry.severity == wem::Severity::Error;
    return errors;
}

u32 ChannelsOf(const wem::Model& model, wem::ProfileId profile) {
    u32 count = 0;
    for (const wem::AnimChannel& channel : model.animChannels.channels)
        count += wem::IsMaterialTarget(channel.target.kind) && channel.target.material.profile == profile;
    return count;
}

/// Sub-tracks naming a channel the model's table does not hold.
u32 DanglingTracks(const wem::Document& document) {
    u32 dangling = 0;
    for (const wem::Clip& clip : document.clips) {
        const wem::AnimChannelTable& table = document.models[clip.model].animChannels;
        for (const wem::SubTrackContainer& container : clip.containers)
            for (const wem::SubTrack& track : container.subTracks)
                dangling += table.find(track.channel) == nullptr;
    }
    return dangling;
}

/// Sub-tracks keying one of @p profile's material channels.
u32 TracksOf(const wem::Document& document, wem::ProfileId profile) {
    u32 count = 0;
    for (const wem::Clip& clip : document.clips) {
        const wem::AnimChannelTable& table = document.models[clip.model].animChannels;
        for (const wem::SubTrackContainer& container : clip.containers)
            for (const wem::SubTrack& track : container.subTracks) {
                const wem::AnimChannel* channel = table.find(track.channel);
                count += channel && wem::IsMaterialTarget(channel->target.kind) &&
                         channel->target.material.profile == profile;
            }
    }
    return count;
}

/// Whether every section drawn in @p source is drawn in @p profile too.
bool DrawnWherever(const wem::Model& model, wem::ProfileId source, wem::ProfileId profile) {
    for (const wem::Mesh& mesh : model.meshes)
        for (const wem::MeshSection& section : mesh.sections)
            if (wem::HasProfile(section.profiles, source) && !wem::HasProfile(section.profiles, profile))
                return false;
    return true;
}

bool AnySectionDrawnIn(const wem::Model& model, wem::ProfileId profile) {
    for (const wem::Mesh& mesh : model.meshes)
        for (const wem::MeshSection& section : mesh.sections)
            if (wem::HasProfile(section.profiles, profile))
                return true;
    return false;
}

bool ExportsAs(const wem::Document& document, wem::ProfileId profile) {
    const wem::MdxConverter converter;
    return converter.toMdx(document, profile).ok();
}

/// The `.mdx` @p profile is written as; empty when it does not write.
std::vector<u8> Written(const wem::Document& document, wem::ProfileId profile) {
    const wem::MdxConverter converter;
    wem::Result<std::vector<u8>> bytes = converter.exportToBytes(document, profile, 0);
    return bytes.ok() ? std::move(*bytes.value) : std::vector<u8>{};
}

} // namespace

TEST_CASE("the fixture carries both Warcraft III sets, each animated", "[profile_edits]") {
    Fixture f;
    REQUIRE(f.Doc().carries(kClassic));
    REQUIRE(f.Doc().carries(kReforged));
    REQUIRE_FALSE(f.Doc().carries(kGeneric));
    CHECK(f.Doc().defaultProfile == kClassic);
    CHECK(ChannelsOf(f.Model(), kClassic) >= 1u);
    CHECK(ChannelsOf(f.Model(), kReforged) > ChannelsOf(f.Model(), kClassic));
    CHECK(TracksOf(f.Doc(), kClassic) >= 1u);
    // The HD material's section is Reforged's alone.
    CHECK_FALSE(DrawnWherever(f.Model(), kReforged, kClassic));
    CHECK(ErrorsOf(f.Doc()) == 0u);
}

TEST_CASE("Delete takes the set with its bits, channels and keys, and undoes to the byte",
          "[profile_edits]") {
    Fixture f;
    const wem::Document original = f.Doc();
    const u32 reforgedChannels = ChannelsOf(f.Model(), kReforged);

    REQUIRE(f.Remove(kClassic));
    CHECK_FALSE(f.Doc().carries(kClassic));
    CHECK(f.Model().setFor(kClassic) == nullptr);
    CHECK_FALSE(AnySectionDrawnIn(f.Model(), kClassic));
    CHECK(ChannelsOf(f.Model(), kClassic) == 0u);
    CHECK(TracksOf(f.Doc(), kClassic) == 0u);
    CHECK(DanglingTracks(f.Doc()) == 0u);
    // The other set, and its animation, are not touched.
    CHECK(ChannelsOf(f.Model(), kReforged) == reforgedChannels);
    CHECK(f.Model().setFor(kReforged) != nullptr);
    // The default was the one deleted, and moves to the profile being edited.
    CHECK(f.Doc().defaultProfile == kReforged);
    CHECK(f.session.Profile() == kReforged);
    CHECK(ErrorsOf(f.Doc()) == 0u);
    CHECK(ExportsAs(f.Doc(), kReforged));
    const wem::Document deleted = f.Doc();

    REQUIRE(f.session.Undo());
    CHECK(wem::SameReflected(f.Doc(), original));
    REQUIRE(f.session.Redo());
    CHECK(wem::SameReflected(f.Doc(), deleted));
}

TEST_CASE("Add derives a set that draws and animates where its source does", "[profile_edits]") {
    Fixture f;
    const wem::Document original = f.Doc();
    REQUIRE(f.Remove(kClassic));
    const wem::Document deleted = f.Doc();

    wem::Diagnostics report;
    REQUIRE(f.Add(kClassic, kReforged, &report));
    CHECK(f.Doc().carries(kClassic));
    const wem::ProfileMaterialSet* classic = f.Model().setFor(kClassic);
    REQUIRE(classic != nullptr);
    CHECK(classic->materials.size() == f.Model().setFor(kReforged)->materials.size());
    // Drawn by every section Reforged draws — the mask the derive alone leaves
    // alone — and keyed where Reforged's set is.
    CHECK(DrawnWherever(f.Model(), kReforged, kClassic));
    CHECK(ChannelsOf(f.Model(), kClassic) == ChannelsOf(f.Model(), kReforged));
    CHECK(TracksOf(f.Doc(), kClassic) == TracksOf(f.Doc(), kReforged));
    CHECK(DanglingTracks(f.Doc()) == 0u);
    CHECK(f.session.Profile() == kReforged);
    CHECK(ErrorsOf(f.Doc()) == 0u);
    CHECK(ExportsAs(f.Doc(), kClassic));
    const wem::Document added = f.Doc();

    REQUIRE(f.session.Undo());
    CHECK(wem::SameReflected(f.Doc(), deleted));
    REQUIRE(f.session.Undo());
    CHECK(wem::SameReflected(f.Doc(), original));
    REQUIRE(f.session.Redo());
    REQUIRE(f.session.Redo());
    CHECK(wem::SameReflected(f.Doc(), added));
}

TEST_CASE("Generic is added as a neutral set, drawn, and never native", "[profile_edits]") {
    Fixture f;
    const wem::Document original = f.Doc();
    REQUIRE(f.Add(kGeneric, kReforged));
    CHECK(f.Doc().carries(kGeneric));
    const wem::ProfileMaterialSet* generic = f.Model().setFor(kGeneric);
    REQUIRE(generic != nullptr);
    REQUIRE_FALSE(generic->materials.empty());
    for (const wem::Material& material : generic->materials)
        CHECK_FALSE(material.hasNative());
    CHECK(DrawnWherever(f.Model(), kReforged, kGeneric));
    CHECK(DanglingTracks(f.Doc()) == 0u);
    CHECK(edit::CanActivateProfile(f.Doc(), kGeneric, f.session.Profile()) ==
          edit::ProfileRefusal::None);

    REQUIRE(f.Remove(kGeneric));
    CHECK_FALSE(f.Doc().carries(kGeneric));
    CHECK(ChannelsOf(f.Model(), kGeneric) == 0u);
    CHECK(DanglingTracks(f.Doc()) == 0u);
    REQUIRE(f.session.Undo());
    REQUIRE(f.session.Undo());
    CHECK(wem::SameReflected(f.Doc(), original));
}

TEST_CASE("Generic is edited, and drawn as the Reforged derive of its own set", "[profile_edits]") {
    Fixture f;
    REQUIRE(f.Add(kGeneric, kReforged));
    REQUIRE(f.Activate(kGeneric));
    CHECK(f.session.Profile() == kGeneric);
    CHECK(f.session.DrawnProfile() == kReforged);
    CHECK(f.Doc().defaultProfile == kGeneric);

    // With Generic the one edited, both Warcraft III sets can go — and the
    // document is still one the editor enters.
    REQUIRE(f.Remove(kClassic));
    REQUIRE(f.Remove(kReforged));
    CHECK(f.Doc().profiles == std::vector<wem::ProfileId>{kGeneric});
    CHECK(edit::EditRefusalFor(f.Doc(), kGeneric) == edit::EditRefusal::None);
    CHECK(edit::EntryProfile(f.Doc(), kReforged, true) == kGeneric);

    // The view's copy draws as Reforged, where Generic draws, and exports;
    // the buffer is not touched.
    const wem::Document buffer = f.Doc();
    wem::Document view = f.Doc();
    REQUIRE(edit::StageDrawnSet(view, f.session.Profile()));
    CHECK(view.carries(kReforged));
    CHECK(DrawnWherever(view.models[0], kGeneric, kReforged));
    CHECK(ExportsAs(view, kReforged));
    CHECK(wem::SameReflected(f.Doc(), buffer));
}

TEST_CASE("a Generic view is of Generic's set, not of a Reforged one carried beside it",
          "[profile_edits]") {
    Fixture f;
    // From Classic's one material, so Generic's set is smaller than Reforged's
    // two, which a view that kept the carried Reforged set would show.
    REQUIRE(f.Add(kGeneric, kClassic));
    REQUIRE(f.Activate(kGeneric));
    const usize generic = f.Model().setFor(kGeneric)->materials.size();
    REQUIRE(generic < f.Model().setFor(kReforged)->materials.size());

    wem::Document view = f.Doc();
    REQUIRE(edit::StageDrawnSet(view, kGeneric));
    CHECK(view.models[0].setFor(kReforged)->materials.size() == generic);
    CHECK(ChannelsOf(view.models[0], kReforged) == ChannelsOf(view.models[0], kGeneric));
    CHECK(DanglingTracks(view) == 0u);

    // A Warcraft III profile is its own view.
    wem::Document same = f.Doc();
    REQUIRE(edit::StageDrawnSet(same, kClassic));
    CHECK(wem::SameReflected(same, f.Doc()));
}

TEST_CASE("Make Active moves the session and the default, and undo puts both back",
          "[profile_edits]") {
    Fixture f;
    f.Doc().defaultProfile = kReforged;
    const wem::Document original = f.Doc();

    REQUIRE(f.Activate(kClassic));
    CHECK(f.session.Profile() == kClassic);
    CHECK(f.Doc().defaultProfile == kClassic);
    // The picture is the other file until a rebuild says otherwise, which is
    // what tells the host to settle the render mode for it.
    CHECK(f.session.BuiltProfile() == kReforged);
    f.session.MarkBuilt();
    CHECK(f.session.BuiltProfile() == kClassic);
    // What the session is edited as is what the journal left, not a field set
    // beside it.
    REQUIRE(f.session.Undo());
    CHECK(f.session.Profile() == kReforged);
    CHECK(f.session.BuiltProfile() == kClassic);
    CHECK(wem::SameReflected(f.Doc(), original));
    REQUIRE(f.session.Redo());
    CHECK(f.session.Profile() == kClassic);
    CHECK(f.Doc().defaultProfile == kClassic);
}

TEST_CASE("no step leaves the session on a profile the document does not carry",
          "[profile_edits]") {
    Fixture f;
    REQUIRE(f.Remove(kClassic));
    REQUIRE(f.Add(kClassic, kReforged));
    REQUIRE(f.Activate(kClassic));
    REQUIRE(f.Remove(kReforged));
    CHECK(f.session.Profile() == kClassic);
    CHECK_FALSE(f.Doc().carries(kReforged));

    const auto honest = [&] {
        return f.Doc().carries(f.session.Profile()) &&
               std::find(f.Doc().profiles.begin(), f.Doc().profiles.end(), f.Doc().defaultProfile) !=
                   f.Doc().profiles.end();
    };
    while (f.session.CanUndo()) {
        REQUIRE(f.session.Undo());
        CHECK(honest());
    }
    CHECK(f.session.Profile() == kReforged);
    while (f.session.CanRedo()) {
        REQUIRE(f.session.Redo());
        CHECK(honest());
    }
    CHECK(f.session.Profile() == kClassic);
    CHECK(ErrorsOf(f.Doc()) == 0u);
}

TEST_CASE("each command says why it is refused, and a refusal journals nothing", "[profile_edits]") {
    Fixture f;
    const wem::Document& d = f.Doc();
    using R = edit::ProfileRefusal;
    CHECK(edit::CanAddProfile(d, kClassic, kReforged) == R::Carried);
    CHECK(edit::CanAddProfile(d, kGeneric, kGeneric) == R::NoSource);
    CHECK(edit::CanAddProfile(d, kGeneric, wem::ProfileId::Wow) == R::NoSource);
    CHECK(edit::CanAddProfile(d, wem::ProfileId::Wow, kReforged) == R::OutOfScope);
    CHECK(edit::CanAddProfile(d, kGeneric, kClassic) == R::None);
    CHECK(edit::CanRemoveProfile(d, kReforged, kReforged) == R::Active);
    CHECK(edit::CanRemoveProfile(d, kGeneric, kReforged) == R::NotCarried);
    CHECK(edit::CanRemoveProfile(d, kClassic, kReforged) == R::None);
    CHECK(edit::CanActivateProfile(d, kReforged, kReforged) == R::AlreadyActive);
    CHECK(edit::CanActivateProfile(d, kGeneric, kReforged) == R::NotCarried);
    CHECK(edit::CanActivateProfile(d, kClassic, kReforged) == R::None);
    wem::Document retargeted = d;
    retargeted.models.front().nodes.rig = wem::RigConvention::ExplicitBind;
    CHECK(edit::CanActivateProfile(retargeted, kClassic, kReforged) == R::NotEditable);
    for (const edit::ProfileRefusal refusal :
         {R::OutOfScope, R::Carried, R::NotCarried, R::NoSource, R::Active, R::AlreadyActive, R::NotEditable})
        CHECK(std::string(edit::ProfileRefusalKey(refusal)).rfind("profiles.refused.", 0) == 0);

    const wem::Document original = f.Doc();
    CHECK_FALSE(f.Remove(kReforged));
    CHECK_FALSE(f.Add(kClassic, kReforged));
    CHECK_FALSE(f.Activate(kReforged));
    CHECK_FALSE(f.session.CanUndo());
    CHECK(wem::SameReflected(f.Doc(), original));
}

TEST_CASE("the list reports what each profile carries", "[profile_edits]") {
    Fixture f;
    const std::vector<edit::ProfileRow> rows = edit::ProfileRows(f.Doc(), 0, f.session.Profile());
    REQUIRE(rows.size() == edit::kWorkspaceProfiles.size());
    for (const edit::ProfileRow& row : rows) {
        CHECK(row.carried == f.Doc().carries(row.profile));
        CHECK(row.active == (row.profile == kReforged));
        const wem::ProfileMaterialSet* set = f.Model().setFor(row.profile);
        CHECK(row.materials == (set ? set->materials.size() : 0u));
        CHECK(row.channels == ChannelsOf(f.Model(), row.profile));
    }
    CHECK(rows[0].profile == kReforged);
    CHECK(rows[0].sections == 2u);
    // The two HD profiles together.
    CHECK(rows[1].profile == kDefinitive);
    CHECK_FALSE(rows[1].carried);
    CHECK(rows[2].profile == kClassic);
    CHECK(rows[2].sections == 1u);
    CHECK(rows[2].isDefault);
    CHECK(rows[3].profile == kGeneric);
    CHECK(rows[3].sections == 0u);
}

// ---- Definitive Edition: Reforged read from another art tier ------------------------

TEST_CASE("Convert names the Reforged set Definitive, the session with it, and undoes to the byte",
          "[profile_edits][definitive]") {
    Fixture f;
    const wem::Document original = f.Doc();
    const u32 channels = ChannelsOf(f.Model(), kReforged);
    const u32 tracks = TracksOf(f.Doc(), kReforged);
    const std::vector<u8> written = Written(f.Doc(), kReforged);
    REQUIRE_FALSE(written.empty());

    using R = edit::ProfileRefusal;
    CHECK(edit::ConvertSource(f.Doc(), kDefinitive) == kReforged);
    CHECK(edit::CanConvertProfile(f.Doc(), kDefinitive) == R::None);
    CHECK(edit::CanConvertProfile(f.Doc(), kReforged) == R::Carried);
    CHECK(edit::CanConvertProfile(f.Doc(), kGeneric) == R::NoTwin);
    CHECK(edit::CanConvertProfile(f.Doc(), wem::ProfileId::Wow) == R::OutOfScope);
    CHECK(std::string(edit::ProfileRefusalKey(R::NoTwin)).rfind("profiles.refused.", 0) == 0);

    REQUIRE(f.session.Commit(edit::ConvertProfile(f.Doc(), kDefinitive, f.session.Profile())));
    CHECK(f.Doc().carries(kDefinitive));
    CHECK_FALSE(f.Doc().carries(kReforged));
    CHECK(f.Model().setFor(kReforged) == nullptr);
    CHECK(f.session.Profile() == kDefinitive);
    CHECK(f.session.DrawnProfile() == kDefinitive);
    // Its sections, channels and keys, under the new name and none left behind.
    CHECK_FALSE(AnySectionDrawnIn(f.Model(), kReforged));
    CHECK(AnySectionDrawnIn(f.Model(), kDefinitive));
    CHECK(ChannelsOf(f.Model(), kDefinitive) == channels);
    CHECK(ChannelsOf(f.Model(), kReforged) == 0u);
    CHECK(TracksOf(f.Doc(), kDefinitive) == tracks);
    CHECK(DanglingTracks(f.Doc()) == 0u);
    CHECK(ErrorsOf(f.Doc()) == 0u);
    // The same file: the two profiles differ in the art they are read from.
    CHECK(Written(f.Doc(), kDefinitive) == written);
    // Classic was the default and still is; the classic set is not touched.
    CHECK(f.Doc().defaultProfile == kClassic);
    CHECK(edit::CanConvertProfile(f.Doc(), kReforged) == R::None);
    const wem::Document converted = f.Doc();

    REQUIRE(f.session.Undo());
    CHECK(wem::SameReflected(f.Doc(), original));
    CHECK(f.session.Profile() == kReforged);
    REQUIRE(f.session.Redo());
    CHECK(wem::SameReflected(f.Doc(), converted));
    CHECK(f.session.Profile() == kDefinitive);

    // And back, to the document it started as.
    REQUIRE(f.session.Commit(edit::ConvertProfile(f.Doc(), kReforged, f.session.Profile())));
    CHECK(f.session.Profile() == kReforged);
    CHECK(wem::SameReflected(f.Doc(), original));
}

TEST_CASE("a session on another profile stays there when the HD set is converted",
          "[profile_edits][definitive]") {
    Fixture f;
    REQUIRE(f.Activate(kClassic));
    REQUIRE(f.session.Commit(edit::ConvertProfile(f.Doc(), kDefinitive, f.session.Profile())));
    CHECK(f.session.Profile() == kClassic);
    CHECK(f.Doc().carries(kDefinitive));
    REQUIRE(f.session.Undo());
    CHECK(f.session.Profile() == kClassic);
    CHECK(f.Doc().carries(kReforged));
}

TEST_CASE("Definitive added from Reforged is a copy, and Reforged from Definitive", "[profile_edits][definitive]") {
    Fixture f;
    const wem::Document original = f.Doc();
    const std::vector<u8> written = Written(f.Doc(), kReforged);

    wem::Diagnostics report;
    REQUIRE(f.Add(kDefinitive, kReforged, &report));
    // Nothing derived, so nothing to warn of: the HD material's SD neighbour
    // would fold into a PBR body on its way to any other profile.
    CHECK(report.bySeverity(wem::Severity::Warning).empty());
    CHECK(f.Doc().carries(kReforged));
    CHECK(ChannelsOf(f.Model(), kDefinitive) == ChannelsOf(f.Model(), kReforged));
    CHECK(TracksOf(f.Doc(), kDefinitive) == TracksOf(f.Doc(), kReforged));
    CHECK(DrawnWherever(f.Model(), kReforged, kDefinitive));
    CHECK(DrawnWherever(f.Model(), kDefinitive, kReforged));
    CHECK(DanglingTracks(f.Doc()) == 0u);
    CHECK(ErrorsOf(f.Doc()) == 0u);
    CHECK(Written(f.Doc(), kDefinitive) == written);
    CHECK(f.session.Profile() == kReforged);

    // Edited as Definitive with Reforged deleted, the same model again.
    REQUIRE(f.Activate(kDefinitive));
    REQUIRE(f.Remove(kReforged));
    CHECK(Written(f.Doc(), kDefinitive) == written);
    REQUIRE(f.Add(kReforged, kDefinitive));
    CHECK(Written(f.Doc(), kReforged) == written);

    while (f.session.CanUndo())
        REQUIRE(f.session.Undo());
    CHECK(wem::SameReflected(f.Doc(), original));
}

// ---- A main profile of another game converts the clips (G-G, the undo half) --------

TEST_CASE("Moving the main profile to another game converts every clip in one entry",
          "[profile_edits][convert]") {
    Fixture f;
    // A second clip made for StarCraft II, as an `.m3` import leaves one.
    f.Doc().declare(wem::ProfileId::Sc2);
    wem::Clip m3 = f.Doc().clips.front();
    m3.name = "Walk";
    m3.native = wem::NativeBag{};
    m3.native.set("sequenceId", 4);
    m3.readRule = wem::ReadRule::Sc2;
    f.Doc().clips.push_back(m3);
    const wem::Document original = f.Doc();
    REQUIRE(original.clips.front().readRule == wem::ReadRule::Wc3);
    REQUIRE(original.clips.front().native.value("intervalStart", -1) >= 0);
    REQUIRE(TracksOf(original, kReforged) > 0u);

    wem::Diagnostics report;
    REQUIRE(f.session.Commit(edit::MakeMainProfile(f.Doc(), wem::ProfileId::Sc2, f.session.Profile(), &report)));
    CHECK(f.Doc().defaultProfile == wem::ProfileId::Sc2);
    for (const wem::Clip& clip : f.Doc().clips)
        CHECK(clip.readRule == wem::ReadRule::Sc2);
    // The Warcraft III window went with the conversion; the clip's own keys stay.
    CHECK(f.Doc().clips.front().native.value("intervalStart", -1) < 0);
    CHECK(report.countOf(wem::DiagCode::ClipRuleConverted) == 1u);
    CHECK(TracksOf(f.Doc(), kReforged) > 0u);
    const wem::Document converted = f.Doc();

    // One undo puts back every clip and the channel table, the material
    // tracks among them at their places; redo is the conversion again.
    REQUIRE(f.session.Undo());
    CHECK(wem::SameReflected(f.Doc(), original));
    REQUIRE(f.session.Redo());
    CHECK(wem::SameReflected(f.Doc(), converted));
}

TEST_CASE("Moving to another game restates the units, keeps the textures' game, and goes back by undo",
          "[profile_edits][convert]") {
    Fixture f;
    f.Doc().declare(wem::ProfileId::Sc2);
    f.Model().nodes.nodes.front().local.translation = Vector3f{10.0f, 0.0f, 0.0f};
    const wem::Document original = f.Doc();
    const wem::ProfileId main = original.defaultProfile;
    const wem::ProfileId edited = f.session.Profile();
    REQUIRE(original.assetProfile == wem::ProfileId::Count);

    REQUIRE(f.session.Commit(edit::MakeMainProfile(f.Doc(), wem::ProfileId::Sc2, f.session.Profile())));
    // StarCraft II's unit is a hundred of Warcraft III's.
    CHECK(std::abs(f.Model().nodes.nodes.front().local.translation.x - 0.1f) < 1e-6f);
    CHECK(f.Doc().assetProfile == main);
    CHECK(f.Doc().assetSource() == main);
    // Nothing edited since, so making the old profile active again is the
    // move's undo, and it gives the document back to the byte.
    CHECK(edit::CursorBeforeMove(f.session, edited) == f.session.JournalCursor() - 1);
    CHECK(edit::CursorBeforeMove(f.session, kDefinitive) == edit::kNoMove);
    REQUIRE(f.session.Undo());
    CHECK(wem::SameReflected(f.Doc(), original));
    CHECK(edit::CursorBeforeMove(f.session, edited) == edit::kNoMove);
}

TEST_CASE("A StarCraft II set added from Warcraft III is edited through the blocks it exports as",
          "[profile_edits][sc2]") {
    Fixture f;
    const wem::Document original = f.Doc();
    REQUIRE(f.Add(wem::ProfileId::Sc2, kReforged));
    const wem::ProfileMaterialSet* set = f.Model().setFor(wem::ProfileId::Sc2);
    REQUIRE(set != nullptr);
    CHECK(std::any_of(set->materials.begin(), set->materials.end(),
                      [](const wem::Material& material) { return material.nativeKind() == wem::NativeKind::M3; }));
    // The Warcraft III set is the one it was.
    CHECK(wem::ReflectBytes(*f.Model().setFor(kReforged)) == wem::ReflectBytes(*original.models.front().setFor(kReforged)));
    REQUIRE(f.session.Undo());
    CHECK(wem::SameReflected(f.Doc(), original));
}

TEST_CASE("A StarCraft II rig moved to Warcraft III is restated with pivots, and goes back by undo",
          "[profile_edits][convert]") {
    // A StarCraft II document: an explicit-bind rig, StarCraft II its main
    // profile, and a Reforged set carried beside it.
    wem::Document document = Convert();
    edit::AddProfile(document, wem::ProfileId::Sc2, kReforged, kReforged);
    document.models.front().nodes.nodes.front().local.translation = Vector3f{10.0f, 0.0f, 0.0f};
    REQUIRE(wem::RetargetSkeleton(document, wem::ProfileId::Sc2).ok);
    REQUIRE(document.models.front().nodes.rig == wem::RigConvention::ExplicitBind);
    document.defaultProfile = wem::ProfileId::Sc2;
    edit::EditSession session{std::move(document), wem::ProfileId::Sc2};
    const wem::Document original = session.Document();
    const usize nodes = original.models.front().nodes.size();

    // Refused as it stands, and offered as the move that restates it.
    CHECK(edit::EditRefusalFor(original, kReforged) == edit::EditRefusal::Retargeted);
    CHECK(edit::MoveRestatesRig(original, kReforged));
    CHECK_FALSE(edit::MoveRestatesRig(original, wem::ProfileId::Heroes));
    CHECK(edit::CanActivateProfile(original, kReforged, wem::ProfileId::Sc2) == edit::ProfileRefusal::None);

    edit::ProfileEdit move = edit::ActivateProfile(session.Document(), kReforged, session.Profile());
    REQUIRE(move.restatesRig);
    const bool renumbers = move.renumbersNodes;
    CHECK(renumbers == (session.Document().models.front().nodes.size() != nodes));
    const u32 numbering = session.Numbering();
    REQUIRE(session.Commit(std::move(move)));
    CHECK((session.Numbering() != numbering) == renumbers);
    CHECK(session.Profile() == kReforged);
    CHECK(session.Document().models.front().nodes.rig == wem::RigConvention::PivotRelative);
    CHECK(edit::EditRefusalFor(session.Document(), kReforged) == edit::EditRefusal::None);
    CHECK(ExportsAs(session.Document(), kReforged));
    REQUIRE(session.Undo());
    CHECK(wem::SameReflected(session.Document(), original));
}

TEST_CASE("A Warcraft III set added from StarCraft II is crossed with what the dialog chose", "[profile_edits][sc2]") {
    wem::Document document = Convert();
    edit::AddProfile(document, wem::ProfileId::Sc2, kReforged, kReforged);
    edit::RemoveProfile(document, kReforged, wem::ProfileId::Sc2);
    REQUIRE_FALSE(document.carries(kReforged));
    std::vector<std::pair<wem::ProfileId, edit::CrossingChoices>> asked;
    const edit::MaterialCrossing crossing = [&](wem::Document&, wem::ProfileId profile, wem::ProfileId,
                                                const edit::CrossingChoices& choices, wem::Diagnostics&) {
        asked.emplace_back(profile, choices);
        return false;
    };
    edit::CrossingChoices choices;
    choices.particles = false;
    REQUIRE_FALSE(edit::AddProfile(document, kReforged, wem::ProfileId::Sc2, wem::ProfileId::Sc2, nullptr,
                                   &crossing, choices)
                      .empty());
    REQUIRE(asked.size() == 1);
    CHECK(asked.front().first == kReforged);
    CHECK(asked.front().second.textures);
    CHECK_FALSE(asked.front().second.particles);
    // Within a game nothing is crossed, and nothing asked.
    REQUIRE_FALSE(edit::AddProfile(document, kDefinitive, kReforged, wem::ProfileId::Sc2, nullptr, &crossing).empty());
    CHECK(asked.size() == 1);
}

TEST_CASE("Generic's textures stay its own when a Warcraft III set is made active", "[profile_edits]") {
    wem::Document document = Convert();
    REQUIRE_FALSE(edit::AddProfile(document, wem::ProfileId::Generic, kReforged, kReforged).empty());
    document.defaultProfile = wem::ProfileId::Generic;
    document.assetProfile = wem::ProfileId::Count;
    // An `.mdx`'s keep the words it gave them.
    wem::Document fromMdx = document;
    fromMdx.textures.front().flags = 3;
    REQUIRE_FALSE(edit::ActivateProfile(fromMdx, kReforged, wem::ProfileId::Generic).empty());
    CHECK(fromMdx.assetSource() == kReforged);
    // A `.glb`'s have none.
    for (wem::TextureRef& ref : document.textures)
        ref.flags = ref.replaceableId = 0;
    const edit::ProfileEdit made = edit::ActivateProfile(document, kReforged, wem::ProfileId::Generic);
    REQUIRE_FALSE(made.empty());
    CHECK(document.defaultProfile == kReforged);
    CHECK(document.assetSource() == wem::ProfileId::Generic);
    edit::Undo(document, made, 0);
    CHECK(document.assetProfile == wem::ProfileId::Count);
}

TEST_CASE("A move within Warcraft III converts nothing", "[profile_edits][convert]") {
    Fixture f;
    const std::vector<wem::Clip> clips = f.Doc().clips;
    REQUIRE(f.Activate(kClassic));
    CHECK(f.Doc().defaultProfile == kClassic);
    REQUIRE(f.Doc().clips.size() == clips.size());
    for (std::size_t c = 0; c < clips.size(); ++c)
        CHECK(wem::ReflectBytes(f.Doc().clips[c]) == wem::ReflectBytes(clips[c]));
}

// ---- StarCraft II and Heroes: one model, for the other game ----------------------------

TEST_CASE("Convert names a StarCraft II set Heroes in place, and says what Heroes' file will not hold",
          "[profile_edits][sc2]") {
    Fixture f;
    REQUIRE(f.Add(wem::ProfileId::Sc2, kReforged));
    // An HDR environment term, which Heroes' MAT_ v19 has no field for.
    wem::ProfileMaterialSet* set = f.Model().setFor(wem::ProfileId::Sc2);
    REQUIRE(set != nullptr);
    REQUIRE_FALSE(set->materials.empty());
    // A derive states the common view; the block is what a read `.m3` holds.
    wem::Material& material = set->materials.front();
    wem::native::M3Material lit;
    wem::native::M3Standard standard;
    standard.hdrEnvironmentDiffuse = 2.0f;
    lit.body = standard;
    material.SetNativeAuthoritative(lit);
    const wem::Document before = f.Doc();

    using R = edit::ProfileRefusal;
    CHECK(edit::ConvertSource(f.Doc(), wem::ProfileId::Heroes) == wem::ProfileId::Sc2);
    CHECK(edit::CanConvertProfile(f.Doc(), wem::ProfileId::Heroes) == R::None);
    CHECK(edit::CanConvertProfile(f.Doc(), wem::ProfileId::Sc2) == R::Carried);
    wem::Diagnostics report;
    REQUIRE(f.session.Commit(edit::ConvertProfile(f.Doc(), wem::ProfileId::Heroes, f.session.Profile(), &report)));
    CHECK(f.Doc().carries(wem::ProfileId::Heroes));
    CHECK_FALSE(f.Doc().carries(wem::ProfileId::Sc2));
    CHECK(report.bySeverity(wem::Severity::Warning).size() == 1u);
    // And back, by the same rename.
    CHECK(edit::ConvertSource(f.Doc(), wem::ProfileId::Sc2) == wem::ProfileId::Heroes);
    REQUIRE(f.session.Undo());
    CHECK(wem::SameReflected(f.Doc(), before));
}

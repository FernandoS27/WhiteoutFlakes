// SPDX-License-Identifier: BSD-3-Clause
// Copyright (c) 2026 Fernando Sahmkow

// ============================================================================
// The Mesh workspace audit, document layer (EDIT_MODE_MESH_AUDIT_PLAN.md §4.D-G):
// the Mesh level's edits, Merge and Delete, the Boolean edits, Copy / Paste,
// Undo, the selection commands and the transforms, through `mesh_edits.h`,
// `boolean_edits.h`, `node_clipboard.h`, the session's journal and the MCP
// registry. Each test is named for its suspect and asserts the CORRECT
// behaviour (3ds Max, the plan's contract, §6's recommendations); one that
// fails as predicted is `[!shouldfail]` until its fix lands.
// ============================================================================

#include "edit/boolean_edits.h"
#include "edit/commands/command_registry.h"
#include "edit/edit_session.h"
#include "edit/element_edits.h"
#include "edit/element_refresh.h"
#include "edit/element_selection.h"
#include "edit/element_view.h"
#include "edit/handle_table.h"
#include "edit/material_edits.h"
#include "edit/mesh_pick.h"
#include "edit/mesh_pose.h"
#include "edit/mesh_edits.h"
#include "edit/model_create.h"
#include "edit/node_clipboard.h"
#include "io/wem/wem_profiles.h"
#include "localization.h"
#include "mcp/command_batch.h"

#include <whiteout/models/mdx/structures.h>
#include <whiteout/models/wem/anim/channel.h>
#include <whiteout/models/wem/anim/pose_stage.h>
#include <whiteout/models/wem/converters.h>
#include <whiteout/models/wem/geometry/attributes.h>
#include <whiteout/models/wem/geometry/kernel.h>
#include <whiteout/models/wem/geometry/merge.h>
#include <whiteout/models/wem/geometry/prepare.h>
#include <whiteout/models/wem/geometry/triangulation.h>
#include <whiteout/models/wem/geometry/topology.h>
#include <whiteout/models/wem/physics/physics.h>
#include <whiteout/models/wem/physics/soft.h>
#include <whiteout/models/wem/reflect_bytes.h>

#include <catch2/catch_test_macros.hpp>

#include <algorithm>
#include <cmath>
#include <initializer_list>
#include <memory>
#include <optional>
#include <span>
#include <string>
#include <utility>
#include <vector>

using namespace whiteout;
using namespace whiteout::flakes;
using edit::MeshLevel;
namespace wem = ::whiteout::models::wem;
namespace geom = ::whiteout::models::wem::geom;
namespace mdx = ::whiteout::mdx;
namespace commands = ::whiteout::flakes::edit::commands;
namespace json = ::whiteout::models::gltf::json;

namespace {

constexpr f32 kDeg = 3.14159265358979f / 180.0f;
constexpr u32 kNone = wem::kInvalidIndex;

// ---- Shapes (as mesh_audit_edit_test's) ---------------------------------------

struct Shape {
    std::vector<Vector3f> p;
    std::vector<std::vector<u32>> f;
};

Shape Grid(u32 w, u32 h, Vector3f at = {0, 0, 0}, std::vector<std::pair<u32, u32>> skip = {}) {
    Shape s;
    for (u32 y = 0; y <= h; ++y)
        for (u32 x = 0; x <= w; ++x)
            s.p.push_back(Vector3f{at.x + static_cast<f32>(x), at.y + static_cast<f32>(y), at.z});
    const auto id = [&](u32 x, u32 y) { return y * (w + 1) + x; };
    for (u32 y = 0; y < h; ++y)
        for (u32 x = 0; x < w; ++x)
            if (std::find(skip.begin(), skip.end(), std::pair<u32, u32>{x, y}) == skip.end())
                s.f.push_back({id(x, y), id(x + 1, y), id(x + 1, y + 1), id(x, y + 1)});
    return s;
}

Shape Box(Vector3f at = {0, 0, 0}) {
    Shape s;
    for (const Vector3f c : {Vector3f{0, 0, 0}, Vector3f{1, 0, 0}, Vector3f{1, 1, 0}, Vector3f{0, 1, 0},
                             Vector3f{0, 0, 1}, Vector3f{1, 0, 1}, Vector3f{1, 1, 1}, Vector3f{0, 1, 1}})
        s.p.push_back(c + at);
    s.f = {{0, 3, 2, 1}, {4, 5, 6, 7}, {0, 1, 5, 4}, {1, 2, 6, 5}, {2, 3, 7, 6}, {3, 0, 4, 7}};
    return s;
}

/// A document of one model holding @p shapes, made as `mesh_create` makes a
/// mesh from arrays, named m0, m1, ...
wem::Document MakeDoc(std::initializer_list<Shape> shapes) {
    edit::NewModelSpec spec;
    spec.profile = wem::ProfileId::Wc3Classic;
    spec.name = "audit";
    edit::EditSession maker(edit::NewModelDocument(spec), spec.profile);
    edit::ElementViews views;
    std::vector<u8> offered;
    u32 n = 0;
    for (const Shape& s : shapes) {
        edit::MeshArrays arrays;
        arrays.positions = s.p;
        arrays.faces = s.f;
        for (const Vector3f& p : s.p)
            arrays.uvs.push_back(Vector2f{p.x * 0.25f, p.y * 0.25f});
        arrays.name = "m" + std::to_string(n++);
        const edit::CreateMeshOutcome made = edit::RunCreateMesh({maker, views, offered}, arrays, 60.0f * kDeg);
        INFO(made.error);
        REQUIRE(made.error.empty());
        REQUIRE_FALSE(made.refusal.Refused());
    }
    return maker.Document();
}

struct Bench {
    edit::EditSession session;
    std::vector<u8> offered;

    explicit Bench(wem::Document doc, wem::ProfileId profile = wem::ProfileId::Wc3Classic)
        : session(std::move(doc), profile) {
        Refresh();
    }
    edit::ElementViews& Views() {
        return edit::SessionElementViews(session);
    }
    edit::ElementScope Scope() {
        return {session, Views(), offered};
    }
    wem::Document& Doc() {
        return session.Document();
    }
    wem::Model& Model() {
        return session.Document().models[session.ModelIndex()];
    }
    u32 Count() {
        return static_cast<u32>(Model().meshes.size());
    }
    void Refresh() {
        offered.assign(Count(), 1);
        edit::RefreshOptions options;
        options.prepareNow = true;
        edit::RefreshElementViews(session, Views(), offered, options);
    }
    const edit::PreparedMesh& View(u32 m) {
        const edit::PreparedMesh* view = Views().Of(m);
        REQUIRE(view != nullptr);
        return *view;
    }
    const wem::Mesh& Seen(u32 m) {
        return View(m).View(Model(), m);
    }
    std::vector<u32> MembersAt(u32 m, Vector3f at) {
        const edit::PreparedMesh& view = View(m);
        for (u32 v = 0; v < view.cast.positions.size(); ++v)
            if ((view.cast.positions[v] - at).length() < 1e-4f) {
                const std::span<const u32> members = view.points.membersOf(view.points.pointOfVertex(v));
                return {members.begin(), members.end()};
            }
        return {};
    }
    u32 EdgeAt(u32 m, Vector3f a, Vector3f b) {
        const edit::ElementCast& cast = View(m).cast;
        for (u32 e = 0; e * 2 + 1 < cast.edgeVertex.size(); ++e) {
            const Vector3f p = cast.positions[cast.edgeVertex[e * 2]];
            const Vector3f q = cast.positions[cast.edgeVertex[e * 2 + 1]];
            if (((p - a).length() < 1e-4f && (q - b).length() < 1e-4f) ||
                ((p - b).length() < 1e-4f && (q - a).length() < 1e-4f))
                return e;
        }
        return kNone;
    }
    void Pick(u32 m, MeshLevel level, std::vector<u32> ids) {
        std::sort(ids.begin(), ids.end());
        ids.erase(std::unique(ids.begin(), ids.end()), ids.end());
        session.ElementPicksToChange().Of(m).At(level).SetAll(ids);
    }
    void PickPoints(u32 m, std::initializer_list<Vector3f> where) {
        std::vector<u32> ids;
        for (const Vector3f& at : where) {
            const std::vector<u32> members = MembersAt(m, at);
            REQUIRE_FALSE(members.empty());
            ids.insert(ids.end(), members.begin(), members.end());
        }
        Pick(m, MeshLevel::Vertex, ids);
    }
    u32 Named(const std::string& name) {
        for (u32 m = 0; m < Count(); ++m)
            if (Model().meshes[m].name == name)
                return m;
        return kNone;
    }
};

u32 Faces(const wem::Mesh& mesh) {
    return static_cast<u32>(mesh.faceSet().faceCount());
}

const std::vector<u32>& PicksAt(const edit::EditSession& session, u32 mesh, MeshLevel level) {
    static const std::vector<u32> kEmpty;
    const edit::ElementSelections& picks = session.ElementPicks();
    return mesh < picks.meshes.size() ? picks.meshes[mesh].At(level).Items() : kEmpty;
}

// ---- MCP ----------------------------------------------------------------------

json::Value Parsed(const std::string& text) {
    json::ParseResult parsed = json::Parse(text);
    INFO(text);
    REQUIRE(parsed.ok());
    return *parsed.value;
}

commands::CommandResult Call(edit::EditSession& session, const char* command, const std::string& args) {
    const commands::CommandSpec* spec = commands::Registry().Get(command);
    REQUIRE(spec != nullptr);
    return mcp::RunGrouped(session, *spec, Parsed(args), std::string("MCP: ") + command);
}

std::string HandleOf(const edit::EditSession& session, u32 mesh) {
    return session.Handles().HandleOf(edit::HandleKind::Mesh, mesh);
}

// ---- The MDX fixture, F22's riders on it ------------------------------------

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

mdx::Node MakeNode(const std::string& name, u32 objectId, u32 parentId) {
    mdx::Node node;
    node.name = name;
    node.objectId = objectId;
    node.parentId = parentId;
    return node;
}

mdx::Layer SdLayer(u32 texture) {
    mdx::Layer layer;
    layer.filterMode = mdx::Layer::FilterMode::None;
    layer.shader = mdx::Layer::ShaderType::SD;
    layer.textureAnimationId = 0xFFFFFFFF;
    mdx::Layer::SubTexture sub;
    sub.textureId = texture;
    layer.subTextures.push_back(sub);
    return layer;
}

/// A unit quad at x = 4·@p at, skinned whole to the bone of @p objectId.
mdx::Geoset Quad(u32 at, u32 material, u32 objectId) {
    mdx::Geoset geoset;
    geoset.lodName = "geoset_" + std::to_string(at);
    const f32 x = static_cast<f32>(at) * 4.0f;
    geoset.vertexPositions = {Vector3f{x, 0, 0}, Vector3f{x + 1, 0, 0}, Vector3f{x + 1, 1, 0}, Vector3f{x, 1, 0}};
    geoset.vertexNormals = {Vector3f{0, 0, 1}, Vector3f{0, 0, 1}, Vector3f{0, 0, 1}, Vector3f{0, 0, 1}};
    const f32 u = static_cast<f32>(at) * 0.125f;
    geoset.textureCoordinateSets.push_back(
        {Vector2f{u, 0}, Vector2f{u + 0.1f, 0}, Vector2f{u + 0.1f, 0.1f}, Vector2f{u, 0.1f}});
    geoset.faces = {0, 1, 2, 0, 2, 3};
    geoset.materialId = material;
    geoset.matrixIndices = {objectId};
    geoset.matrixGroups = {1};
    geoset.vertexGroups = {0, 0, 0, 0};
    return geoset;
}

/// Six quads (geosets 0, 1, 4 on material 0; 2, 3, 5 on 1), a bone gated on
/// geoset 5, keyed alpha on geosets 1 and 4 and keyed colour on 4 (a Section
/// alpha and colour channel interleaved), a static alpha of 0 on geoset 2 and a
/// tint on 3. With @p rawBone, the bone `raw` carries a raw `geosetId` of 3 and
/// no gate, and geoset 3 is skinned to it.
mdx::Model F22Model(bool rawBone, const std::string& textures = "textures/t") {
    mdx::Model model;
    model.version = 800;
    model.modelName = "riders";
    mdx::Sequence stand;
    stand.name = "Stand";
    stand.intervalStart = 0;
    stand.intervalEnd = 1000;
    model.sequences.push_back(stand);
    for (u32 t = 0; t < 2; ++t) {
        mdx::Texture texture;
        texture.fileName = textures + std::to_string(t) + ".blp";
        model.textures.push_back(texture);
    }
    for (u32 m = 0; m < 2; ++m) {
        mdx::Material material;
        material.layers.push_back(SdLayer(m));
        model.materials.push_back(material);
    }
    mdx::Bone root;
    root.node = MakeNode("root", 0, mdx::Node::NO_PARENT);
    mdx::Bone arm;
    arm.node = MakeNode("arm", 1, 0);
    mdx::Bone gate;
    gate.node = MakeNode("gate", 2, 0);
    gate.geosetId = 5;
    gate.geosetAnimationId = 0;
    model.bones = {root, arm, gate};
    model.pivotPoints = {Vector3f{0, 0, 0}, Vector3f{0, 0, 1}, Vector3f{0, 0, 2}};
    if (rawBone) {
        mdx::Bone raw;
        raw.node = MakeNode("raw", 3, 0);
        raw.geosetId = 3;
        raw.geosetAnimationId = 0xFFFFFFFFu;
        model.bones.push_back(raw);
        model.pivotPoints.push_back(Vector3f{0, 0, 3});
    }
    const u32 materials[6] = {0, 0, 1, 1, 0, 1};
    for (u32 g = 0; g < 6; ++g)
        model.geosets.push_back(Quad(g, materials[g], g == 1 ? 1u : (g == 3 && rawBone ? 3u : 0u)));

    mdx::GeosetAnimation shadowed;
    shadowed.geosetId = 5;
    shadowed.flags = static_cast<mdx::GeosetAnimation::Flag>(0x1B);
    mdx::GeosetAnimation tinted;
    tinted.geosetId = 3;
    tinted.color = Vector3f{0.25f, 0.5f, 0.75f};
    tinted.alpha = 0.5f;
    tinted.flags = mdx::GeosetAnimation::Flag::Color;
    mdx::GeosetAnimation hidden;
    hidden.geosetId = 2;
    hidden.alpha = 0.0f;
    hidden.flags = mdx::GeosetAnimation::Flag::Color;
    mdx::GeosetAnimation keyed;
    keyed.geosetId = 4;
    keyed.flags = mdx::GeosetAnimation::Flag::Color;
    keyed.alphaTracks = MakeTrack<f32>({0, 500}, {1.0f, 0.0f});
    keyed.colorTracks = MakeTrack<Vector3f>({0, 500}, {Vector3f{1, 1, 1}, Vector3f{0.5f, 0.5f, 0.5f}});
    mdx::GeosetAnimation keyedArm;
    keyedArm.geosetId = 1;
    keyedArm.flags = mdx::GeosetAnimation::Flag::Color;
    keyedArm.alphaTracks = MakeTrack<f32>({0, 250}, {1.0f, 0.25f});
    model.geosetAnimations = {shadowed, tinted, hidden, keyed, keyedArm};
    return model;
}

wem::Document Convert(const mdx::Model& source) {
    const wem::MdxConverter converter;
    wem::Result<wem::Document> result = converter.fromMdx(source);
    REQUIRE(result.ok());
    return std::move(*result.value);
}

struct RiderIds {
    u32 cloth = 0;
    u32 rig = 0;
    u32 soft = 0;
};

/// F22's riders the MDX fixture cannot carry: a cloth whose cage is mesh 2, its
/// active channel and a pose stage previewing it; a fracture rig whose source
/// is mesh 3 and whose made meshes are 5 and none; a soft body on mesh 1.
RiderIds AddRiders(wem::Document& doc) {
    wem::Model& m = doc.models[0];
    RiderIds ids;
    wem::Cloth cloth;
    cloth.id = m.physics.allocateId();
    cloth.cage = wem::SectionRef{2, 0};
    cloth.bindings.push_back(wem::ClothBinding{wem::SectionRef{2, 0}});
    m.physics.cloths.push_back(cloth);
    ids.cloth = cloth.id;
    wem::AnimChannel active;
    active.target.kind = wem::TrackTarget::Kind::Physics;
    active.target.channel = wem::Channel::ClothActive;
    active.target.sub = cloth.id;
    active.valueType = geom::AttrType::F32;
    m.animChannels.add(active);
    wem::PoseStage stage;
    stage.id = 77;
    stage.name = "cloth preview";
    stage.cloth = cloth.id;
    m.poseStages.push_back(stage);
    wem::PhysicsRig rig;
    rig.id = m.physics.allocateId();
    rig.name = "fracture";
    wem::FractureRecipe recipe;
    recipe.sources = {3};
    recipe.made = {5, kNone};
    recipe.pieces = {4};
    rig.fracture = recipe;
    m.physics.rigs.push_back(rig);
    ids.rig = rig.id;
    wem::SoftBody body;
    body.id = m.physics.allocateId();
    body.name = "soft";
    body.meshes = {1};
    m.physics.soft.push_back(body);
    ids.soft = body.id;
    return ids;
}

struct Riders {
    RiderIds ids;
    edit::EditSession session;

    explicit Riders(bool rawBone = true, bool riders = true)
        : session(Make(rawBone, riders, ids), wem::ProfileId::Wc3Classic) {}

    static wem::Document Make(bool rawBone, bool riders, RiderIds& ids) {
        wem::Document doc = Convert(F22Model(rawBone));
        if (riders)
            ids = AddRiders(doc);
        return doc;
    }
    wem::Document& Doc() {
        return session.Document();
    }
    wem::Model& Model() {
        return session.Document().models[0];
    }
};

const wem::Node* NodeNamed(const wem::Model& model, const std::string& name) {
    for (const wem::Node& node : model.nodes.nodes)
        if (node.name == name)
            return &node;
    return nullptr;
}

i64 RawGeosetId(const wem::Model& model) {
    const wem::Node* raw = NodeNamed(model, "raw");
    REQUIRE(raw != nullptr);
    const wem::NativeBag::Entry* entry = raw->native.find("geosetId");
    REQUIRE(entry != nullptr);
    return entry->value;
}

const wem::AnimChannel* ClothChannel(const wem::Model& model) {
    for (const wem::AnimChannel& channel : model.animChannels.channels)
        if (channel.target.kind == wem::TrackTarget::Kind::Physics &&
            channel.target.channel == wem::Channel::ClothActive)
            return &channel;
    return nullptr;
}

/// Each rider, checked apart, so a failure says which one Undo lost.
void CheckRiders(const wem::Model& now, const wem::Model& was, const RiderIds& ids) {
    INFO("cloths");
    CHECK(now.physics.cloths.size() == was.physics.cloths.size());
    CHECK(now.physics.cloth(ids.cloth) != nullptr);
    INFO("the pose stage's cloth");
    REQUIRE(now.poseStages.size() == 1);
    CHECK(now.poseStages[0].cloth == ids.cloth);
    INFO("the cloth's channel");
    const wem::AnimChannel* channel = ClothChannel(now);
    REQUIRE(channel != nullptr);
    CHECK(channel->target.sub == ids.cloth);
    INFO("the fracture rig's sources and made meshes");
    REQUIRE(now.physics.rigs.size() == 1);
    REQUIRE(now.physics.rigs[0].fracture.has_value());
    CHECK(now.physics.rigs[0].fracture->sources == was.physics.rigs[0].fracture->sources);
    CHECK(now.physics.rigs[0].fracture->made == was.physics.rigs[0].fracture->made);
    INFO("the soft body");
    REQUIRE(now.physics.soft.size() == 1);
    CHECK(now.physics.soft[0].meshes == was.physics.soft[0].meshes);
    INFO("the raw geosetId");
    CHECK(RawGeosetId(now) == RawGeosetId(was));
}

/// The sub-tracks of every clip, compared in order.
bool SameClips(const wem::Document& a, const wem::Document& b) {
    if (a.clips.size() != b.clips.size())
        return false;
    for (usize c = 0; c < a.clips.size(); ++c) {
        if (a.clips[c].containers.size() != b.clips[c].containers.size())
            return false;
        for (usize k = 0; k < a.clips[c].containers.size(); ++k) {
            const auto& x = a.clips[c].containers[k].subTracks;
            const auto& y = b.clips[c].containers[k].subTracks;
            if (x.size() != y.size())
                return false;
            for (usize i = 0; i < x.size(); ++i)
                if (!wem::SameReflected(x[i], y[i]))
                    return false;
        }
    }
    return true;
}

// ---- Boolean previews, held as the tool holds them ------------------------------

/// The Boolean tool open over @p targets and @p operands, held by the session
/// exactly as `BooleanTool::Reopen` holds it, its result shown.
std::shared_ptr<edit::BooleanGesture> OpenPreview(edit::EditSession& session, std::vector<u32> targets,
                                                  std::vector<u32> operands) {
    edit::BooleanSetup setup;
    setup.targets = std::move(targets);
    setup.operands = std::move(operands);
    auto state = std::make_shared<edit::BooleanGesture>();
    REQUIRE(edit::OpenBoolean(session, setup, *state) == edit::BooleanBlock::None);
    edit::EditSession::HostGesture gesture;
    gesture.apply = [state](edit::EditSession& s) {
        if (!edit::ApplyBoolean(s, *state))
            edit::CancelBoolean(s, *state);
    };
    gesture.cancel = [state](edit::EditSession& s) { edit::CancelBoolean(s, *state); };
    gesture.token = state.get();
    session.BeginHostGesture(std::move(gesture));
    const edit::BooleanJob job = edit::JobOf(session, *state);
    edit::ShowBoolean(session, *state, edit::SolveBoolean(job), job.serial);
    REQUIRE(edit::CanApply(*state));
    return state;
}

void UndoAll(edit::EditSession& session) {
    for (int guard = 0; guard < 32 && session.CanUndo(); ++guard)
        if (!session.Undo())
            break;
}

} // namespace

// ============================================================================
// Loss: Merge / Delete and their Undo (X22, MRG-1, MDL-2, MRG-8)
// ============================================================================

TEST_CASE("audit X22 (Delete): Undo of a Delete gives back the cloth, its stage and channel, the fracture rig "
          "and the raw geosetId",
          "[mesh-audit-doc]") {
    Riders f;
    const wem::Document original = f.Doc();
    f.session.MeshPicks().SetAll({0, 2});
    REQUIRE(f.session.DeleteSelectedMeshes());
    CHECK(f.session.JournalCursor() == 1);
    const wem::Document deleted = f.Doc();
    REQUIRE(f.session.Undo());
    CheckRiders(f.Model(), original.models[0], f.ids);
    CHECK(wem::SameReflected(f.Doc(), original));
    REQUIRE(f.session.Redo());
    CHECK(wem::SameReflected(f.Doc(), deleted));
}

TEST_CASE("audit MRG-1 (X22, Merge): Undo of a Merge gives back the cloth, its stage and channel, the fracture rig "
          "and the raw geosetId",
          "[mesh-audit-doc]") {
    Riders f;
    const wem::Document original = f.Doc();
    f.session.MeshPicks().SetAll({1, 2});
    f.session.MeshPicks().Add(1);
    REQUIRE(f.session.MergeSelectedMeshes());
    CHECK(f.session.JournalCursor() == 1);
    const wem::Document merged = f.Doc();
    REQUIRE(f.session.Undo());
    CheckRiders(f.Model(), original.models[0], f.ids);
    CHECK(wem::SameReflected(f.Doc(), original));
    REQUIRE(f.session.Redo());
    CHECK(wem::SameReflected(f.Doc(), merged));
}

TEST_CASE("audit MDL-2: Delete then Undo keeps the sub-tracks in their order", "[mesh-audit-doc]") {
    Riders f(/*rawBone=*/false, /*riders=*/false);
    // Sub-tracks in another order than their channels: a file's own order.
    usize held = 0;
    for (wem::Clip& clip : f.Doc().clips)
        for (wem::SubTrackContainer& container : clip.containers) {
            std::reverse(container.subTracks.begin(), container.subTracks.end());
            held += container.subTracks.size();
        }
    REQUIRE(held >= 3);
    const wem::Document original = f.Doc();
    f.session.MeshPicks().SetAll({1, 4});
    REQUIRE(f.session.DeleteSelectedMeshes());
    REQUIRE(f.session.Undo());
    CHECK(SameClips(f.Doc(), original));
    CHECK(wem::SameReflected(f.Doc(), original));
}

TEST_CASE("audit MRG-8: a raw geosetId naming an absorbed mesh follows it into the merged mesh",
          "[mesh-audit-doc]") {
    Riders f(/*rawBone=*/true, /*riders=*/false);
    REQUIRE(RawGeosetId(f.Model()) == 3);
    f.session.MeshPicks().SetAll({1, 3});
    f.session.MeshPicks().Add(1);
    REQUIRE(f.session.MergeSelectedMeshes());
    // Mesh 1 kept its index; mesh 3 is in it now, as the gate of an absorbed
    // mesh moves to the merged one.
    CHECK(RawGeosetId(f.Model()) == 1);
}

// ============================================================================
// Loss: a command while the Boolean preview is open (X21 / MRG-2)
// ============================================================================

TEST_CASE("audit X21 (Delete): Delete with a Boolean preview open leaves the other meshes alone, and Undo "
          "gives the document back",
          "[mesh-audit-doc]") {
    Bench b(MakeDoc({Box(), Box({0.5f, 0.5f, 0.5f}), Box({5, 0, 0})}));
    const wem::Document original = b.Doc();
    const wem::Mesh far = b.Model().meshes[2];
    auto preview = OpenPreview(b.session, {0}, {1});
    // Delete the target while the cut is shown.
    b.session.MeshPicks().SetAll({0});
    b.session.DeleteSelectedMeshes();
    const u32 m2 = b.Named("m2");
    REQUIRE(m2 != kNone);
    CHECK(wem::SameReflected(b.Model().meshes[m2], far));
    for (u32 m = 0; m < b.Count(); ++m) {
        INFO("mesh " << m << " '" << b.Model().meshes[m].name << "'");
        CHECK(Faces(b.Model().meshes[m]) > 0);
    }
    UndoAll(b.session);
    CHECK(wem::SameReflected(b.Doc(), original));
}

TEST_CASE("audit MRG-2 (X21, Merge): Merge with a Boolean preview open keeps the merged mesh, and Undo gives "
          "the document back",
          "[mesh-audit-doc]") {
    Bench b(MakeDoc({Box(), Box({0.5f, 0.5f, 0.5f}), Box({5, 0, 0})}));
    const wem::Document original = b.Doc();
    const u32 farFaces = Faces(b.Model().meshes[2]);
    auto preview = OpenPreview(b.session, {0}, {1});
    // The cut target merged into the far box.
    b.session.MeshPicks().SetAll({0, 2});
    b.session.MeshPicks().Add(2);
    b.session.MergeSelectedMeshes();
    const u32 m2 = b.Named("m2");
    REQUIRE(m2 != kNone);
    CHECK(Faces(b.Model().meshes[m2]) > farFaces);
    UndoAll(b.session);
    CHECK(wem::SameReflected(b.Doc(), original));
}

// ============================================================================
// Loss: the Mesh level's props (MSH-7, MSH-6)
// ============================================================================

namespace {

template <class Change>
bool WriteProps(edit::EditSession& session, const std::vector<u32>& meshes, Change change) {
    wem::Model& model = session.Document().models[session.ModelIndex()];
    auto before = edit::CaptureMeshPropsOf(model, meshes);
    edit::WriteMeshProps(model, meshes, change);
    return session.Commit(edit::MakeMeshPropsEdit(model, std::move(before)));
}

} // namespace

TEST_CASE("audit MSH-7: a colour edit keeps the mesh's own name, and Undo gives the document back",
          "[mesh-audit-doc]") {
    Bench b(MakeDoc({Grid(1, 1)}));
    // An `.m3` mesh: the mesh and its section are named apart.
    b.Model().meshes[0].name = "body";
    b.Model().meshes[0].sections[0].name = "body_section";
    const wem::Document original = b.Doc();
    REQUIRE(WriteProps(b.session, {0}, [](edit::MeshProps& p) { p.tint.color = Vector3f{0.5f, 0.25f, 1.0f}; }));
    CHECK(b.Model().meshes[0].name == "body");
    CHECK(b.Model().meshes[0].sections[0].name == "body_section");
    REQUIRE(b.session.Undo());
    CHECK(b.Model().meshes[0].name == "body");
    CHECK(wem::SameReflected(b.Doc(), original));
}

TEST_CASE("audit MSH-6: tint, flags and selection group reach every section of the mesh",
          "[mesh-audit-doc]") {
    Bench b(MakeDoc({Grid(2, 1)}));
    wem::Mesh& mesh = b.Model().meshes[0];
    mesh.sections.push_back(mesh.sections[0]);
    mesh.sections[1].name = "second";
    REQUIRE(WriteProps(b.session, {0}, [](edit::MeshProps& p) {
        p.tint.color = Vector3f{0.5f, 0.25f, 1.0f};
        p.flags.selection = wem::GeosetFlags::kUnselectable;
        p.selectionGroup = 7;
    }));
    const wem::MdxConverter converter;
    const wem::Mesh& now = b.Model().meshes[0];
    REQUIRE(now.sections.size() == 2);
    CHECK(converter.geosetTint(now.sections[0]).color.y == 0.25f);
    CHECK(converter.geosetTint(now.sections[1]).color.y == 0.25f);
    CHECK(converter.geosetFlags(now.sections[1]).selection == wem::GeosetFlags::kUnselectable);
    CHECK(now.sections[1].selectionGroup == 7);
}

// ============================================================================
// Loss: Undo / Redo and the live gesture (UND-1, UND-2, UND-3)
// ============================================================================

TEST_CASE("audit UND-1: a Mesh-level Duplicate, its Undo and Redo keep another mesh's element selection",
          "[mesh-audit-doc]") {
    Bench b(MakeDoc({Grid(2, 2), Grid(1, 1, {5, 0, 0})}));
    b.PickPoints(0, {{1, 1, 0}});
    const std::vector<u32> picked = PicksAt(b.session, 0, MeshLevel::Vertex);
    REQUIRE_FALSE(picked.empty());
    b.session.MeshPicks().SetAll({1});
    REQUIRE_FALSE(edit::RunDuplicate(b.Scope(), MeshLevel::Mesh).Refused());
    REQUIRE(b.Count() == 3);
    b.Refresh();
    CHECK(PicksAt(b.session, 0, MeshLevel::Vertex) == picked);
    REQUIRE(b.session.Undo());
    b.Refresh();
    CHECK(PicksAt(b.session, 0, MeshLevel::Vertex) == picked);
    REQUIRE(b.session.Redo());
    b.Refresh();
    CHECK(PicksAt(b.session, 0, MeshLevel::Vertex) == picked);
}

TEST_CASE("audit UND-2: a move frame after an Undo cancelled the drag writes nothing", "[mesh-audit-doc]") {
    Bench b(MakeDoc({Grid(1, 1)}));
    const wem::Document original = b.Doc();
    b.PickPoints(0, {{1, 1, 0}});
    edit::MoveDrag drag;
    REQUIRE_FALSE(edit::BeginMove(b.Scope(), MeshLevel::Vertex, drag, 0, kNone).Refused());
    edit::MoveTo(b.session, drag, Matrix44f::translation(Vector3f{0, 0, 1}), std::nullopt, true);
    // An MCP undo (or a settle) lands while the button is still held.
    REQUIRE(b.session.Undo());
    REQUIRE_FALSE(b.session.HasLive());
    CHECK(wem::SameReflected(b.Doc(), original));
    // The user's next frame of the same drag.
    edit::MoveTo(b.session, drag, Matrix44f::translation(Vector3f{0, 0, 2}), std::nullopt, true);
    CHECK(wem::SameReflected(b.Doc(), original));
    CHECK(b.session.JournalCursor() == 0);
}

TEST_CASE("audit UND-3: a pick on the frame a tool opens its gesture is its own Undo step",
          "[mesh-audit-doc]") {
    Bench b(MakeDoc({Grid(2, 2)}));
    b.session.RecordSelection(false, false);
    // The click picks a point, and the same frame opens the move on it.
    b.PickPoints(0, {{1, 1, 0}});
    edit::MoveDrag drag;
    REQUIRE_FALSE(edit::BeginMove(b.Scope(), MeshLevel::Vertex, drag, 0, kNone).Refused());
    b.session.RecordSelection(true, false);
    edit::MoveTo(b.session, drag, Matrix44f::translation(Vector3f{0, 0, 1}), std::nullopt, true);
    REQUIRE_FALSE(edit::EndMove(b.Scope(), drag, false).Refused());
    REQUIRE(b.session.Undo()); // the move
    CHECK_FALSE(PicksAt(b.session, 0, MeshLevel::Vertex).empty());
    b.session.Undo(); // the pick
    CHECK(PicksAt(b.session, 0, MeshLevel::Vertex).empty());
}

// ============================================================================
// Refuse: WC3-classic limits on other games (X18 / MRG-3)
// ============================================================================

namespace {

/// A strip of @p count vertices, vertex v skinned half and half to pair
/// @p first + v of the 24 bones' pairs: one bone set per vertex.
mdx::Geoset PairStrip(u32 count, u32 first, f32 y) {
    std::vector<std::pair<u32, u32>> pairs;
    for (u32 a = 0; a < 24; ++a)
        for (u32 c = a + 1; c < 24; ++c)
            pairs.push_back({a, c});
    mdx::Geoset geoset;
    geoset.materialId = 0;
    std::vector<Vector2f> uvs;
    for (u32 v = 0; v < count; ++v) {
        geoset.vertexPositions.push_back(Vector3f{static_cast<f32>(v / 2), y + static_cast<f32>(v % 2), 0});
        geoset.vertexNormals.push_back(Vector3f{0, 0, 1});
        uvs.push_back(Vector2f{static_cast<f32>(v / 2) * 0.01f, static_cast<f32>(v % 2)});
        const auto [a, c] = pairs[first + v];
        geoset.matrixIndices.push_back(a);
        geoset.matrixIndices.push_back(c);
        geoset.matrixGroups.push_back(2);
        geoset.vertexGroups.push_back(static_cast<u8>(v));
    }
    geoset.textureCoordinateSets.push_back(std::move(uvs));
    for (u32 i = 0; i + 2 < count; ++i) {
        const u16 a = static_cast<u16>(i), b = static_cast<u16>(i + 1), c = static_cast<u16>(i + 2);
        if (i % 2 == 0)
            geoset.faces.insert(geoset.faces.end(), {a, b, c});
        else
            geoset.faces.insert(geoset.faces.end(), {b, a, c});
    }
    return geoset;
}

/// 24 bones, two strips whose vertices use 276 distinct pairs of them.
wem::Document PairStrips() {
    mdx::Model model;
    model.version = 800;
    model.modelName = "pairs";
    mdx::Texture texture;
    texture.fileName = "textures/t.blp";
    model.textures.push_back(texture);
    mdx::Material material;
    material.layers.push_back(SdLayer(0));
    model.materials.push_back(material);
    for (u32 i = 0; i < 24; ++i) {
        mdx::Bone bone;
        bone.node = MakeNode("b" + std::to_string(i), i, mdx::Node::NO_PARENT);
        model.bones.push_back(bone);
        model.pivotPoints.push_back(Vector3f{0, 0, 0});
    }
    model.geosets = {PairStrip(138, 0, 0), PairStrip(138, 138, 4)};
    wem::Document doc = Convert(model);
    for (wem::Node& node : doc.models[0].nodes.nodes)
        node.profiles = wem::kAllProfiles;
    return doc;
}

} // namespace

TEST_CASE("audit X18 (MRG-3): a StarCraft II merge of 24 bones in 276 sets is not held to Warcraft III's 256 "
          "bone groups",
          "[mesh-audit-doc]") {
    const wem::Document doc = PairStrips();
    edit::MeshSelection pair;
    pair.SetAll({0, 1});
    pair.Add(0);
    // The classic file does refuse it: the limit is real there.
    CHECK(edit::CanMerge(doc, 0, pair, wem::ProfileId::Wc3Classic, 800).refusal == edit::MergeRefusal::Groups);
    CHECK(edit::CanMerge(doc, 0, pair, wem::ProfileId::Wc3Reforged, 1000).refusal == edit::MergeRefusal::None);
    // What the panel, the wheel and mesh_merge ask for an SC2 document.
    const u32 version = whiteout::flakes::io::MdxVersionForWemProfile(wem::ProfileId::Sc2);
    const edit::MergeCheck sc2 = edit::CanMerge(doc, 0, pair, wem::ProfileId::Sc2, version);
    INFO("refusal " << static_cast<int>(sc2.refusal) << " count " << sc2.count << " version " << version);
    CHECK(sc2.refusal == edit::MergeRefusal::None);
}

TEST_CASE("audit MRG-9: mesh_merge is flagged destructive, as mesh_remove and mesh_boolean are",
          "[mesh-audit-doc]") {
    const commands::CommandSpec* merge = commands::Registry().Get("mesh_merge");
    REQUIRE(merge != nullptr);
    CHECK(merge->hints.destructive);
}

// ============================================================================
// Copy / Paste (CLP-1, CLP-3, CLP-4)
// ============================================================================

TEST_CASE("audit CLP-1: a Link paste does not bind an unrelated material that shares a positional slot name",
          "[mesh-audit-doc]") {
    edit::EditSession source(Convert(F22Model(false)), wem::ProfileId::Wc3Classic);
    edit::EditSession target(Convert(F22Model(false, "textures/other")), wem::ProfileId::Wc3Classic);
    const wem::Model& from = source.Document().models[0];
    REQUIRE(from.materialSlots.size() == 2);
    REQUIRE(target.Document().models[0].materialSlots[1] == from.materialSlots[1]);
    edit::NodeClipboard clip = edit::CopyMeshesToClipboard(source.Document(), 0, {{2, from.meshes[2]}}, source.Serial());
    REQUIRE(clip.HasMeshes());
    edit::PasteOptions options;
    options.materials = edit::PasteMaterials::Link;
    options.bones = edit::PasteBones::NewBone;
    const edit::PasteOutcome out = edit::Paste(target, clip, options);
    REQUIRE(out.ok);
    REQUIRE(out.meshes.size() == 1);
    const wem::Mesh& pasted = target.Document().models[0].meshes[out.meshes[0]];
    REQUIRE_FALSE(pasted.sections.empty());
    // Material 1 here draws textures/other1.blp, not the copied textures/t1.blp.
    CHECK(pasted.sections[0].materialSlot != 1u);
    CHECK(out.unlinked >= 1u);
}

TEST_CASE("audit CLP-3: a mesh copy keeps the Native channel its section's stream names", "[mesh-audit-doc]") {
    edit::EditSession source(Convert(F22Model(false)), wem::ProfileId::Wc3Classic);
    wem::Model& model = source.Document().models[0];
    // An `.m3` section's own stream (its bounds): kept whole under its id, which
    // the mesh names (`sc2Bounds`), its STC slot in `sub`. Another record's
    // stream, which the mesh does not name, stays behind.
    wem::AnimChannel stream;
    stream.id = 0x5151;
    stream.target.kind = wem::TrackTarget::Kind::Native;
    stream.target.sub = 0x40;
    stream.valueType = geom::AttrType::F32;
    model.animChannels.add(stream);
    wem::AnimChannel other = stream;
    other.id = 0x5252;
    model.animChannels.add(other);
    wem::native::M3MeshSection bounds;
    bounds.bounds.animId = stream.id;
    model.meshes[4].sc2Bounds.push_back(bounds);
    edit::NodeClipboard clip = edit::CopyMeshesToClipboard(source.Document(), 0, {{4, model.meshes[4]}}, source.Serial());
    REQUIRE(clip.HasMeshes());
    u32 natives = 0;
    for (const wem::AnimChannel& channel : clip.document.models[0].animChannels.channels)
        natives += channel.target.kind == wem::TrackTarget::Kind::Native ? 1u : 0u;
    CHECK(natives == 1u);
}

TEST_CASE("audit CLP-4: a copied bone's raw geosetId names the pasted mesh, not the source's index",
          "[mesh-audit-doc]") {
    edit::EditSession source(Convert(F22Model(true)), wem::ProfileId::Wc3Classic);
    edit::EditSession target(Convert(F22Model(false)), wem::ProfileId::Wc3Classic);
    const wem::Model& from = source.Document().models[0];
    REQUIRE(RawGeosetId(from) == 3);
    edit::NodeClipboard clip = edit::CopyMeshesToClipboard(source.Document(), 0, {{3, from.meshes[3]}}, source.Serial());
    edit::PasteOptions options;
    options.bones = edit::PasteBones::Copy;
    const edit::PasteOutcome out = edit::Paste(target, clip, options);
    REQUIRE(out.ok);
    REQUIRE(out.meshes.size() == 1);
    const wem::Model& into = target.Document().models[0];
    const wem::NativeBag::Entry* raw = nullptr;
    for (const u32 n : out.made)
        if (n < into.nodes.size())
            if (const wem::NativeBag::Entry* e = into.nodes.nodes[n].native.find("geosetId"))
                raw = e;
    REQUIRE(raw != nullptr);
    INFO("raw geosetId " << raw->value << ", pasted mesh " << out.meshes[0]);
    CHECK((raw->value == static_cast<i64>(out.meshes[0]) || raw->value == static_cast<i64>(0xFFFFFFFFu)));
}

// ============================================================================
// The selection commands (SEL-1, SEL-7) and the primary (XFM-1)
// ============================================================================

TEST_CASE("audit SEL-1: Grow, Linked and Shrink at the Border level keep to border edges",
          "[mesh-audit-doc]") {
    // A 3 x 3 grid with its middle cell open: an outer loop of 12, a hole of 4.
    Bench b(MakeDoc({Grid(3, 3, {0, 0, 0}, {{1, 1}})}));
    const wem::Mesh& view = b.Seen(0);
    const auto& points = b.View(0).points;
    const geom::Topology& t = view.topology();
    const u32 e = b.EdgeAt(0, {1, 1, 0}, {2, 1, 0});
    REQUIRE(e != kNone);
    const std::vector<u32> hole = edit::ElementsOfPick(MeshLevel::Border, e, view, points);
    REQUIRE(hole.size() == 4);
    const auto allBorders = [&](const edit::ElementSelection& s) {
        for (const u32 x : s.At(MeshLevel::Border).Items())
            if (!t.isBoundary(geom::EdgeId(x)))
                return false;
        return true;
    };
    edit::ElementSelection grown;
    grown.At(MeshLevel::Border).SetAll(hole);
    edit::RunElementCommand(grown, MeshLevel::Border, edit::ElementCommand::Grow, view, points);
    INFO("grown " << grown.At(MeshLevel::Border).Items().size());
    CHECK(allBorders(grown));
    edit::ElementSelection linked;
    linked.At(MeshLevel::Border).SetAll(hole);
    edit::RunElementCommand(linked, MeshLevel::Border, edit::ElementCommand::Linked, view, points);
    INFO("linked " << linked.At(MeshLevel::Border).Items().size());
    CHECK(allBorders(linked));
    CHECK(linked.At(MeshLevel::Border).Items().size() == 16u);
    edit::ElementSelection shrunk;
    shrunk.At(MeshLevel::Border).SetAll(hole);
    edit::RunElementCommand(shrunk, MeshLevel::Border, edit::ElementCommand::Shrink, view, points);
    CHECK_FALSE(shrunk.At(MeshLevel::Border).Empty());
}

TEST_CASE("audit SEL-7: Convert to Border with Enclosed takes no loop from a single corner point",
          "[mesh-audit-doc]") {
    Bench b(MakeDoc({Grid(2, 2)}));
    const wem::Mesh& view = b.Seen(0);
    edit::ElementSelection s;
    s.At(MeshLevel::Vertex).SetAll(b.MembersAt(0, {0, 0, 0}));
    edit::ConvertElementSelection(s, MeshLevel::Vertex, MeshLevel::Border, /*enclosed=*/true, view, b.View(0).points);
    CHECK(s.At(MeshLevel::Border).Empty());
    // The open rule does take the loop the point is on.
    edit::ElementSelection open;
    open.At(MeshLevel::Vertex).SetAll(b.MembersAt(0, {0, 0, 0}));
    edit::ConvertElementSelection(open, MeshLevel::Vertex, MeshLevel::Border, false, view, b.View(0).points);
    CHECK(open.At(MeshLevel::Border).Items().size() == 8u);
}

TEST_CASE("audit XFM-1 (Invert): a primary point left out by Invert is not Snap's primary", "[mesh-audit-doc]") {
    Bench b(MakeDoc({Grid(2, 2)}));
    const std::vector<u32> a = b.MembersAt(0, {1, 1, 0});
    REQUIRE_FALSE(a.empty());
    b.Pick(0, MeshLevel::Vertex, a);
    edit::ElementSelections& picks = b.session.ElementPicksToChange();
    picks.primaryMesh = 0;
    picks.primaryElement = a.front();
    edit::RunElementCommand(picks.Of(0), MeshLevel::Vertex, edit::ElementCommand::Invert, b.Seen(0), b.View(0).points);
    edit::MoveDrag drag;
    REQUIRE_FALSE(edit::BeginMove(b.Scope(), MeshLevel::Vertex, drag, picks.primaryMesh, picks.primaryElement).Refused());
    CHECK(drag.primaryVertex != a.front());
    b.session.CancelLive();
}

// ============================================================================
// Boolean edits (BOO-3, BOO-10, BOO-11)
// ============================================================================

TEST_CASE("audit BOO-3: a Union of two targets joined leaves no zero-face mesh", "[mesh-audit-doc]") {
    Bench b(MakeDoc({Box(), Box({0.5f, 0, 0}), Box({0, 0.5f, 0.5f})}));
    edit::BooleanSetup setup;
    setup.targets = {0, 1};
    setup.operands = {2};
    setup.op = geom::BooleanOp::Union;
    setup.faces = edit::BooleanFaces::Join;
    const edit::BooleanRun run = edit::RunBoolean(b.session, setup);
    REQUIRE(run.block == edit::BooleanBlock::None);
    REQUIRE(run.result.ok());
    for (u32 m = 0; m < b.Count(); ++m) {
        INFO("mesh " << m << " '" << b.Model().meshes[m].name << "'");
        CHECK(Faces(b.Model().meshes[m]) > 0);
    }
}

TEST_CASE("audit BOO-10: a moved operand's normals stay square to its faces under a non-uniform scale",
          "[mesh-audit-doc]") {
    // One quad in the plane x + y = 1, facing (1, 1, 0).
    Shape slanted;
    slanted.p = {Vector3f{1, 0, 0}, Vector3f{0, 1, 0}, Vector3f{0, 1, 1}, Vector3f{1, 0, 1}};
    slanted.f = {{0, 1, 2, 3}};
    const wem::Document doc = MakeDoc({slanted});
    const wem::Mesh moved = edit::MovedMesh(doc.models[0].meshes[0], Matrix44f::scaling(Vector3f{2, 1, 1}));
    const auto normals = moved.attributes.get<const Vector3f>(geom::names::kNormal, geom::Domain::Halfedge);
    REQUIRE_FALSE(normals.empty());
    // x / 2 + y = 1 faces (0.5, 1, 0) normalised.
    const f32 s = 1.0f / std::sqrt(1.25f);
    for (const Vector3f& n : normals) {
        if (n.length() < 0.5f)
            continue; // a border halfedge, which has no face
        INFO("normal " << n.x << " " << n.y << " " << n.z);
        CHECK(std::abs(n.x - 0.5f * s) < 1e-3f);
        CHECK(std::abs(n.y - s) < 1e-3f);
    }
}

TEST_CASE("audit BOO-11 (identity Keep): a kept operand that never moved is left byte-equal", "[mesh-audit-doc]") {
    Bench b(MakeDoc({Box(), Box({0.5f, 0.5f, 0.5f})}));
    const wem::Mesh operand = b.Model().meshes[1];
    edit::BooleanSetup setup;
    setup.targets = {0};
    setup.operands = {1};
    setup.keepOperands = true;
    const edit::BooleanRun run = edit::RunBoolean(b.session, setup);
    REQUIRE(run.result.ok());
    const u32 m1 = b.Named("m1");
    REQUIRE(m1 != kNone);
    CHECK(wem::SameReflected(b.Model().meshes[m1], operand));
}

TEST_CASE("audit BOO-11 (Keep + Own): mesh_boolean names the walls mesh it made", "[mesh-audit-doc]") {
    Bench b(MakeDoc({Box(), Box({0.5f, 0.5f, 0.5f})}));
    const u32 before = b.Count();
    const std::string args = R"({"targets":[")" + HandleOf(b.session, 0) + R"("],"operands":[")" +
                             HandleOf(b.session, 1) + R"("],"operation":"subtract","operand_faces":"own","keep_operands":true})";
    const commands::CommandResult r = Call(b.session, "mesh_boolean", args);
    INFO(r.error << " " << r.text);
    REQUIRE(r.ok);
    REQUIRE(b.Count() == before + 1); // the walls, a mesh of their own
    CHECK(r.data.arrayOf("made").size() == 2u);
    CHECK(b.session.MeshPicks().Contains(before));
}

// ============================================================================
// Batch 2: the rest of the Mesh level, Merge and Delete
// ============================================================================

TEST_CASE("audit MSH-8: an alpha drag 0.3 -> 0 -> 0.3 in one gesture ends shown at 0.3", "[mesh-audit-doc]") {
    Bench b(MakeDoc({Grid(1, 1)}));
    wem::Model& model = b.Model();
    auto before = edit::CaptureMeshPropsOf(model, {0});
    for (const f32 value : {0.3f, 0.0f, 0.3f})
        edit::WriteMeshProps(model, {0}, [&](edit::MeshProps& p) { p.tint.alpha = value; });
    REQUIRE(b.session.Commit(edit::MakeMeshPropsEdit(model, std::move(before))));
    const edit::MeshProps now = edit::CaptureMeshProps(model.meshes[0]);
    CHECK_FALSE(now.tint.hidden);
    CHECK(now.tint.alpha == 0.3f);
}

TEST_CASE("audit MSH-10: an MCP verb sets a mesh's alpha and selection group", "[mesh-audit-doc]") {
    bool alpha = false, group = false;
    for (const commands::CommandSpec& spec : commands::Registry().All()) {
        const json::Value* properties = spec.schema.find("properties");
        if (properties == nullptr)
            continue;
        alpha = alpha || properties->find("alpha") != nullptr;
        group = group || properties->find("selection_group") != nullptr;
    }
    CHECK(alpha);
    CHECK(group);
}

TEST_CASE("audit MRG-4: the popup says when the primary's keys come to play on a static mesh",
          "[mesh-audit-doc]") {
    Riders f(false, false);
    REQUIRE(edit::AnimationsKeyingMesh(f.Doc(), 0, 0) == 0);
    REQUIRE(edit::AnimationsKeyingMesh(f.Doc(), 0, 4) == 1);
    edit::MeshSelection pair;
    pair.SetAll({0, 4});
    pair.Add(4);
    bool keyed = false;
    for (const edit::MergeDifference& d : edit::MergeDifferences(f.Doc(), 0, pair))
        keyed = keyed || (d.mesh == 0 && d.kind == edit::MergeDifference::Kind::Keyed);
    CHECK(keyed);
}

TEST_CASE("audit MRG-6 (skin): an unskinned mesh merged into a skinned one leaves no vertex without an influence",
          "[mesh-audit-doc]") {
    Bench b(MakeDoc({Grid(1, 1), Grid(1, 1, {3, 0, 0})}));
    REQUIRE_FALSE(b.Model().meshes[0].skin.empty());
    b.Model().meshes[1].skin = decltype(b.Model().meshes[1].skin){};
    b.session.MeshPicks().SetAll({0, 1});
    b.session.MeshPicks().Add(0);
    REQUIRE(b.session.MergeSelectedMeshes());
    const wem::Mesh& merged = b.Model().meshes[0];
    u32 bare = 0;
    for (u32 v = 0; v < merged.skin.vertexCount(); ++v)
        bare += merged.skin.forVertex(v).empty() ? 1u : 0u;
    INFO(merged.skin.vertexCount() << " vertices in the skin, " << merged.vertexCount() << " in the mesh");
    CHECK(bare == 0u);
}

TEST_CASE("audit MRG-6 (tangents): a primary without tangents gets real ones beside an input that has them",
          "[mesh-audit-doc]") {
    mdx::Model source = F22Model(false);
    source.version = 1000;
    source.geosets[0].tangents.assign(4, Vector4f{1, 0, 0, 1});
    edit::EditSession session(Convert(source), wem::ProfileId::Wc3Reforged);
    session.MeshPicks().SetAll({0, 1});
    session.MeshPicks().Add(1);
    REQUIRE(session.MergeSelectedMeshes());
    wem::Mesh merged = session.Document().models[0].meshes[0];
    REQUIRE(merged.ensureConnectivity().ok());
    const auto tangents = merged.attributes.get<const Vector4f>(geom::names::kTangent, geom::Domain::Halfedge);
    REQUIRE_FALSE(tangents.empty());
    const geom::Topology& t = merged.topology();
    u32 zero = 0, corners = 0;
    for (u32 face = 0; face < t.faceCount(); ++face)
        for (const geom::HalfedgeId h : t.fh(geom::FaceId(face))) {
            const Vector4f& x = tangents[h.value()];
            zero += (x.x * x.x + x.y * x.y + x.z * x.z) < 0.25f ? 1u : 0u;
            ++corners;
        }
    INFO(zero << " of " << corners << " corners have a zero tangent");
    CHECK(zero == 0u);
}

TEST_CASE("audit MDL-1: mesh_remove says a cloth went with the mesh", "[mesh-audit-doc]") {
    Riders f;
    const commands::CommandResult r = Call(f.session, "mesh_remove", R"({"meshes":")" + HandleOf(f.session, 2) + R"("})");
    INFO(r.text << r.error);
    REQUIRE(r.ok);
    REQUIRE(f.Model().physics.cloths.empty());
    CHECK((r.text.find("cloth") != std::string::npos || r.text.find("Cloth") != std::string::npos));
}

TEST_CASE("audit MDL-3 (session half): a hidden mesh deleted and undone is hidden again", "[mesh-audit-doc]") {
    Riders f(false, false);
    // The tab hides geoset 2 (mesh 2), and hands the set over as it does each frame.
    std::vector<i32> hidden{2}, frozen, seeThrough;
    f.session.FollowGeosetView(hidden, frozen, seeThrough);
    f.session.RecordSelection(false, false);
    f.session.MeshPicks().SetAll({2});
    REQUIRE(f.session.DeleteSelectedMeshes());
    // The rebuild after the delete: geoset 2 is gone, so nothing is hidden.
    f.session.FollowGeosetView({}, {}, {});
    REQUIRE(f.session.Undo());
    std::vector<i32> h, fr, s;
    f.session.KeepGeosetView(h, fr, s);
    CHECK(h == std::vector<i32>{2});
}

// ============================================================================
// Batch 2: Boolean (BOO-4), Copy / Paste (CLP-2, 5, 8, 9, 11, 12), posed (POS-1)
// ============================================================================

TEST_CASE("audit BOO-4 (edit half): every Boolean result has a consumed flag per input", "[mesh-audit-doc]") {
    for (const geom::BooleanOp op : {geom::BooleanOp::Union, geom::BooleanOp::Intersect, geom::BooleanOp::Subtract}) {
        Bench b(MakeDoc({Box(), Box({0.5f, 0.5f, 0.5f})}));
        edit::BooleanSetup setup;
        setup.targets = {0};
        setup.operands = {1};
        setup.op = op;
        const edit::BooleanRun run = edit::RunBoolean(b.session, setup);
        INFO("op " << static_cast<int>(op));
        REQUIRE(run.result.ok());
        CHECK(run.result.consumed.size() == run.result.meshes.size());
    }
}

TEST_CASE("audit CLP-2: FindTexture tells two FileDataID textures with empty paths apart", "[mesh-audit-doc]") {
    wem::Document doc;
    wem::TextureRef first;
    first.key = wem::TextureFileDataId{111};
    doc.textures.push_back(first);
    wem::TextureRef second;
    second.key = wem::TextureFileDataId{222};
    CHECK(edit::FindTexture(doc, second) == kNone);
    CHECK(edit::FindTexture(doc, first) == 0u);
}

TEST_CASE("audit CLP-5: across rig types the default bones choice is one the paste accepts",
          "[mesh-audit-doc]") {
    edit::EditSession source(Convert(F22Model(false)), wem::ProfileId::Wc3Classic);
    edit::EditSession target(Convert(F22Model(false)), wem::ProfileId::Wc3Classic);
    wem::Model& into = target.Document().models[0];
    into.nodes.rig = wem::RigConvention::ExplicitBind;
    for (wem::Node& node : into.nodes.nodes)
        node.name = "x_" + node.name;
    const wem::Model& from = source.Document().models[0];
    edit::NodeClipboard clip = edit::CopyMeshesToClipboard(source.Document(), 0, {{1, from.meshes[1]}}, source.Serial());
    edit::PasteOptions options;
    options.bones = edit::DefaultBones(clip, target.Document(), 0);
    options.assigned = edit::GuessBones(clip, target.Document(), 0);
    const edit::PasteOutcome out = edit::Paste(target, clip, options);
    INFO("default " << static_cast<int>(options.bones) << ", refusal " << (out.refusal ? out.refusal : ""));
    CHECK(out.ok);
}

TEST_CASE("audit CLP-8: a home paste after its bone was deleted leaves every vertex weighted to 1",
          "[mesh-audit-doc]") {
    Riders f(false, false);
    const wem::Model& model = f.Model();
    edit::NodeClipboard clip = edit::CopyMeshesToClipboard(f.Doc(), 0, {{1, model.meshes[1]}}, f.session.Serial());
    u32 arm = kNone;
    for (u32 n = 0; n < model.nodes.size(); ++n)
        if (model.nodes.nodes[n].name == "arm")
            arm = n;
    REQUIRE(arm != kNone);
    REQUIRE(f.session.RemoveNodeSet({arm}));
    const edit::PasteOutcome out = edit::Paste(f.session, clip, edit::PasteOptions{});
    INFO((out.refusal ? out.refusal : ""));
    REQUIRE(out.ok);
    REQUIRE(out.meshes.size() == 1);
    const wem::Mesh& pasted = f.Model().meshes[out.meshes[0]];
    REQUIRE(pasted.skin.vertexCount() == pasted.vertexCount());
    for (u32 v = 0; v < pasted.skin.vertexCount(); ++v) {
        f32 sum = 0;
        for (const geom::Influence& influence : pasted.skin.forVertex(v))
            sum += influence.weight;
        INFO("vertex " << v);
        CHECK(std::abs(sum - 1.0f) < 1e-3f);
    }
}

TEST_CASE("audit CLP-9: a mesh copy brings only the slot and texture it uses", "[mesh-audit-doc]") {
    edit::EditSession source(Convert(F22Model(false)), wem::ProfileId::Wc3Classic);
    edit::EditSession target(Convert(F22Model(false, "textures/other")), wem::ProfileId::Wc3Classic);
    const wem::Model& from = source.Document().models[0];
    edit::NodeClipboard clip = edit::CopyMeshesToClipboard(source.Document(), 0, {{2, from.meshes[2]}}, source.Serial());
    edit::PasteOptions options;
    options.materials = edit::PasteMaterials::Copy;
    options.bones = edit::PasteBones::NewBone;
    const edit::PasteOutcome out = edit::Paste(target, clip, options);
    REQUIRE(out.ok);
    CHECK(out.slots == 1u);
    CHECK(out.textures == 1u);
}

TEST_CASE("audit CLP-11: mesh_clip with where journals nothing, as a read-only verb", "[mesh-audit-doc]") {
    Bench b(MakeDoc({Box()}));
    const commands::CommandSpec* spec = commands::Registry().Get("mesh_clip");
    REQUIRE(spec != nullptr);
    REQUIRE(spec->hints.readOnly);
    const usize journal = b.session.JournalCursor();
    const commands::CommandResult r = Call(b.session, "mesh_clip",
                                           R"({"mesh":")" + HandleOf(b.session, 0) +
                                               R"(","where":{"position":{"axis":"z","above":0.5}}})");
    INFO(r.error);
    REQUIRE(r.ok);
    CHECK(b.session.JournalCursor() == journal);
    CHECK(PicksAt(b.session, 0, MeshLevel::Polygon).empty());
}

TEST_CASE("audit CLP-12: a polygon copy from one section of a two-section mesh holds no faceless section",
          "[mesh-audit-doc]") {
    wem::Document doc = MakeDoc({Grid(2, 1), Grid(1, 1, {0, 2, 0})});
    {
        wem::Model& model = doc.models[0];
        const std::vector<wem::Mesh> parts = model.meshes;
        wem::Mesh host = geom::MergeMeshes(parts);
        REQUIRE(host.sections.size() == 2);
        geom::PrepareForModelling(host);
        (void)host.ensureConnectivity();
        geom::Canonicalize(host);
        geom::MaterialiseRows(host);
        host.recomputeBounds();
        host.name = "host";
        model.meshes = {host};
    }
    Bench b(std::move(doc));
    const wem::Mesh& view = b.Seen(0);
    const auto sectionOf = view.attributes.get<const u32>(geom::names::kSection, geom::Domain::Face);
    REQUIRE(sectionOf.size() == view.faceCount());
    u32 inFirst = kNone;
    for (u32 face = 0; face < sectionOf.size() && inFirst == kNone; ++face)
        if (sectionOf[face] == 0)
            inFirst = face;
    REQUIRE(inFirst != kNone);
    b.Pick(0, MeshLevel::Polygon, {inFirst});
    REQUIRE(edit::CopyToClipboard(b.Scope(), MeshLevel::Polygon));
    const edit::NodeClipboard& clip = edit::SharedNodeClipboard();
    REQUIRE(clip.HasMeshes());
    const wem::Mesh& copied = clip.document.models[0].meshes[0];
    const auto copiedSection = copied.attributes.get<const u32>(geom::names::kSection, geom::Domain::Face);
    std::vector<u32> faces(copied.sections.size(), 0);
    for (u32 face = 0; face < copied.faceCount(); ++face) {
        const u32 s = face < copiedSection.size() ? copiedSection[face] : 0u;
        if (s < faces.size())
            ++faces[s];
    }
    for (usize s = 0; s < faces.size(); ++s) {
        INFO("section " << s << " of " << faces.size());
        CHECK(faces[s] > 0u);
    }
}

TEST_CASE("audit POS-1: Space = Parent while posed takes the bone's posed frame", "[mesh-audit-doc]") {
    Bench b(MakeDoc({Grid(1, 1)}));
    b.PickPoints(0, {{1, 1, 0}});
    const wem::Mesh& mesh = b.Model().meshes[0];
    REQUIRE_FALSE(mesh.skin.empty());
    REQUIRE_FALSE(mesh.skin.forVertex(0).empty());
    const u32 bone = mesh.skin.forVertex(0)[0].bone;
    // The bone turned 90 degrees about z in the pose: x goes to y.
    Matrix44f turn = Matrix44f::identity();
    turn.data[0][0] = 0;
    turn.data[0][1] = 1;
    turn.data[1][0] = -1;
    turn.data[1][1] = 0;
    edit::ViewPose pose;
    pose.skin.assign(b.Model().nodes.size(), Matrix44f::identity());
    pose.skin[bone] = turn;
    pose.key = 1;
    const edit::ElementScope scope{b.session, b.Views(), b.offered, &pose};
    edit::SelectionFrame frame;
    REQUIRE(edit::AlignToBone(scope, MeshLevel::Vertex, frame));
    const Matrix44f posed = wem::ToMatrix(b.Model().nodes.worldBind(bone)) * turn;
    const Vector3f want = Vector3f{posed.data[0][0], posed.data[0][1], posed.data[0][2]}.normalized();
    INFO("axis x " << frame.axis[0].x << " " << frame.axis[0].y << " " << frame.axis[0].z);
    CHECK((frame.axis[0] - want).length() < 1e-3f);
}

// ============================================================================
// Batch 3: the marquee (MSH-2), and what reading turned up (DOC-n)
// ============================================================================

TEST_CASE("audit MSH-2: the marquee does not catch a mesh by a section no profile draws", "[mesh-audit-doc]") {
    wem::Document doc = MakeDoc({Grid(2, 1, {0, 0, 0.5f}), Grid(1, 1, {0, 2, 0.5f})});
    wem::Model& model = doc.models[0];
    {
        const std::vector<wem::Mesh> parts = model.meshes;
        wem::Mesh host = geom::MergeMeshes(parts);
        REQUIRE(host.sections.size() == 2);
        host.sections[1].profiles = wem::kNoProfiles;
        model.meshes = {host};
    }
    const std::vector<u8> pickable{1};
    const Matrix44f identity = Matrix44f::identity();
    // Around the hidden section alone (y 2..3); the drawn one is at y 0..1.
    const std::vector<u32> caught =
        edit::PickMeshesInRect(model, identity, identity, Vector2f{-0.5f, 1.5f}, Vector2f{1.5f, 3.5f}, pickable);
    CHECK(caught.empty());
    // Around the drawn section it is caught: the rectangle itself works.
    CHECK(edit::PickMeshesInRect(model, identity, identity, Vector2f{-0.5f, -0.5f}, Vector2f{2.5f, 1.5f}, pickable) ==
          std::vector<u32>{0});
}

TEST_CASE("audit DOC-1: deleting a mesh keeps the element selection of the meshes it did not touch",
          "[mesh-audit-doc]") {
    Bench b(MakeDoc({Grid(1, 1), Grid(1, 1, {3, 0, 0}), Grid(2, 2, {6, 0, 0})}));
    b.PickPoints(2, {{7, 1, 0}});
    const std::vector<u32> picked = PicksAt(b.session, 2, MeshLevel::Vertex);
    REQUIRE_FALSE(picked.empty());
    b.session.MeshPicks().SetAll({0});
    REQUIRE(b.session.DeleteSelectedMeshes());
    b.Refresh();
    // Mesh 2 is mesh 1 now; its vertices did not move.
    CHECK(PicksAt(b.session, 1, MeshLevel::Vertex) == picked);
    REQUIRE(b.session.Undo());
    b.Refresh();
    CHECK(PicksAt(b.session, 2, MeshLevel::Vertex) == picked);
}

// ============================================================================
// M3 geometry (REFACTOR_PLAN.md P10) — the untextured-white claim, checked.
//
// Runs against the extracted corpora under `C:/Projects/WhiteoutLib/Corpus`
// (Sc2M3, Sc2BetaM3, StarM3, HotSM3); override the root with
// WDX_TEST_SC2_CORPUS. `.m3` is one self-contained file, so unlike `.m2` there
// are no siblings to resolve and no content provider in the picture.
//
// The plan wanted a committed fixture; its own risk register named "skip when
// no corpus is configured" as the fallback, because these files cannot be
// committed for licensing reasons. That is what this does. Skipped is not
// passed.
//
// The corpus is ~56,000 models, which is far more than a unit test should walk
// on every run. WDX_TEST_M3_LIMIT caps the count per corpus (default 400,
// deterministically the first N in sorted order); set it to 0 for the whole
// set. What was skipped is printed, because a bounded sweep that reads like
// full coverage is worse than an honest partial one.
// ============================================================================

#include <catch2/catch_test_macros.hpp>

#include "io/m3/m3_model_adapter.h"
#include "m3_anim_builders.h"
#include "whiteout/flakes/content_ref.h"

#include <algorithm>
#include <cstdio>
#include <cstdlib>
#include <cstring>
#include <filesystem>
#include <fstream>
#include <string>
#include <vector>

using whiteout::flakes::ContentRef;
namespace io = whiteout::flakes::io;
namespace m3 = whiteout::m3;
namespace fs = std::filesystem;

namespace {

fs::path CorpusRoot() {
    if (const char* v = std::getenv("WDX_TEST_SC2_CORPUS"); v && *v)
        return fs::path(v);
    return fs::path("C:/Projects/WhiteoutLib/Corpus");
}

// The four extracted sets, each a separate game/build generation. Listed
// rather than globbed so an unrelated corpus directory appearing next to them
// does not silently join the sweep.
constexpr const char* kCorpora[] = {"Sc2M3", "Sc2BetaM3", "StarM3", "HotSM3"};

std::size_t PerCorpusLimit() {
    if (const char* v = std::getenv("WDX_TEST_M3_LIMIT"); v && *v)
        return static_cast<std::size_t>(std::strtoul(v, nullptr, 10));
    return 400;
}

std::vector<fs::path> FindModels(const fs::path& dir) {
    std::vector<fs::path> out;
    std::error_code ec;
    if (!fs::is_directory(dir, ec))
        return out;
    for (fs::recursive_directory_iterator it(dir, ec), end; it != end; it.increment(ec)) {
        if (ec)
            break;
        if (!it->is_regular_file(ec))
            continue;
        auto ext = it->path().extension().string();
        std::transform(ext.begin(), ext.end(), ext.begin(),
                       [](unsigned char c) { return static_cast<char>(std::tolower(c)); });
        if (ext == ".m3")
            out.push_back(it->path());
    }
    // Deterministic order, so a failure names the same model on every run and
    // the limit takes the same slice.
    std::sort(out.begin(), out.end());
    return out;
}

std::vector<whiteout::u8> ReadAll(const fs::path& p) {
    std::ifstream f(p, std::ios::binary);
    if (!f)
        return {};
    return std::vector<whiteout::u8>((std::istreambuf_iterator<char>(f)),
                                     std::istreambuf_iterator<char>());
}

} // namespace

TEST_CASE("corpus .m3 files load geometry", "[m3]") {
    const fs::path root = CorpusRoot();
    const std::size_t limit = PerCorpusLimit();

    std::size_t loaded = 0, noVertices = 0, noDrawable = 0, hadRegions = 0, regnBelowV3 = 0,
                considered = 0, skippedByLimit = 0;
    // Extent statistics, which is what the profile's WorldScale is set from.
    // Reported rather than asserted: there is no correct answer to assert, only
    // a number that has to come from data instead of from a guess.
    float minExtent = 0.0f, maxExtent = 0.0f;
    double sumExtent = 0.0;
    std::size_t extentCount = 0;
    std::string smallest, largest;

    for (const char* name : kCorpora) {
        auto models = FindModels(root / name);
        if (models.empty())
            continue;
        if (limit > 0 && models.size() > limit) {
            skippedByLimit += models.size() - limit;
            models.resize(limit);
        }

        for (const auto& path : models) {
            ++considered;
            const std::string utf8 = path.string();
            INFO("model " << utf8);

            const auto bytes = ReadAll(path);
            REQUIRE_FALSE(bytes.empty());

            auto adapter = io::M3ModelAdapter::Load(ContentRef::FromPath(utf8),
                                                    std::span<const whiteout::u8>(bytes));
            if (!adapter) {
                // Effect-only and physics-only `.m3` carry no vertex buffer at
                // all — beams, splats, decals, camera rigs. A real and common
                // shape of the format, not a failure.
                ++noVertices;
                continue;
            }

            const auto meshes = adapter->GetMeshes();
            if (meshes.empty()) {
                // Vertices, but no region carried a face range. Split out and
                // attributed by REGN version because the cause is a known
                // parser gap, not a property of these models: below v3
                // WhiteoutLib never reads firstIndex/indexCount. Keeping the
                // tally here is what turns "some models don't draw" into a
                // number someone can fix against.
                ++noDrawable;
                const auto& m = adapter->SourceModel();
                if (!m.divisions.empty() && !m.divisions[0].regions.empty()) {
                    ++hadRegions;
                    if (m.divisions[0].regions[0].getVersion() < 3)
                        ++regnBelowV3;
                }
                continue;
            }

            std::size_t totalVerts = 0, totalIndices = 0;
            for (const auto& m : meshes) {
                CHECK_FALSE(m.positions.empty());
                CHECK(m.indices.size() % 3 == 0);
                // The claim the header makes and this asserts: DIV_.faces
                // entries are region-LOCAL. If they were global, every region
                // past the first would index beyond its own vertex slice and
                // this fires, naming the model.
                for (auto idx : m.indices)
                    REQUIRE(idx < m.positions.size());
                // Normals and UVs used to be zero-filled to match, because the
                // upload path re-interleaved all three arrays. They are in the
                // baked buffer now and the arrays are gone; mesh_buffer_test
                // checks the buffer itself against the parser's decode.
                CHECK(m.baked.Valid());
                CHECK(m.baked.VertexCount() == m.positions.size());
                totalVerts += m.positions.size();
                totalIndices += m.indices.size();
            }
            CHECK(totalVerts > 0);
            CHECK(totalIndices > 0);

            // Bounds are what camera framing measures against; a degenerate
            // box is exactly the failure that renders as a sub-pixel dot.
            const auto b = adapter->GetBounds();
            REQUIRE(b.valid);
            const float sx = b.max.x - b.min.x;
            const float sy = b.max.y - b.min.y;
            const float sz = b.max.z - b.min.z;
            CHECK((sx > 0.0f || sy > 0.0f || sz > 0.0f));

            const float extent = std::max({sx, sy, sz});
            if (extentCount == 0 || extent < minExtent) {
                minExtent = extent;
                smallest = path.filename().string();
            }
            if (extentCount == 0 || extent > maxExtent) {
                maxExtent = extent;
                largest = path.filename().string();
            }
            sumExtent += extent;
            ++extentCount;
            ++loaded;
        }
    }

    if (considered == 0) {
        SKIP("no .m3 files under " + root.string() +
             " (set WDX_TEST_SC2_CORPUS to point elsewhere)");
    }

    std::printf("[m3] %zu considered, %zu loaded, %zu without vertices, %zu with vertices but "
                "no drawable region (%zu had regions, %zu of those REGN v<3), %zu skipped by "
                "limit\n",
                considered, loaded, noVertices, noDrawable, hadRegions, regnBelowV3,
                skippedByLimit);
    // The gap is entirely REGN v<3, and this pins that. If a v3+ model ever
    // lands in this bucket the cause is something new and worth finding.
    CHECK(regnBelowV3 == hadRegions);
    if (extentCount > 0) {
        std::printf("[m3] extents: min %.2f (%s), max %.2f (%s), mean %.2f over %zu models\n",
                    static_cast<double>(minExtent), smallest.c_str(),
                    static_cast<double>(maxExtent), largest.c_str(),
                    sumExtent / static_cast<double>(extentCount), extentCount);
    }
    // Not every `.m3` has a mesh, but if none of them did the adapter would be
    // returning null for reasons unrelated to the format's shape.
    CHECK(loaded > 0);
}

// ============================================================================
// Which geosets get emitted: the two decisions that are not "one region, one
// geoset".
// ============================================================================

namespace {

/// One region of @p vertexCount vertices with one triangle, drawn by one batch
/// naming MATM entry @p matm.
void AddRegion(m3::Model& model, whiteout::u32 vertexCount, whiteout::u16 matm,
               m3::RegionFlag flags = m3::RegionFlag::None) {
    if (model.divisions.empty())
        model.divisions.emplace_back();
    auto& div = model.divisions[0];

    m3::Region region;
    region.firstVertex = static_cast<whiteout::u32>(model.vertices.data.size() / 32);
    region.vertexCount = vertexCount;
    region.firstIndex = static_cast<whiteout::u32>(div.faces.size());
    region.indexCount = 3;
    region.rootBone = 0;
    region.flags = flags;
    div.faces.insert(div.faces.end(), {0, 1, 2});

    m3::Batch batch;
    batch.regionIndex = static_cast<whiteout::u16>(div.regions.size());
    batch.materialIndex = matm;
    batch.boneCount = 0xFFFFu;
    div.regions.push_back(region);
    div.batches.push_back(batch);

    // Stride 24 + 4 (one UV) + 4 (tangent) = 32.
    model.vertices.flags = m3::VertexFormatFlag::UV1;
    model.vertices.data.resize(model.vertices.data.size() + vertexCount * 32, 0);
    model.vertices.initialize();
}

m3::MaterialMap Map(m3::MaterialType type, whiteout::u32 index) {
    m3::MaterialMap m;
    m.materialType = type;
    m.materialIndex = index;
    return m;
}

} // namespace

TEST_CASE("A composite material emits one geoset per section, in section order", "[m3]") {
    m3fix::ModelBuilder mb;
    mb.StaticBone("root", -1);
    m3::Model model = mb.Build();
    model.standardMaterials.resize(2);
    model.standardMaterials[0].name = "glow";
    model.standardMaterials[1].name = "skin";

    m3::CompositeMaterial comp;
    m3::CompositeSection glow;
    glow.materialIndex = 0;
    glow.mapMultiplier.initValue = 1.0f;
    m3::CompositeSection skin;
    skin.materialIndex = 1;
    skin.mapMultiplier.initValue = 1.0f;
    comp.sections = {glow, skin};
    model.compositeMaterials = {comp};
    model.materialMaps = {Map(m3::MaterialType::Standard, 0), Map(m3::MaterialType::Standard, 1),
                          Map(m3::MaterialType::Composite, 0)};

    AddRegion(model, 4, 2); // the batch names the composite
    io::M3ModelAdapter adapter(std::move(model));

    // Both passes over the one region, MATM 0 then MATM 1 — the death ragdolls'
    // dissolve glow draws under the skin, not instead of it.
    REQUIRE(adapter.EmittedRegions().size() == 2);
    CHECK(adapter.EmittedRegions()[0] == 0);
    CHECK(adapter.EmittedRegions()[1] == 0);
    REQUIRE(adapter.EmittedMaterials().size() == 2);
    CHECK(adapter.EmittedMaterials()[0] == 0);
    CHECK(adapter.EmittedMaterials()[1] == 1);

    const auto meshes = adapter.GetMeshes();
    REQUIRE(meshes.size() == 2);
    CHECK(meshes[0].materialId == 0);
    CHECK(meshes[1].materialId == 1);
    CHECK(meshes[0].positions.size() == meshes[1].positions.size());
}

TEST_CASE("A vertex with custom data after its tangent is described whole", "[m3]") {
    // slayn_elementalex3.m3 and 257 more: four bytes past the tangent. Read
    // without them, every vertex but the first came from the wrong place.
    constexpr std::size_t kStride = 40;
    m3fix::ModelBuilder mb;
    mb.StaticBone("root", -1);
    m3::Model model = mb.Build();
    model.standardMaterials.resize(1);
    model.materialMaps = {Map(m3::MaterialType::Standard, 0)};
    AddRegion(model, 4, 0);

    model.vertices.flags = static_cast<m3::VertexFormatFlag>(0x41860061u);
    model.vertices.data.assign(4 * kStride, 0);
    for (std::size_t v = 0; v < 4; ++v) {
        const float position[3] = {static_cast<float>(v), 2.0f, 3.0f};
        whiteout::u8* const out = model.vertices.data.data() + v * kStride;
        std::memcpy(out, position, sizeof(position));
        std::memset(out + 36, 0xFF, 4);
    }
    model.vertices.initialize();

    io::M3ModelAdapter adapter(std::move(model));
    const auto meshes = adapter.GetMeshes();
    REQUIRE(meshes.size() == 1);
    CHECK(meshes[0].baked.stride == kStride);
    REQUIRE(meshes[0].positions.size() == 4);
    for (std::size_t v = 0; v < 4; ++v) {
        CHECK(meshes[0].positions[v].x == static_cast<float>(v));
        CHECK(meshes[0].positions[v].z == 3.0f);
    }
    std::vector<std::size_t> uvs;
    std::size_t tangent = 0;
    for (const auto& attribute : meshes[0].baked.attributes) {
        if (attribute.semantic == whiteout::flakes::VertexSemantic::TexCoord)
            uvs.push_back(attribute.offset);
        if (attribute.semantic == whiteout::flakes::VertexSemantic::Tangent)
            tangent = attribute.offset;
    }
    CHECK(uvs == std::vector<std::size_t>{24, 28});
    CHECK(tangent == 32);
}

namespace {

/// An effect with no mesh as the games ship it: one bone two units up, two
/// sequences, and a `MODL` box that is a rounded zero.
m3::Model MeshlessFixture(m3::SubTrackContainer second = m3fix::StcBuilder("Second").Build()) {
    m3fix::ModelBuilder mb;
    mb.StaticBone("root", -1, {0.0f, 0.0f, 2.0f});
    const whiteout::u32 a = mb.AddStc(m3fix::StcBuilder("First").Build());
    const whiteout::u32 b = mb.AddStc(std::move(second));
    mb.Sequence("First", 0, 1000, {a}).Sequence("Second", 0, 1000, {b});
    m3::Model model = mb.Build();
    model.bounds.max = {9.53674e-07f, 9.53674e-07f, 9.53674e-07f};
    model.standardMaterials.resize(1);
    model.materialMaps = {Map(m3::MaterialType::Standard, 0)};
    return model;
}

/// Launched straight up at four units a second for a second, half a unit in size.
m3::ParticleEmitter Fountain(m3::AnimRef<float> rate) {
    m3::ParticleEmitter par;
    par.emissionRate = rate;
    par.maxParticles = 20;
    par.initialSpeed = m3fix::ConstRef(4.0f);
    par.lifetime = m3fix::ConstRef(1.0f);
    par.sizeAnimation = m3fix::ConstRef(whiteout::Vector3f{0.5f, 0.5f, 0.5f});
    par.mass = 1.0f;
    return par;
}

} // namespace

TEST_CASE("A model with no mesh is framed by what its particles cover", "[m3][framing]") {
    m3::Model model = MeshlessFixture();
    model.particleEmitters = {Fountain(m3fix::ConstRef(10.0f))};
    io::M3ModelAdapter adapter(std::move(model));
    // Taken as a box, the rounded zero put the camera on the origin.
    CHECK_FALSE(adapter.GetBounds().valid);

    const auto box = adapter.GetFramingBounds(0);
    REQUIRE(box.valid);
    CHECK(box.min.z < 2.0f);
    CHECK(box.min.z > 1.0f);
    CHECK(box.max.z > 4.5f);
    CHECK(box.max.z < 6.5f);
    CHECK(box.max.x > 0.1f);
    CHECK(box.max.x < 1.0f);
    CHECK(box.min.x > -1.0f);
}

TEST_CASE("A model that only emits in another sequence is framed by that one", "[m3][framing]") {
    constexpr whiteout::u32 kRate = 77;
    m3::Model model = MeshlessFixture(
        m3fix::StcBuilder("Second").Float(kRate, m3fix::Block<float>({0, 1000}, {10.0f, 10.0f})).Build());
    model.particleEmitters = {Fountain(m3fix::Ref(kRate, 0.0f))};
    io::M3ModelAdapter adapter(std::move(model));
    const auto playing = adapter.GetFramingBounds(1), silent = adapter.GetFramingBounds(0);
    REQUIRE(playing.valid);
    REQUIRE(silent.valid);
    CHECK(silent.max.z == playing.max.z);
}

TEST_CASE("A model with nothing to draw has no box, so the camera takes its default", "[m3][framing]") {
    m3::Model model = MeshlessFixture();
    SECTION("no emitters") {}
    SECTION("an emitter that never emits") {
        model.particleEmitters = {Fountain(m3fix::ConstRef(0.0f))};
    }
    SECTION("a trail standing still") {
        m3::RibbonEmitter rib;
        rib.active = m3fix::ConstRef<whiteout::u32>(1);
        rib.lifetime = m3fix::ConstRef(1.0f);
        rib.sizeAnimation = m3fix::ConstRef(whiteout::Vector3f{0.5f, 0.5f, 0.5f});
        rib.mass = 1.0f;
        model.ribbonEmitters = {rib};
    }
    io::M3ModelAdapter adapter(std::move(model));
    CHECK_FALSE(adapter.GetFramingBounds(0).valid);
    CHECK_FALSE(adapter.GetFramingBounds(-1).valid);
}

TEST_CASE("A trail that launches its segments frames its run", "[m3][framing]") {
    m3::Model model = MeshlessFixture();
    m3::RibbonEmitter rib;
    rib.active = m3fix::ConstRef<whiteout::u32>(1);
    rib.initialSpeed = m3fix::ConstRef(3.0f);
    rib.lifetime = m3fix::ConstRef(1.0f);
    rib.sizeAnimation = m3fix::ConstRef(whiteout::Vector3f{0.5f, 0.5f, 0.5f});
    rib.mass = 1.0f;
    model.ribbonEmitters = {rib};
    io::M3ModelAdapter adapter(std::move(model));
    const auto box = adapter.GetFramingBounds(0);
    REQUIRE(box.valid);
    CHECK((box.max - box.min).length() > 2.0f);
    CHECK((box.max - box.min).length() < 5.0f);
}

TEST_CASE("Particles held toward the camera are framed at the bone that turns them", "[m3][framing]") {
    // storm_fx_auriel_demonic_weapon_impact: the emitters hang 1.5 units off a
    // bone that faces the eye, so an orbit keeps that bone's point centred.
    m3::Model model = MeshlessFixture();
    m3::Bone arm = model.bones[0];
    arm.parentIndex = 0;
    arm.position = m3fix::ConstRef(whiteout::Vector3f{0.0f, -3.0f, 0.0f});
    model.bones.push_back(arm);
    model.initialReference.push_back(model.initialReference[0]);
    m3::BillboardBehavior aim;
    aim.billboardType = 6;
    aim.up = aim.forward = {0.0f, 0.0f, 0.0f, 1.0f};
    model.billboardBehaviors = {aim};
    model.particleEmitters = {Fountain(m3fix::ConstRef(10.0f))};
    model.particleEmitters[0].initialSpeed = m3fix::ConstRef(0.0f);
    model.particleEmitters[0].boneIndex = 1;
    io::M3ModelAdapter adapter(std::move(model));
    const auto box = adapter.GetFramingBounds(0);
    REQUIRE(box.valid);
    const whiteout::Vector3f centre = (box.min + box.max) * 0.5f;
    CHECK((centre - whiteout::Vector3f{0.0f, 0.0f, 2.0f}).length() < 0.05f);
    // Wider than the particle, as it looks from three units nearer the eye.
    CHECK(box.max.x - centre.x > 1.0f);
    CHECK(box.max.x - centre.x < 2.5f);
}

TEST_CASE("Emitters never widen the frame of a model with a mesh", "[m3][framing]") {
    m3::Model bare = MeshlessFixture();
    AddRegion(bare, 4, 0);
    m3::Model lit = bare;
    lit.particleEmitters = {Fountain(m3fix::ConstRef(10.0f))};
    io::M3ModelAdapter a(std::move(bare)), b(std::move(lit));
    const auto plain = a.GetFramingBounds(0), withEmitter = b.GetFramingBounds(0);
    REQUIRE(plain.valid);
    REQUIRE(withEmitter.valid);
    CHECK((withEmitter.max - plain.max).length() == 0.0f);
    CHECK((withEmitter.min - plain.min).length() == 0.0f);
}

TEST_CASE("A cloth's simulation cage never draws, simulated or not", "[m3]") {
    m3fix::ModelBuilder mb;
    mb.StaticBone("root", -1);
    m3::Model model = mb.Build();
    model.standardMaterials.resize(1);
    model.materialMaps = {Map(m3::MaterialType::Standard, 0)};

    // The shipped pair: Hidden|ClothSimulated is the cage, Hidden|Placeholder|
    // ClothInfluenced the garment. No PHCL at all, so nothing simulates either —
    // which is the case that used to draw the cage over the model.
    AddRegion(model, 4, 0);
    AddRegion(model, 4, 0,
              m3::RegionFlag::Hidden | m3::RegionFlag::ClothSimulated);
    AddRegion(model, 4, 0,
              m3::RegionFlag::Hidden | m3::RegionFlag::Placeholder |
                  m3::RegionFlag::ClothInfluenced);

    io::M3ModelAdapter adapter(std::move(model));
    REQUIRE(adapter.EmittedRegions().size() == 3);

    const auto fs = adapter.Evaluate({});
    REQUIRE(fs.geosetHidden.size() == 3);
    CHECK(fs.geosetHidden[0] == 0);
    CHECK(fs.geosetHidden[1] == 1); // the cage
    CHECK(fs.geosetHidden[2] == 0); // the garment it drives
}

TEST_CASE("A projector off at rest and unkeyed draws only from a model with no body", "[m3]") {
    // Assets/Splats models and the UI rings rest `active` at 0 and the game's
    // splat actor spawns them anyway; on a unit (the Overlord, the Ultralisk)
    // only an ability's event would. A terrain bake is laid regardless.
    const auto build = [](m3::MaterialType body, m3::ProjectorFlag flags) {
        m3fix::ModelBuilder mb;
        mb.StaticBone("root", -1);
        m3::Model model = mb.Build();
        model.standardMaterials.resize(1);
        model.displacementMaterials.resize(1);
        model.materialMaps = {Map(body, 0), Map(m3::MaterialType::Standard, 0)};
        AddRegion(model, 4, 0);
        m3::Projector proj;
        proj.materialReferenceIndex = 1;
        proj.active.initValue = 0;
        proj.flags = flags;
        model.projections = {proj};
        return model;
    };
    io::M3ModelAdapter unit(build(m3::MaterialType::Standard, m3::ProjectorFlag::None));
    CHECK(unit.Evaluate({}).projectors.empty());
    io::M3ModelAdapter bake(build(m3::MaterialType::Standard, m3::ProjectorFlag::UnknownFlag0x4));
    CHECK(bake.Evaluate({}).projectors.size() == 1);
    // splat_protosssmallunitdeath: a heat haze is not a body.
    io::M3ModelAdapter splat(build(m3::MaterialType::Displacement, m3::ProjectorFlag::None));
    CHECK(splat.Evaluate({}).projectors.size() == 1);
}

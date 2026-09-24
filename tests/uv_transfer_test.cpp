// U7 -- Transfer, the command (EDIT_MODE_UV_DESIGN.md §9.3; EDIT_MODE_UV_PLAN.md
// §12.2).
//
// A document with a folder in the temp directory and a provider that serves two
// images, one replaceable and one missing beside them. The plan has to name
// what it will do and every reason it will not; the run has to write the files
// beside the document, intern them by relative path and move every reader onto
// the new set; and the journal has to put every byte back while the files stay,
// and redo without baking again.

#include "edit/edit_session.h"
#include "edit/element_edits.h"
#include "edit/uv_sets.h"
#include "edit/uv_transfer.h"

#include "whiteout/flakes/content_provider.h"
#include "whiteout/flakes/util/path_utf8.h"

#include <whiteout/models/wem/geometry/attributes.h>
#include <whiteout/models/wem/geometry/builder.h>
#include <whiteout/models/wem/native/mdx_native.h>
#include <whiteout/models/wem/reflect_bytes.h>
#include <whiteout/textures/png/parser.h>
#include <whiteout/textures/png/writer.h>

#include <catch2/catch_test_macros.hpp>

#include <filesystem>
#include <fstream>
#include <iterator>
#include <map>
#include <string>
#include <vector>

using namespace whiteout;
using namespace whiteout::flakes;
namespace wem = ::whiteout::models::wem;
namespace geom = ::whiteout::models::wem::geom;
namespace uv = ::whiteout::models::wem::geom::uv;
namespace tx = ::whiteout::textures;
namespace fs = std::filesystem;

namespace {

constexpr u32 kSize = 32;

/// An image whose every texel says where it is, so a mirrored bake shows.
tx::Texture Ramp(u8 blue) {
    tx::Texture t = tx::Texture::create2D(tx::PixelFormat::RGBA8, kSize, kSize, 1);
    const std::span<u8> bytes = t.mipData(0);
    for (u32 y = 0; y < kSize; ++y) {
        for (u32 x = 0; x < kSize; ++x) {
            u8* p = bytes.data() + (static_cast<std::size_t>(y) * kSize + x) * 4;
            p[0] = static_cast<u8>(x * 8);
            p[1] = static_cast<u8>(y * 8);
            p[2] = blue;
            p[3] = 255;
        }
    }
    return t;
}

std::vector<u8> Png(const tx::Texture& texture) {
    tx::png::Writer writer;
    return writer.write(texture);
}

/// Serves named files from memory; anything else is missing.
class MemoryProvider final : public io::IContentProvider {
public:
    std::map<std::string, std::vector<u8>> files;

    io::RequestId Request(const io::ContentRef& ref, io::CompletionCallback done) override {
        io::RequestResult result;
        if (const auto it = files.find(ref.path); it != files.end()) {
            result.data = it->second;
            result.ok = true;
            result.actualExt = ".png";
        }
        done(std::move(result));
        return ++next_;
    }
    void Wait(io::RequestId) override {}
    void Cancel(io::RequestId) override {}
    void Pump() override {}

private:
    io::RequestId next_ = 0;
};

/// A unit quad with two sets: set 0 the tile, set 1 the tile mirrored in u.
/// @p set1 moves set 1 wholesale, for the layouts a transfer refuses.
wem::Mesh Quad(u32 slot, Vector2f set1Offset = {0, 0}, f32 set1Scale = 1.0f) {
    geom::MeshBuilder builder;
    wem::MeshSection section;
    section.name = "quad";
    section.materialSlot = slot;
    builder.addSection(std::move(section));
    const geom::VertexId v[4] = {
        builder.addVertex(Vector3f{0, 0, 0}), builder.addVertex(Vector3f{1, 0, 0}),
        builder.addVertex(Vector3f{1, 1, 0}), builder.addVertex(Vector3f{0, 1, 0})};
    const Vector2f uv0[4] = {{0, 0}, {1, 0}, {1, 1}, {0, 1}};
    const u32 triangles[2][3] = {{0, 1, 2}, {0, 2, 3}};
    for (u32 t = 0; t < 2; ++t) {
        const geom::FaceId face =
            builder.addTriangle(v[triangles[t][0]], v[triangles[t][1]], v[triangles[t][2]], 0);
        for (u32 c = 0; c < 3; ++c) {
            const Vector2f a = uv0[triangles[t][c]];
            builder.setCornerAttr(face, c, geom::names::kNormal, Vector3f{0, 0, 1});
            builder.setCornerAttr(face, c, geom::names::uv(0), a);
            builder.setCornerAttr(face, c, geom::names::uv(1),
                                  Vector2f{(1.0f - a.x) * set1Scale + set1Offset.x,
                                           a.y * set1Scale + set1Offset.y});
        }
    }
    return builder.build().mesh;
}

/// A Reforged material with one classic layer: @p texture through set 0, then
/// @p second through set 0 too.
wem::Material Material(const std::string& name, u32 texture, u32 second) {
    wem::native::MdxMaterial block;
    for (const u32 t : {texture, second}) {
        wem::native::MdxLayer layer;
        layer.textureId = t;
        layer.coordId = 0;
        layer.alpha = 1.0f;
        block.layers.push_back(layer);
    }
    wem::Material material;
    material.name = name;
    wem::CompositeBody body;
    for (const u32 t : {texture, second}) {
        wem::CompositeLayer layer;
        layer.input.texture = t;
        layer.input.uvSet = 0;
        body.layers.push_back(layer);
    }
    material.InitCommon().body = std::move(body);
    material.SetNativeAuthoritative(std::move(block));
    return material;
}

wem::TextureRef Texture(const std::string& path, u32 replaceable = 0) {
    wem::TextureRef ref;
    ref.path = path;
    ref.flags = 0x3u;
    ref.replaceableId = replaceable;
    return ref;
}

/// Two quads, each drawn by its own material: `a.png` and a team colour on
/// one, `b.png` and a missing `m.png` on the other.
wem::Document Fixture(Vector2f set1Offset = {0, 0}, f32 set1Scale = 1.0f) {
    wem::Document document;
    document.declare(wem::ProfileId::Wc3Reforged);
    document.defaultProfile = wem::ProfileId::Wc3Reforged;
    document.name = "transfer";
    document.textures = {Texture("a.png"), Texture("b.png"), Texture("", 1), Texture("m.png")};

    wem::Model model;
    model.name = "transfer";
    model.meshes.push_back(Quad(0, set1Offset, set1Scale));
    model.meshes.push_back(Quad(1));
    model.addSlot("a");
    model.addSlot("b");
    wem::ProfileMaterialSet set;
    set.profile = wem::ProfileId::Wc3Reforged;
    set.looks.looks.push_back(wem::Look{});
    set.resizeBindings(2);
    set.slotBindings[0].byLook[0] = 0;
    set.slotBindings[1].byLook[0] = 1;
    set.materials.push_back(Material("a", 0, 2));
    set.materials.push_back(Material("b", 1, 3));
    model.profileSets.push_back(std::move(set));
    document.models.push_back(std::move(model));
    return document;
}

/// A folder of its own under the temp directory, emptied first.
fs::path Folder(const char* name) {
    const fs::path folder = fs::temp_directory_path() / "whiteout_uv_transfer_test" / name;
    std::error_code error;
    fs::remove_all(folder, error);
    fs::create_directories(folder, error);
    return folder;
}

struct Bench {
    edit::EditSession session;
    edit::ElementViews views;
    std::vector<u8> offered;
    MemoryProvider provider;

    explicit Bench(wem::Document document) : session(std::move(document), wem::ProfileId::Wc3Reforged) {
        offered.assign(session.Document().models.front().meshes.size(), 1);
        provider.files["a.png"] = Png(Ramp(10));
        provider.files["b.png"] = Png(Ramp(200));
    }
    edit::ElementScope Scope() {
        return edit::ElementScope{session, views, std::span<const u8>(offered.data(), offered.size())};
    }
    wem::Model& Model() {
        return session.Document().models.front();
    }
};

const char* Refusal(Bench& bench, const fs::path& folder, u32 from, u32 to, bool provider = true) {
    return edit::PlanTransfer(bench.session, provider ? &bench.provider : nullptr, folder, from, to, 0)
        .refusal;
}

std::string Key(const char* key) {
    return key == nullptr ? std::string("(none)") : std::string(key);
}

} // namespace

TEST_CASE("uv transfer: the plan names every image, mesh and skip", "[edit][uv][transfer]") {
    Bench bench(Fixture());
    const fs::path folder = Folder("plan");
    const edit::UvTransferPlan plan = edit::PlanTransfer(bench.session, &bench.provider, folder, 0, 1, 0);
    CHECK(Key(plan.refusal) == "(none)");
    REQUIRE(plan.images.size() == 2u);
    CHECK(plan.images[0].texture == 0u);
    CHECK(plan.images[1].texture == 1u);
    REQUIRE(plan.skipped.size() == 2u);
    CHECK(plan.skipped[0].texture == 2u);
    CHECK(Key(plan.skipped[0].key) == "edit.uv.transfer.skip.replaceable");
    CHECK(plan.skipped[1].texture == 3u);
    CHECK(Key(plan.skipped[1].key) == "edit.uv.transfer.skip.undecodable");
    CHECK(plan.meshes == std::vector<u32>{0, 1});
}

TEST_CASE("uv transfer: the refusals, in order", "[edit][uv][transfer]") {
    const fs::path folder = Folder("refusals");
    {
        Bench bench(Fixture());
        CHECK(Key(Refusal(bench, folder, 1, 1)) == "edit.uv.transfer.refused.same");
        // Set 2 is on no mesh.
        const edit::UvTransferPlan plan = edit::PlanTransfer(bench.session, &bench.provider, folder, 0, 2, 0);
        CHECK(Key(plan.refusal) == "edit.uv.transfer.refused.no_set");
        CHECK(plan.refusalMesh == 0u);
        // Nothing decodes without a provider.
        CHECK(Key(Refusal(bench, folder, 0, 1, false)) == "edit.uv.transfer.refused.no_images");
        CHECK(Key(Refusal(bench, {}, 0, 1)) == "edit.uv.transfer.refused.no_folder");
        CHECK(Key(Refusal(bench, folder / "not-there", 0, 1)) == "edit.uv.transfer.refused.no_folder");
    }
    {
        // Set 1 of the first quad parked beside the tile: the staging strip.
        Bench bench(Fixture({1.5f, 0.0f}, 0.4f));
        const edit::UvTransferPlan plan = edit::PlanTransfer(bench.session, &bench.provider, folder, 0, 1, 0);
        CHECK(Key(plan.refusal) == "edit.uv.transfer.refused.strip");
        CHECK(plan.refusalSet == 1u);
        // Same wins over strip: the order is the design's.
        CHECK(Key(Refusal(bench, folder, 1, 1)) == "edit.uv.transfer.refused.same");
    }
    {
        // Across the tile's edge: a layout that repeats the image.
        Bench bench(Fixture({0.5f, 0.0f}, 1.0f));
        CHECK(Key(Refusal(bench, folder, 0, 1)) == "edit.uv.transfer.refused.tiling");
        // And tiling wins over no folder.
        CHECK(Key(Refusal(bench, {}, 0, 1)) == "edit.uv.transfer.refused.tiling");
    }
}

TEST_CASE("uv transfer: the run writes, interns, re-points, and undoes", "[edit][uv][transfer]") {
    Bench bench(Fixture());
    const fs::path folder = Folder("run");
    const std::vector<u8> before = wem::ReflectBytes(bench.session.Document());

    const edit::UvTransferPlan plan = edit::PlanTransfer(bench.session, &bench.provider, folder, 0, 1, 0);
    REQUIRE(plan.ok());
    u32 bakes = 0;
    const edit::UvTransferBake counting = [&](auto meshes, const auto& source, const auto& options,
                                            auto& report) {
        ++bakes;
        return uv::TransferTexture(meshes, source, options, report);
    };
    edit::UvSetEdit edit;
    const edit::UvTransferRun run = edit::RunTransfer(bench.Scope(), plan, 2, edit, counting);
    REQUIRE(run.ok());
    CHECK(run.images == 2u);
    CHECK(bakes == 2u);
    CHECK(run.report.written == 2u * kSize * kSize);
    CHECK(edit.activeAfter == 1u);

    // Beside the document, as PNG, and the paint followed set 1's mirror.
    const fs::path a = folder / "a_uv1.png";
    REQUIRE(fs::exists(a));
    REQUIRE(fs::exists(folder / "b_uv1.png"));
    {
        tx::png::Parser reader;
        const std::vector<u8> bytes = [&] {
            std::ifstream file(a, std::ios::binary);
            return std::vector<u8>(std::istreambuf_iterator<char>(file), std::istreambuf_iterator<char>());
        }();
        const std::optional<tx::Texture> read = reader.parse(std::span<const u8>(bytes));
        REQUIRE(read.has_value());
        const u8* texel = read->mipData(0).data() + (static_cast<std::size_t>(5) * kSize + 3) * 4;
        CHECK(texel[0] == (kSize - 1 - 3) * 8);
        CHECK(texel[1] == 5 * 8);
        CHECK(texel[2] == 10);
    }

    // Interned by relative path at the end of the table.
    const wem::Document& document = bench.session.Document();
    REQUIRE(document.textures.size() == 6u);
    CHECK(document.textures[4].path == "a_uv1.png");
    CHECK(document.textures[5].path == "b_uv1.png");
    REQUIRE(edit.textures.size() == 2u);

    // Every reader of a transferred image moved, in both spellings; the team
    // colour and the missing image did not.
    const auto& materials = bench.Model().profileSets[0].materials;
    for (u32 m = 0; m < 2; ++m) {
        const auto* block = std::get_if<wem::native::MdxMaterial>(&materials[m].Native());
        REQUIRE(block != nullptr);
        CHECK(block->layers[0].textureId == 4u + m);
        CHECK(block->layers[0].coordId == 1u);
        CHECK(block->layers[1].textureId == 2u + m);
        CHECK(block->layers[1].coordId == 0u);
        CHECK(edit::LayerUvSet(materials[m], 0) == std::optional<u32>(1));
        CHECK(edit::LayerUvSet(materials[m], 1) == std::optional<u32>(0));
    }

    // The journal: undo is the document it was, and the files stay.
    REQUIRE(bench.session.Commit(edit));
    bench.session.Undo();
    CHECK(wem::ReflectBytes(bench.session.Document()) == before);
    CHECK(fs::exists(a));
    // Redo puts the references back without baking again.
    bench.session.Redo();
    CHECK(bakes == 2u);
    CHECK(bench.session.Document().textures.size() == 6u);
    CHECK(bench.session.Document().textures[4].path == "a_uv1.png");
    const auto* redone = std::get_if<wem::native::MdxMaterial>(
        &bench.Model().profileSets[0].materials[0].Native());
    REQUIRE(redone != nullptr);
    CHECK(redone->layers[0].textureId == 4u);
    CHECK(redone->layers[0].coordId == 1u);
}

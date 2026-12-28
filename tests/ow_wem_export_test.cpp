// ============================================================================
// Overwatch heroes exported to WEM (ow_wem_export.h) and, through it, glTF.
//
// What shows of a hero, as a Generic document: one mesh per shown geoset with
// its triangles, weights that sum to one, its maps by storage path, a clip per
// sequence opening on the rest, the document valid, and the pose a clip plays
// equal to the one the adapter evaluates, bone by bone and vertex by vertex.
// The maps are restated for what reads the document, a `.glb` reads back, and a
// `.wem` opens with maps Reforged reads.
//
// `[install]`: reads the install through CASC (detected, or named by
// WHITEOUT_CASC_OW). Without one it skips, and skipped is not passed.
// ============================================================================

#ifdef _MSC_VER
#define _CRT_SECURE_NO_WARNINGS // getenv
#endif

#include <catch2/catch_test_macros.hpp>

#include "export/gltf_export.h"
#include "export/texture_bakes.h"
#include "export/texture_codec.h"
#include "io/file_content_provider.h"
#include "io/ow/ow_animation.h"
#include "io/ow/ow_asset_cache.h"
#include "io/ow/ow_color_work.h"
#include "io/ow/ow_model_adapter.h"
#include "io/ow/ow_paths.h"
#include "io/ow/ow_texture.h"
#include "io/ow/ow_wem_export.h"
#include "io/ow/ow_wem_maps.h"
#include "io/wem/adapter_wem_export.h"
#include "io/wem/wem_export.h"
#include "io/wem/wem_import.h"
#include "renderer/profiles/overwatch/overwatch_profile.h"
#include "whiteout/flakes/content_ref.h"

#include <whiteout/models/gltf/parser.h>
#include <whiteout/models/wem/anim/pose.h>
#include <whiteout/models/wem/document.h>
#include <whiteout/models/wem/geometry/render_view.h>
#include <whiteout/models/wem/validate.h>
#include <whiteout/textures/dds/parser.h>

#include <algorithm>
#include <chrono>
#include <cmath>
#include <cstdio>
#include <cstdlib>
#include <cstring>
#include <filesystem>
#include <fstream>
#include <iterator>
#include <limits>
#include <map>
#include <memory>
#include <optional>
#include <span>
#include <string>
#include <string_view>
#include <unordered_map>
#include <vector>

using namespace ::whiteout;
using namespace ::whiteout::flakes::io;
using ::whiteout::flakes::ContentRef;
using ::whiteout::flakes::ProductId;
using ::whiteout::flakes::usize;
namespace fs = std::filesystem;
namespace flakes = ::whiteout::flakes;
namespace rm = ::whiteout::flakes::renderer::model;
namespace owm = ::whiteout::models::ow;
namespace wem = ::whiteout::models::wem;
namespace geom = ::whiteout::models::wem::geom;
namespace tx = ::whiteout::textures;
using Kind = OwSurfaceDesc::Kind;

namespace {

constexpr owm::Guid kTracer = 0x02E0000000000003ull;
constexpr owm::Guid kMercy = 0x02E0000000000004ull;
constexpr owm::Guid kReinhardt = 0x02E0000000000007ull;
constexpr owm::Guid kKiriko = 0x02E0000000000231ull;
constexpr owm::Guid kVendetta = 0x02E0000000000472ull;

constexpr f32 kScale = flakes::renderer::profiles::overwatch::OverwatchProfile::kMetresToRendererUnits;

struct Install {
    FileContentProvider reader;
    OwAssetCache cache{&reader};

    Install() {
        const char* named = std::getenv("WHITEOUT_CASC_OW");
        const std::string root = named && *named ? named : reader.GamePath(ProductId::Overwatch);
        if (root.empty())
            SKIP("no Overwatch install found");
        reader.SetGame(ProductId::Overwatch);
        reader.SetInstallPath(root);
    }

    std::shared_ptr<OwModelAdapter> Open(owm::Guid guid) {
        const std::string path = OwAssetPath(guid);
        const auto bytes = reader.ReadFile(path);
        REQUIRE(bytes);
        auto adapter = OwModelAdapter::Load(ContentRef::FromPath(path), *bytes, cache);
        REQUIRE(adapter);
        return adapter;
    }
};

struct TempDir {
    fs::path path;
    TempDir() {
        path = fs::temp_directory_path() /
               ("wdx_ow_export_" + std::to_string(std::chrono::steady_clock::now().time_since_epoch().count()));
        fs::create_directories(path);
    }
    ~TempDir() {
        std::error_code ignored;
        fs::remove_all(path, ignored);
    }
};

struct Clock {
    std::chrono::steady_clock::time_point from = std::chrono::steady_clock::now();
    double Ms() const {
        return std::chrono::duration<double, std::milli>(std::chrono::steady_clock::now() - from).count();
    }
};

Vector3f Point(const Matrix44f& m, const Vector3f& v) {
    return {v.x * m.data[0][0] + v.y * m.data[1][0] + v.z * m.data[2][0] + m.data[3][0],
            v.x * m.data[0][1] + v.y * m.data[1][1] + v.z * m.data[2][1] + m.data[3][1],
            v.x * m.data[0][2] + v.y * m.data[1][2] + v.z * m.data[2][2] + m.data[3][2]};
}
Vector3f Scaled(const Vector3f& v) {
    return {v.x * kScale, v.y * kScale, v.z * kScale};
}
f32 Distance(const Vector3f& a, const Vector3f& b) {
    return std::sqrt((a.x - b.x) * (a.x - b.x) + (a.y - b.y) * (a.y - b.y) + (a.z - b.z) * (a.z - b.z));
}
std::string Key(const Vector3f& p) {
    return std::string(reinterpret_cast<const char*>(&p), sizeof(p));
}

/// The geosets the export has a mesh of.
std::vector<usize> Exported(const OwModelAdapter& adapter) {
    std::vector<usize> out;
    for (usize g = 0; g < adapter.Geosets().size(); ++g) {
        const Kind kind = adapter.SurfaceOf(g).desc.kind;
        if (adapter.Shown(g) && kind != Kind::Shell && kind != Kind::Effect)
            out.push_back(g);
    }
    return out;
}

/// The adapter's node per document node: those of a piece with no mesh stay out.
std::vector<usize> NodesOf(const OwModelAdapter& adapter) {
    std::vector<u8> with(adapter.Pieces().size(), 0);
    with[0] = 1;
    for (const usize g : Exported(adapter))
        with[adapter.Geosets()[g].piece] = 1;
    std::vector<usize> out{0};
    for (usize p = 0; p < with.size(); ++p) {
        const usize first = static_cast<usize>(adapter.FirstNode(p));
        const usize bones = adapter.Pieces()[p].model.skeleton.bones.size();
        for (usize n = p > 0 ? first - 1 : first; with[p] && n < first + bones; ++n)
            out.push_back(n);
    }
    return out;
}

/// The document's clip of sequence @p s: the rest first, then the others in order.
u32 ClipOf(const OwModelAdapter& adapter, i32 s) {
    const i32 rest = adapter.RestSequence();
    return static_cast<u32>(s == rest ? 0 : rest >= 0 && s < rest ? s + 1 : s);
}

struct PoseMiss {
    f32 frames = 0.0f;   ///< Worst bone origin, in the document's units.
    f32 vertices = 0.0f; ///< Worst skinned vertex, of those no cloth bone moves.
    f32 cloth = 0.0f;    ///< The same of the others.
    usize matched = 0;   ///< Adapter vertices found in the document.
    usize total = 0;
};

PoseMiss ComparePose(OwModelAdapter& adapter, const wem::Document& document, i32 sequence, i32 ms) {
    PoseMiss miss;
    const rm::SequenceInfo info = adapter.GetSequences()[static_cast<usize>(sequence)];
    flakes::ClipRef play;
    play.sequence = sequence;
    play.timeMs = info.startMs + ms;
    play.elapsedMs = ms;
    play.loop = !info.nonLooping;
    const rm::FrameState pose = adapter.Evaluate(flakes::PoseRequest::OneClip(play));
    const rm::SkeletonData skeleton = adapter.GetSkeleton();

    const u32 index = ClipOf(adapter, sequence);
    REQUIRE(index < document.clips.size());
    REQUIRE(document.clips[index].name == (sequence == adapter.RestSequence() ? "Stand" : info.name));
    const wem::ClipPose clip(document, 0, index);
    REQUIRE_FALSE(clip.empty());
    std::vector<Matrix44f> frames, skinning;
    clip.framesAt(static_cast<f32>(ms) / 1000.0f, frames);
    clip.skinningAt(static_cast<f32>(ms) / 1000.0f, skinning);

    const wem::Model& model = document.models.front();
    const std::vector<usize> source = NodesOf(adapter);
    REQUIRE(model.nodes.size() >= source.size()); // Its points come after.
    for (u32 n = 0; n < source.size(); ++n) {
        const Matrix44f& a = pose.boneWorldMatrices[source[n]];
        miss.frames = std::max(miss.frames, Distance(Scaled({a.data[3][0], a.data[3][1], a.data[3][2]}),
                                                     {frames[n].data[3][0], frames[n].data[3][1], frames[n].data[3][2]}));
    }
    std::vector<u8> cloth(adapter.NodeCount(), 0);
    for (usize p = 0; p < adapter.Pieces().size(); ++p)
        for (usize b = 0; b < adapter.Pieces()[p].model.skeleton.bones.size(); ++b)
            cloth[static_cast<usize>(adapter.FirstNode(p)) + b] = adapter.Pieces()[p].model.skeleton.bones[b].cloth;

    const std::vector<rm::MeshData> meshes = adapter.GetMeshes();
    const std::vector<rm::SkinWeightData> skins = adapter.GetSkinWeights();
    const std::vector<usize> geosets = Exported(adapter);
    REQUIRE(model.meshes.size() == geosets.size());
    for (usize m = 0; m < geosets.size(); ++m) {
        const usize g = geosets[m];
        const wem::Mesh& mesh = model.meshes[m];
        const auto positions = mesh.attributes.get<Vector3f>(geom::names::kPosition, geom::Domain::Vertex);
        std::unordered_multimap<std::string, u32> at;
        for (u32 v = 0; v < positions.size(); ++v)
            at.emplace(Key(positions[v]), v);
        const auto& baked = meshes[g].baked;
        for (usize k = 0; k < baked.VertexCount(); ++k) {
            Vector3f v;
            std::memcpy(&v, baked.data.data() + k * baked.stride, sizeof(v));
            ++miss.total;
            const auto [first, last] = at.equal_range(Key(Scaled(v)));
            if (first == last)
                continue;
            ++miss.matched;
            Vector3f ours{0, 0, 0};
            bool onCloth = false;
            const rm::VertexInfluence& in = skins[g].influences[k];
            for (int lane = 0; lane < 4; ++lane) {
                if (!(in.weight[lane] > 0.0f))
                    continue;
                const usize n = static_cast<usize>(in.boneIdx[lane]);
                onCloth = onCloth || cloth[n];
                const Vector3f p = Point(skeleton.inverseBindMatrices[n] * pose.boneWorldMatrices[n], v);
                ours = {ours.x + p.x * in.weight[lane], ours.y + p.y * in.weight[lane], ours.z + p.z * in.weight[lane]};
            }
            f32 nearest = std::numeric_limits<f32>::max();
            for (auto it = first; it != last; ++it) {
                Vector3f theirs{0, 0, 0};
                for (const geom::Influence& influence : mesh.skin.forVertex(it->second)) {
                    const Vector3f p = Point(skinning[influence.bone], positions[it->second]);
                    theirs = {theirs.x + p.x * influence.weight, theirs.y + p.y * influence.weight,
                              theirs.z + p.z * influence.weight};
                }
                nearest = std::min(nearest, Distance(Scaled(ours), theirs));
            }
            f32& worst = onCloth ? miss.cloth : miss.vertices;
            worst = std::max(worst, nearest);
        }
    }
    return miss;
}

/// The rest and a few of the other clips, on a key and halfway to the next. A
/// hero stands about 100 units tall.
void CheckPoses(OwModelAdapter& adapter, const wem::Document& document, const char* what) {
    static_assert(kOwExportFps == 30, "the tolerances were measured at 30 fps");
    const auto table = adapter.GetSequences();
    std::vector<i32> clips{adapter.RestSequence()};
    for (i32 s = 5; s < static_cast<i32>(table.size()) && clips.size() < 5; s += static_cast<i32>(table.size() / 5))
        if (table[static_cast<usize>(s)].endMs - table[static_cast<usize>(s)].startMs > 300)
            clips.push_back(s);
    for (const i32 s : clips)
        for (const i32 ms : {200, 250}) {
            const PoseMiss miss = ComparePose(adapter, document, s, ms);
            std::printf("[ow-wem] %s '%s' %d ms: bones within %.4f, %zu of %zu vertices within %.4f, on cloth %.4f\n",
                        what, table[static_cast<usize>(s)].name.c_str(), ms, miss.frames, miss.matched, miss.total,
                        miss.vertices, miss.cloth);
            CHECK(miss.matched == miss.total);
            CHECK(miss.frames < (ms == 200 ? 0.05f : 1.0f));
            CHECK(miss.vertices < (ms == 200 ? 0.05f : 1.0f));
            // A blend of the bones that hold it has a shear a key does not.
            CHECK(miss.cloth < 3.0f);
        }
}

void CheckDocument(OwModelAdapter& adapter, const wem::Document& document, const char* what) {
    REQUIRE(document.models.size() == 1);
    const wem::Model& model = document.models.front();
    CHECK(document.defaultProfile == wem::ProfileId::Generic);
    CHECK(model.nodes.rig == wem::RigConvention::ExplicitBind);
    CHECK(model.nodes.nodes[0].name == "root");

    const std::vector<rm::MeshData> meshes = adapter.GetMeshes();
    const std::vector<rm::TextureData> textures = adapter.GetTextures();
    const std::vector<usize> geosets = Exported(adapter);
    REQUIRE(model.meshes.size() == geosets.size());
    const wem::ProfileMaterialSet* set = model.setFor(wem::ProfileId::Generic);
    REQUIRE(set);
    usize triangles = 0, drawn = 0;
    f32 worstSum = 0.0f;
    std::map<int, usize> kinds;
    usize onOther = 0, masks = 0, colours = 0;
    for (usize m = 0; m < geosets.size(); ++m) {
        const wem::Mesh& mesh = model.meshes[m];
        triangles += mesh.faceCount();
        drawn += meshes[geosets[m]].indices.size() / 3;
        for (u32 v = 0; v < mesh.vertexCount(); ++v) {
            f32 sum = 0.0f;
            for (const geom::Influence& influence : mesh.skin.forVertex(v))
                sum += influence.weight;
            worstSum = std::max(worstSum, std::fabs(sum - 1.0f));
        }
        REQUIRE(mesh.sections.size() == 1);
        const wem::MeshSection& section = mesh.sections.front();
        const OwSurfaceDesc& desc = adapter.SurfaceOf(geosets[m]).desc;
        CHECK(section.native.value(ow_marks::kKind, -1) == static_cast<i64>(desc.kind));
        ++kinds[static_cast<int>(desc.kind)];
        onOther += desc.maps[OwSurfaceDesc::kOcclusion].uvSet != 0;
        masks += desc.maps[OwSurfaceDesc::kEmission] && desc.emissionIsMask;
        colours += desc.maps[OwSurfaceDesc::kEmission] && !desc.emissionIsMask;
        const wem::Material& material =
            set->materials[set->slotBindings[section.materialSlot].byLook[set->defaultLook]];
        const wem::PbrDeferredBody* body = material.Common().pbr();
        REQUIRE(body);
        // Glass that darkens nothing is what is painted on it, the shadow of an eyelid.
        const OwModelAdapter::GeosetMaps maps = adapter.MapsOf(geosets[m]);
        const bool paint = desc.kind == OwSurfaceDesc::Kind::Glass && desc.glass.thickness == 0.0f &&
                           maps[OwSurfaceDesc::kGlassPaint] >= 0;
        const i32 base = maps[paint ? OwSurfaceDesc::kGlassPaint : OwSurfaceDesc::kBaseColor];
        const wem::TextureInput* input = body->find(wem::PbrSlot::BaseColor);
        REQUIRE((input != nullptr) == (base >= 0));
        if (input)
            CHECK(document.textures[input->texture].path == textures[static_cast<usize>(base)].sharedKey);
    }
    std::printf("[ow-wem] %s: %zu meshes, %zu of %zu triangles, weights within %.1e, %zu nodes, %zu materials, "
                "%zu textures, %zu clips; kinds",
                what, geosets.size(), triangles, drawn, worstSum, static_cast<usize>(model.nodes.size()), set->materials.size(),
                document.textures.size(), document.clips.size());
    for (const auto& [kind, count] : kinds)
        std::printf(" %d:%zu", kind, count);
    std::printf("; occlusion elsewhere %zu, emission masks %zu, colours %zu\n", onOther, masks, colours);
    // The builder drops triangles without area.
    CHECK(triangles <= drawn);
    CHECK(triangles * 1000 > drawn * 995);
    CHECK(worstSum < 1e-3f);
    for (const wem::TextureRef& ref : document.textures)
        CHECK(OwIsTexturePath(ref.path));

    const auto table = adapter.GetSequences();
    CHECK(document.clips.size() == (adapter.Animation() ? table.size() : 0u));
    if (!document.clips.empty())
        CHECK(document.clips.front().name == "Stand");
    // The points every hero has.
    for (const char* point : {"Head", "Chest", "Overhead", "Hand Left", "Hand Right"}) {
        INFO(point);
        CHECK(std::any_of(model.nodes.nodes.begin(), model.nodes.nodes.end(), [&](const wem::Node& node) {
            return node.kind == wem::NodeKind::Attachment && node.name == point;
        }));
    }

    const wem::Diagnostics validation = wem::Validate(document, wem::ValidateLevel::Profile);
    for (const wem::Diagnostic& entry : validation.all())
        if (entry.severity == wem::Severity::Error)
            std::printf("[ow-wem] %s: validate: %s\n", what, entry.message.c_str());
    CHECK_FALSE(validation.hasErrors());
}

WemExportResult Export(OwModelAdapter& adapter, Install& install, const char* what) {
    REQUIRE(CanExportModelToWem(adapter));
    const Clock clock;
    WemExportResult exported = ExportModelToWem(adapter, &install.reader, {});
    REQUIRE(exported.ok());
    CHECK(exported.formatId == "ow");
    usize bytes = 0;
    for (const wem::Clip& clip : exported.document->clips)
        for (const wem::SubTrackContainer& container : clip.containers)
            for (const wem::SubTrack& track : container.subTracks)
                bytes += track.values.size() + track.times.size() * sizeof(f32);
    std::printf("[ow-wem] %s: exported in %.0f ms, clips %.1f MB\n", what, clock.Ms(), bytes / 1048576.0);
    for (const wem::Diagnostic& entry : exported.diagnostics.all())
        std::printf("[ow-wem] %s: %s\n", what, entry.message.c_str());
    return exported;
}

void CheckHero(owm::Guid hero, const char* what) {
    Install install;
    const auto adapter = install.Open(hero);
    const WemExportResult exported = Export(*adapter, install, what);
    CheckDocument(*adapter, *exported.document, what);
    CheckPoses(*adapter, *exported.document, what);
}

struct Rgba {
    f32 v[4];
};

/// A storage map's largest mip.
struct Map {
    tx::Texture texture;
    Rgba at(u32 x, u32 y) const {
        const u8* t = texture.mipData(0).data() + (static_cast<usize>(y) * texture.width() + x) * 4;
        return {t[0] / 255.0f, t[1] / 255.0f, t[2] / 255.0f, t[3] / 255.0f};
    }
    /// This map, filtered, under texel (@p x, @p y) of @p other.
    Rgba over(u32 x, u32 y, const tx::Texture& other) const {
        const u32 w = texture.width(), h = texture.height();
        const f32 u = (x + 0.5f) * w / other.width() - 0.5f + w, v = (y + 0.5f) * h / other.height() - 0.5f + h;
        const u32 i = static_cast<u32>(u), j = static_cast<u32>(v);
        const f32 a = u - i, b = v - j;
        Rgba out;
        for (int c = 0; c < 4; ++c)
            out.v[c] = (at(i % w, j % h).v[c] * (1 - a) + at((i + 1) % w, j % h).v[c] * a) * (1 - b) +
                       (at(i % w, (j + 1) % h).v[c] * (1 - a) + at((i + 1) % w, (j + 1) % h).v[c] * a) * b;
        return out;
    }
};

f32 Linear(f32 c) {
    return c <= 0.04045f ? c / 12.92f : std::pow((c + 0.055f) / 1.055f, 2.4f);
}

f32 Encoded(f32 c) {
    c = std::min(c, 1.0f);
    return c <= 0.0031308f ? c * 12.92f : 1.055f * std::pow(c, 1.0f / 2.4f) - 0.055f;
}

Map ReadMap(FileContentProvider& reader, const std::string& path) {
    const auto bundle = OwReadTexture(reader, path);
    REQUIRE(bundle);
    auto texture = OwDecodeTexture(*bundle);
    REQUIRE(texture);
    texture->format(tx::PixelFormat::RGBA8);
    return {std::move(*texture)};
}

} // namespace

TEST_CASE("Tracer exports to WEM as she is drawn", "[ow][install]") {
    CheckHero(kTracer, "Tracer");
}

TEST_CASE("Mercy exports to WEM with what she carries", "[ow][install]") {
    CheckHero(kMercy, "Mercy");
}

TEST_CASE("Reinhardt exports to WEM as he is drawn", "[ow][install]") {
    CheckHero(kReinhardt, "Reinhardt");
}

TEST_CASE("Kiriko exports to WEM with the props her clips use", "[ow][install]") {
    CheckHero(kKiriko, "Kiriko");
}

TEST_CASE("A part that is hidden is not exported", "[ow][install]") {
    Install install;
    const auto mercy = install.Open(kMercy);
    const usize nodes = NodesOf(*mercy).size(), meshes = Exported(*mercy).size();
    for (usize p = 0; p < mercy->Parts().size(); ++p)
        if (mercy->Parts()[p].piece != 0)
            mercy->SetPartShown(p, false);
    wem::Document document;
    wem::Diagnostics diagnostics;
    REQUIRE(ExportOwToWem(*mercy, {.physics = false}, document, diagnostics));
    CHECK(document.models.front().meshes.size() < meshes);
    const auto& exported = document.models.front().nodes.nodes;
    const auto bones = static_cast<usize>(std::count_if(exported.begin(), exported.end(), [](const wem::Node& node) {
        return node.kind == wem::NodeKind::Bone;
    }));
    CHECK(bones < nodes);
    CHECK(bones == NodesOf(*mercy).size());
}

TEST_CASE("Overwatch's cloth is simulated into the clips when asked", "[ow][install]") {
    Install install;
    const auto mercy = install.Open(kMercy);
    if (!mercy->HasCloth())
        SKIP("built without physics");
    wem::Document held, simulated;
    wem::Diagnostics diagnostics;
    REQUIRE(ExportOwToWem(*mercy, {.physics = false}, held, diagnostics));
    const Clock clock;
    REQUIRE(ExportOwToWem(*mercy, {.physics = true}, simulated, diagnostics));
    const double ms = clock.Ms();
    REQUIRE(simulated.clips.size() == held.clips.size());
    const wem::Model& model = simulated.models.front();
    const auto& bones = mercy->Pieces()[0].model.skeleton.bones;
    f32 most = 0.0f, others = 0.0f, seam = 0.0f;
    usize loops = 0;
    for (u32 c = 0; c < simulated.clips.size(); c += 7) {
        const wem::ClipPose a(held, 0, c), b(simulated, 0, c);
        std::vector<Matrix44f> before, after, start, end;
        const f32 length = simulated.clips[c].duration;
        a.framesAt(length * 0.5f, before);
        b.framesAt(length * 0.5f, after);
        b.framesAt(0.0f, start);
        b.framesAt(length, end);
        const auto apart = [](const Matrix44f& p, const Matrix44f& q) {
            return Distance({p.data[3][0], p.data[3][1], p.data[3][2]}, {q.data[3][0], q.data[3][1], q.data[3][2]});
        };
        // A clip is a loop when her body ends where it began.
        f32 body = 0.0f, cloth = 0.0f;
        for (usize n = 1; n <= bones.size(); ++n) {
            f32& worst = bones[n - 1].cloth ? cloth : body;
            worst = std::max(worst, apart(start[n], end[n]));
        }
        if (body < 0.5f) {
            ++loops;
            seam = std::max(seam, cloth);
        }
        for (usize n = 1; n <= bones.size(); ++n) {
            f32& worst = bones[n - 1].cloth ? most : others;
            worst = std::max(worst, apart(before[n], after[n]));
        }
    }
    std::printf("[ow-wem] Mercy's cloth: %zu clips in %.0f ms, at most %.2f from where it is held, the others %.4f; "
                "over the seam of %zu loops %.2f; %u nodes\n",
                simulated.clips.size(), ms, most, others, loops, seam, model.nodes.size());
    CHECK(most > 1.0f);
    CHECK(most < 90.0f); // The hem of her coat swung right over: it stays on her.
    CHECK(loops > 5);
    CHECK(seam < 1.0f);
    CHECK(others < 0.01f);
    CHECK_FALSE(wem::Validate(simulated, wem::ValidateLevel::Profile).hasErrors());
}

TEST_CASE("Overwatch's maps are restated as the slots mean them", "[ow][install]") {
    Install install;
    const auto tracer = install.Open(kTracer);
    wem::Diagnostics diagnostics;
    for (const bool forWc3 : {false, true}) {
        wem::Document document;
        REQUIRE(ExportOwToWem(*tracer, {.physics = false}, document, diagnostics));
        const wem::Document before = document;
        std::map<std::string, u32> made;
        usize sums = 0;
        const Clock clock;
        const OwPlaceMap place = [&](const OwMadeMap& map) -> u32 {
            CHECK_FALSE(made.contains(map.recipe)); // Asked once each.
            auto pixels = map.pixels();
            REQUIRE(pixels);
            const u32 index = static_cast<u32>(document.textures.size());
            made.emplace(map.recipe, index);
            wem::TextureRef ref;
            ref.path = map.stem + ".png";
            document.textures.push_back(std::move(ref));
            // Against the game's, at a grid of texels: ow_material.slang's reading.
            const usize bar = map.recipe.find('|');
            const std::string from = map.recipe.substr(bar + 1, map.recipe.find('|', bar + 1) - bar - 1);
            if (from.starts_with("flat"))
                return index;
            const Map game = ReadMap(install.reader, from);
            const Map ours{std::move(*pixels)};
            // One made without a packed map is made of the occlusion alone.
            if (ours.texture.width() != game.texture.width() || ours.texture.height() != game.texture.height() ||
                map.recipe.find("|bare") != std::string::npos)
                return index;
            // Skin has a second colour, the recipe's fourth part, added to its first.
            std::optional<Map> added;
            if (const usize last = map.recipe.rfind('|');
                map.holds == OwMadeMap::Holds::Color && std::count(map.recipe.begin(), map.recipe.end(), '|') == 3) {
                added = ReadMap(install.reader, map.recipe.substr(last + 1));
                ++sums;
            }
            f32 worst = 0.0f;
            for (u32 y = 3; y < game.texture.height(); y += 61)
                for (u32 x = 5; x < game.texture.width(); x += 59) {
                    const Rgba s = game.at(x, y), m = ours.at(x, y);
                    if (map.holds == OwMadeMap::Holds::Normal) {
                        const f32 k = 2.0f / (1.0f + 31.875f * s.v[2]);
                        const f32 px = (s.v[0] - 128.0f / 255.0f) * k, py = (s.v[1] - 128.0f / 255.0f) * k;
                        const f32 z = 2.0f / (1.0f + px * px + py * py);
                        const f32 n[3] = {px * z, py * z, z - 1.0f}; // Green up the image for every target.
                        for (int c = 0; c < 3; ++c)
                            worst = std::max(worst, std::fabs(m.v[c] * 2.0f - 1.0f - n[c]));
                    } else if (map.holds == OwMadeMap::Holds::Orm) {
                        const f32 metal = std::max(2.0f * s.v[0] - 1.0f, 0.0f);
                        worst = std::max(worst, std::fabs(m.v[1] - ((1.0f - s.v[1]) * 0.985f + 0.015f)));
                        worst = std::max(worst, std::fabs(m.v[2] - metal * metal));
                        worst = std::max(worst, m.v[3]);
                    } else if (map.holds == OwMadeMap::Holds::Color) {
                        const Rgba more = added ? added->over(x, y, game.texture) : Rgba{};
                        for (int c = 0; c < 3; ++c) {
                            const f32 want = added ? Encoded(Linear(s.v[c]) + Linear(more.v[c])) : s.v[c];
                            worst = std::max(worst, std::fabs(m.v[c] - want));
                        }
                    }
                }
            INFO(map.recipe);
            CHECK(worst < 0.01f);
            return index;
        };
        const u32 count = RestateOwMaps(document, wem::ProfileId::Generic, {.forWc3 = forWc3}, &install.reader, place, diagnostics);
        std::printf("[ow-maps] Tracer%s: %u maps in %.0f ms\n", forWc3 ? " for Warcraft III" : "", count, clock.Ms());
        CHECK(count == made.size());
        CHECK(count > 0);
        CHECK(sums > 0);
        // What it does not restate stands as it was.
        const wem::ProfileMaterialSet* was = before.models.front().setFor(wem::ProfileId::Generic);
        const wem::ProfileMaterialSet* is = document.models.front().setFor(wem::ProfileId::Generic);
        for (usize m = 0; m < was->materials.size(); ++m) {
            const wem::PbrDeferredBody* a = was->materials[m].Common().pbr();
            const wem::PbrDeferredBody* b = is->materials[m].Common().pbr();
            for (const wem::PbrSlot slot : {wem::PbrSlot::Normal, wem::PbrSlot::Orm}) {
                if (a->find(slot))
                    CHECK(b->find(slot)->texture >= before.textures.size());
            }
        }
        // Again, there is nothing left of the game's to restate.
        if (!forWc3)
            CHECK(RestateOwMaps(document, wem::ProfileId::Generic, {}, &install.reader,
                                [](const OwMadeMap&) -> u32 { return wem::kInvalidIndex; }, diagnostics) == 0);
    }
}

// Newer hair has its colour on one UV set and its opacity, the same map's alpha,
// on the next, where no slot can say it is.
TEST_CASE("Overwatch's hair keeps an opacity laid out on its own", "[ow][install]") {
    Install install;
    const auto hero = install.Open(kVendetta);
    wem::Diagnostics diagnostics;
    wem::Document document;
    REQUIRE(ExportOwToWem(*hero, {.physics = false}, document, diagnostics));
    const wem::Document before = document;
    std::map<u32, Map> made;
    const Clock clock;
    const OwPlaceMap place = [&](const OwMadeMap& map) -> u32 {
        const u32 index = static_cast<u32>(document.textures.size());
        auto pixels = map.pixels();
        REQUIRE(pixels);
        if (map.holds == OwMadeMap::Holds::Color)
            made.emplace(index, Map{std::move(*pixels)});
        document.textures.emplace_back().path = map.stem + ".png";
        return index;
    };
    RestateOwMaps(document, wem::ProfileId::Generic, {}, &install.reader, place, diagnostics);
    const double ms = clock.Ms();

    const auto baseOf = [](const wem::Document& d, u32 slot) {
        const wem::ProfileMaterialSet* set = d.models.front().setFor(wem::ProfileId::Generic);
        const wem::Material& material = set->materials[set->slotBindings[slot].byLook[0]];
        CHECK(material.Common().blend == wem::BlendMode::AlphaKey);
        return material.Common().pbr()->find(wem::PbrSlot::BaseColor)->texture;
    };
    const auto alphaAt = [](const Map& map, const Vector2f& uv) {
        const auto texel = [](f32 at, u32 size) {
            return std::min(static_cast<u32>((at - std::floor(at)) * size), size - 1);
        };
        return map.at(texel(uv.x, map.texture.width()), texel(uv.y, map.texture.height())).v[3];
    };
    usize triangles = 0, same = 0, thinner = 0, unlike = 0;
    for (const wem::Mesh& mesh : before.models.front().meshes) {
        if (mesh.sections.front().native.value(ow_marks::kOpacity) != 2)
            continue;
        const u32 slot = mesh.sections.front().materialSlot;
        const Map game = ReadMap(install.reader, before.textures[baseOf(before, slot)].path);
        const auto ours = made.find(baseOf(document, slot));
        REQUIRE(ours != made.end());
        geom::RenderMeshDesc desc;
        desc.attributes = {{geom::names::uv(0), utils::AttributeClass::UV},
                           {geom::names::uv(1), utils::AttributeClass::UV}};
        const geom::RenderMesh view = geom::BuildRenderMesh(mesh, desc);
        REQUIRE(view.vertices.vertex_stride == 16);
        for (usize i = 0; i + 2 < view.indices.size(); i += 3, ++triangles) {
            Vector2f middle[2]{};
            for (usize c = 0; c < 3; ++c) {
                Vector2f uvs[2];
                std::memcpy(uvs, view.vertices.data.data() + usize(view.indices[i + c]) * 16, 16);
                for (int set = 0; set < 2; ++set)
                    middle[set] = {middle[set].x + uvs[set].x / 3, middle[set].y + uvs[set].y / 3};
            }
            const f32 want = alphaAt(game, middle[1]), is = alphaAt(ours->second, middle[0]);
            same += std::fabs(is - want) < 0.15f;
            thinner += is < want - 0.15f;
            unlike += std::fabs(alphaAt(game, middle[0]) - want) >= 0.15f;
        }
    }
    std::printf("[ow-maps] Vendetta's hair: %zu triangles, %zu as the game's, %zu thinner; by the colour's UVs %zu would "
                "be wrong; %.0f ms\n",
                triangles, same, thinner, unlike, ms);
    CHECK(triangles > 1000);
    CHECK(same * 10 > triangles * 8);
    CHECK(thinner * 50 < triangles);
    CHECK(unlike * 3 > triangles);
}

TEST_CASE("Overwatch's rims go into the colour and one fresnel", "[ow][install]") {
    Install install;
    const auto zomnic = install.Open(0x02E0000000000175ull); // The Halloween one: orange at every edge.
    using Rims = OwRestating::Rims;
    std::map<Rims, f32> red;
    for (const Rims rims : {Rims::LeftOut, Rims::InColor, Rims::WithEdge}) {
        wem::Diagnostics diagnostics;
        wem::Document document;
        REQUIRE(ExportOwToWem(*zomnic, {.physics = false}, document, diagnostics));
        std::map<u32, flakes::BakedTexture> baked;
        flakes::BakeOverwatchMaps(document, &install.reader, baked, {.reflectance = true, .rims = rims, .maxSize = 256},
                                  diagnostics);
        usize edges = 0;
        f64 sum = 0.0, count = 0.0;
        for (const wem::Material& material : document.models.front().setFor(wem::ProfileId::Generic)->materials) {
            const wem::CommonMaterial& common = material.Common();
            if (const wem::MaterialFeature* edge = common.feature(wem::FeatureKind::Fresnel)) {
                ++edges;
                CHECK(edge->layer == wem::kWholeMaterial);
                CHECK(edge->fresnel()->outMax > 0.0f);
                CHECK(edge->fresnel()->outMax <= 1.0f);
                CHECK(edge->fresnel()->color.x > edge->fresnel()->color.y);
            }
            const wem::TextureInput* base = common.pbr()->find(wem::PbrSlot::BaseColor);
            if (!base || !baked.contains(base->texture))
                continue;
            const auto texels = std::as_const(baked.at(base->texture).texture).mipData(0);
            for (usize i = 0; i + 3 < texels.size(); i += 4, count += 1.0)
                sum += texels[i] - texels[i + 2];
        }
        CHECK(edges == (rims == Rims::WithEdge ? 1u : 0u));
        red[rims] = static_cast<f32>(sum / std::max(count, 1.0));
    }
    // The more of the rim the colour holds, the redder it is.
    CHECK(red[Rims::InColor] > red[Rims::WithEdge]);
    CHECK(red[Rims::WithEdge] > red[Rims::LeftOut]);
}

TEST_CASE("A colour's work is the same as text", "[ow]") {
    CHECK(OwColorWorkText({}).empty());
    CHECK_FALSE(OwColorWorkOfText(""));
    CHECK_FALSE(OwColorWorkOfText("overlay|a|b"));
    OwColorWork work;
    work.does = OwColorWork::Does::Overlay;
    work.maps[1] = {.path = "a/b.txtr", .scale = {4.0f, -1.0f}, .offset = {0.1f, 0.0f}, .apart = true};
    work.numbers = {1.0f, 0.3f, -2.5e-7f, 0.0f};
    const std::string text = OwColorWorkText(work);
    const OwColorWork read = OwColorWorkOfText(text);
    CHECK(read.does == work.does);
    CHECK(read.maps[0].path.empty());
    CHECK(read.maps[1].path == work.maps[1].path);
    CHECK(read.maps[1].scale.x == 4.0f);
    CHECK(read.maps[1].offset.x == 0.1f);
    CHECK(read.maps[1].apart);
    CHECK(read.numbers == work.numbers);
    CHECK_FALSE(OwColorWorkOfText(text + "x"));
}

namespace {

/// A model's document with its maps made, and what each material's colour was and is.
struct Worked {
    struct Colors {
        std::string name;
        std::string work; ///< The first word of it.
        Vector3f before{}, after{}; ///< The mean, as stored.
        wem::BlendMode blend = wem::BlendMode::Opaque;
    };
    wem::Document document;
    std::vector<Colors> materials;

    Worked(Install& install, const OwModelAdapter& adapter, const char* what) {
        wem::Diagnostics diagnostics;
        OwModelAdapter& source = const_cast<OwModelAdapter&>(adapter);
        REQUIRE(ExportOwToWem(source, {.physics = false}, document, diagnostics));
        CHECK_FALSE(wem::Validate(document, wem::ValidateLevel::Profile).hasErrors());
        const wem::ProfileMaterialSet& set = *document.models.front().setFor(wem::ProfileId::Generic);
        materials.resize(set.materials.size());
        // The mean over the surface, not over the map: most of it may be of what is not worn.
        const auto mean = [&](u32 material, const wem::TextureInput& at, const Map& map) {
            Vector3f sum{};
            f32 area = 0.0f;
            for (const wem::Mesh& mesh : document.models.front().meshes) {
                geom::RenderMeshDesc desc;
                desc.attributes = {{geom::names::kPosition, utils::AttributeClass::Position},
                                   {geom::names::uv(at.uvSet), utils::AttributeClass::UV}};
                const geom::RenderMesh view = geom::BuildRenderMesh(mesh, desc);
                struct Corner {
                    Vector3f position;
                    Vector2f uv;
                };
                if (view.vertices.vertex_stride != sizeof(Corner) || set.slotBindings[mesh.sections.front().materialSlot].byLook[0] != material)
                    continue;
                for (usize i = 0; i + 2 < view.indices.size(); i += 3) {
                    Corner c[3];
                    for (usize k = 0; k < 3; ++k)
                        std::memcpy(&c[k], view.vertices.data.data() + usize(view.indices[i + k]) * sizeof(Corner), sizeof(Corner));
                    const Vector3f p = c[1].position - c[0].position, q = c[2].position - c[0].position;
                    const f32 size = std::hypot(p.y * q.z - p.z * q.y, p.z * q.x - p.x * q.z, p.x * q.y - p.y * q.x);
                    const auto place = [&](f32 a, f32 b2, f32 d, int axis, u32 texels) {
                        const f32 u = (a + b2 + d) / 3.0f * at.uvTransform.m[axis][axis] + at.uvTransform.m[axis][2];
                        return std::min(static_cast<u32>((u - std::floor(u)) * texels), texels - 1);
                    };
                    const Rgba texel = map.at(place(c[0].uv.x, c[1].uv.x, c[2].uv.x, 0, map.texture.width()),
                                              place(c[0].uv.y, c[1].uv.y, c[2].uv.y, 1, map.texture.height()));
                    sum = {sum.x + texel.v[0] * 255.0f * size, sum.y + texel.v[1] * 255.0f * size, sum.z + texel.v[2] * 255.0f * size};
                    area += size;
                }
            }
            return area > 0.0f ? Vector3f{sum.x / area, sum.y / area, sum.z / area} : sum;
        };
        const auto baseOf = [&](usize m) { return set.materials[m].Common().pbr()->find(wem::PbrSlot::BaseColor); };
        for (usize m = 0; m < materials.size(); ++m) {
            materials[m].name = set.materials[m].name;
            materials[m].blend = set.materials[m].Common().blend;
            if (const wem::TextureInput* base = baseOf(m))
                materials[m].before = mean(static_cast<u32>(m), *base, ReadMap(install.reader, document.textures[base->texture].path));
        }
        for (const wem::Mesh& mesh : document.models.front().meshes)
            for (const wem::MeshSection& section : mesh.sections) {
                const std::string text = section.native.text(ow_marks::kWork);
                materials[set.slotBindings[section.materialSlot].byLook[0]].work = text.substr(0, text.find('|'));
            }
        std::map<u32, flakes::BakedTexture> baked;
        flakes::BakeOverwatchMaps(document, &install.reader, baked, {}, diagnostics);
        for (const wem::Diagnostic& entry : diagnostics.all())
            CHECK(entry.code != wem::DiagCode::TextureUnresolved);
        for (usize m = 0; m < materials.size(); ++m) {
            const wem::TextureInput* base = baseOf(m);
            materials[m].after = !base                          ? Vector3f{}
                                 : baked.contains(base->texture) ? mean(static_cast<u32>(m), *base, Map{baked.at(base->texture).texture})
                                                                 : materials[m].before;
            const Colors& c = materials[m];
            std::printf("[ow-work] %s: %s, %s, %.0f %.0f %.0f -> %.0f %.0f %.0f\n", what, c.name.c_str(),
                        c.work.empty() ? "plain" : c.work.c_str(), c.before.x, c.before.y, c.before.z, c.after.x,
                        c.after.y, c.after.z);
        }
    }
    const Colors* With(std::string_view work) const {
        const auto at = std::ranges::find(materials, work, &Colors::work);
        return at == materials.end() ? nullptr : &*at;
    }
};

} // namespace

// What a hero or a wall has over its plain maps has no slot in any format.
TEST_CASE("What lies over Overwatch's maps goes into their colour", "[ow][install]") {
    Install install;
    SECTION("dyes") {
        const auto bot = install.Open(0x0D00000000013B9Aull);
        const Worked worked(install, *bot, "a training bot");
        const Worked::Colors* dyed = worked.With("dyes");
        REQUIRE(dyed);
        CHECK(dyed->after.y > dyed->before.y + 10.0f);
    }
    SECTION("a team's colours") {
        const auto dva = install.Open(0x0A50000000001D40ull);
        const Worked worked(install, *dva, "D.Va for a team");
        CHECK(std::ranges::any_of(worked.materials, [](const Worked::Colors& c) { return c.work == "team" || c.work == "palette"; }));
    }
    SECTION("the colours of a team of the League") {
        const auto bastion = install.Open(0x0A50000000004D65ull);
        const Worked worked(install, *bastion, "Bastion for Atlanta");
        CHECK(std::ranges::any_of(worked.materials, [](const Worked::Colors& c) { return c.work == "team" || c.work == "palette"; }));
    }
    SECTION("the room behind a window") {
        const auto window = install.Open(0x0D0000000001B34Bull);
        const Worked worked(install, *window, "a window");
        REQUIRE(worked.With("room"));
    }
    SECTION("a glow card is light alone") {
        const auto card = install.Open(0x0D00000000005B39ull);
        const Worked worked(install, *card, "a glow card");
        CHECK(std::ranges::any_of(worked.materials, [](const Worked::Colors& c) { return c.blend == wem::BlendMode::Additive; }));
    }
}

TEST_CASE("Overwatch's painted layers are two meshes", "[ow][install]") {
    Install install;
    const auto wall = install.Open(0x0D0000000001EE87ull);
    const Worked worked(install, *wall, "a wall");
    usize wanted = 0, faces = 0, over = 0;
    const auto meshes = wall->GetMeshes();
    for (usize g = 0; g < meshes.size(); ++g)
        wanted += wall->Shown(g) ? meshes[g].indices.size() / 3 : 0;
    for (const wem::Mesh& mesh : worked.document.models.front().meshes) {
        faces += mesh.faceCount();
        over += mesh.name.ends_with("_over") ? mesh.faceCount() : 0;
    }
    std::printf("[ow-work] a wall: %zu triangles, %zu of the upper layer, %zu in the game's\n", faces, over, wanted);
    CHECK(over > 0);
    CHECK(over < faces);
    CHECK(faces <= wanted);
    CHECK(faces * 100 >= wanted * 98); // Those without an area are left out.
}

TEST_CASE("Overwatch's maps are written as a Warcraft III export writes them", "[ow][install]") {
    Install install;
    const auto mercy = install.Open(kMercy); // Her feathers have no colour but their glow.
    wem::Diagnostics diagnostics;
    wem::Document document;
    REQUIRE(ExportOwToWem(*mercy, {.physics = false}, document, diagnostics));
    std::map<u32, flakes::BakedTexture> baked;
    flakes::BakeOverwatchMaps(document, &install.reader, baked, {.forWc3 = true}, diagnostics);
    // The smallest of each container: a colour, a normal and an ORM.
    std::map<tx::PixelFormat, const flakes::BakedTexture*> each;
    for (const auto& [index, map] : baked) {
        const flakes::BakedTexture*& kept = each[map.format];
        if (!kept || map.texture.width() * map.texture.height() < kept->texture.width() * kept->texture.height())
            kept = &map;
    }
    CHECK(each.size() >= 2);
    CHECK(each.contains(tx::PixelFormat::BC5));
    for (const auto& [format, map] : each) {
        const flakes::EncodedTexture written = flakes::EncodeBaked(*map);
        INFO(written.problem);
        CHECK(written);
    }
    // Every material has a colour, and no team colour at any size of its maps.
    usize packed = 0;
    for (const wem::Material& material : document.models.front().setFor(wem::ProfileId::Generic)->materials) {
        const wem::PbrDeferredBody& body = *material.Common().pbr();
        INFO(material.name);
        CHECK(body.find(wem::PbrSlot::BaseColor));
        const wem::TextureInput* orm = body.find(wem::PbrSlot::Orm);
        if (!orm)
            continue;
        const flakes::EncodedTexture written = flakes::EncodeBaked(baked.at(orm->texture));
        REQUIRE(written);
        auto read = tx::dds::Parser().parse(written.bytes);
        REQUIRE(read);
        read->format(tx::PixelFormat::RGBA8);
        for (u32 mip = 0; mip < read->mipCount(); ++mip) {
            const std::span<const u8> texels = std::as_const(*read).mipData(mip);
            u8 most = 0;
            for (usize i = 3; i < texels.size(); i += 4)
                most = std::max(most, texels[i]);
            CHECK(most == 0);
        }
        ++packed;
    }
    CHECK(packed > 0);
}

TEST_CASE("An Overwatch hero exports to glTF with its maps", "[ow][install]") {
    Install install;
    const auto tracer = install.Open(kTracer);
    TempDir temp;
    flakes::GltfExportRequest request;
    request.subject = {tracer.get(), &install.reader, temp.path / "tracer.glb", "tracer"};
    const Clock clock;
    const flakes::GltfExportReport report = flakes::ExportModelAsGltf(request);
    INFO(report.error);
    REQUIRE(report.ok);
    std::printf("[ow-gltf] Tracer: %.1f MB in %.0f ms, %u texture(s), %u failed\n",
                fs::file_size(temp.path / "tracer.glb") / 1048576.0, clock.Ms(), report.textures.exported,
                report.textures.failed);
    CHECK(report.textures.exported > 0);
    CHECK(report.textures.failed == 0);

    std::ifstream file(temp.path / "tracer.glb", std::ios::binary);
    const std::vector<u8> glb((std::istreambuf_iterator<char>(file)), std::istreambuf_iterator<char>());
    const auto parsed = ::whiteout::models::gltf::Parser::FromBytes(glb);
    REQUIRE(parsed.ok());
    usize packed = 0;
    for (const auto& material : parsed.asset->materials)
        packed += material.pbr.metallicRoughnessTexture.present();
    CHECK(parsed.asset->skins.size() == 1);
    CHECK(packed > 0);
    CHECK(parsed.asset->animations.size() == tracer->GetSequences().size());
}

TEST_CASE("A WEM of an Overwatch hero opens with maps Reforged reads", "[ow][install]") {
    Install install;
    const auto tracer = install.Open(kTracer);
    const WemExportResult exported = Export(*tracer, install, "Tracer");
    WemDocument parsed;
    parsed.document = *exported.document;
    parsed.document.clips.resize(1);
    parsed.name = "tracer";
    for (int open = 0; open < 2; ++open) {
        const Clock clock;
        const WemSourceResult opened = BuildWemSource(parsed, wem::ProfileId::Count, {}, &install.reader, nullptr);
        INFO(opened.error);
        REQUIRE(opened.source);
        std::printf("[ow-view] open %d in %.0f ms\n", open + 1, clock.Ms());
        for (const wem::Diagnostic& entry : opened.diagnostics.all())
            CHECK(entry.code != wem::DiagCode::TextureUnresolved);
        CHECK(opened.source->GetMeshes().size() == Exported(*tracer).size());
        usize restated = 0;
        for (const rm::TextureData& texture : opened.source->GetTextures())
            restated += texture.sharedKey.find("/embedded/") != std::string::npos;
        CHECK(restated > 0);
    }
}

// ============================================================================
// Diablo IV geometry through D4ModelAdapter (D4_SUPPORT_PLAN.md P3.8).
//
// Three actors the installed game ships — a monster, a weapon and a prop —
// opened by their storage names as the viewer opens them, and pinned: their
// geosets, vertices and triangles, their bounds, UV ranges and tangent signs.
// Also the facts the shading rests on (design §3.3, measured in P3.3):
//
//   - the basis: +X forward, +Z up, left at +Y, so the profile's source space
//     is Blizzard's and nothing is turned;
//   - the bind: the raw buffer is the rest pose, and every node's inverse
//     bind times its rest world is the identity;
//   - the bitangent the shader builds, tangent.w * cross(N, T), against dP/dv.
//
// And what the Fallen Shaman plays (P4.4-P4.6): its anim sets' clip list, the
// game's switch timing, poses that keep the bones' lengths, and root motion.
//
// `[install]`: reads the install through CASC (detected, or WHITEOUT_CASC_D4
// through the provider's records). Without one it skips, and skipped is not
// passed.
// ============================================================================

#include <catch2/catch_test_macros.hpp>
#include <catch2/matchers/catch_matchers_floating_point.hpp>

#include "io/d4/d4_animation.h"
#include "io/d4/d4_asset_cache.h"
#include "io/d4/d4_model_adapter.h"
#include "io/file_content_provider.h"
#include "renderer/animation/clip_playlist.h"
#include "whiteout/flakes/content_ref.h"
#include "whiteout/flakes/display.h"
#include "whiteout/flakes/pose_request.h"

#include <whiteout/sno/d4/animation.h>
#include <whiteout/sno/d4/appearance.h>
#include <whiteout/sno/d4/common.h>

#include <algorithm>
#include <cmath>
#include <cstdio>
#include <cstring>
#include <string>
#include <vector>

using namespace ::whiteout;
using ::whiteout::flakes::ContentRef;
using ::whiteout::flakes::ProductId;
using ::whiteout::flakes::usize;
using ::whiteout::flakes::io::D4AssetCache;
using ::whiteout::flakes::io::D4Animation;
using ::whiteout::flakes::io::D4ModelAdapter;
using ::whiteout::flakes::io::FileContentProvider;
namespace rm = ::whiteout::flakes::renderer::model;
using Catch::Matchers::WithinAbs;

namespace {

struct Measured {
    usize geosets = 0;
    usize shown = 0;
    usize vertices = 0;
    usize triangles = 0;
    usize tangentPlus = 0;
    usize tangentMinus = 0;
    f32 uMin = 1e9f, uMax = -1e9f, vMin = 1e9f, vMax = -1e9f;
    // Triangles whose w * cross(N, T) points along dP/dv, and against.
    usize bitangentAlong = 0;
    usize bitangentAgainst = 0;
    // Triangles wound counter-clockwise about their vertex normals, and not.
    usize ccw = 0;
    usize cw = 0;
};

struct BakedVertex {
    Vector3f position;
    Vector3f normal;
    Vector2f uv;
    Vector4f tangent;
    Vector2f uv1;
    std::array<u8, 4> color;
};
static_assert(sizeof(BakedVertex) == 60);

Vector3f Sub(const Vector3f& a, const Vector3f& b) {
    return {a.x - b.x, a.y - b.y, a.z - b.z};
}
Vector3f Cross(const Vector3f& a, const Vector3f& b) {
    return {a.y * b.z - a.z * b.y, a.z * b.x - a.x * b.z, a.x * b.y - a.y * b.x};
}
f32 Dot(const Vector3f& a, const Vector3f& b) {
    return a.x * b.x + a.y * b.y + a.z * b.z;
}

Measured Measure(D4ModelAdapter& adapter) {
    Measured m;
    const std::vector<rm::MeshData> meshes = adapter.GetMeshes();
    m.geosets = meshes.size();
    for (usize g = 0; g < adapter.Geosets().size(); ++g)
        m.shown += adapter.Geosets()[g].material >= 0 ? 1 : 0;
    for (const rm::MeshData& mesh : meshes) {
        REQUIRE(mesh.baked.Valid());
        REQUIRE(mesh.baked.stride == sizeof(BakedVertex));
        const usize n = mesh.baked.VertexCount();
        CHECK(n == mesh.positions.size());
        std::vector<BakedVertex> v(n);
        std::memcpy(v.data(), mesh.baked.data.data(), n * sizeof(BakedVertex));
        m.vertices += n;
        m.triangles += mesh.indices.size() / 3;
        for (const BakedVertex& x : v) {
            (x.tangent.w > 0.0f ? m.tangentPlus : m.tangentMinus)++;
            m.uMin = std::min(m.uMin, x.uv.x);
            m.uMax = std::max(m.uMax, x.uv.x);
            m.vMin = std::min(m.vMin, x.uv.y);
            m.vMax = std::max(m.vMax, x.uv.y);
        }
        for (usize i = 0; i + 3 <= mesh.indices.size(); i += 3) {
            const u32 a = mesh.indices[i], b = mesh.indices[i + 1], c = mesh.indices[i + 2];
            REQUIRE((a < n && b < n && c < n));
            const Vector3f e1 = Sub(v[b].position, v[a].position);
            const Vector3f e2 = Sub(v[c].position, v[a].position);
            const Vector3f face = Cross(e1, e2);
            const Vector3f vn{v[a].normal.x + v[b].normal.x + v[c].normal.x,
                              v[a].normal.y + v[b].normal.y + v[c].normal.y,
                              v[a].normal.z + v[b].normal.z + v[c].normal.z};
            const f32 facing = Dot(face, vn);
            if (facing != 0.0f)
                (facing > 0.0f ? m.ccw : m.cw)++;

            const f32 du1 = v[b].uv.x - v[a].uv.x, dv1 = v[b].uv.y - v[a].uv.y;
            const f32 du2 = v[c].uv.x - v[a].uv.x, dv2 = v[c].uv.y - v[a].uv.y;
            const f32 det = du1 * dv2 - du2 * dv1;
            if (std::fabs(det) < 1e-12f)
                continue;
            const Vector3f dPdv{(e2.x * du1 - e1.x * du2) / det, (e2.y * du1 - e1.y * du2) / det,
                                (e2.z * du1 - e1.z * du2) / det};
            const Vector3f t{v[a].tangent.x, v[a].tangent.y, v[a].tangent.z};
            const Vector3f bitangent = Cross(v[a].normal, t);
            (Dot(bitangent, dPdv) * v[a].tangent.w > 0.0f ? m.bitangentAlong : m.bitangentAgainst)++;
        }
    }
    return m;
}

// Every node's palette entry at rest: inverse bind times rest world.
f32 WorstBindPalette(D4ModelAdapter& adapter) {
    const rm::SkeletonData skeleton = adapter.GetSkeleton();
    const rm::FrameState pose = adapter.Evaluate(flakes::PoseRequest{});
    REQUIRE(pose.boneWorldMatrices.size() == static_cast<usize>(skeleton.nodeCount));
    f32 worst = 0.0f;
    for (i32 i = 0; i < skeleton.nodeCount; ++i) {
        const Matrix44f p = skeleton.inverseBindMatrices[static_cast<usize>(i)] *
                            pose.boneWorldMatrices[static_cast<usize>(i)];
        for (int r = 0; r < 4; ++r)
            for (int c = 0; c < 4; ++c)
                worst = std::max(worst, std::fabs(p.data[r][c] - (r == c ? 1.0f : 0.0f)));
    }
    return worst;
}

Vector3f Hardpoint(const D4ModelAdapter& adapter, const char* name) {
    const auto* hp = adapter.Appearance().skeleton.findHardpoint(sno::d4::hashLowerColon(name));
    REQUIRE(hp != nullptr);
    return hp->transform.translation;
}

void Print(const char* what, const Measured& m, const flakes::ModelBounds& b) {
    std::printf("[d4] %s: %zu geosets (%zu shown), %zu vertices, %zu triangles, tangent w +%zu -%zu, "
                "u [%.4f %.4f] v [%.4f %.4f], bitangent along dP/dv %zu against %zu, ccw %zu cw %zu, "
                "bounds (%.4f %.4f %.4f)-(%.4f %.4f %.4f)\n",
                what, m.geosets, m.shown, m.vertices, m.triangles, m.tangentPlus, m.tangentMinus, m.uMin,
                m.uMax, m.vMin, m.vMax, m.bitangentAlong, m.bitangentAgainst, m.ccw, m.cw, b.min.x, b.min.y,
                b.min.z, b.max.x, b.max.y, b.max.z);
}

void CheckBounds(const flakes::ModelBounds& b, Vector3f lo, Vector3f hi) {
    REQUIRE(b.valid);
    CHECK_THAT(b.min.x, WithinAbs(lo.x, 2e-3));
    CHECK_THAT(b.min.y, WithinAbs(lo.y, 2e-3));
    CHECK_THAT(b.min.z, WithinAbs(lo.z, 2e-3));
    CHECK_THAT(b.max.x, WithinAbs(hi.x, 2e-3));
    CHECK_THAT(b.max.y, WithinAbs(hi.y, 2e-3));
    CHECK_THAT(b.max.z, WithinAbs(hi.z, 2e-3));
}

} // namespace

TEST_CASE("Diablo IV actors open in the renderer's space", "[d4][install]") {
    FileContentProvider probe;
    const std::string root = probe.GamePath(ProductId::D4);
    if (root.empty())
        SKIP("no Diablo IV install found");
    FileContentProvider reader;
    reader.SetGame(ProductId::D4);
    reader.SetInstallPath(root);
    D4AssetCache cache(&reader);
    // Through the provider, as the viewer opens it: its CoreTOC sits at the
    // storage's root (`base:coretoc.dat`).
    REQUIRE(cache.Game() != nullptr);

    const auto open = [&](const char* path) {
        auto bytes = reader.ReadFile(path);
        REQUIRE(bytes);
        CHECK(::whiteout::flakes::io::LooksLikeD4(*bytes));
        auto adapter = D4ModelAdapter::Load(ContentRef::FromPath(path), cache);
        REQUIRE(adapter);
        return adapter;
    };

    // Blocks, not sections: a section would open the storage and the CoreTOC
    // again for each.
    {
        // The Fallen Shaman: skinned, its look 0 showing two of twenty meshes.
        auto adapter = open("base:meta\\Actor\\fallen_shaman.acr");
        const Measured m = Measure(*adapter);
        const auto bounds = adapter->GetBounds();
        Print("fallen_shaman", m, bounds);
        CHECK(m.geosets == 20);
        CHECK(m.shown == 2);
        CHECK(m.vertices == 28098);
        CHECK(m.triangles == 40524);
        CHECK(m.tangentPlus == 20907);
        CHECK(m.tangentMinus == 7191);
        CHECK_THAT(m.uMin, WithinAbs(0.0, 1e-3));
        CHECK_THAT(m.uMax, WithinAbs(1.998, 1e-3));
        CHECK_THAT(m.vMin, WithinAbs(0.0, 1e-3));
        CHECK_THAT(m.vMax, WithinAbs(1.0, 1e-3));
        // The shader's w * cross(N, T) runs against dP/dv: a normal map's
        // green is +y toward decreasing v.
        CHECK(m.bitangentAgainst > 99 * m.bitangentAlong);
        CHECK(m.ccw > 99 * m.cw);
        // The shown meshes: 2.5 units tall, the arms out along Y.
        CheckBounds(bounds, {-0.2896f, -1.1035f, 0.0050f}, {0.2268f, 1.1035f, 2.5022f});
        CHECK(adapter->NodeCount() == 97);
        CHECK(WorstBindPalette(*adapter) < 1e-4f);

        // Faces +X, left at +Y: the mouth ahead of the head, the left hand on
        // the left.
        CHECK(Hardpoint(*adapter, "HP_mouth").x > Hardpoint(*adapter, "HP_head").x + 0.1f);
        CHECK(Hardpoint(*adapter, "HP_leftHand").y > 0.5f);
        CHECK(Hardpoint(*adapter, "HP_rightHand").y < -0.5f);

        // Every binding resolves, and every vertex's weights add to one.
        for (const rm::SkinWeightData& sw : adapter->GetSkinWeights()) {
            for (const rm::VertexInfluence& inf : sw.influences) {
                f32 sum = 0.0f;
                for (int k = 0; k < 4; ++k) {
                    CHECK(inf.boneIdx[k] < static_cast<i32>(adapter->NodeCount()));
                    sum += inf.weight[k];
                }
                CHECK_THAT(sum, WithinAbs(1.0, 0.02));
            }
        }

        // The textures a drawn material binds, keyed by storage path; the
        // albedo has a binding somewhere.
        namespace d4r = flakes::renderer::profiles::diablo4;
        const auto textures = adapter->GetTextures();
        bool sawAlbedo = false;
        for (usize g = 0; g < adapter->Geosets().size(); ++g) {
            const D4ModelAdapter::MaterialEntry* entry = adapter->MaterialOf(g);
            if (!entry || entry->block.family == d4r::D4Family::NotDrawn)
                continue;
            for (const i32 t : entry->textures)
                if (t >= 0)
                    CHECK(textures[static_cast<usize>(t)].sharedKey.starts_with("base:"));
            const i32 albedo = entry->block.data.binding[d4r::kD4Albedo / 4][d4r::kD4Albedo % 4];
            sawAlbedo = sawAlbedo || (albedo >= 0 && entry->textures[static_cast<usize>(albedo)] >= 0);
        }
        CHECK(sawAlbedo);
    }

    {
        // sword_base01: boneless, lying along +X, with its weapon shell.
        auto adapter = open("base:meta\\Actor\\sword_base01.acr");
        const Measured m = Measure(*adapter);
        const auto bounds = adapter->GetBounds();
        Print("sword_base01", m, bounds);
        CHECK(m.geosets == 3);
        CHECK(m.shown == 2);
        CHECK(m.vertices == 1159);
        CHECK(m.triangles == 1564);
        CHECK(m.tangentPlus == 659);
        CHECK(m.tangentMinus == 500);
        CHECK_THAT(m.uMin, WithinAbs(0.0078, 1e-3));
        CHECK_THAT(m.uMax, WithinAbs(1.9922, 1e-3));
        CHECK_THAT(m.vMin, WithinAbs(0.0, 1e-3));
        CHECK_THAT(m.vMax, WithinAbs(1.0, 1e-3));
        CHECK(m.bitangentAlong == 0);
        CHECK(m.cw == 0);
        CheckBounds(bounds, {-0.3441f, -0.1909f, -0.0227f}, {1.0935f, 0.1909f, 0.0227f});
        CHECK(adapter->GetSkinWeights().empty());
    }

    {
        // Zakarum_Barrel_01: a prop, one mesh, every tangent unmirrored.
        auto adapter = open("base:meta\\Actor\\Zakarum_Barrel_01.acr");
        const Measured m = Measure(*adapter);
        const auto bounds = adapter->GetBounds();
        Print("Zakarum_Barrel_01", m, bounds);
        CHECK(m.geosets == 1);
        CHECK(m.shown == 1);
        CHECK(m.vertices == 2221);
        CHECK(m.triangles == 3058);
        CHECK(m.tangentPlus == 2221);
        CHECK(m.tangentMinus == 0);
        CHECK_THAT(m.uMin, WithinAbs(0.0, 1e-3));
        CHECK_THAT(m.uMax, WithinAbs(0.8892, 1e-3));
        CHECK_THAT(m.vMin, WithinAbs(0.1141, 1e-3));
        CHECK_THAT(m.vMax, WithinAbs(1.0, 1e-3));
        CHECK(m.bitangentAgainst > 99 * m.bitangentAlong);
        CHECK(m.ccw > 99 * m.cw);
        CheckBounds(bounds, {-0.3351f, -0.4007f, 0.0f}, {0.3769f, 0.3796f, 0.8720f});
    }
}

namespace {

i32 SequenceNamed(const std::vector<flakes::SequenceInfo>& seqs, const char* name) {
    for (usize i = 0; i < seqs.size(); ++i)
        if (seqs[i].name == name)
            return static_cast<i32>(i);
    return -1;
}

rm::FrameState PoseAt(const D4ModelAdapter& adapter, i32 sequence, i32 timeMs, i32 elapsedMs) {
    flakes::ClipRef clip;
    clip.sequence = sequence;
    clip.timeMs = timeMs;
    clip.elapsedMs = elapsedMs;
    return adapter.Evaluate(flakes::PoseRequest::OneClip(clip));
}

// The bones whose distance to their parent the pose changes by more than
// 0.1%, over the edges longer than 2 cm.
usize StretchedEdges(const D4ModelAdapter& adapter, const rm::FrameState& pose) {
    const auto& bones = adapter.Appearance().skeleton.bones;
    usize stretched = 0;
    for (usize b = 0; b < bones.size(); ++b) {
        if (bones[b].parent < 0 || bones[b].cloth)
            continue;
        const usize n = b + 1, p = static_cast<usize>(bones[b].parent) + 1;
        const auto length = [](const Matrix44f& a, const Matrix44f& c) {
            const f32 x = a.data[3][0] - c.data[3][0], y = a.data[3][1] - c.data[3][1], z = a.data[3][2] - c.data[3][2];
            return std::sqrt(x * x + y * y + z * z);
        };
        const f32 rest = length(adapter.RestWorld(n), adapter.RestWorld(p));
        if (rest <= 0.02f)
            continue;
        const f32 posed = length(pose.boneWorldMatrices[n], pose.boneWorldMatrices[p]);
        if (std::fabs(posed / rest - 1.0f) > 1e-3f) {
            ++stretched;
            UNSCOPED_INFO("bone " << b << " (parent " << bones[b].parent << ") rest " << rest << " posed " << posed);
        }
    }
    return stretched;
}

} // namespace

TEST_CASE("The viewer's blend curves are Diablo IV's", "[d4]") {
    using flakes::BlendCurve;
    for (const BlendCurve c : {BlendCurve::QuadraticInOut, BlendCurve::CubicInOut, BlendCurve::ExponentialInOut}) {
        for (int i = 0; i <= 32; ++i) {
            const f32 x = static_cast<f32>(i - 1) / 30.0f;
            INFO("curve " << static_cast<int>(c) << " x " << x);
            CHECK(flakes::renderer::animation::BlendCurveWeight(c, x) ==
                  sno::d4::blendCurveWeight(x, static_cast<i32>(c)));
        }
    }
}

TEST_CASE("Diablo IV actors play their anim sets", "[d4][install]") {
    FileContentProvider probe;
    const std::string root = probe.GamePath(ProductId::D4);
    if (root.empty())
        SKIP("no Diablo IV install found");
    FileContentProvider reader;
    reader.SetGame(ProductId::D4);
    reader.SetInstallPath(root);
    D4AssetCache cache(&reader);
    REQUIRE(cache.Game() != nullptr);

    auto adapter = D4ModelAdapter::Load(ContentRef::FromPath("base:meta\\Actor\\fallen_shaman.acr"), cache);
    REQUIRE(adapter);
    D4Animation* anim = adapter->Animation();
    REQUIRE(anim);
    const auto seqs = adapter->GetSequences();
    std::printf("[d4] fallen_shaman: %zu sequences\n", seqs.size());
    // Three sets, 89 entries; a power a set repeats is listed under its set.
    CHECK(seqs.size() == 89);
    const i32 walk = SequenceNamed(seqs, "AnimKey_Walk");
    const i32 cast = SequenceNamed(seqs, "fallen_shaman_elementalbolt");
    REQUIRE(walk >= 0);
    REQUIRE(cast >= 0);
    CHECK(SequenceNamed(seqs, "AnimKey_Dead_Pose (fallen_shaman)") >= 0);
    CHECK(adapter->RestSequence() == SequenceNamed(seqs, "AnimKey_Neutral"));
    CHECK(anim->ClipName(walk) == "fallen_shaman_walk");
    // Walk loops (ePlaybackMode 2), 33 keys at 30 fps; the cast plays once.
    CHECK_FALSE(seqs[static_cast<usize>(walk)].nonLooping);
    CHECK(seqs[static_cast<usize>(walk)].endMs == 1067);
    CHECK(seqs[static_cast<usize>(cast)].nonLooping);

    // The walk blends in over its 0.2 s, quadratic in-out; the set's
    // overrides time pairs of powers.
    const flakes::TransitionPolicy policy = adapter->DefaultTransition();
    CHECK(policy.crossFade);
    CHECK(policy.style == flakes::TransitionStyle::Snapshot);
    CHECK(policy.BlendInFor(walk) == 200);
    CHECK(policy.CurveFor(walk) == flakes::BlendCurve::QuadraticInOut);
    CHECK_FALSE(policy.pairBlendInMs.empty());

    // Poses move, stay finite and keep the bones' lengths, but for the four the
    // walk keys a translation away from the bind for: the pelvis 20 cm lower
    // (bone 1), bone 68 0.15 m from its parent where the bind holds it 1.42 m
    // off, and bones 23 and 44 by under 8%.
    const rm::FrameState start = PoseAt(*adapter, walk, 0, 0);
    const rm::FrameState mid = PoseAt(*adapter, walk, 533, 533);
    REQUIRE(start.boneWorldMatrices.size() == adapter->NodeCount());
    f32 moved = 0.0f;
    for (usize n = 0; n < adapter->NodeCount(); ++n)
        for (int r = 0; r < 4; ++r)
            for (int c = 0; c < 4; ++c) {
                CHECK(std::isfinite(mid.boneWorldMatrices[n].data[r][c]));
                moved = std::max(moved, std::fabs(mid.boneWorldMatrices[n].data[r][c] -
                                                  start.boneWorldMatrices[n].data[r][c]));
            }
    CHECK(moved > 0.05f);
    CHECK(StretchedEdges(*adapter, start) == 4);
    CHECK(StretchedEdges(*adapter, mid) == 4);
    // Held in place.
    CHECK(mid.boneWorldMatrices[0].data[3][0] == 0.0f);

    // Travelling: 2 m/s ahead, and each whole loop carries its 1.0667 s on.
    anim->SetTravels(true);
    CHECK_THAT(PoseAt(*adapter, walk, 500, 500).boneWorldMatrices[0].data[3][0], WithinAbs(1.0, 1e-4));
    CHECK_THAT(PoseAt(*adapter, walk, 500, 1567).boneWorldMatrices[0].data[3][0], WithinAbs(1.0 + 2 * 32 / 30.0, 1e-3));
    anim->SetTravels(false);

    // A bare clip opens on its appearance and plays itself.
    auto bare = D4ModelAdapter::Load(ContentRef::FromPath("base:meta\\Animation\\fallen_shaman_walk.ani"), cache);
    REQUIRE(bare);
    REQUIRE(bare->Animation());
    const auto bareSeqs = bare->GetSequences();
    REQUIRE(bareSeqs.size() == 1);
    CHECK(bareSeqs[0].name == "fallen_shaman_walk");
    CHECK(bare->RestSequence() == 0);
    CHECK(bare->NodeCount() == adapter->NodeCount());
}

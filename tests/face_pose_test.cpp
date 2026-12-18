// The face step (FACE_PLAYER_DESIGN.md §3): its blends against FrostFace's
// own, and what it writes into a hand-made skeleton in each space.

#include <catch2/catch_test_macros.hpp>

#include "face/face_actor.h"
#include "face/face_library.h"
#include "renderer/animation/face_pose_step.h"

#include <frostface/wfd/player.h>

#include <array>
#include <cmath>
#include <string>
#include <vector>

using namespace whiteout::flakes;
namespace anim = whiteout::flakes::renderer::animation;
namespace wfd = frostface::wfd;

namespace {

constexpr f32 kEps = 1e-4f;

bool Near(f32 a, f32 b) {
    return std::abs(a - b) <= kEps * (1.0f + std::abs(a) + std::abs(b));
}

bool Same(const Matrix44f& a, const Matrix44f& b) {
    for (i32 r = 0; r < 4; ++r)
        for (i32 c = 0; c < 4; ++c)
            if (!Near(a.data[r][c], b.data[r][c]))
                return false;
    return true;
}

bool Same(const Matrix44f& m, const wfd::Matrix34& f) {
    const std::array<frostface::Vec3, 4> rows = {f.x, f.y, f.z, f.position};
    for (i32 r = 0; r < 4; ++r)
        if (!Near(m.data[r][0], rows[r].x) || !Near(m.data[r][1], rows[r].y) || !Near(m.data[r][2], rows[r].z))
            return false;
    return true;
}

bool Finite(const Matrix44f& m) {
    for (i32 r = 0; r < 4; ++r)
        for (i32 c = 0; c < 4; ++c)
            if (!std::isfinite(m.data[r][c]))
                return false;
    return true;
}

wfd::Matrix34 ToFrost(const Matrix44f& m) {
    wfd::Matrix34 f;
    f.x = {m.data[0][0], m.data[0][1], m.data[0][2]};
    f.y = {m.data[1][0], m.data[1][1], m.data[1][2]};
    f.z = {m.data[2][0], m.data[2][1], m.data[2][2]};
    f.position = {m.data[3][0], m.data[3][1], m.data[3][2]};
    return f;
}

Quaternion Turn(const Vector3f& axis, f32 radians) {
    return Quaternion::from_axis_angle(axis.normalized(), radians);
}

struct Local {
    Vector3f position;
    Quaternion rotation;
    Vector3f scale;
};

const std::array<Local, 4> kLocals = {{
    {{0.0f, 0.0f, 0.0f}, Quaternion{0.0f, 0.0f, 0.0f, 1.0f}, {1.0f, 1.0f, 1.0f}},
    {{1.5f, -2.0f, 0.25f}, Turn({0.0f, 0.0f, 1.0f}, 0.7f), {1.0f, 1.0f, 1.0f}},
    {{-3.0f, 0.5f, 4.0f}, Turn({1.0f, 2.0f, -0.5f}, 2.1f), {1.2f, 0.8f, 1.0f}},
    {{0.1f, 0.2f, -0.3f}, Turn({-0.3f, 1.0f, 0.2f}, -2.9f), {0.5f, 2.0f, 1.5f}},
}};

wfd::Transform ToFrost(const Local& l) {
    wfd::Transform t;
    t.position = {l.position.x, l.position.y, l.position.z};
    t.rotation = {l.rotation.x, l.rotation.y, l.rotation.z, l.rotation.w};
    t.scale = {l.scale.x, l.scale.y, l.scale.z};
    return t;
}

Matrix44f M(const Local& l) {
    return anim::FaceLocalMatrix(l.position, l.rotation, l.scale);
}

} // namespace

TEST_CASE("a face's local matrix is FrostFace's", "[face]") {
    for (const Local& l : kLocals)
        CHECK(Same(M(l), wfd::toMatrix(ToFrost(l))));
}

TEST_CASE("the trs blend is FrostFace's, the shorter arc included", "[face]") {
    for (const Local& body : kLocals)
        for (const Local& face : kLocals)
            for (const f32 g : {0.0f, 0.3f, 0.5f, 1.0f}) {
                // The same turn as -q, which the shorter arc must not take the long way round.
                for (const f32 sign : {1.0f, -1.0f}) {
                    Local f = face;
                    f.rotation = Quaternion{sign * f.rotation.x, sign * f.rotation.y, sign * f.rotation.z,
                                            sign * f.rotation.w};
                    Local mine = body;
                    anim::FaceBlendTrs(mine.position, mine.rotation, mine.scale, f.position, f.rotation, f.scale, g);
                    const wfd::Transform theirs = wfd::blendTrs(ToFrost(body), ToFrost(f), g);
                    CHECK(Same(M(mine), wfd::toMatrix(theirs)));
                }
            }
}

TEST_CASE("the matrix blend is FrostFace's", "[face]") {
    for (const Local& body : kLocals)
        for (const Local& face : kLocals)
            for (const f32 g : {0.0f, 0.4f, 1.0f})
                CHECK(Same(anim::FaceBlendMatrix(M(body), M(face), g),
                           wfd::blendMatrix(ToFrost(M(body)), ToFrost(M(face)), g)));
}

namespace {

// root (0) <- jaw (1) <- lip (2), and a bone beside the jaw (3).
const std::vector<i32> kParents = {-1, 0, 1, 0};
const std::vector<Vector3f> kPivots = {{0, 0, 0}, {0, 1, 2}, {0, 2, 2}, {1, 0, 2}};

std::vector<Matrix44f> Binds() {
    return {Matrix44f::translation({0, 0, 0}), M({{0, 1, 2}, Turn({1, 0, 0}, 0.3f), {1, 1, 1}}),
            M({{0, 2, 2}, Turn({0, 1, 0}, -0.2f), {1, 1, 1}}), Matrix44f::translation({1, 0, 2})};
}

// The body's pose: skin deltas in Matrix space, globals in Trs.
std::vector<Matrix44f> Body() {
    return {M({{0.2f, 0, 0}, Turn({0, 0, 1}, 0.4f), {1, 1, 1}}), M({{0, 0.1f, 0}, Turn({1, 0, 0}, 0.25f), {1, 1, 1}}),
            M({{0, 0, 0.3f}, Turn({0, 1, 1}, 0.5f), {1, 1, 1}}), M({{0.5f, 0.5f, 0}, Turn({1, 1, 0}, 0.1f), {1, 1, 1}})};
}

const Local kJaw = {{0.0f, 0.5f, 1.8f}, Turn({1.0f, 0.0f, 0.0f}, 0.6f), {1.0f, 1.0f, 1.0f}};

FacePose JawPose(FacePose::Space space, FacePose::Descendants descendants, f32 blend) {
    FacePose pose;
    pose.space = space;
    pose.descendants = descendants;
    pose.bones.push_back({1, kJaw.position, kJaw.rotation, kJaw.scale, blend});
    return pose;
}

Matrix44f Inverse(const Matrix44f& m) {
    return Matrix44f::inverse(m);
}

} // namespace

TEST_CASE("a matrix face writes the bound bone against its parent's frame", "[face]") {
    const std::vector<Matrix44f> binds = Binds();
    const std::vector<Matrix44f> body = Body();
    anim::FacePoseScratch scratch;

    SECTION("at no weight the body is kept") {
        std::vector<Matrix44f> bones = body;
        anim::ApplyFacePose(JawPose(FacePose::Space::Matrix, FacePose::Descendants::Stay, 0.0f), kParents, binds,
                            kPivots, bones, scratch);
        for (usize i = 0; i < bones.size(); ++i)
            CHECK(Same(bones[i], body[i]));
    }
    SECTION("at full weight the bone's frame is the face's local under its parent") {
        std::vector<Matrix44f> bones = body;
        anim::ApplyFacePose(JawPose(FacePose::Space::Matrix, FacePose::Descendants::Stay, 1.0f), kParents, binds,
                            kPivots, bones, scratch);
        const Matrix44f parent = binds[0] * body[0];
        CHECK(Same(binds[1] * bones[1], M(kJaw) * parent));
        // The rest keep the body's: the root, and under Stay the lip too.
        CHECK(Same(bones[0], body[0]));
        CHECK(Same(bones[2], body[2]));
        CHECK(Same(bones[3], body[3]));
    }
    SECTION("half way is the elementwise blend of the two locals") {
        std::vector<Matrix44f> bones = body;
        anim::ApplyFacePose(JawPose(FacePose::Space::Matrix, FacePose::Descendants::Stay, 0.5f), kParents, binds,
                            kPivots, bones, scratch);
        const Matrix44f parent = binds[0] * body[0];
        const Matrix44f local = anim::FaceBlendMatrix(binds[1] * body[1] * Inverse(parent), M(kJaw), 0.5f);
        CHECK(Same(binds[1] * bones[1], local * parent));
    }
}

TEST_CASE("a trs face moves the bound bone and its children follow", "[face]") {
    const std::vector<Matrix44f> body = Body();
    anim::FacePoseScratch scratch;

    std::vector<Matrix44f> bones = body;
    anim::ApplyFacePose(JawPose(FacePose::Space::Trs, FacePose::Descendants::Follow, 1.0f), kParents, {}, kPivots,
                        bones, scratch);
    CHECK(Same(bones[1], M(kJaw) * body[0]));
    // The lip keeps its local under the jaw that moved.
    CHECK(Same(bones[2], body[2] * Inverse(body[1]) * bones[1]));
    CHECK(Same(bones[0], body[0]));
    CHECK(Same(bones[3], body[3]));

    SECTION("and stay put under Stay") {
        std::vector<Matrix44f> stay = body;
        anim::ApplyFacePose(JawPose(FacePose::Space::Trs, FacePose::Descendants::Stay, 1.0f), kParents, {}, kPivots,
                            stay, scratch);
        CHECK(Same(stay[1], bones[1]));
        CHECK(Same(stay[2], body[2]));
    }
}

TEST_CASE("a bone whose parent is scaled away keeps the body's", "[face]") {
    std::vector<Matrix44f> body = Body();
    // An animation hiding the root by scaling it to nothing.
    body[0] = Matrix44f::scaling({0.0f, 0.0f, 0.0f}) * body[0];
    anim::FacePoseScratch scratch;
    for (const FacePose::Space space : {FacePose::Space::Trs, FacePose::Space::Matrix}) {
        std::vector<Matrix44f> bones = body;
        anim::ApplyFacePose(JawPose(space, FacePose::Descendants::Follow, 1.0f), kParents, Binds(), kPivots, bones,
                            scratch);
        for (usize i = 0; i < bones.size(); ++i) {
            CHECK(Finite(bones[i]));
            CHECK(Same(bones[i], body[i]));
        }
    }
}

TEST_CASE("an actor is the file the game opens for it", "[face]") {
    using Paths = std::vector<std::string>;
    // Warcraft III replaces the last extension, `_ingame` first.
    CHECK(face::Warcraft3RigCandidates("Units/Human/Arthas/Arthas.facefx") ==
          Paths{"Units/Human/Arthas/Arthas.facefx_ingame", "Units/Human/Arthas/Arthas.facefx"});
    // StarCraft II mounts a model's facial controller from its own mod, the
    // speech locale's assets before base.
    CHECK(face::StarCraft2RigCandidates(
              "mods/liberty.sc2mod/base.sc2assets/assets/portraits/terran/marineportrait/marineportrait.m3",
              "localizeddata/facial/marineportrait.fxa", "enUS") ==
          Paths{"mods/liberty.sc2mod/enus.sc2assets/localizeddata/facial/marineportrait.fxa",
                "mods/liberty.sc2mod/base.sc2assets/localizeddata/facial/marineportrait.fxa",
                "localizeddata/facial/marineportrait.fxa"});
    CHECK(face::StarCraft2RigCandidates("mods/heroes.stormmod/base.stormassets/assets/units/x/x.m3",
                                        "localizeddata/facial/x.fxa", "") ==
          Paths{"mods/heroes.stormmod/base.stormassets/localizeddata/facial/x.fxa", "localizeddata/facial/x.fxa"});
    // Outside a mod, as written.
    CHECK(face::StarCraft2RigCandidates("x.m3", "localizeddata/facial/x.fxa", "enUS") ==
          Paths{"localizeddata/facial/x.fxa"});
    // A `.m3` keeps the terminator in its names; the face's layers find them.
    CHECK(face::SameSequenceName(std::string("AngryEyes\0", 10), "angryeyes"));
    CHECK_FALSE(face::SameSequenceName("AngryEyes", "Angry"));
    // Without one, the model's name in the same place.
    CHECK(face::StarCraft2RigCandidates("mods/liberty.sc2mod/base.sc2assets/assets/X.m3", "", "enUS") ==
          Paths{"mods/liberty.sc2mod/enus.sc2assets/localizeddata/facial/x.fxa",
                "mods/liberty.sc2mod/base.sc2assets/localizeddata/facial/x.fxa", "localizeddata/facial/x.fxa"});
}

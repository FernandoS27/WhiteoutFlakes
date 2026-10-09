// ============================================================================
// What Warcraft III plays at a sequence's edges, read off the 3.0 binary
// (EDIT_MODE_ANIMATIONS_DESIGN.md §1.5, Q16), held against the renderer's own
// track arithmetic.
//
// The game sees only a sequence's own keys (`SetSequenceIndices`). Past the
// last it wraps round to the first, measured from the last key. Before the
// first it takes the same pair measured from the FIRST key (`SetAnimTime`,
// `InterpolateVolatile_*`), so its fraction is negative: the wrap span is
// extrapolated backwards and the value jumps at the first key. No interpolator
// clamps. The numbers below are that arithmetic done by hand.
//
// Device-free: `io::EvaluateTrack*` on hand-built tracks.
// ============================================================================

#include "io/mdx_animation.h"
#include "io/mdx_eval_math.h"
#include "io/mdx_model_adapter.h"
#include "renderer/camera.h"

#include <whiteout/models/wem/converters.h>

#include <catch2/catch_test_macros.hpp>

#include <cmath>
#include <tuple>
#include <vector>

using namespace whiteout;
using namespace whiteout::flakes;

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

bool Near(f32 a, f32 b, f32 eps = 1e-4f) {
    return std::abs(a - b) <= eps;
}

f32 X(const mdx::Track<Vector3f>& track, i32 ms, i32 start, i32 end) {
    return io::EvaluateTrackVec3(track, ms, start, end, Vector3f{-99, -99, -99}).x;
}

} // namespace

TEST_CASE("before its first key a sequence plays the wrap extrapolated backwards", "[anim][q16]") {
    // Window [0, 1000], keys at 200 (x = 0) and 800 (x = 10). The wrap span
    // runs from 800 round to 200: 200 + 200 = 400 ms.
    const auto track =
        MakeTrack<Vector3f>(mdx::InterpolationType::Linear, {200, 800}, {Vector3f{0, 0, 0}, Vector3f{10, 0, 0}});
    // Past the last key, measured from it: 900 is a quarter of the way round.
    CHECK(Near(X(track, 900, 0, 1000), 7.5f));
    CHECK(Near(X(track, 1000, 0, 1000), 5.0f));
    // Before the first, measured from the first: at 100 the fraction is
    // (100 - 200) / 400 = -0.25, so 1.25 * 10 - 0.25 * 0.
    CHECK(Near(X(track, 100, 0, 1000), 12.5f));
    CHECK(Near(X(track, 0, 0, 1000), 15.0f));
    CHECK(Near(X(track, 199, 0, 1000), 10.025f));
    // And the first key's own value the moment the time reaches it.
    CHECK(Near(X(track, 200, 0, 1000), 0.0f));
    CHECK(Near(X(track, 500, 0, 1000), 5.0f));
}

TEST_CASE("a sequence never reads its neighbour's keys", "[anim][q16]") {
    // The same window with a key either side of it, in the neighbours'
    // windows: nothing inside [0, 1000] moves.
    const auto alone =
        MakeTrack<Vector3f>(mdx::InterpolationType::Linear, {200, 800}, {Vector3f{0, 0, 0}, Vector3f{10, 0, 0}});
    const auto flanked = MakeTrack<Vector3f>(
        mdx::InterpolationType::Linear, {200, 800, 1100},
        {Vector3f{0, 0, 0}, Vector3f{10, 0, 0}, Vector3f{50, 0, 0}});
    const auto shifted = MakeTrack<Vector3f>(
        mdx::InterpolationType::Linear, {100, 1200, 1800, 2100},
        {Vector3f{-40, 0, 0}, Vector3f{0, 0, 0}, Vector3f{10, 0, 0}, Vector3f{50, 0, 0}});
    for (i32 ms = 0; ms <= 1000; ms += 25) {
        INFO(ms << " ms");
        CHECK(Near(X(flanked, ms, 0, 1000), X(alone, ms, 0, 1000)));
        CHECK(Near(X(shifted, ms + 1000, 1000, 2000), X(alone, ms, 0, 1000)));
    }
}

TEST_CASE("a smooth track extrapolates its own curve before the first key", "[anim][q16]") {
    // Hermite: the wrap span's cubic at the negative fraction, unclamped. Per
    // key the track holds value, in-tangent, out-tangent; the wrap runs from
    // the 700 key round to the 300 key, over (1000 - 700) + 300 = 600 ms.
    const Vector3f a{10, 0, 0}, aOut{4, 0, 0}, bIn{-6, 0, 0}, b{0, 0, 0};
    mdx::Track<Vector3f> track;
    track.isUsed = true;
    track.interpolationType = mdx::InterpolationType::Hermite;
    track.keyCount = 2;
    track.timestamps = {300, 700};
    track.keys_data = {b, bIn, Vector3f{0, 0, 0}, a, Vector3f{0, 0, 0}, aOut};
    for (const i32 ms : {0, 100, 250, 299}) {
        INFO(ms << " ms");
        const f32 f = static_cast<f32>(ms - 300) / 600.0f;
        CHECK(Near(X(track, ms, 0, 1000), io::HermiteInterp(a.x, aOut.x, bIn.x, b.x, f), 1e-3f));
    }
    const f32 past = static_cast<f32>(900 - 700) / 600.0f;
    CHECK(Near(X(track, 900, 0, 1000), io::HermiteInterp(a.x, aOut.x, bIn.x, b.x, past), 1e-3f));
}

TEST_CASE("the engine's slerp takes the lerp on the raw dot alone", "[anim][q16]") {
    // Two rotations 20 degrees apart about Z, a quarter of the way: close
    // enough for the normalised lerp, which is not the arc away from 0.5.
    const f32 half = 0.5f * 20.0f * 3.14159265f / 180.0f;
    const Quaternion a{0, 0, 0, 1};
    const Quaternion b{0, 0, std::sin(half), std::cos(half)};
    const Quaternion nlerp = Quaternion{0, 0, 0.25f * b.z, 0.75f + 0.25f * b.w}.normalized();
    const Quaternion same = io::Wc3Slerp(a, b, 0.25f);
    CHECK(Near(same.z, nlerp.z, 1e-6f));
    CHECK(Near(same.w, nlerp.w, 1e-6f));
    // The far one written in the other hemisphere: the raw dot is below 0.9,
    // so the game takes the arc, flipped (`C4Quaternion::Slerp`), which is a
    // quarter of the angle exactly and not the lerp's value.
    const Quaternion far{-b.x, -b.y, -b.z, -b.w};
    const Quaternion arc = io::Wc3Slerp(a, far, 0.25f);
    CHECK(Near(arc.z, std::sin(half * 0.25f), 1e-5f));
    CHECK(Near(arc.w, std::cos(half * 0.25f), 1e-5f));
    CHECK(std::abs(arc.z - nlerp.z) > 5e-5f);
}

TEST_CASE("an integer track holds its last key before its first", "[anim][q16]") {
    // `InterpolateRetained<unsigned int>`: a stepped track shows its "from"
    // key, and before the window's first key that is the LAST one, so a
    // flipbook shows its last frame until the first key and then jumps
    // (EDIT_MODE_CURVE_EDITOR_DESIGN.md §8).
    const auto track = MakeTrack<u32>(mdx::InterpolationType::None, {300, 600, 800}, {1u, 2u, 3u});
    const auto at = [&](i32 ms) { return io::EvaluateTrackU32(track, ms, 0, 1000, 99u); };
    CHECK(at(0) == 3u);
    CHECK(at(299) == 3u);
    CHECK(at(300) == 1u);
    CHECK(at(599) == 1u);
    CHECK(at(600) == 2u);
    CHECK(at(800) == 3u);
    CHECK(at(1000) == 3u);
    // Its own keys only, whatever its neighbours key.
    const auto flanked = MakeTrack<u32>(mdx::InterpolationType::None, {0, 1300, 1600, 1800, 2500},
                                        {7u, 1u, 2u, 3u, 8u});
    for (i32 ms = 0; ms <= 1000; ms += 50) {
        INFO(ms << " ms");
        CHECK(io::EvaluateTrackU32(flanked, ms + 1000, 1000, 2000, 99u) == at(ms));
    }
    // One key plays throughout; none plays the default.
    const auto lone = MakeTrack<u32>(mdx::InterpolationType::None, {500}, {4u});
    CHECK(io::EvaluateTrackU32(lone, 0, 0, 1000, 99u) == 4u);
    CHECK(io::EvaluateTrackU32(lone, 1000, 0, 1000, 99u) == 4u);
    CHECK(io::EvaluateTrackU32(lone, 1500, 1200, 2000, 99u) == 99u);
    // The engine never writes a non-stepped integer track's value: the
    // renderer holds it all the same.
    const auto linear = MakeTrack<u32>(mdx::InterpolationType::Linear, {300, 600, 800}, {1u, 2u, 3u});
    CHECK(io::EvaluateTrackU32(linear, 450, 0, 1000, 99u) == 1u);
    CHECK(io::EvaluateTrackU32(linear, 100, 0, 1000, 99u) == 3u);
}

TEST_CASE("A model camera's lens is AnimateCamera's", "[mdx][camera]") {
    // The focus is the IDUF key in the window or 0; the blur scale is
    // focalLength^2 / fStop, halved as the cinematic player hands it on, and
    // only while all three have a key there; a camera keyed 0 visible is held.
    mdx::Model model;
    model.version = 1800;
    mdx::Camera lens;
    lens.name = "CAM_010";
    lens.position = Vector3f{300, 0, 120};
    lens.focusDistanceTracks = MakeTrack<f32>(mdx::InterpolationType::Linear, {0, 1000}, {500.0f, 700.0f});
    lens.focalLengthTracks = MakeTrack<f32>(mdx::InterpolationType::Linear, {0}, {50.0f});
    lens.fStopTracks = MakeTrack<f32>(mdx::InterpolationType::Linear, {0}, {5.0f});
    lens.visibilityTracks = MakeTrack<f32>(mdx::InterpolationType::None, {0, 800}, {1.0f, 0.0f});
    model.cameras.push_back(lens);
    mdx::Camera focusOnly = lens;
    focusOnly.name = "CAM_020";
    focusOnly.fStopTracks = {};
    focusOnly.visibilityTracks = {};
    model.cameras.push_back(focusOnly);
    mdx::Camera plain;
    plain.name = "Portrait";
    plain.position = Vector3f{100, 0, 50};
    model.cameras.push_back(plain);

    io::MdxModelAdapter adapter(std::move(model));
    const std::vector<CameraPreset> presets = adapter.GetCameraPresets();
    REQUIRE(presets.size() == 3u);
    const auto at = [](const CameraPreset& preset, i32 ms, i32 start, i32 end) {
        CameraPresetLens out;
        REQUIRE(preset.lensAnimator);
        preset.lensAnimator(out, CameraPresetClock{ms, start, end});
        return out;
    };

    const CameraPresetLens mid = at(presets[0], 500, 0, 1000);
    CHECK(mid.visible);
    CHECK(Near(mid.focusDistance, 600.0f));
    CHECK(Near(mid.focusScale, 0.5f * 50.0f * 50.0f / 5.0f));
    CHECK_FALSE(at(presets[0], 900, 0, 1000).visible);
    // A later shot: none of its keys in the window, so no focus and no blur.
    const CameraPresetLens later = at(presets[0], 2500, 2000, 3000);
    CHECK(later.focusDistance == 0.0f);
    CHECK(later.focusScale == 0.0f);
    CHECK(later.visible);

    // Focused, but with no f-stop the game never sets a blur.
    const CameraPresetLens partial = at(presets[1], 500, 0, 1000);
    CHECK(Near(partial.focusDistance, 600.0f));
    CHECK(partial.focusScale == 0.0f);

    // Neither keyed: no lens, so the view keeps the settings' own.
    CHECK_FALSE(presets[2].lensAnimator);
}

TEST_CASE("A model camera frames as its class does", "[mdx][camera]") {
    // `MdlReadCameras` makes a `CAM_` camera a `CCineCamera`, which rolls about
    // its line of sight and holds a vertical field of view across 16:9. Any
    // other camera is a `CCamera`, whose roll turns about model X.
    const auto rolled = [](std::string name, Vector3f position, Vector3f target) {
        mdx::Camera camera;
        camera.name = std::move(name);
        camera.position = position;
        camera.targetPosition = target;
        camera.fieldOfView = 0.8f;
        camera.targetRotationTracks = MakeTrack<f32>(mdx::InterpolationType::None, {0}, {0.5f});
        return camera;
    };
    const auto rollOf = [](const CameraPreset& preset) {
        Vector3f position = preset.position;
        Vector3f target = preset.target;
        f32 roll = preset.staticRoll;
        REQUIRE(preset.animator);
        preset.animator(position, target, roll, CameraPresetClock{0, 0, 1000});
        return roll;
    };

    mdx::Model shots;
    shots.cameras.push_back(rolled("CAM_010", {300, 0, 100}, {0, 300, 100}));
    io::MdxModelAdapter cine(std::move(shots));
    const CameraPreset shot = cine.GetCameraPresets()[0];
    CHECK(Near(rollOf(shot), 0.5f));
    CHECK(Near(shot.fovVertical, 2.0f * std::atan(std::tan(0.4f) * 9.0f / 16.0f)));

    // Down -X, as a portrait looks, the two agree; down +X a plain camera rolls
    // the other way, and down Y not at all.
    mdx::Model portraits;
    portraits.cameras.push_back(rolled("Portrait_Camera", {400, 0, 60}, {0, 0, 60}));
    portraits.cameras.push_back(rolled("Behind", {-400, 0, 60}, {0, 0, 60}));
    portraits.cameras.push_back(rolled("Side", {0, -400, 60}, {0, 0, 60}));
    io::MdxModelAdapter plain(std::move(portraits));
    const std::vector<CameraPreset> presets = plain.GetCameraPresets();
    REQUIRE(presets.size() == 3u);
    CHECK(presets[0].fovVertical == 0.0f);
    CHECK(Near(rollOf(presets[0]), 0.5f));
    CHECK(Near(rollOf(presets[1]), -0.5f));
    CHECK(Near(rollOf(presets[2]), 0.0f));
}

TEST_CASE("A model camera's track on a global sequence loops on the model's clock", "[mdx][camera]") {
    // The shipped camera-shake rigs (`objects\cinematiccameras\*noise.mdx`) key
    // KCTR on a global sequence: the loop is its window, not the playing one.
    mdx::Model model;
    model.globalSequences = {1000};
    mdx::Camera shake;
    shake.name = "Camera02";
    shake.position = Vector3f{100, 0, 0};
    shake.positionTracks =
        MakeTrack<Vector3f>(mdx::InterpolationType::Linear, {0, 1000}, {Vector3f{0, 0, 0}, Vector3f{0, 0, 100}});
    shake.positionTracks.globalSequenceId = 0;
    model.cameras.push_back(shake);
    io::MdxModelAdapter adapter(std::move(model));
    const CameraPreset preset = adapter.GetCameraPresets()[0];
    REQUIRE(preset.animator);
    Vector3f position;
    Vector3f target;
    f32 roll = 0.0f;
    preset.animator(position, target, roll, CameraPresetClock{5000, 5000, 6000, 1250});
    CHECK(Near(position.z, 25.0f));
}

TEST_CASE("A rolled camera's view is CCineCamera's in every pass", "[camera]") {
    renderer::Camera camera;
    // Looking down +Y: u = +Z and right = forward x u = +X, so CCineCamera's
    // up is u cos(roll) - right sin(roll) = (-sin, 0, cos).
    camera.SetDirectPose(Vector3f{0, -400, 60}, Vector3f{0, 0, 60}, 0.5f);
    const Matrix44f lh = camera.ViewLH();
    CHECK(Near(lh.data[0][1], -std::sin(0.5f)));
    CHECK(Near(lh.data[1][1], 0.0f));
    CHECK(Near(lh.data[2][1], std::cos(0.5f)));
    // The RH view is the same frame with z mirrored: it rolls too.
    const Matrix44f rh = camera.ViewRH();
    for (int r = 0; r < 3; ++r) {
        CHECK(Near(rh.data[r][0], lh.data[r][0]));
        CHECK(Near(rh.data[r][1], lh.data[r][1]));
        CHECK(Near(rh.data[r][2], -lh.data[r][2]));
    }
    // The free camera does not keep a model camera's roll.
    camera.SetOrbitalMode();
    CHECK(camera.GetRoll() == 0.0f);

    // A vertical field of view holds at every aspect, until a diagonal one.
    camera.SetFovVertical(0.6f);
    for (const f32 aspect : {1.0f, 16.0f / 9.0f, 2.4f}) {
        CHECK(Near(camera.ProjectionLH(aspect).data[1][1], 1.0f / std::tan(0.3f)));
        CHECK(Near(camera.ProjectionRH(aspect).data[1][1], 1.0f / std::tan(0.3f)));
    }
    camera.SetFovDiagonal(1.0f);
    CHECK(Near(camera.ProjectionLH(1.0f).data[1][1], 1.0f / std::tan(0.5f / std::sqrt(2.0f))));
}

TEST_CASE("a layer's fixed UV transform plays in every sequence", "[anim][tvanim]") {
    // EDIT_MODE_TVANIM_PLAN.md V11. A material with no MDX block states its
    // tiling as a fixed transform, which the export has to write as keys. A
    // key at time 0 of the animations' clock is inside the first sequence's
    // window alone, so every later sequence played the identity; on a global
    // sequence it plays under all of them. Read as the adapter reads a track.
    namespace wem = ::whiteout::models::wem;
    mdx::Model source;
    source.version = 800;
    for (const auto& [name, start, end] :
         {std::tuple{"Stand", 0u, 1000u}, std::tuple{"Walk", 2000u, 3000u}, std::tuple{"Attack", 4000u, 4500u}}) {
        mdx::Sequence sequence;
        sequence.name = name;
        sequence.intervalStart = start;
        sequence.intervalEnd = end;
        source.sequences.push_back(sequence);
    }
    mdx::Texture texture;
    texture.fileName = "textures/water.blp";
    source.textures.push_back(texture);
    mdx::Material material;
    mdx::Layer layer;
    layer.textureAnimationId = 0xFFFFFFFF;
    material.layers.push_back(layer);
    source.materials.push_back(material);
    mdx::Bone root;
    root.node.name = "root";
    root.node.parentId = mdx::Node::NO_PARENT;
    source.bones.push_back(root);
    source.pivotPoints = {Vector3f{0, 0, 0}};
    mdx::Geoset geoset;
    geoset.vertexPositions = {Vector3f{0, 0, 0}, Vector3f{1, 0, 0}, Vector3f{1, 1, 0}};
    geoset.vertexNormals = {Vector3f{0, 0, 1}, Vector3f{0, 0, 1}, Vector3f{0, 0, 1}};
    geoset.textureCoordinateSets.push_back({Vector2f{0, 0}, Vector2f{1, 0}, Vector2f{1, 1}});
    geoset.faces = {0, 1, 2};
    source.geosets.push_back(geoset);

    const wem::MdxConverter converter;
    wem::Result<wem::Document> imported = converter.fromMdx(source);
    REQUIRE(imported.ok());
    wem::Document document = std::move(*imported.value);
    wem::ProfileMaterialSet* set = document.models[0].setFor(wem::ProfileId::Wc3Classic);
    REQUIRE(set != nullptr);
    set->materials[0].ClearNative();
    wem::TextureInput* input = set->materials[0].InitCommon().inputAt(0);
    REQUIRE(input != nullptr);
    input->uvTransform.m[0][0] = 2.0f;
    input->uvTransform.m[1][1] = 2.0f;

    const wem::Result<mdx::Model> exported = converter.toMdx(document, wem::ProfileId::Wc3Classic);
    REQUIRE(exported.ok());
    const mdx::Model& file = *exported.value;
    REQUIRE(file.sequences.size() == 3u);
    REQUIRE(file.textureAnimations.size() == 1u);
    const mdx::TextureAnimation& animation = file.textureAnimations[0];
    for (const mdx::Sequence& sequence : file.sequences) {
        const i32 start = static_cast<i32>(sequence.intervalStart);
        const i32 end = static_cast<i32>(sequence.intervalEnd);
        for (const i32 ms : {start, (start + end) / 2, end}) {
            const auto played = [&](const mdx::Track<Vector3f>& track, const Vector3f& rest) {
                const io::TrackTime at =
                    io::GlobalSequenceTime(track.globalSequenceId, file.globalSequences, ms, start, end, ms);
                return io::EvaluateTrackVec3(track, at.time, at.start, at.end, rest);
            };
            const Vector3f scale = played(animation.scalingTracks, Vector3f{1, 1, 1});
            const Vector3f translation = played(animation.translationTracks, Vector3f{0, 0, 0});
            CHECK(Near(scale.x, 2.0f));
            CHECK(Near(scale.y, 2.0f));
            // R * S * (uv + T - 0.5) + 0.5 = 2 * uv needs T = (0.25, 0.25).
            CHECK(Near(translation.x, 0.25f));
            CHECK(Near(translation.y, 0.25f));
        }
    }
}

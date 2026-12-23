// ============================================================================
// SC2_CURVE_LIFT_DESIGN.md §11, the export: a smooth track of a StarCraft II
// clip goes through io::PrepareWemExport as lines cut on the frame grid and
// thinned, within the bake's tolerance, and with fewer keys than the halving
// bake the .m3 writer would make of it. The library's wem_convert_m3_test
// cannot reach the staging.
// ============================================================================

#include "io/wem/wem_export.h"
#include "io/wem/wem_import.h"

#include <whiteout/models/wem/anim/clip.h>
#include <whiteout/models/wem/anim/curve_bake.h>
#include <whiteout/models/wem/anim/curve_fit.h>
#include <whiteout/models/wem/anim/curves.h>
#include <whiteout/models/wem/anim/key_exact.h>
#include <whiteout/models/wem/anim/key_reduce.h>
#include <whiteout/models/wem/anim/track_read.h>
#include <whiteout/models/wem/document.h>
#include <whiteout/models/wem/parser.h>

#include <catch2/catch_test_macros.hpp>

#include <algorithm>
#include <cmath>
#include <cstring>
#include <optional>
#include <string>
#include <vector>

using namespace whiteout;
using namespace whiteout::models::wem;

namespace {

/// Two bones up Z, 50 long, a triangle skinned to each: height 100.
Document TwoBones() {
    Document document;
    document.defaultProfile = ProfileId::Sc2;
    document.declare(ProfileId::Sc2);
    document.models.emplace_back();
    Model& model = document.models.back();
    model.nodes.rig = RigConvention::PivotRelative;
    std::vector<u32> bones;
    for (u32 i = 0; i < 2; ++i) {
        Node bone;
        bone.name = "bone" + std::to_string(i);
        bone.kind = NodeKind::Bone;
        bone.parent = i == 0 ? kInvalidNode : bones.back();
        bone.pivot = Vector3f{0, 0, 50.0f * static_cast<f32>(i)};
        bones.push_back(model.nodes.add(bone));
    }
    geom::FaceSet faces;
    faces.vertexCount = 6;
    faces.addTriangle(0, 1, 2);
    faces.addTriangle(3, 4, 5);
    Mesh mesh;
    mesh.setFaceSet(faces);
    const std::span<Vector3f> points = mesh.attributes.getOrCreate<Vector3f>(
        geom::names::kPosition, geom::Domain::Vertex, geom::AttrType::F32x3);
    for (u32 i = 0; i < 2; ++i) {
        const f32 z = 50.0f * static_cast<f32>(i + 1);
        points[3 * i] = {-2, 0, z - 25.0f};
        points[3 * i + 1] = {2, 0, z - 25.0f};
        points[3 * i + 2] = {0, 0, z};
    }
    mesh.attributes.getOrCreate<u32>(geom::names::kSection, geom::Domain::Face, geom::AttrType::U32);
    mesh.sections.emplace_back();
    mesh.skin.offsets.push_back(0);
    for (u32 v = 0; v < 6; ++v) {
        mesh.skin.influences.push_back(geom::Influence{bones[v / 3], 1.0f});
        mesh.skin.offsets.push_back(static_cast<u32>(mesh.skin.influences.size()));
    }
    model.meshes.push_back(std::move(mesh));
    return document;
}

void Append(std::vector<u8>& bytes, const Vector3f& v) {
    const std::size_t at = bytes.size();
    bytes.resize(at + sizeof(Vector3f));
    std::memcpy(bytes.data() + at, &v, sizeof(Vector3f));
}

} // namespace

TEST_CASE("A StarCraft II curve is written as thinned lines", "[export][curves]") {
    Document document = TwoBones();
    Model& model = document.models[0];
    AnimChannel entry;
    entry.id = model.animChannels.nextFreeId();
    entry.target.kind = TrackTarget::Kind::Node;
    entry.target.node = 0;
    entry.target.channel = Channel::Translation;
    entry.valueType = geom::AttrType::F32x3;
    const u32 channel = model.animChannels.add(entry);

    // The root swung on a Hermite curve keyed every half second: each key its
    // value, then its two tangents, the slope times the span.
    const auto at = [](f32 t) { return Vector3f{20.0f * std::sin(3.0f * t), 0.0f, 10.0f * std::cos(2.0f * t)}; };
    const auto slope = [](f32 t) { return Vector3f{60.0f * std::cos(3.0f * t), 0.0f, -20.0f * std::sin(2.0f * t)}; };
    SubTrack curve;
    curve.channel = channel;
    curve.interp = Interpolation::Hermite;
    for (u32 k = 0; k <= 4; ++k) {
        const f32 t = 0.5f * static_cast<f32>(k);
        curve.times.push_back(t);
        Append(curve.values, at(t));
        Append(curve.values, slope(t) * 0.5f);
        Append(curve.values, slope(t) * 0.5f);
    }
    Clip clip;
    clip.name = "Walk";
    clip.model = 0;
    clip.duration = 2.0f;
    clip.readRule = ReadRule::Sc2;
    clip.containers.emplace_back();
    clip.containers[0].subTracks.push_back(curve);
    document.clips.push_back(clip);

    // What the writer's own bake makes of it: halved until within 0.1° or
    // 0.1% of a span's size.
    const SubTrack halving = LinearisedTrack(curve, geom::AttrType::F32x3, 0.0f, 2.0f);

    flakes::io::WemStagingOptions staging;
    staging.thinBakedCurves = true;
    Document scratch;
    const flakes::io::WemStagingResult staged =
        flakes::io::PrepareWemExport(document, ProfileId::Sc2, scratch, staging);
    INFO(staged.error);
    REQUIRE(staged.ok());
    const Document& out = *staged.document;
    REQUIRE(out.clips.size() == 1u);
    const SubTrack* lines = FindSubTrack(out.clips[0], channel);
    REQUIRE(lines != nullptr);
    CHECK(lines->interp == Interpolation::Linear);
    INFO("halving bake " << halving.times.size() << " keys, the export's " << lines->times.size());
    CHECK(lines->times.size() < halving.times.size());
    // Thinned too: the 30 Hz grid alone is 61 keys.
    CHECK(lines->times.size() < 61u);

    // The root's move is every vertex's: the track's error is the mesh's, and
    // the bake's thinning holds it to 0.1% of the height.
    f32 worst = 0.0f;
    const Clip& source = document.clips[0];
    const Clip& written = out.clips[0];
    for (u32 ms = 0; ms <= 2000; ++ms) {
        const Vector3f a = SampleVec3(source, curve, ClipWindow(source, ms, -1), {});
        const Vector3f b = SampleVec3(written, *lines, ClipWindow(written, ms, -1), {});
        const Vector3f d = a - b;
        worst = std::max(worst, std::sqrt(d.dot(d)));
    }
    INFO("worst " << worst);
    CHECK(worst <= 0.1f * 1.01f);
}

// The zergling with every track in lines, thinned as *Bake to linear keys* thins
// them: the sample is saved lifted already, and a fit leaves a curve alone.
std::optional<Document> LinearZergling() {
    std::optional<Document> document =
        Parser().parse(std::string(WDX_SOURCE_DIR) + "/resources/samples/zergling_rigged.wem");
    if (document) {
        Diagnostics diagnostics;
        KeyReduceOptions thin;
        thin.clipChannels = BakeCurves(*document, 0, CurveBakeOptions{}, diagnostics);
        for (const ClipChannels& scoped : thin.clipChannels)
            thin.clips.push_back(scoped.clip);
        ReduceKeys(*document, 0, thin);
    }
    return document;
}

// §11, a lifted model crosses: one of the zergling's animations lifted, then
// staged for an .mdx beside the model as it was. The bake runs ahead of the
// rig's restatement, which draws lines between a track's keys: placed after
// it, a lifted track would cross as lines through its few keys. The head is
// split for its shear: that turn's keys once came with either sign, and the
// head collapsed between two of them (§15.6).
TEST_CASE("A lifted StarCraft II model is staged for Warcraft III within the tolerances", "[export][curves]") {
    std::optional<Document> original = LinearZergling();
    REQUIRE(original);
    u32 clip = 0;
    while (clip < original->clips.size() && original->clips[clip].name != "Stand 01")
        ++clip;
    REQUIRE(clip < original->clips.size());
    Document lifted = *original;
    CurveFitOptions options;
    options.clips = {clip};
    const CurveFitReport report = FitCurves(lifted, 0, options);
    REQUIRE(report.tracksLifted > 0u);

    flakes::io::WemStagingOptions staging;
    staging.thinBakedCurves = true;
    Document asWas, asLifted;
    const flakes::io::WemStagingResult was =
        flakes::io::PrepareWemExport(*original, ProfileId::Wc3Reforged, asWas, staging);
    const flakes::io::WemStagingResult now =
        flakes::io::PrepareWemExport(lifted, ProfileId::Wc3Reforged, asLifted, staging);
    INFO(was.error << now.error);
    REQUIRE(was.ok());
    REQUIRE(now.ok());
    // The lift's ε and the bake's 0.1%, and each crossing's own 0.1%, in the
    // staged model's units.
    const f32 height = ModelHeight(original->models[0]);
    const f32 bound = (report.tolerance + 0.003f * height) * now.rescaled;
    const KeyReduceReport measured = MeasureKeyError(*was.document, *now.document, 0, {clip});
    INFO(report.tracksLifted << " tracks lifted; staged apart by " << measured.maxError << ", bound " << bound);
    CHECK(measured.maxError <= bound);
}

// @p document with the turn between two keys far apart keyed every 5 degrees, each
// key of unit length: the motion the lift is fitted to (§4.1), without the raw
// lerp's shrink between them.
Document WithoutShrink(Document document) {
    for (Clip& clip : document.clips)
        for (SubTrackContainer& container : clip.containers)
            for (SubTrack& track : container.subTracks) {
                const AnimChannel* channel = document.models[0].animChannels.find(track.channel);
                if (!channel || channel->valueType != geom::AttrType::Quat ||
                    (track.interp != Interpolation::Linear && track.interp != Interpolation::Slerp))
                    continue;
                std::vector<Quaternion> keys(track.times.size());
                std::memcpy(keys.data(), track.values.data(), keys.size() * sizeof(Quaternion));
                SubTrack out = track;
                out.times.clear();
                out.values.clear();
                const auto push = [&](f32 time, const Quaternion& turn) {
                    out.times.push_back(time);
                    const auto* bytes = reinterpret_cast<const u8*>(&turn);
                    out.values.insert(out.values.end(), bytes, bytes + sizeof(turn));
                };
                for (std::size_t k = 0; k < keys.size(); ++k) {
                    push(track.times[k], keys[k]);
                    if (k + 1 == keys.size())
                        break;
                    const Quaternion &from = keys[k], &to = keys[k + 1];
                    const f32 degrees = std::acos(std::clamp(from.dot(to), -1.0f, 1.0f)) * 360.0f / 3.14159265f;
                    const f32 ms0 = track.times[k] * 1000.0f, span = track.times[k + 1] * 1000.0f - ms0;
                    const f32 step = std::max(1.0f, span * 5.0f / std::max(degrees, 5.0f));
                    for (f32 ms = std::round(ms0 + step); ms < ms0 + span - 0.5f; ms = std::round(ms + step)) {
                        const f32 f = (ms - ms0) / span;
                        push(ms * 1e-3f, Quaternion{from.x + (to.x - from.x) * f, from.y + (to.y - from.y) * f,
                                                    from.z + (to.z - from.z) * f, from.w + (to.w - from.w) * f}
                                             .normalized());
                    }
                }
                track = std::move(out);
            }
    return document;
}

// §11, the sample, hidden for the quarter minute its fit takes: the zergling
// lifted at the default and written back as an .m3, with at most a tenth more
// keys than it held before the lift, and within the lift's tolerance and the
// bake's 0.1% of the file. One animation alone can write more (Stand 01, where
// only position tracks lift, writes 28% more); the model as a whole does not.
// Both are measured without the raw lerp's shrink between far keys, which the
// lift sets aside, and an IK stage keeps where it finds it.
TEST_CASE("The lifted zergling is written with about the keys it had", "[.zergling-export]") {
    std::optional<Document> original = LinearZergling();
    REQUIRE(original);
    Document lifted = *original;
    const CurveFitReport report = FitCurves(lifted, 0, CurveFitOptions{});
    REQUIRE(report.tracksLifted > 0u);

    flakes::io::WemStagingOptions staging;
    staging.thinBakedCurves = true;
    Document asWas, asLifted;
    const flakes::io::WemStagingResult was = flakes::io::PrepareWemExport(*original, ProfileId::Sc2, asWas, staging);
    const flakes::io::WemStagingResult now = flakes::io::PrepareWemExport(lifted, ProfileId::Sc2, asLifted, staging);
    INFO(was.error << now.error);
    REQUIRE(was.ok());
    REQUIRE(now.ok());
    const auto keys = [](const Document& document) {
        std::size_t count = 0;
        for (const Clip& clip : document.clips)
            for (const SubTrackContainer& container : clip.containers)
                for (const SubTrack& track : container.subTracks)
                    count += track.times.size();
        return count;
    };
    const std::size_t before = keys(*was.document);
    const std::size_t after = keys(*now.document);
    const f32 height = ModelHeight(original->models[0]);
    const Document wholeOriginal = WithoutShrink(*original), wholeLifted = WithoutShrink(lifted);
    Document asWhole, asWholeLifted;
    const flakes::io::WemStagingResult a = flakes::io::PrepareWemExport(wholeOriginal, ProfileId::Sc2, asWhole, staging);
    const flakes::io::WemStagingResult b = flakes::io::PrepareWemExport(wholeLifted, ProfileId::Sc2, asWholeLifted, staging);
    REQUIRE(a.ok());
    REQUIRE(b.ok());
    const KeyReduceReport measured = MeasureKeyError(*a.document, *b.document, 0, {}, true);
    WARN("zergling written with " << before << " keys before the lift, " << after << " after it; "
                                  << 100.0f * measured.maxError / (height * now.rescaled)
                                  << "% of its height from the file");
    CHECK(after * 10 <= before * 11);
    CHECK(measured.maxError <= (report.tolerance + 0.001f * height) * now.rescaled);
}

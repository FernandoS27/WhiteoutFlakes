#include "io/m3/m3_effect_bounds.h"

#include "io/m3/m3_model_adapter.h"
#include "renderer/particle/particle_adapters.h"
#include "renderer/particle/sc2/sc2_kernels_build.h"
#include "renderer/particle/sc2/sc2_kernels_move.h"
#include "renderer/particle/sc2/sc2_tick.h"
#include "renderer/ribbon/ribbon_desc.h"
#include "renderer/ribbon/ribbon_forecast.h"
#include "renderer/ribbon/ribbon_frame_state.h"
#include "renderer/ribbon/ribbon_stages_sc2.h"
#include "renderer/sc2/sc2_element.h"
#include "renderer/sc2/sc2_element_math.h"
#include "whiteout/flakes/pose_request.h"

#include <whiteout/models/m3/structures.h>

#include <algorithm>
#include <array>
#include <cmath>
#include <memory>
#include <span>
#include <vector>

namespace whiteout::flakes::io {

namespace {

namespace particle = renderer::particle;
namespace ribbon = renderer::ribbon;
namespace sc2 = renderer::sc2;
using renderer::model::FrameState;
using ::whiteout::flakes::ModelBounds;

/// Moments a sequence is posed at, and launches an emission slot makes at each.
constexpr i32 kMoments = 16;
constexpr usize kLaunches = 16;
/// The ages a launch is measured at: the last of a life is mostly faded out.
constexpr std::array<f32, 5> kAges = {0.0f, 0.2f, 0.4f, 0.6f, 0.8f};
/// The share of an emitter's measures left out at each end of an axis, so a
/// few stray particles do not decide the frame.
constexpr f32 kStray = 0.05f;
/// A trail whose segments stay within this of each other draws nothing.
constexpr f32 kStillRibbon = 1e-3f;

/// Toward the eye in the view a model is framed from (`FrameCameraToModel`): 45
/// degrees off its front, 0.6 radians up. And that view's half angle's tangent.
constexpr Vector3f kToEye{-0.583600f, -0.583600f, 0.564642f};
constexpr f32 kHalfView = 0.4f;
/// Far enough that every billboard faces the one way.
constexpr f32 kEyeDistance = 1e4f;

/// The billboarded bone each bone is or hangs from, -1 for none.
std::vector<i32> BillboardsOf(const ::whiteout::m3::Model& model) {
    std::vector<i32> aimed(model.bones.size(), -1);
    for (const auto& record : model.billboardBehaviors)
        if (record.boneIndex < aimed.size())
            aimed[record.boneIndex] = record.boneIndex;
    for (usize i = 0; i < aimed.size(); ++i)
        if (const usize parent = model.bones[i].parentIndex; aimed[i] < 0 && parent < i)
            aimed[i] = aimed[parent];
    return aimed;
}

Vector3f Origin(const Matrix44f& m) {
    return {m.data[3][0], m.data[3][1], m.data[3][2]};
}

f32 LongestRow(const Matrix44f& m) {
    f32 best = 0.0f;
    for (i32 r = 0; r < 3; ++r)
        best = (std::max)(best, Vector3f{m.data[r][0], m.data[r][1], m.data[r][2]}.length());
    return best;
}

/// What one emitter covers: points, each with the half size drawn there.
class Cover {
public:
    /// What is added next hangs @p nearer the eye than the bone that turns it to
    /// the view. It is taken at that bone, where an orbit keeps it centred, and
    /// as much wider as it looks.
    void Turned(f32 nearer) {
        back_ = kToEye * nearer;
        wider_ = (std::max)(nearer, 0.0f) * kHalfView;
    }
    void Add(const Vector3f& where, f32 half) {
        const Vector3f at = where - back_;
        if (!std::isfinite(at.x) || !std::isfinite(at.y) || !std::isfinite(at.z) ||
            !std::isfinite(half))
            return;
        if (lo_[0].empty())
            first_ = at;
        spread_ = (std::max)(spread_, (at - first_).length());
        for (i32 a = 0; a < 3; ++a) {
            const f32 c = a == 0 ? at.x : a == 1 ? at.y : at.z;
            lo_[a].push_back(c - half - wider_);
            hi_[a].push_back(c + half + wider_);
        }
    }
    /// The furthest a point lies from the first.
    f32 Spread() const {
        return spread_;
    }
    void GrowInto(ModelBounds& box) {
        if (lo_[0].empty())
            return;
        const usize stray = static_cast<usize>(kStray * static_cast<f32>(lo_[0].size()));
        f32 lo[3], hi[3];
        for (i32 a = 0; a < 3; ++a) {
            std::nth_element(lo_[a].begin(), lo_[a].begin() + stray, lo_[a].end());
            lo[a] = lo_[a][stray];
            std::nth_element(hi_[a].begin(), hi_[a].end() - 1 - stray, hi_[a].end());
            hi[a] = *(hi_[a].end() - 1 - stray);
        }
        const Vector3f l{lo[0], lo[1], lo[2]}, h{hi[0], hi[1], hi[2]};
        if (!box.valid)
            box = {l, h, true};
        box.min = {(std::min)(box.min.x, l.x), (std::min)(box.min.y, l.y),
                   (std::min)(box.min.z, l.z)};
        box.max = {(std::max)(box.max.x, h.x), (std::max)(box.max.y, h.y),
                   (std::max)(box.max.z, h.z)};
    }

private:
    std::vector<f32> lo_[3], hi_[3];
    Vector3f first_{0, 0, 0}, back_{0, 0, 0};
    f32 spread_ = 0.0f, wider_ = 0.0f;
};

/// Whether slot @p slot of @p desc emits in @p frame: at a rate, or in a burst
/// one of the playing containers keys.
bool Emits(const particle::sc2::EmitterDesc& desc, const FrameState& frame,
           const FrameState::ParticleFrameState::Sc2ParticleFrame& s, usize slot) {
    const f32 rate = slot == 0                   ? s.emissionRate
                     : slot - 1 < s.slots.size() ? s.slots[slot - 1].emissionRate
                                                 : 0.0f;
    if (rate > 0.0f)
        return true;
    if (slot >= desc.emit.squirt.size())
        return false;
    return std::any_of(
        desc.emit.squirt[slot].begin(), desc.emit.squirt[slot].end(), [&](const auto& key) {
            return key.amount > 0.0f &&
                   std::any_of(frame.sc2AnimPlayers.begin(), frame.sc2AnimPlayers.end(),
                               [&](const auto& player) { return player.stc == key.stc; });
        });
}

/// A few launches of slot @p slot at this pose, over their lives.
void CoverParticles(const particle::sc2::EmitterDesc& desc,
                    const FrameState::ParticleFrameState& state,
                    const FrameState::ParticleFrameState::Sc2ParticleFrame& s, usize slot,
                    f32 seconds, sc2::Rng& rng, Cover& cover) {
    using particle::sc2::InstanceType;
    particle::sc2::InitInputs in = particle::sc2::SpawnInputsOf(desc, s, {seconds, s.overlayPhase});
    in.worldMatrix = state.transform;
    in.slot = static_cast<u32>(slot);
    in.hasBone = slot > 0;
    in.boneMatrix = in.hasBone ? s.slots[slot - 1].boneWorld : state.transform;
    particle::sc2::InitState at;
    at.curPos = state.worldPosition;
    std::array<particle::sc2::SpawnedElement, kLaunches> born;
    particle::sc2::InitSpawned(rng, in, {}, at, born);

    const particle::sc2::DragLanes drag = particle::sc2::ComputeDragLanes(desc.motion.drag);
    const f32 scale = LongestRow(state.transform);
    const InstanceType type = particle::sc2::InstanceTypeOf(desc.look.instanceType);
    const i32 size = sc2::MidChannel::Size;
    particle::sc2::AnalyticInputs now;
    now.drag = drag.drag;
    now.invDrag = drag.invDrag;
    now.gravityZ = desc.motion.gravity3.z;
    now.instanceType = desc.look.instanceType;
    now.tailLength = desc.look.tailLength;
    now.fixedTailLength = desc.Has(particle::ParticleFlag::FixTailLengthOnCreation);
    now.clampedTailLength = desc.Has(particle::ParticleFlag::ClampTailLength);
    for (const particle::sc2::SpawnedElement& e : born) {
        now.position = e.position;
        now.velocity0 = e.velocity;
        now.invMass = e.invMass;
        now.deathTime = e.deathTime - e.birthTime;
        if (!(now.deathTime > 0.0f) || !(now.invMass > 0.0f))
            continue;
        // The keys are signed: a size past zero draws the quad turned over.
        const auto key = [&](usize k) {
            return static_cast<f32>(static_cast<i16>(e.size[k])) / sc2::kSizeQuant;
        };
        for (const f32 age : kAges) {
            now.systemTime = age * now.deathTime;
            now.size = std::abs(sc2::vs::InterpolateValue(
                age, key(0), key(1), key(2), desc.look.midTime[size],
                1.0f / desc.look.midTime[size], desc.look.midHold[size], desc.look.sizeSmoothing));
            const f32 half = now.size * scale;
            if (!(half > 0.0f))
                continue;
            const particle::sc2::AnalyticStep step = particle::sc2::StepAnalytic(now);
            if (desc.motion.killRadius > 0.0f &&
                step.displacement.length() > desc.motion.killRadius)
                break;
            Vector3f p = step.position, along = step.velocity;
            if (!desc.emit.worldSpace) {
                p = ::whiteout::transform_point(p, state.transform);
                along = ::whiteout::transform_point(along, state.transform) - state.worldPosition;
            }
            if (desc.Has(particle::ParticleFlag::CollideTerrain))
                p.z = (std::max)(p.z, 0.0f);
            cover.Add(p, half);
            const f32 speed = along.length();
            if ((type != InstanceType::Tail && type != InstanceType::Trail) || !(speed > 0.0f))
                continue;
            // A streak's ends: a Tail is centred on the particle, a Trail behind it.
            const f32 tail =
                now.fixedTailLength
                    ? step.tailLength
                    : (std::max)(step.tailLength, step.velocity.length() * step.tailLength);
            const Vector3f reach = along * (half * tail / speed);
            cover.Add(p - (type == InstanceType::Trail ? reach * 2.0f : reach), half);
            if (type == InstanceType::Tail)
                cover.Add(p + reach, half);
        }
    }
}

/// A trail's segments launched at this pose, over their lives; a spline whole.
void CoverRibbon(const ribbon::RibbonDesc& desc, const FrameState::RibbonFrameState& state,
                 Cover& cover) {
    const auto& s = state.sc2;
    const auto& d = desc.sc2;
    if (d.hasSpline) {
        ribbon::RibbonForecast strip;
        const ribbon::RibbonState now = ribbon::ToRibbonState(state, {});
        if (ribbon::ForecastSc2(desc, [&](usize, i32) { return now; }, {}, {}, strip))
            for (const ribbon::ForecastNode& n : strip.nodes)
                cover.Add(n.position, n.halfWidth);
        return;
    }
    const sc2::vs::Mat3 basis = ribbon::sc2::YawPitchBasis(s.yawDeg, s.pitchDeg, d.SwapsYawPitch());
    const Vector3f origin = Origin(state.transform);
    const Vector3f launch =
        ::whiteout::transform_point(Vector3f{basis.m[2][0], basis.m[2][1], basis.m[2][2]} * s.speed,
                                    state.transform) -
        origin;
    const f32 speed = launch.length();
    const f32 scale = LongestRow(state.transform);
    // A trail ended by its length reaches no further than that from its head,
    // and lives as long as it takes to run it.
    const bool cut = d.cullMethod == ribbon::CullMethod::Length;
    const f32 length = s.maxLength * scale;
    const f32 life = !cut ? s.lifetime : speed > kStillRibbon ? length / speed : 0.0f;
    const f32 half = 0.5f * scale * (std::max)({s.size3.x, s.size3.y, s.size3.z});
    if (!(life >= 0.0f) || !(half > 0.0f) || !(d.mass > 0.0f))
        return;
    const particle::sc2::DragLanes drag = particle::sc2::ComputeDragLanes(d.drag);
    for (const f32 age : kAges) {
        Vector3f run =
            sc2::vs::CalculateDisplacementAndVelocity(age * life, launch, d.mass, 1.0f / d.mass,
                                                      drag.drag, drag.invDrag, -d.gravity3.z)
                .displacement;
        if (const f32 ran = run.length(); cut && ran > length)
            run = run * (length / ran);
        cover.Add(origin + run, half);
    }
}

} // namespace

ModelBounds M3EffectBounds(M3ModelAdapter& source, i32 sequence) {
    const auto particles = source.GetSc2ParticleConfigs();
    const auto ribbons = source.GetSc2RibbonConfigs();
    if (particles.empty() && ribbons.empty())
        return {};
    std::vector<std::shared_ptr<particle::EmitterDesc>> emitters;
    for (const auto& config : particles)
        emitters.push_back(particle::DescFromSc2ParticleConfig(config, particles));
    std::vector<ribbon::RibbonDesc> trails;
    for (const auto& config : ribbons)
        trails.push_back(ribbon::DescFromSc2Config(config));

    const ::whiteout::m3::Model& model = source.SourceModel();
    const std::vector<i32> billboards = BillboardsOf(model);
    const std::vector<renderer::model::SequenceInfo> sequences = source.GetSequences();
    // -1 is the bind pose, all a model without sequences has.
    const auto during = [&](i32 index) {
        const auto played =
            index < 0 ? renderer::model::SequenceInfo{} : sequences[static_cast<usize>(index)];
        const i32 length = (std::max)(played.endMs - played.startMs, 0);
        std::vector<Cover> covers(emitters.size()), strips(trails.size());
        sc2::Rng rng(0x5EED5u, 0u);
        for (i32 m = 0; m < kMoments; ++m) {
            ClipRef clip;
            clip.sequence = index;
            clip.elapsedMs = length * m / kMoments;
            clip.timeMs = played.startMs + clip.elapsedMs;
            clip.loop = !played.nonLooping;
            PoseRequest request;
            request.clips = {&clip, 1};
            request.cameraPos = kToEye * kEyeDistance;
            request.view = Matrix44f::look_at_rh(request.cameraPos, {0, 0, 0}, {0, 0, 1});
            const FrameState frame = source.Evaluate(request);
            const auto turned = [&](Cover& cover, u32 bone, const Vector3f& origin) {
                const i32 by = bone < billboards.size() ? billboards[bone] : -1;
                cover.Turned(by < 0 ? 0.0f
                                    : (origin - Origin(frame.boneWorldMatrices[by])).dot(kToEye));
            };
            const f32 seconds = static_cast<f32>(clip.elapsedMs) * 0.001f;
            for (const FrameState::ParticleFrameState& state : frame.particleStates) {
                const auto& desc = emitters[static_cast<usize>(state.emitterId)]->sc2;
                if (!state.sc2.active)
                    continue;
                auto s = state.sc2;
                particle::sc2::ConvertBezierKeys(s, desc);
                const auto& record = model.particleEmitters[static_cast<usize>(state.emitterId)];
                Cover& cover = covers[static_cast<usize>(state.emitterId)];
                for (usize slot = 0; slot <= s.slots.size(); ++slot) {
                    if (!Emits(desc, frame, s, slot))
                        continue;
                    const u32 copy = slot == 0 ? 0u : record.copyIndices[slot - 1];
                    if (slot == 0)
                        turned(cover, record.boneIndex, state.worldPosition);
                    else if (copy < model.particleEmitterCopies.size())
                        turned(cover, model.particleEmitterCopies[copy].boneIndex,
                               Origin(s.slots[slot - 1].boneWorld));
                    CoverParticles(desc, state, s, slot, seconds, rng, cover);
                }
            }
            for (const FrameState::RibbonFrameState& state : frame.ribbonStates) {
                if (!(state.visibility > 0.0f) || !state.sc2.active)
                    continue;
                Cover& strip = strips[static_cast<usize>(state.emitterId)];
                turned(strip, model.ribbonEmitters[static_cast<usize>(state.emitterId)].boneIndex,
                       Origin(state.transform));
                CoverRibbon(trails[static_cast<usize>(state.emitterId)], state, strip);
            }
        }
        ModelBounds box;
        for (Cover& cover : covers)
            cover.GrowInto(box);
        for (Cover& strip : strips)
            if (strip.Spread() > kStillRibbon)
                strip.GrowInto(box);
        return box;
    };

    const i32 count = static_cast<i32>(sequences.size());
    ModelBounds box = count == 0 || (sequence >= 0 && sequence < count)
                          ? during(count == 0 ? -1 : sequence)
                          : ModelBounds{};
    for (i32 i = 0; i < count && !box.valid; ++i)
        if (i != sequence)
            box = during(i);
    return box;
}

} // namespace whiteout::flakes::io

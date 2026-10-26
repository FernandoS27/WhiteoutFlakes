// The soft bodies' Problems rows (EDIT_MODE_SOFTBODY_DESIGN.md §16): what a
// target cannot hold, and what the user may want to know before a bake. Found
// with the Physics workspace's rows (physics_problems.h) and listed with them.

#include "edit/physics_problems.h"

#include "edit/pose_stage_edits.h"
#include "edit/soft_edits.h"

#include <whiteout/models/wem/anim/track_read.h>
#include <whiteout/models/wem/geometry/attributes.h>
#include <whiteout/models/wem/physics/soft_region.h>
#include <whiteout/models/wem/reflect_bytes.h>
#include <whiteout/models/wem/physics/soft_run.h>
#include <whiteout/models/wem/physics/soft_step.h>

#include <algorithm>
#include <array>
#include <cmath>
#include <cstdio>
#include <optional>
#include <set>
#include <vector>

namespace whiteout::flakes::edit {

namespace {

namespace geom = wem::geom;

/// A point this far from where the effects ask it, over their largest move,
/// is worth a row; a bake whose lumps miss by this much on the whole is worth
/// the trial that reads it; and a remake at more *Detail* is worth its bakes
/// where it leaves at most this share of what they miss on the whole.
constexpr f32 kSoftFollowsAsked = 0.2f;
constexpr f32 kSoftFollowsRead = 0.01f;
constexpr f32 kSoftDetailWorth = 0.75f;

bool Targets(const wem::Document& document, wem::ProfileId profile) {
    return document.defaultProfile == profile ||
           std::find(document.profiles.begin(), document.profiles.end(), profile) != document.profiles.end();
}

/// The most palette slots, and the most distinct sets of them, that one
/// section of a soft mesh binds: a geoset's bones, and a classic geoset's
/// matrix groups. And the same with a section's faces that have a point of
/// the body counted apart from its faces with none.
SoftCrowding CrowdingOf(const wem::Model& model, const wem::SoftBody& body, wem::SoftWeights weights) {
    SoftCrowding worst;
    const wem::SoftDeformer deformer(model, weights);
    const std::vector<std::vector<u8>> soft = wem::SoftSections(model);
    for (const u32 m : body.meshes) {
        if (m >= model.meshes.size() || !deformer.soft(m))
            continue;
        const wem::Mesh& mesh = model.meshes[m];
        const std::span<const u32> sectionOf = mesh.faceSections();
        const std::span<const u32> bodyOf = mesh.attributes.get<u32>(geom::names::kSoftBody, geom::Domain::Vertex);
        const geom::FaceSet& faces = mesh.faceSet();
        // Per section, then by whether the face has a point of the body.
        std::vector<std::array<std::set<u32>, 2>> slots(mesh.sections.size());
        std::vector<std::array<std::set<std::vector<u32>>, 2>> groups(mesh.sections.size());
        std::size_t corner = 0;
        for (std::size_t f = 0; f < faces.faceCount(); ++f) {
            const u32 section = f < sectionOf.size() ? sectionOf[f] : 0;
            const u32 valence = faces.faceValence[f];
            u32 held = 0;
            for (u32 k = 0; k < valence; ++k) {
                const u32 v = faces.cornerVertex[corner + k];
                held = v < bodyOf.size() && bodyOf[v] == body.id ? 1 : held;
            }
            for (u32 k = 0; k < valence && section < slots.size() && soft[m][section] != 0; ++k) {
                std::vector<u32> group;
                for (const geom::Influence& influence : deformer.influences(m, faces.cornerVertex[corner + k]))
                    if (influence.weight > 0.0f) {
                        slots[section][held].insert(influence.bone);
                        group.push_back(influence.bone);
                    }
                std::sort(group.begin(), group.end());
                groups[section][held].insert(std::move(group));
            }
            corner += valence;
        }
        for (std::size_t s = 0; s < slots.size(); ++s) {
            std::set<u32> all = slots[s][0];
            all.insert(slots[s][1].begin(), slots[s][1].end());
            std::set<std::vector<u32>> sets = groups[s][0];
            sets.insert(groups[s][1].begin(), groups[s][1].end());
            worst.slots = std::max(worst.slots, static_cast<u32>(all.size()));
            worst.groups = std::max(worst.groups, static_cast<u32>(sets.size()));
            for (const u32 side : {0u, 1u}) {
                worst.splitSlots = std::max(worst.splitSlots, static_cast<u32>(slots[s][side].size()));
                worst.splitGroups = std::max(worst.splitGroups, static_cast<u32>(groups[s][side].size()));
            }
        }
    }
    return worst;
}

/// How thick the body is under @p place at the bind: from it, inward, to the
/// nearest face of the body's solid. None where nothing lies behind it.
std::optional<f32> ThicknessUnder(const wem::SoftRig& rig, const wem::SoftVolume& volume, const wem::SoftPlaceAt& place) {
    const std::vector<wem::SoftPoint>& points = rig.points().points;
    const Vector3f direction = place.normal * -1.0f;
    // From just under the surface, so the place's own face is behind the ray.
    const Vector3f origin = place.at + direction * (rig.points().size * 1e-4f);
    std::optional<f32> nearest;
    for (const std::array<u32, 3>& triangle : volume.triangles) {
        const Vector3f a = points[triangle[0]].at;
        const Vector3f ab = points[triangle[1]].at - a;
        const Vector3f ac = points[triangle[2]].at - a;
        const Vector3f p = cross(direction, ac);
        const f32 det = ab.dot(p);
        if (std::abs(det) < 1e-20f)
            continue;
        const Vector3f s = origin - a;
        const f32 u = s.dot(p) / det;
        const Vector3f q = cross(s, ab);
        const f32 v = direction.dot(q) / det;
        const f32 t = ac.dot(q) / det;
        if (u < 0.0f || v < 0.0f || u + v > 1.0f || t <= 0.0f)
            continue;
        if (!nearest || t < *nearest)
            nearest = t;
    }
    return nearest;
}

/// Whether an effect of @p body reads the body's volume.
bool ReadsVolume(const wem::SoftEffect& effect) {
    return effect.enabled && (effect.kind == wem::SoftEffectKind::Inflate ||
                              (effect.bulge && effect.bulge->keepVolume) || (effect.wobble && effect.wobble->keepVolume));
}

bool HasSurfacePlace(const wem::SoftEffect& effect) {
    return effect.enabled && effect.place.mesh != wem::kInvalidIndex &&
           ((effect.bulge && effect.bulge->along == wem::SoftAlong::Surface) ||
            (effect.inflate && effect.inflate->towardPlace && effect.inflate->along == wem::SoftAlong::Surface));
}

bool Rolls(const wem::SoftEffect& effect) {
    return effect.enabled && effect.wobble && effect.wobble->pattern == wem::SoftWobblePattern::Roll;
}

/// A Ripple the lumps have to draw: along the surface. Along the bones it is
/// the lumps' own scale.
bool Ripples(const wem::SoftEffect& effect) {
    return effect.enabled && effect.ripple && effect.ripple->along == wem::SoftAlong::Surface;
}

/// `TrySoftDetail`, found once for a bake of a body as it stands: the rows
/// are found again at every edit, and a trial is a remake and a dozen fits.
SoftDetailTrial DetailTrialOf(const wem::Document& document, u32 model, wem::ProfileId profile, const wem::SoftBody& body,
                              u32 clip, u32 detail) {
    struct Tried {
        u64 key = 0;
        SoftDetailTrial trial;
    };
    static std::vector<Tried> tried;
    const wem::PhysicsBake& record = *document.clips[clip].physics->baked;
    u64 key = 1469598103934665603ull;
    for (const u8 byte : wem::ReflectBytes(body))
        key = (key ^ byte) * 1099511628211ull;
    for (u64 value : {record.inputs, record.written, static_cast<u64>(model), static_cast<u64>(clip),
                      static_cast<u64>(detail), static_cast<u64>(profile)})
        for (int i = 0; i < 8; ++i, value >>= 8)
            key = (key ^ (value & 0xFFu)) * 1099511628211ull;
    for (const Tried& each : tried)
        if (each.key == key)
            return each.trial;
    if (tried.size() >= 32)
        tried.erase(tried.begin());
    tried.push_back({key, TrySoftDetail(document, model, profile, body.id, clip, detail)});
    return tried.back().trial;
}

} // namespace

SoftCrowding SoftCrowdingOf(const wem::Document& document, u32 model, u32 body, bool byGroups) {
    const wem::SoftBody* found = model < document.models.size() ? document.models[model].physics.softBody(body) : nullptr;
    return found != nullptr ? CrowdingOf(document.models[model], *found,
                                         byGroups ? wem::SoftWeights::EqualShares : wem::SoftWeights::Bytes)
                            : SoftCrowding{};
}

std::vector<PhysicsProblem> FindSoftProblems(const wem::Document& document, u32 model, wem::ProfileId profile) {
    std::vector<PhysicsProblem> out;
    if (model >= document.models.size())
        return out;
    const wem::Model& owner = document.models[model];
    if (owner.physics.soft.empty())
        return out;
    const bool classic = profile == wem::ProfileId::Wc3Classic || Targets(document, wem::ProfileId::Wc3Classic);
    const bool counted = classic || Targets(document, wem::ProfileId::Wow);
    u32 bones = 0;
    for (const wem::Node& node : owner.nodes.nodes)
        bones += node.kind == wem::NodeKind::Bone && !node.removed ? 1 : 0;
    u32 added = 0;
    for (const wem::SoftBody& body : owner.physics.soft)
        for (const wem::SoftLump& lump : body.lumps)
            added += lump.kind != wem::SoftLumpKind::Bone ? 1 : 0;

    for (const wem::SoftBody& body : owner.physics.soft) {
        const SoftReadout read = ReadSoftBody(document, model, profile, body.id);
        const auto add = [&](wem::Severity severity, ProblemKind kind, const char* key, std::string subject,
                             ProblemFix fix = ProblemFix::None, u32 detail = 0) {
            PhysicsProblem problem;
            problem.severity = severity;
            problem.kind = kind;
            problem.key = key;
            problem.subject = std::move(subject);
            problem.fix = fix;
            problem.profile = profile;
            problem.soft = body.id;
            problem.detail = detail;
            out.push_back(std::move(problem));
        };
        const auto numbered = [&](u32 n) { return body.name + ", " + std::to_string(n); };
        // Bones and lumps over what a byte names (WoW, and a classic file).
        if (counted && bones + added > 256) {
            const u32 over = bones + added - 256;
            const u32 spread = read.surface - read.claimed;
            add(wem::Severity::Error, ProblemKind::SoftTooManyBones, "physics.problem.soft_too_many_bones",
                numbered(bones + added), spread >= over ? ProblemFix::SoftDetail : ProblemFix::None,
                spread >= over ? spread - over : 0);
        }
        // A geoset's palette, and a classic geoset's groups. Its Fix is the
        // split, where the region in a section of its own would be under. An
        // `.m3` region is split at its bone budget by the export itself.
        if (const SoftCrowding crowd = CrowdingOf(owner, body, wem::SoftWeights::Bytes);
            crowd.slots > 256 && !wem::IsStarCraft(profile))
            add(wem::Severity::Error, ProblemKind::SoftPalette, "physics.problem.soft_palette", body.name,
                crowd.splitSlots <= 256 ? ProblemFix::SoftSplit : ProblemFix::None);
        if (classic) {
            const SoftCrowding crowd = CrowdingOf(owner, body, wem::SoftWeights::EqualShares);
            const u32 groups = crowd.groups;
            if (groups > 256)
                add(wem::Severity::Warning, ProblemKind::SoftClassicGroups, "physics.problem.soft_classic_groups",
                    numbered(groups), crowd.splitGroups <= 256 ? ProblemFix::SoftSplit : ProblemFix::None);
            add(wem::Severity::Info, ProblemKind::SoftClassicShares, "physics.problem.soft_classic_shares", body.name);
        }
        if (!read.lanesForProfile)
            add(wem::Severity::Warning, ProblemKind::SoftLanesProfile, "physics.problem.soft_lanes_profile", body.name,
                ProblemFix::SoftRemake);
        // A lump has no child bone (§6.5), and Make sees to it. A bone deleted
        // since can leave a lump of the surface on its heir, where the body
        // uses that bone as it is: a bake keys the bone in place, and the lump
        // takes its departure on top of its own. A remake copies the bone.
        const bool onBone = std::any_of(body.lumps.begin(), body.lumps.end(), [&](const wem::SoftLump& lump) {
            return lump.kind == wem::SoftLumpKind::Surface && lump.carrier != wem::kInvalidNode &&
                   std::any_of(body.lumps.begin(), body.lumps.end(), [&](const wem::SoftLump& own) {
                       return own.kind == wem::SoftLumpKind::Bone && own.node == lump.carrier &&
                              !SoftIsStrandBone(body, own.node);
                   });
        });
        if (onBone)
            add(wem::Severity::Warning, ProblemKind::SoftLumpOnBone, "physics.problem.soft_lump_on_bone", body.name,
                ProblemFix::SoftRemake);
        // Nor is a bone a stage places or reads used as it is (§6.5): the stage
        // writes over what a bake keys on it, or hands its departure on to
        // what it moves. Make sees to that too; a stage made since does not.
        const u32 staged = static_cast<u32>(std::count_if(body.lumps.begin(), body.lumps.end(), [&](const wem::SoftLump& lump) {
            return lump.kind == wem::SoftLumpKind::Bone && !SoftIsStrandBone(body, lump.node) &&
                   wem::SoftBoneIsStaged(owner, lump.node);
        }));
        if (staged > 0)
            add(wem::Severity::Warning, ProblemKind::SoftBoneStaged, "physics.problem.soft_bone_staged", numbered(staged),
                ProblemFix::SoftRemake);
        if (read.allOrNone > 0)
            add(wem::Severity::Info, ProblemKind::SoftAllOrNone, "physics.problem.soft_all_or_none",
                numbered(read.allOrNone));
        // Surface lumps that reach less than half the region: the bones that
        // would, three lumps each, where *Detail* has room for them.
        const u32 spread = read.surface - read.claimed;
        if (spread > 0 && read.reach < 0.5f) {
            u32 wanted = 1;
            while (wanted < read.count.bones.size() && read.count.largestShare(wanted) < 0.5f)
                ++wanted;
            const u32 detail = wanted * 3;
            char subject[160];
            std::snprintf(subject, sizeof subject, "%s, %.0f %%", body.name.c_str(),
                          static_cast<double>(read.reach * 100.0f));
            const bool fits = detail <= 96 && detail > spread;
            add(wem::Severity::Info, ProblemKind::SoftReach, "physics.problem.soft_reach", subject,
                fits ? ProblemFix::SoftDetail : ProblemFix::None, fits ? detail : 0);
        }
        // Bones that hang from the model itself (§6.2): a new clip that keys the
        // trunk alone leaves them where they stand.
        if (const std::vector<SoftLinkPlan> loose = PlanSoftLinks(document, model, body.id); !loose.empty()) {
            const bool any = std::any_of(loose.begin(), loose.end(),
                                         [](const SoftLinkPlan& link) { return link.to != wem::kInvalidNode; });
            add(wem::Severity::Info, ProblemKind::SoftParentless, "physics.problem.soft_parentless",
                numbered(static_cast<u32>(loose.size())), any ? ProblemFix::SoftLink : ProblemFix::None);
        }
        // The bake (§11.4). A clip an effect of this body acts in, and not
        // baked: a file plays it without the body.
        if (!body.effects.empty()) {
            u32 unbaked = 0;
            for (u32 c = 0; c < document.clips.size(); ++c) {
                const wem::Clip& clip = document.clips[c];
                if (clip.model != model || wem::IsGlobalLoop(clip) || (clip.physics && clip.physics->baked))
                    continue;
                const bool acts = std::any_of(body.effects.begin(), body.effects.end(), [&](const wem::SoftEffect& effect) {
                    return effect.enabled &&
                           (effect.everywhere || !wem::SoftSpansOf(document, model, c, body.id, effect.id).empty());
                });
                unbaked += acts ? 1 : 0;
            }
            if (unbaked > 0)
                add(wem::Severity::Warning, ProblemKind::SoftUnbaked, "physics.problem.soft_unbaked", numbered(unbaked));
            // Bones a bake keys in place: said before it does.
            // A game that plays a clip's physics from its source puts their
            // keys back on export, and the motion with them.
            if (const usize bones = SoftBonesKeyedInPlace(document, model, body.id).size(); bones > 0) {
                const bool lost = SoftCopiesEveryBone(profile);
                add(lost ? wem::Severity::Warning : wem::Severity::Info, ProblemKind::SoftKeysChanged,
                    lost ? "physics.problem.soft_keys_lost" : "physics.problem.soft_keys_changed",
                    numbered(static_cast<u32>(bones)), ProblemFix::SoftCopyAll);
            }
            // A baked clip in which a point of the body is over a fifth of the
            // effects' largest move from where they ask it (§6.6), where more
            // *Detail* brings the lumps nearer. It does not always: a point on
            // four bones has no weight to give a lump of the surface, and the
            // two faces of a thin part are asked apart. So the remake is tried
            // on a copy first, and a row it would not answer is not shown: the
            // panel's line and *Show: The goal* say how the lumps follow.
            f32 worst = 0.0f;
            u32 where = wem::kInvalidIndex;
            for (u32 c = 0; c < document.clips.size(); ++c) {
                const wem::Clip& clip = document.clips[c];
                if (clip.model != model || !clip.physics || !clip.physics->baked)
                    continue;
                const wem::PhysicsBake& record = *clip.physics->baked;
                for (std::size_t i = 0; i < record.softIds.size() && i < record.softFollows.size(); ++i)
                    if (record.softIds[i] == body.id && record.softFollows[i] > worst) {
                        worst = record.softFollows[i];
                        where = c;
                    }
            }
            const u32 detail = body.detail == 0 ? 16u : std::min<u32>(body.detail * 2, 96);
            if (worst > kSoftFollowsRead && detail > body.detail) {
                const SoftDetailTrial trial = DetailTrialOf(document, model, profile, body, where, detail);
                if (trial.worst > kSoftFollowsAsked && trial.remade <= kSoftDetailWorth * trial.now) {
                    char subject[200];
                    std::snprintf(subject, sizeof subject, "%s, %s, %.0f %%", body.name.c_str(),
                                  document.clips[where].name.c_str(), static_cast<double>(trial.worst * 100.0f));
                    add(wem::Severity::Warning, ProblemKind::SoftFollows, "physics.problem.soft_follows", subject,
                        ProblemFix::SoftDetail, detail);
                }
            }
            // What its Jiggle did in the clips baked with it (§8.3), from their records.
            u32 limited = 0, moving = 0;
            for (const wem::Clip& clip : document.clips) {
                if (clip.model != model || !clip.physics || !clip.physics->baked)
                    continue;
                const wem::PhysicsBake& record = *clip.physics->baked;
                for (std::size_t i = 0; i < record.softIds.size(); ++i) {
                    if (record.softIds[i] != body.id)
                        continue;
                    limited += i < record.softPush.size() && record.softPush[i] > 1.0f ? 1 : 0;
                    moving += !clip.looping && i < record.softAtEnd.size() && record.softAtEnd[i] > 0.1f ? 1 : 0;
                }
            }
            if (limited > 0)
                add(wem::Severity::Info, ProblemKind::SoftPushLimited, "physics.problem.soft_push_limited",
                    numbered(limited));
            if (moving > 0)
                add(wem::Severity::Warning, ProblemKind::SoftMovingAtEnd, "physics.problem.soft_moving_at_end",
                    numbered(moving));
            // A bone the body moves as a lump that a Spring stage carries as well.
            u32 sprung = 0;
            for (const wem::SoftLump& lump : body.lumps) {
                if (lump.kind != wem::SoftLumpKind::Bone)
                    continue;
                sprung += std::any_of(owner.poseStages.begin(), owner.poseStages.end(), [&](const wem::PoseStage& stage) {
                    return stage.enabled && stage.kind == wem::StageKind::Spring &&
                           std::find(stage.driven.begin(), stage.driven.end(), lump.node) != stage.driven.end();
                }) ? 1 : 0;
            }
            if (sprung > 0)
                add(wem::Severity::Info, ProblemKind::SoftAndSpring, "physics.problem.soft_and_spring",
                    numbered(sprung));
        }
        // A Bulge from contact (§8.2): it has no lumps of its own, where the
        // collider will press not being known when they are placed, so it
        // wants them spread; and with nothing to meet it does nothing.
        for (const wem::SoftEffect& effect : body.effects) {
            if (!effect.enabled || !effect.bulge || effect.bulge->from != wem::SoftComesFrom::Contact)
                continue;
            const std::string named = body.name + ", " + effect.name;
            const bool meets = std::any_of(body.colliders.begin(), body.colliders.end(),
                                           [&](u32 id) { return owner.physics.collider(id) != nullptr; });
            if (!meets) {
                add(wem::Severity::Warning, ProblemKind::SoftContactNone, "physics.problem.soft_contact_none", named);
                out.back().effect = effect.id;
            } else if (body.detail < 32) {
                add(wem::Severity::Info, ProblemKind::SoftContactDetail, "physics.problem.soft_contact_detail", named,
                    ProblemFix::SoftDetail, 32);
                out.back().effect = effect.id;
            }
        }
        // What the effects ask of the body's shape: read from it as they read it.
        const auto asks = [&](bool (*of)(const wem::SoftEffect&)) {
            return std::any_of(body.effects.begin(), body.effects.end(), of);
        };
        if (!asks(ReadsVolume) && !asks(HasSurfacePlace) && !asks(Rolls) && !asks(Ripples))
            continue;
        const wem::SoftStepper stepper(document, model, body.id);
        if (stepper.empty())
            continue;
        const wem::SoftRig& rig = stepper.rig();
        if (asks(ReadsVolume) && !stepper.volume().encloses)
            add(wem::Severity::Info, ProblemKind::SoftFlat, "physics.problem.soft_flat", body.name);
        for (const wem::SoftEffect& effect : body.effects) {
            const std::string named = body.name + ", " + effect.name;
            if (HasSurfacePlace(effect)) {
                // A place on a part thinner than its radius: the far face is within reach.
                const wem::SoftPlaceAt place = wem::ResolveSoftPlace(owner, rig, effect.place);
                const f32 radius = effect.place.radius > 0.0f ? effect.place.radius : 0.3f * rig.points().size;
                const std::optional<f32> thick = place.valid ? ThicknessUnder(rig, stepper.volume(), place) : std::nullopt;
                if (thick && *thick < radius) {
                    add(wem::Severity::Warning, ProblemKind::SoftThinPlace, "physics.problem.soft_thin_place", named,
                        ProblemFix::SoftRadius);
                    out.back().effect = effect.id;
                    out.back().radius = *thick;
                }
                // A place that claims no lumps of its own (§6.2): spread over
                // several bones, or on points with no weight to spare. Under a
                // classic group's shares none does, and that has its own row.
                if (wem::SoftEffectClaims(effect) && !body.equalShares) {
                    const wem::SoftPlaceRoom room = wem::SoftPlaceRoomOf(owner, rig.points(), effect);
                    if (room.valid && !room.pays()) {
                        add(wem::Severity::Info, ProblemKind::SoftPlaceShared, "physics.problem.soft_place_shared", named);
                        out.back().effect = effect.id;
                    }
                }
            }
            if (Rolls(effect) || Ripples(effect)) {
                // A wave needs five lumps along it to be drawn (§8.4, §8.9): the
                // share of the body's lumps that one wavelength spans.
                const f32 waves =
                    1.0f / std::max(Rolls(effect) ? effect.wobble->size : effect.ripple->wavelength, 0.5f);
                const u32 lumps = static_cast<u32>(body.lumps.size());
                const u32 wanted = static_cast<u32>(std::ceil(5.0f * std::max(waves, 1.0f)));
                if (lumps < wanted) {
                    const u32 detail = body.detail + (wanted - lumps);
                    add(wem::Severity::Warning, ProblemKind::SoftWaveDetail, "physics.problem.soft_wave_detail", named,
                        detail <= 96 ? ProblemFix::SoftDetail : ProblemFix::None, detail <= 96 ? detail : 0);
                }
            }
        }
    }
    return out;
}

StageEdit FixStageProblem(wem::Document& document, u32 model, const PhysicsProblem& problem, const char* name) {
    if (problem.fix == ProblemFix::SoftLink)
        return LinkSoftParentless(document, model, problem.soft, name);
    return {};
}

} // namespace whiteout::flakes::edit

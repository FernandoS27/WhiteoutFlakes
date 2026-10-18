#pragma once

// ============================================================================
// The carry census's comparator (EDIT_MODE_SC2_PROFILE_PLAN.md S0.1): a
// canonical text per kind of `.m3` record, and what an export is allowed to
// change. The census reads it over both storages; the entry gate (S3a) reads it
// over the models a user enters, saves and exports.
// ============================================================================

#include "whiteout/flakes/types.h"

#include <whiteout/models/m3/structures.h>
#include <whiteout/models/m3/writer.h>

#include <algorithm>
#include <array>
#include <cctype>
#include <cmath>
#include <cstdlib>
#include <map>
#include <set>
#include <string>
#include <vector>

namespace m3carry {

using namespace whiteout;
using namespace whiteout::flakes;
namespace m3 = ::whiteout::m3;


enum class Kind : u8 {
    Rig,
    Skin, ///< Each region's palette: changed only by the import's weld, reported.
    Seqs,
    Stc,
    Ids,
    Sts,
    Evnt,
    Bbsc,
    Patu,
    Trgd,
    Ikjt,
    Ssgs,
    Shbx,
    Atvl,
    Proj,
    Att,
    Cam,
    Lite,
    Msec,
    Mat,
    Cms,
    Madd,
    M3a,   ///< Each external animation's containers, as the `.m3a` holds them.
    Rules, ///< `CheckEditorRules` on the export.
    Par,   ///< Each `PAR_`, by bytes, its material by name and its fallback pair apart.
    Parf,  ///< Each `PAR_`'s fallback force pair, which the exporter derives.
    Parc,  ///< Each `PARC`.
    Rib,   ///< Each `RIB_`, as `Par` is.
    Ribf,  ///< Each `RIB_`'s fallback force pair.
    For,   ///< Each `FOR_`.
    Phrb,  ///< Each `PHRB` with its `PHSH` shapes, by bytes (EDIT_MODE_SC2_PHYSICS_PLAN.md S8f).
    Phyj,  ///< Each `PHYJ`.
    Phcl,  ///< Each `PHCL` with its colliders and proxies.
    Count,
};

constexpr std::array<const char*, static_cast<usize>(Kind::Count)> kKindNames = {
    "rig",  "skin", "seqs", "stc",  "ids",  "sts",  "evnt", "bbsc", "patu", "trgd", "ikjt", "ssgs",
    "shbx", "atvl", "proj", "att",  "cam",  "lite", "msec", "mat",  "cms",  "madd", "m3a",  "rules",
    "par",  "parf", "parc", "rib",  "ribf", "for",  "phrb", "phyj", "phcl",
};

/// The kinds a phase has made its own: anything but `same` fails the case.
/// S1 claims all but `skin`, whose palettes the import's weld may reorder
/// and which is reported. X0 claims the effects but `rib`: two shipped ribbons
/// key `rotationAnimation` with AnimRef flag 0x8, which nothing carries.
constexpr std::array kClaimed = {Kind::Rig,  Kind::Seqs, Kind::Stc,  Kind::Ids,  Kind::Sts,  Kind::Evnt,
                                 Kind::Bbsc, Kind::Patu, Kind::Trgd, Kind::Ikjt, Kind::Ssgs, Kind::Shbx,
                                 Kind::Atvl, Kind::Proj, Kind::Att,  Kind::Cam,  Kind::Lite, Kind::Msec,
                                 Kind::Mat,  Kind::Cms,  Kind::Madd, Kind::M3a,  Kind::Rules, Kind::Par,
                                 Kind::Parf, Kind::Parc, Kind::Ribf, Kind::For};

enum class Verdict : u8 { Absent, Same, Differs, Lost, Gained, Count };

constexpr std::array<const char*, static_cast<usize>(Verdict::Count)> kVerdictNames = {
    "absent", "same", "differs", "lost", "gained",
};

inline std::string Lower(std::string text) {
    for (char& c : text)
        c = static_cast<char>(std::tolower(static_cast<unsigned char>(c)));
    return text;
}

inline std::string Env(const char* name) {
    const char* value = std::getenv(name);
    return value ? std::string(value) : std::string{};
}

/// A canonical text for one kind of record, so two models compare by string.
class Sig {
public:
    /// A NUL is spelled out: a counted name keeps its terminator, and a dump
    /// must not stop at it.
    Sig& operator<<(const std::string& text) {
        for (char c : text) {
            if (c == '\0')
                out_ += "\\0";
            else
                out_ += c;
        }
        out_ += '|';
        return *this;
    }
    Sig& operator<<(const char* text) {
        return *this << std::string(text);
    }
    Sig& operator<<(u64 value) {
        return *this << std::to_string(value);
    }
    Sig& operator<<(i64 value) {
        return *this << std::to_string(value);
    }
    Sig& operator<<(u32 value) {
        return *this << static_cast<u64>(value);
    }
    Sig& operator<<(i32 value) {
        return *this << static_cast<i64>(value);
    }
    Sig& operator<<(u16 value) {
        return *this << static_cast<u64>(value);
    }
    /// Rounded, so a float that came back through a matrix still matches.
    Sig& operator<<(f32 value) {
        const f64 step = 1e-4 * std::max(1.0, std::abs(static_cast<f64>(value)));
        return *this << static_cast<i64>(std::llround(value / step));
    }
    Sig& Bytes(const std::vector<u8>& bytes) {
        static constexpr char kHex[] = "0123456789abcdef";
        for (u8 b : bytes) {
            out_ += kHex[b >> 4];
            out_ += kHex[b & 15];
        }
        out_ += '|';
        return *this;
    }
    Sig& Line() {
        out_ += '\n';
        return *this;
    }
    const std::string& str() const {
        return out_;
    }

private:
    std::string out_;
};

/// One kind's records written alone, so their bytes compare whatever else the
/// export moved. Both sides are written at the same MODL version.
template <class Fill>
inline std::vector<u8> AloneBytes(Fill fill, i32 version = 29) {
    m3::Model alone;
    alone.setVersion(version);
    fill(alone);
    return m3::Writer().write(alone);
}

inline std::string BoneName(const m3::Model& model, u32 bone) {
    return bone < model.bones.size() ? model.bones[bone].name : "#" + std::to_string(bone);
}

/// The bone flags of the rig. The animated bits (0x2000, 0x200, 0x8000,
/// 0x4000) are not: they cache which AnimRefs are bound, which the export
/// states on every keyed one and solves from (`SolveBoneAnimFlags`), where a
/// few shipped files left keyed refs unbound.
inline u32 BoneFlags(const m3::Model&, const m3::Bone& bone) {
    return static_cast<u32>(bone.flags) & ~0xE200u;
}

/// The sub-track containers of one sequence, in its group's order.
inline std::vector<const m3::SubTrackContainer*> ContainersOf(const m3::Model& model, usize sequence) {
    std::vector<const m3::SubTrackContainer*> out;
    if (sequence >= model.animationGroups.size())
        return out;
    for (u32 index : model.animationGroups[sequence].subtrackIndices)
        if (index < model.subTrackCollections.size())
            out.push_back(&model.subTrackCollections[index]);
    return out;
}

/// The name of the material a `MATM` entry maps to: what an emitter's
/// material index means, since the export may number them otherwise.
inline std::string MaterialNameOf(const m3::Model& model, u32 index) {
    if (index >= model.materialMaps.size())
        return "#" + std::to_string(index);
    const m3::MaterialMap& map = model.materialMaps[index];
    const u32 at = map.materialIndex;
    switch (map.materialType) {
    case m3::MaterialType::Standard:
        return at < model.standardMaterials.size() ? model.standardMaterials[at].name : "?";
    case m3::MaterialType::Composite:
        return at < model.compositeMaterials.size() ? model.compositeMaterials[at].name : "?";
    case m3::MaterialType::DataDriven:
        return at < model.dataDrivenMaterials.size() ? model.dataDrivenMaterials[at].materialName : "?";
    default:
        return "type" + std::to_string(static_cast<u32>(map.materialType)) + ":" + std::to_string(at);
    }
}

/// What an AnimRef holds that nothing reads: its last word always, and its
/// interpolation and flags where nothing keys it. The export states them as
/// its defaults, so they are quieted and a record compares by what it holds.
/// An id of -1, which Heroes gives the refs it never animates (several share
/// it), names no track as 0 does; the export writes 0. A keyed ref's row is
/// read once, as whether it is 0 -- the loader then sets flag 0x10, by which
/// it steps -- so it is quieted to that: a stepping ref states a zero row,
/// the export's spelling, and any other states 1.
template <class T>
void QuietRef(m3::AnimRef<T>& ref, const std::set<u32>& keyed) {
    ref.unused = -1;
    if (keyed.count(ref.animId) != 0) {
        const bool step = (ref.flags & 0x10u) != 0 || ref.interpType == 0;
        ref.interpType = step ? 0 : 1;
        ref.flags = static_cast<u16>(ref.flags & ~0x10u);
        return;
    }
    ref.interpType = 0;
    ref.flags = 0;
    if (ref.animId == 0xFFFFFFFFu)
        ref.animId = 0;
}

inline std::set<u32> KeyedIds(const m3::Model& model) {
    std::set<u32> out;
    for (const m3::SubTrackContainer& stc : model.subTrackCollections)
        out.insert(stc.animIds.begin(), stc.animIds.end());
    return out;
}

template <class F>
inline void EachRef(m3::ParticleEmitter& p, F&& f) {
    f(p.initialSpeed);
    f(p.initialSpeedRandom);
    f(p.initialYaw);
    f(p.initialPitch);
    f(p.initialHorizontal);
    f(p.initialVertical);
    f(p.lifetime);
    f(p.lifetimeRandom);
    f(p.sizeAnimation);
    f(p.rotationAnimation);
    f(p.colorStart);
    f(p.colorMid);
    f(p.colorEnd);
    f(p.emissionRate);
    f(p.shapeOuter);
    f(p.shapeInner);
    f(p.outerRadius);
    f(p.innerRadius);
    f(p.sizeRandomAnimation);
    f(p.rotationRandomAnimation);
    f(p.colorStartRandom);
    f(p.colorMidRandom);
    f(p.colorEndRandom);
    f(p.squirtAmount);
    f(p.pitchAmplitude);
    f(p.pitchFrequency);
    f(p.yawAmplitude);
    f(p.yawFrequency);
    f(p.speedAmplitude);
    f(p.speedFrequency);
    f(p.sizeAmplitude);
    f(p.sizeFrequency);
    f(p.alphaAmplitude);
    f(p.alphaFrequency);
    f(p.colorAmplitude);
    f(p.colorFrequency);
    f(p.rotationAmplitude);
    f(p.rotationFrequency);
    f(p.horizontalAmplitude);
    f(p.horizontalFrequency);
    f(p.verticalAmplitude);
    f(p.verticalFrequency);
    f(p.particleVelocity);
    f(p.phaseShift);
    f(p.alphaThreshold);
    f(p.uvOffset);
    f(p.uvAngle);
    f(p.uvTiling);
    f(p.lowerBound);
    f(p.upperBound);
    f(p.trailEmissionRate);
    for (m3::AnimRef<Vector3f>& point : p.splineLineData)
        f(point);
}

template <class F>
inline void EachRef(m3::ParticleEmitterCopy& c, F&& f) {
    f(c.emissionRate);
    f(c.squirtAmount);
}

template <class F>
inline void EachRef(m3::RibbonEmitter& r, F&& f) {
    f(r.initialSpeed);
    f(r.initialSpeedRandom);
    f(r.initialYaw);
    f(r.initialPitch);
    f(r.initialHorizontal);
    f(r.initialVertical);
    f(r.lifetime);
    f(r.lifetimeRandom);
    f(r.sizeAnimation);
    f(r.rotationAnimation);
    f(r.colorStart);
    f(r.colorMid);
    f(r.colorEnd);
    f(r.maxLength);
    f(r.active);
    f(r.yawAmplitude);
    f(r.yawFrequency);
    f(r.pitchAmplitude);
    f(r.pitchFrequency);
    f(r.speedAmplitude);
    f(r.speedFrequency);
    f(r.sizeAmplitude);
    f(r.sizeFrequency);
    f(r.alphaAmplitude);
    f(r.alphaFrequency);
    f(r.particleVelocity);
    f(r.overlay);
    for (m3::SplineRibbon& point : r.splineRibbons) {
        f(point.velocityBaseFactor);
        f(point.velocityEndFactor);
        f(point.yawAmplitude);
        f(point.yawFrequency);
        f(point.pitchAmplitude);
        f(point.pitchFrequency);
        f(point.velocityAmplitude);
        f(point.velocityFrequency);
        f(point.yaw);
        f(point.pitch);
    }
}

template <class F>
inline void EachRef(m3::Force& force, F&& f) {
    f(force.strength);
    f(force.width);
    f(force.height);
    f(force.length);
}

/// Each emitter and force record's AnimRefs quieted (`QuietRef`).
template <class Record>
void Quiet(Record& record, const std::set<u32>& keyed) {
    EachRef(record, [&](auto& ref) { QuietRef(ref, keyed); });
}

/// A `PARC` by what it holds, at one record version.
inline std::string CopyOf(const m3::Model& model, u32 index, const std::set<u32>& keyed) {
    if (index >= model.particleEmitterCopies.size())
        return "#" + std::to_string(index);
    m3::ParticleEmitterCopy copy = model.particleEmitterCopies[index];
    copy.forceVersion(-1);
    Quiet(copy, keyed);
    Sig one;
    one.Bytes(AloneBytes([&](m3::Model& m) { m.particleEmitterCopies = {copy}; }));
    return one.str();
}

/// @p model's records of @p kind as text. @p sequences limits the sequence
/// kinds to the first ones -- the base model's, before any merged `.m3a`.
/// @p flagsOf states each bone's flags the way the original would.
/// @p keyedIn, when given, is the model whose keyed ids the effect kinds quiet
/// by: the export's for both sides, since it keys what an attached `.m3a` did.
inline std::string Signature(const m3::Model& model, Kind kind, usize sequences, const m3::Model& flagsOf,
                             const m3::Model* keyedIn = nullptr) {
    Sig sig;
    const std::set<u32> keyed =
        kind >= Kind::Par && kind <= Kind::Phcl ? KeyedIds(keyedIn ? *keyedIn : model) : std::set<u32>{};
    sequences = std::min(sequences, model.sequences.size());
    switch (kind) {
    case Kind::Rig: {
        if (model.bones.empty())
            return {};
        for (const m3::Bone& bone : model.bones)
            sig << bone.name << bone.parentIndex << BoneFlags(flagsOf, bone);
        sig.Line();
        for (const m3::InitialReference& ref : model.initialReference) {
            for (int r = 0; r < 4; ++r)
                for (int c = 0; c < 4; ++c)
                    sig << ref.matrix.data[r][c];
        }
        sig.Line();
        return sig.str();
    }
    case Kind::Skin: {
        if (model.bones.empty())
            return {};
        // Each region's skin, by bone name: the bones its vertices use, through
        // the pairs and the lookup window the region states (an index past it
        // is the root's). A palette entry nothing uses is not skin, and the
        // writer's order is not either.
        const std::vector<std::array<u8, 4>> indices = model.vertices.getBoneIndices();
        const std::vector<std::array<u8, 4>> weights = model.vertices.getBoneWeights();
        for (const m3::MeshDivision& division : model.divisions)
            for (const m3::Region& region : division.regions) {
                const u32 pairs = region.boneWeightPairs == 0 ? 4u : std::min<u32>(region.boneWeightPairs, 4u);
                std::vector<std::string> palette;
                for (u32 v = region.firstVertex; v < region.firstVertex + region.vertexCount && v < indices.size() &&
                                                 v < weights.size();
                     ++v)
                    for (u32 k = 0; k < pairs; ++k) {
                        if (weights[v][k] == 0)
                            continue;
                        const u32 at = region.firstBoneLookup + indices[v][k];
                        palette.push_back(indices[v][k] < region.boneLookupCount && at < model.boneLookup.size()
                                              ? BoneName(model, model.boneLookup[at])
                                              : BoneName(model, region.rootBone));
                    }
                std::sort(palette.begin(), palette.end());
                palette.erase(std::unique(palette.begin(), palette.end()), palette.end());
                sig << "regn";
                for (const std::string& name : palette)
                    sig << name;
                sig << "root" << BoneName(model, region.rootBone);
                sig.Line();
            }
        return sig.str();
    }
    case Kind::Seqs:
        for (usize at = 0; at < sequences; ++at) {
            const m3::Sequence& s = model.sequences[at];
            sig << s.name << s.startFrame << s.endFrame << s.moveSpeed << static_cast<u32>(s.flags) << s.frequency
                << s.replayStart << s.replayEnd << s.blendTime << s.index << s.id;
            sig.Line();
        }
        return sig.str();
    case Kind::Stc:
        // The layout: each sequence's containers, in order, with their priority
        // and whether they are transparent.
        for (usize s = 0; s < sequences; ++s) {
            sig << model.sequences[s].name;
            for (const m3::SubTrackContainer* stc : ContainersOf(model, s))
                sig << stc->name << stc->runsConcurrent << stc->animPriority;
            sig.Line();
        }
        return sig.str();
    case Kind::Ids:
        for (usize s = 0; s < sequences; ++s) {
            sig << model.sequences[s].name;
            for (const m3::SubTrackContainer* stc : ContainersOf(model, s)) {
                std::vector<u32> ids = stc->animIds;
                std::sort(ids.begin(), ids.end());
                sig << stc->name;
                for (u32 id : ids)
                    sig << id;
                sig << ";";
            }
            sig.Line();
        }
        return sig.str();
    case Kind::Sts: {
        // The sharing: each container's state, numbered in first use, and
        // whether the state is the container's own list.
        if (model.animationStates.empty())
            return {};
        std::map<u32, u32> renumbered;
        for (usize s = 0; s < sequences; ++s)
            for (const m3::SubTrackContainer* stc : ContainersOf(model, s)) {
                const u32 state = stc->animationStateIndex;
                const auto [at, added] = renumbered.emplace(state, static_cast<u32>(renumbered.size()));
                const bool own = state < model.animationStates.size() &&
                                 model.animationStates[state].animIds == stc->animIds;
                sig << stc->name << at->second << (own ? "own" : "other") << stc->animationStateIndexCopy;
                (void)added;
            }
        return sig.str();
    }
    case Kind::Evnt:
        for (usize s = 0; s < sequences; ++s)
            for (const m3::SubTrackContainer* stc : ContainersOf(model, s))
                for (const m3::AnimBlock<m3::Event>& block : stc->sdev)
                    for (usize k = 0; k < block.keys.size() && k < block.timestamps.size(); ++k) {
                        const m3::Event& e = block.keys[k];
                        sig << model.sequences[s].name << stc->name << block.timestamps[k] << e.name << e.unknown
                            << BoneName(model, e.boneIndex) << e.eventType << e.optionString << e.rttChannelIndex
                            << e.extraParameter;
                        for (int r = 0; r < 4; ++r)
                            for (int c = 0; c < 4; ++c)
                                sig << e.transform.data[r][c];
                        sig.Line();
                    }
        return sig.str();
    case Kind::Bbsc:
        if (model.billboardBehaviors.empty())
            return {};
        return sig.Bytes(AloneBytes([&](m3::Model& m) { m.billboardBehaviors = model.billboardBehaviors; })).str();
    case Kind::Patu:
        if (model.turretBehaviors.empty())
            return {};
        return sig.Bytes(AloneBytes([&](m3::Model& m) { m.turretBehaviors = model.turretBehaviors; })).str();
    case Kind::Trgd:
        if (model.triggerData.empty())
            return {};
        return sig.Bytes(AloneBytes([&](m3::Model& m) { m.triggerData = model.triggerData; })).str();
    case Kind::Ikjt:
        if (model.ikJoints.empty())
            return {};
        return sig.Bytes(AloneBytes([&](m3::Model& m) { m.ikJoints = model.ikJoints; })).str();
    case Kind::Ssgs: {
        const std::vector<u8> empty = AloneBytes([](m3::Model&) {});
        const std::vector<u8> bytes = AloneBytes([&](m3::Model& m) {
            m.tightHitTestObject = model.tightHitTestObject;
            m.fuzzyHitTestObjects = model.fuzzyHitTestObjects;
        });
        if (bytes == empty)
            return {};
        return sig.Bytes(bytes).str();
    }
    case Kind::Shbx:
        if (model.shadowBoxes.empty())
            return {};
        return sig.Bytes(AloneBytes([&](m3::Model& m) { m.shadowBoxes = model.shadowBoxes; })).str();
    case Kind::Atvl:
        if (model.attachmentVolumes.empty())
            return {};
        return sig
            .Bytes(AloneBytes([&](m3::Model& m) {
                m.attachmentVolumes = model.attachmentVolumes;
                m.attachmentVolumesAddon0 = model.attachmentVolumesAddon0;
                m.attachmentVolumesAddon1 = model.attachmentVolumesAddon1;
            }))
            .str();
    case Kind::Proj:
        if (model.projections.empty())
            return {};
        return sig.Bytes(AloneBytes([&](m3::Model& m) { m.projections = model.projections; })).str();
    case Kind::Att:
        if (model.attachmentPoints.empty())
            return {};
        return sig
            .Bytes(AloneBytes([&](m3::Model& m) {
                m.attachmentPoints = model.attachmentPoints;
                m.attachmentPointAddons = model.attachmentPointAddons;
            }))
            .str();
    case Kind::Cam:
        if (model.cameras.empty())
            return {};
        return sig
            .Bytes(AloneBytes([&](m3::Model& m) {
                m.cameras = model.cameras;
                m.camerasAddons = model.camerasAddons;
            }))
            .str();
    case Kind::Lite:
        if (model.lights.empty())
            return {};
        return sig.Bytes(AloneBytes([&](m3::Model& m) { m.lights = model.lights; })).str();
    case Kind::Msec:
        for (const m3::MeshDivision& division : model.divisions)
            for (const m3::MeshSection& section : division.msec) {
                sig << BoneName(model, section.nodeIndex) << section.bounds.animId << section.bounds.interpType
                    << section.bounds.flags;
                sig.Line();
            }
        return sig.str();
    case Kind::Mat: {
        // By bytes, as a set: the export may number them differently.
        std::vector<std::string> each;
        for (const m3::StandardMaterial& material : model.standardMaterials) {
            Sig one;
            one.Bytes(AloneBytes([&](m3::Model& m) { m.standardMaterials = {material}; }));
            each.push_back(material.name + "=" + one.str());
        }
        std::sort(each.begin(), each.end());
        for (const std::string& line : each)
            sig << line;
        return sig.str();
    }
    case Kind::Cms: {
        std::vector<std::string> each;
        for (const m3::CompositeMaterial& material : model.compositeMaterials) {
            Sig one;
            one.Bytes(AloneBytes([&](m3::Model& m) { m.compositeMaterials = {material}; }));
            each.push_back(material.name + "=" + one.str());
        }
        std::sort(each.begin(), each.end());
        for (const std::string& line : each)
            sig << line;
        return sig.str();
    }
    case Kind::Madd: {
        std::vector<std::string> each;
        for (const m3::DataDrivenMaterial& material : model.dataDrivenMaterials) {
            Sig one;
            one.Bytes(AloneBytes([&](m3::Model& m) { m.dataDrivenMaterials = {material}; }, 30));
            each.push_back(material.materialName + "=" + one.str());
        }
        std::sort(each.begin(), each.end());
        for (const std::string& line : each)
            sig << line;
        return sig.str();
    }
    case Kind::Par:
        for (const m3::ParticleEmitter& emitter : model.particleEmitters) {
            // At one record version: the export writes the newest.
            m3::ParticleEmitter bare = emitter;
            bare.localForcesFallback = bare.worldForcesFallback = 0;
            bare.materialIndex = 0;
            bare.copyIndices.clear();
            bare.forceVersion(-1);
            Quiet(bare, keyed);
            sig << MaterialNameOf(model, emitter.materialIndex);
            // Its copies by what they hold: the export numbers them in node order.
            std::vector<std::string> copies;
            for (const u32 index : emitter.copyIndices)
                copies.push_back(CopyOf(model, index, keyed));
            std::sort(copies.begin(), copies.end());
            for (const std::string& copy : copies)
                sig << copy;
            sig.Bytes(AloneBytes([&](m3::Model& m) { m.particleEmitters = {bare}; }));
            sig.Line();
        }
        return sig.str();
    case Kind::Parf:
        for (const m3::ParticleEmitter& emitter : model.particleEmitters)
            sig << emitter.localForcesFallback << emitter.worldForcesFallback;
        return model.particleEmitters.empty() ? std::string{} : sig.str();
    case Kind::Parc: {
        if (model.particleEmitterCopies.empty())
            return {};
        // As a set: a copy is named by its place only in its source's
        // `copyIndices`, which `Par` reads by content, and the export writes
        // them in node order.
        std::vector<std::string> each;
        for (u32 c = 0; c < model.particleEmitterCopies.size(); ++c)
            each.push_back(CopyOf(model, c, keyed));
        std::sort(each.begin(), each.end());
        for (const std::string& line : each)
            sig << line;
        return sig.str();
    }
    case Kind::Rib:
        for (const m3::RibbonEmitter& emitter : model.ribbonEmitters) {
            m3::RibbonEmitter bare = emitter;
            bare.localForcesFallback = bare.worldForcesFallback = 0;
            bare.materialIndex = 0;
            bare.forceVersion(-1);
            Quiet(bare, keyed);
            sig << MaterialNameOf(model, emitter.materialIndex);
            sig.Bytes(AloneBytes([&](m3::Model& m) { m.ribbonEmitters = {bare}; }));
            sig.Line();
        }
        return sig.str();
    case Kind::Ribf:
        for (const m3::RibbonEmitter& emitter : model.ribbonEmitters)
            sig << emitter.localForcesFallback << emitter.worldForcesFallback;
        return model.ribbonEmitters.empty() ? std::string{} : sig.str();
    case Kind::For:
        if (model.forces.empty())
            return {};
        return sig
            .Bytes(AloneBytes([&](m3::Model& m) {
                m.forces = model.forces;
                for (m3::Force& force : m.forces) {
                    force.forceVersion(-1);
                    Quiet(force, keyed);
                }
            }))
            .str();
    case Kind::Phrb:
        if (model.rigidBodies.empty())
            return {};
        return sig
            .Bytes(AloneBytes([&](m3::Model& m) {
                m.rigidBodies = model.rigidBodies;
                for (m3::RigidBody& body : m.rigidBodies) {
                    body.forceVersion(-1);
                    // An id no container keys binds nothing: the export writes 0.
                    if (keyed.count(body.dynamicState.animId) == 0)
                        body.dynamicState.animId = 0;
                    QuietRef(body.dynamicState, keyed);
                    for (m3::PhysicsShape& shape : body.rigidBodyShape)
                        shape.forceVersion(-1);
                }
            }))
            .str();
    case Kind::Phyj:
        if (model.physicsJoints.empty())
            return {};
        return sig
            .Bytes(AloneBytes([&](m3::Model& m) {
                m.physicsJoints = model.physicsJoints;
                for (m3::PhysicsJoint& joint : m.physicsJoints)
                    joint.forceVersion(-1);
            }))
            .str();
    case Kind::Phcl:
        if (model.clothPhysics.empty())
            return {};
        return sig
            .Bytes(AloneBytes([&](m3::Model& m) {
                m.clothPhysics = model.clothPhysics;
                for (m3::ClothPhysics& cloth : m.clothPhysics) {
                    cloth.forceVersion(-1);
                    if (keyed.count(cloth.active.animId) == 0)
                        cloth.active.animId = 0;
                    QuietRef(cloth.active, keyed);
                }
            }))
            .str();
    case Kind::Count:
        break;
    }
    return {};
}

/// The container layout of the sequences @p names, as @p model holds them: the
/// last sequence of each name, which is the one a merge appended.
/// @p names' sequences of @p model, each the next of its name after those
/// @p seen counts (two attached files may name one sequence alike): each
/// container's name, opacity, priority and sorted ids.
inline std::string LayoutOf(const m3::Model& model, const std::vector<std::string>& names,
                     std::map<std::string, usize>& seen) {
    Sig sig;
    for (const std::string& name : names) {
        usize found = model.sequences.size();
        for (usize s = 0, n = 0; s < model.sequences.size(); ++s)
            if (model.sequences[s].name == name && n++ == seen[name]) {
                found = s;
                break;
            }
        ++seen[name];
        sig << name;
        if (found < model.sequences.size())
            for (const m3::SubTrackContainer* stc : ContainersOf(model, found)) {
                std::vector<u32> ids = stc->animIds;
                std::sort(ids.begin(), ids.end());
                sig << stc->name << stc->runsConcurrent << stc->animPriority;
                for (u32 id : ids)
                    sig << id;
            }
        sig.Line();
    }
    return sig.str();
}

/// The shipped model as the export must write it, where it is right to
/// change it: a light ref only an attached `.m3a` keys -- which the game binds
/// when it attaches the file -- is keyed by the model's own clips now, so it
/// states itself bound and a row (a writer's 0 steps the track); a v19+
/// material's normal blend without its factors is cleared, since the editor's
/// draw reads them without looking; and a `MADD` no material map names, which
/// nothing draws, is not written.
inline m3::Model Expected(const m3::Model& original, const std::vector<m3::Model>& externals) {
    m3::Model out = original;
    std::set<u32> own, external;
    for (const m3::SubTrackContainer& stc : original.subTrackCollections)
        own.insert(stc.animIds.begin(), stc.animIds.end());
    for (const m3::Model& model : externals)
        for (const m3::SubTrackContainer& stc : model.subTrackCollections)
            external.insert(stc.animIds.begin(), stc.animIds.end());
    const auto keyedNow = [&](auto& ref) {
        if (own.count(ref.animId) == 0 && external.count(ref.animId) != 0) {
            ref.flags = 0x6;
            ref.interpType = 1;
        }
    };
    for (m3::Light& light : out.lights) {
        keyedNow(light.diffuseColor);
        keyedNow(light.intensityMultiplier);
        keyedNow(light.attenuationStart);
    }
    // So with an effect's, and one a few shipped files key and leave unbound:
    // the export states every keyed ref bound, as it does a bone's.
    const auto boundNow = [&](auto& ref) {
        keyedNow(ref);
        if (ref.flags == 0 && own.count(ref.animId) != 0) {
            ref.flags = 0x6;
            ref.interpType = 1;
        }
    };
    for (m3::ParticleEmitter& particle : out.particleEmitters)
        EachRef(particle, boundNow);
    for (m3::ParticleEmitterCopy& copy : out.particleEmitterCopies)
        EachRef(copy, boundNow);
    for (m3::RibbonEmitter& ribbon : out.ribbonEmitters)
        EachRef(ribbon, boundNow);
    for (m3::Force& force : out.forces)
        EachRef(force, boundNow);
    for (m3::StandardMaterial& material : out.standardMaterials) {
        if (material.getVersion() >= 19 && material.normalBlendFactors.size() < 4)
            material.flags &= ~m3::MaterialFlag::NormalBlend;
        if (material.getVersion() >= 19 && material.normalBlendFactors.size() < 8)
            material.flags &= ~m3::MaterialFlag::NormalBlend2;
    }
    std::vector<m3::DataDrivenMaterial> named;
    for (usize i = 0; i < out.dataDrivenMaterials.size(); ++i)
        if (std::any_of(out.materialMaps.begin(), out.materialMaps.end(), [&](const m3::MaterialMap& map) {
                return map.materialType == m3::MaterialType::DataDriven && map.materialIndex == i;
            }))
            named.push_back(out.dataDrivenMaterials[i]);
    out.dataDrivenMaterials = std::move(named);
    return out;
}

inline Verdict Compare(const std::string& original, const std::string& exported) {
    if (original.empty() && exported.empty())
        return Verdict::Absent;
    if (original.empty())
        return Verdict::Gained;
    if (exported.empty())
        return Verdict::Lost;
    return original == exported ? Verdict::Same : Verdict::Differs;
}

/// The first line where two signatures part, for a dump.
inline std::string FirstDifference(const std::string& a, const std::string& b) {
    const auto lines = [](const std::string& s) {
        std::vector<std::string> out;
        usize at = 0;
        while (at <= s.size()) {
            const usize end = s.find('\n', at);
            out.push_back(s.substr(at, end == std::string::npos ? std::string::npos : end - at));
            if (end == std::string::npos)
                break;
            at = end + 1;
        }
        return out;
    };
    const std::vector<std::string> was = lines(a), now = lines(b);
    usize i = 0;
    while (i < was.size() && i < now.size() && was[i] == now[i])
        ++i;
    const auto cut = [](const std::vector<std::string>& in, usize at) {
        if (at >= in.size())
            return std::string("<none>");
        return in[at].size() > 240 ? in[at].substr(0, 240) + "..." : in[at];
    };
    return "  line " + std::to_string(i) + " of " + std::to_string(was.size()) + " / " + std::to_string(now.size()) +
           "\n  was: " + cut(was, i) + "\n  now: " + cut(now, i);
}

} // namespace m3carry

// ============================================================================
// The carry census (EDIT_MODE_SC2_PROFILE_PLAN.md S0.1): what a shipped .m3
// keeps on its way through WEM and back out, written as Export writes it.
//
// Hidden, by hand, against the installs: every .m3 of one game's storage is
// parsed, imported with that game's profile, saved as .wem and read back, then
// exported at the version the game reads (29 or 30) and parsed again. Each
// kind of record is compared, original against export, and counted as same,
// differs, lost or gained. A kind a phase has claimed (`kClaimed`) fails the
// case when it is not the same.
//
// WDX_M3_CARRY_GAME is `sc2` (the default) or `heroes`. WDX_M3_CARRY_LIMIT
// caps the models read, WDX_M3_CARRY_FILTER keeps paths containing it,
// WDX_M3_CARRY_SHARD (`i/n`) reads every n-th from the i-th, WDX_M3_CARRY_OUT
// names a CSV of one row per file and kind, and WDX_M3_CARRY_DUMP=<kind>
// prints that kind's records for every file that has them (S1.0's leads).
// ============================================================================

#include "io/file_content_provider.h"
#include "io/wem/wem_export.h"
#include "renderer/profiles/sc2_heroes/sc2_model_catalog.h"

#include <whiteout/models/m3/engine_compat.h>
#include <whiteout/models/m3/parser.h>
#include <whiteout/models/m3/writer.h>
#include <whiteout/models/wem/converters.h>
#include <whiteout/models/wem/parser.h>
#include <whiteout/models/wem/writer.h>

#include <catch2/catch_test_macros.hpp>

#include <algorithm>
#include <array>
#include <cctype>
#include <chrono>
#include <cmath>
#include <cstdio>
#include <cstdlib>
#include <cstring>
#include <map>
#include <set>
#include <string>
#include <vector>

using namespace whiteout;
using namespace whiteout::flakes;
namespace wem = ::whiteout::models::wem;

namespace {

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
    Count,
};

constexpr std::array<const char*, static_cast<usize>(Kind::Count)> kKindNames = {
    "rig",  "skin", "seqs", "stc",  "ids",  "sts",  "evnt", "bbsc", "patu", "trgd", "ikjt", "ssgs",
    "shbx", "atvl", "proj", "att",  "cam",  "lite", "msec", "mat",  "cms",  "madd", "m3a",  "rules",
};

/// The kinds a phase has made its own: anything but `same` fails the case.
/// S1 claims all but `skin`, whose palettes the import's weld may reorder
/// and which is reported.
constexpr std::array kClaimed = {Kind::Rig,  Kind::Seqs, Kind::Stc,  Kind::Ids,  Kind::Sts,  Kind::Evnt,
                                 Kind::Bbsc, Kind::Patu, Kind::Trgd, Kind::Ikjt, Kind::Ssgs, Kind::Shbx,
                                 Kind::Atvl, Kind::Proj, Kind::Att,  Kind::Cam,  Kind::Lite, Kind::Msec,
                                 Kind::Mat,  Kind::Cms,  Kind::Madd, Kind::M3a,  Kind::Rules};

enum class Verdict : u8 { Absent, Same, Differs, Lost, Gained, Count };

constexpr std::array<const char*, static_cast<usize>(Verdict::Count)> kVerdictNames = {
    "absent", "same", "differs", "lost", "gained",
};

std::string Lower(std::string text) {
    for (char& c : text)
        c = static_cast<char>(std::tolower(static_cast<unsigned char>(c)));
    return text;
}

std::string Env(const char* name) {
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
std::vector<u8> AloneBytes(Fill fill, i32 version = 29) {
    m3::Model alone;
    alone.setVersion(version);
    fill(alone);
    return m3::Writer().write(alone);
}

std::string BoneName(const m3::Model& model, u32 bone) {
    return bone < model.bones.size() ? model.bones[bone].name : "#" + std::to_string(bone);
}

/// The bone flags of the rig. The animated bits (0x2000, 0x200, 0x8000,
/// 0x4000) are not: they cache which AnimRefs are bound, which the export
/// states on every keyed one and solves from (`SolveBoneAnimFlags`), where a
/// few shipped files left keyed refs unbound.
u32 BoneFlags(const m3::Model&, const m3::Bone& bone) {
    return static_cast<u32>(bone.flags) & ~0xE200u;
}

/// The sub-track containers of one sequence, in its group's order.
std::vector<const m3::SubTrackContainer*> ContainersOf(const m3::Model& model, usize sequence) {
    std::vector<const m3::SubTrackContainer*> out;
    if (sequence >= model.animationGroups.size())
        return out;
    for (u32 index : model.animationGroups[sequence].subtrackIndices)
        if (index < model.subTrackCollections.size())
            out.push_back(&model.subTrackCollections[index]);
    return out;
}

/// @p model's records of @p kind as text. @p sequences limits the sequence
/// kinds to the first ones -- the base model's, before any merged `.m3a`.
/// @p flagsOf states each bone's flags the way the original would.
std::string Signature(const m3::Model& model, Kind kind, usize sequences, const m3::Model& flagsOf) {
    Sig sig;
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
std::string LayoutOf(const m3::Model& model, const std::vector<std::string>& names,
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
m3::Model Expected(const m3::Model& original, const std::vector<m3::Model>& externals) {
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

Verdict Compare(const std::string& original, const std::string& exported) {
    if (original.empty() && exported.empty())
        return Verdict::Absent;
    if (original.empty())
        return Verdict::Gained;
    if (exported.empty())
        return Verdict::Lost;
    return original == exported ? Verdict::Same : Verdict::Differs;
}

struct Totals {
    std::array<std::array<u32, static_cast<usize>(Verdict::Count)>, static_cast<usize>(Kind::Count)> counts{};
    u32 files = 0, unread = 0, failed = 0;
};

/// The chunks of an MD34 file that hold a 4-aligned copy of @p id, past the
/// id lists themselves (`U32_`): which record an animId belongs to.
std::string OwnersOf(const std::vector<u8>& bytes, u32 id) {
    const auto word = [&](usize at) {
        u32 v = 0;
        if (at + 4 <= bytes.size())
            std::memcpy(&v, bytes.data() + at, 4);
        return v;
    };
    struct Entry {
        u32 offset;
        std::string tag;
    };
    std::vector<Entry> entries;
    const u32 indexOffset = word(4), indexCount = word(8);
    for (u32 i = 0; i < indexCount; ++i) {
        const usize at = indexOffset + 16ull * i;
        if (at + 16 > bytes.size())
            break;
        std::string tag(reinterpret_cast<const char*>(bytes.data() + at), 4);
        std::reverse(tag.begin(), tag.end());
        entries.push_back({word(at + 4), tag});
    }
    std::sort(entries.begin(), entries.end(), [](const Entry& a, const Entry& b) { return a.offset < b.offset; });
    std::map<std::string, u32> found;
    for (usize at = 0; at + 4 <= std::min<usize>(bytes.size(), indexOffset); at += 4) {
        if (word(at) != id)
            continue;
        auto it = std::upper_bound(entries.begin(), entries.end(), static_cast<u32>(at),
                                   [](u32 v, const Entry& e) { return v < e.offset; });
        if (it == entries.begin())
            continue;
        const std::string& tag = std::prev(it)->tag;
        if (tag != "U32_")
            ++found[tag];
    }
    std::string out;
    for (const auto& [tag, count] : found)
        out += (out.empty() ? "" : ",") + tag + (count > 1 ? "x" + std::to_string(count) : "");
    return out.empty() ? "?" : out;
}

std::vector<u32> AllIds(const m3::Model& model) {
    std::vector<u32> ids;
    for (const m3::SubTrackContainer& stc : model.subTrackCollections)
        ids.insert(ids.end(), stc.animIds.begin(), stc.animIds.end());
    std::sort(ids.begin(), ids.end());
    ids.erase(std::unique(ids.begin(), ids.end()), ids.end());
    return ids;
}

/// The first line where two signatures part, for a dump.
std::string FirstDifference(const std::string& a, const std::string& b) {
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

} // namespace

TEST_CASE("a shipped .m3 comes back out of WEM as it went in", "[.m3-carry]") {
    const bool heroes = Lower(Env("WDX_M3_CARRY_GAME")) == "heroes";
    const u32 limit = Env("WDX_M3_CARRY_LIMIT").empty() ? ~0u : std::atoi(Env("WDX_M3_CARRY_LIMIT").c_str());
    const std::string filter = Lower(Env("WDX_M3_CARRY_FILTER"));
    const std::string dump = Lower(Env("WDX_M3_CARRY_DUMP"));
    u32 shard = 0, shards = 1;
    if (const std::string named = Env("WDX_M3_CARRY_SHARD"); !named.empty())
        std::sscanf(named.c_str(), "%u/%u", &shard, &shards);
    shards = std::max(shards, 1u);

    // One game's root alone: both slots name it, and the builder keeps one.
    io::FileContentProvider provider;
    provider.SetGame(ProductId::Sc2);
    const std::string root = heroes ? provider.HotsPath() : provider.GamePath(ProductId::Sc2);
    REQUIRE(!root.empty());
    provider.SetInstallPath(root);
    provider.SetHotsInstallPath(root);
    REQUIRE(provider.HasCasc());
    for (const std::string& open : provider.OpenCascRoots())
        std::printf("[carry] storage %s\n", open.c_str());

    // WDX_M3_CARRY_LIST names a file of paths, one a line: a rerun of the
    // rows a CSV reported.
    std::vector<std::string> listed;
    if (const std::string list = Env("WDX_M3_CARRY_LIST"); !list.empty()) {
        if (std::FILE* in = std::fopen(list.c_str(), "rb")) {
            char line[1024];
            while (std::fgets(line, sizeof line, in)) {
                std::string path = line;
                while (!path.empty() && (path.back() == '\n' || path.back() == '\r'))
                    path.pop_back();
                if (!path.empty())
                    listed.push_back(Lower(path));
            }
            std::fclose(in);
        }
    }
    std::vector<std::string> paths;
    u32 candidate = 0;
    for (const std::string& path : provider.ListFiles("", true)) {
        if (!listed.empty() && std::find(listed.begin(), listed.end(), Lower(path)) == listed.end())
            continue;
        const std::string lower = Lower(path);
        if (lower.size() < 3 || lower.compare(lower.size() - 3, 3, ".m3") != 0 ||
            (!filter.empty() && lower.find(filter) == std::string::npos))
            continue;
        if (candidate++ % shards == shard && paths.size() < limit)
            paths.push_back(path);
    }
    std::printf("[carry] %zu .m3 files (%s)\n", paths.size(), heroes ? "heroes" : "sc2");

    renderer::profiles::sc2_heroes::Sc2ModelCatalog catalog;
    catalog.SetContentProvider(&provider);
    catalog.Prewarm();
    std::printf("[carry] the game data names animation files for %zu models\n", catalog.ModelCount());

    std::FILE* csv = nullptr;
    if (const std::string out = Env("WDX_M3_CARRY_OUT"); !out.empty()) {
        csv = std::fopen(out.c_str(), "wb");
        if (csv)
            std::fprintf(csv, "path,kind,verdict\n");
    }

    const wem::ProfileId profile = heroes ? wem::ProfileId::Heroes : wem::ProfileId::Sc2;
    const u32 version = heroes ? 30u : 29u;
    const wem::M3Converter converter;
    Totals totals;
    std::map<std::string, u32> failures;
    const auto started = std::chrono::steady_clock::now();
    for (const std::string& path : paths) {
        const std::optional<std::vector<u8>> bytes = provider.ReadFile(path);
        if (!bytes || bytes->size() < 16) {
            ++totals.unread;
            continue;
        }
        m3::Parser parser;
        const m3::Model original = parser.parse(std::span<const u8>(bytes->data(), bytes->size()));
        if (original.getVersion() <= 0) {
            ++totals.unread;
            continue;
        }

        // The import, as `ExportModelToWem` makes it: the storage's profile and
        // the animation files the game's data names for this model.
        wem::Result<wem::Document> imported = converter.fromM3(original, profile);
        if (!imported.ok()) {
            ++failures["import"];
            ++totals.failed;
            continue;
        }
        wem::Document document = imported.take();
        std::vector<m3::Model> externals;
        for (const std::string& external : catalog.AnimationsFor(ContentRef::FromPath(path))) {
            if (const auto anim = provider.ReadFile(external); anim && !anim->empty()) {
                m3::Parser animParser;
                externals.push_back(animParser.parse(std::span<const u8>(anim->data(), anim->size())));
                (void)converter.mergeAnimation(document, 0, externals.back());
            }
        }

        // Saved, read back, and exported as Export writes it.
        const std::vector<u8> saved = wem::Writer().write(document);
        std::optional<wem::Document> reread = wem::Parser().parse(std::span<const u8>(saved.data(), saved.size()));
        if (!reread) {
            ++failures["wem read"];
            ++totals.failed;
            continue;
        }
        io::M3ExportOptions options;
        options.profile = profile;
        const io::M3ExportResult exported = io::ConvertWemToM3(*reread, options);
        if (!exported.ok()) {
            ++failures["export: " + exported.error];
            ++totals.failed;
            continue;
        }
        const std::vector<u8> written = m3::Writer().write(*exported.model);
        m3::Parser backParser;
        const m3::Model back = backParser.parse(std::span<const u8>(written.data(), written.size()));
        if (back.getVersion() != static_cast<i32>(version))
            ++failures["export version"];
        ++totals.files;
        // `raw:TAG[:n]`: each TAG chunk of the shipped file as words, n per line
        // (S1.0's leads read records the parser may have the layout of wrong).
        if (dump.rfind("raw:", 0) == 0 && dump.size() >= 8) {
            std::string tag = dump.substr(4, 4);
            for (char& c : tag)
                c = static_cast<char>(std::toupper(static_cast<unsigned char>(c)));
            const u32 perLine = dump.size() > 9 ? std::max(1, std::atoi(dump.c_str() + 9)) : 8;
            const auto word = [&](usize at) {
                u32 v = 0;
                if (at + 4 <= bytes->size())
                    std::memcpy(&v, bytes->data() + at, 4);
                return v;
            };
            const u32 indexOffset = word(4), indexCount = word(8);
            std::vector<std::pair<u32, u32>> offsets;
            for (u32 i = 0; i < indexCount; ++i)
                offsets.push_back({word(indexOffset + 16ull * i + 4), i});
            std::sort(offsets.begin(), offsets.end());
            for (u32 i = 0; i < indexCount; ++i) {
                const usize at = indexOffset + 16ull * i;
                std::string name(reinterpret_cast<const char*>(bytes->data() + at), 4);
                std::reverse(name.begin(), name.end());
                if (name != tag)
                    continue;
                const u32 offset = word(at + 4), count = word(at + 8), version = word(at + 12);
                u32 end = indexOffset;
                for (const auto& [o, index] : offsets)
                    if (o > offset) {
                        end = o;
                        break;
                    }
                std::printf("[carry] raw %s %s v%u x%u (%u bytes)\n", tag.c_str(), path.c_str(), version, count,
                            end - offset);
                for (u32 w = 0; offset + 4ull * w < end; ++w) {
                    if (w % perLine == 0)
                        std::printf("%s  %4u:", w ? "\n" : "", w);
                    std::printf(" %08x", word(offset + 4ull * w));
                }
                std::printf("\n");
            }
        }
        if (dump == "turret" && (!original.turretBehaviors.empty() || !original.ikJoints.empty())) {
            std::printf("[carry] turret %s\n", path.c_str());
            for (const m3::TurretBehavior& t : original.turretBehaviors)
                std::printf("    PATU bone %u %s main %u group %u yaw %u %.3f %.3f %.3f pitch %u %.3f %.3f %.3f u %.3f "
                            "%.3f off %.3f %.3f %.3f v%d\n",
                            t.boneIndex, BoneName(original, t.boneIndex).c_str(), t.useAsMainTurret, t.turretGroupId,
                            t.yawLimited, t.yawMin, t.yawMax, t.yawWeight, t.pitchLimited, t.pitchMin, t.pitchMax,
                            t.pitchWeight, t.unknown3, t.unknown4, t.mainBoneOffset.x, t.mainBoneOffset.y,
                            t.mainBoneOffset.z, t.getVersion());
            for (const m3::TriggerData& g : original.triggerData) {
                std::string list;
                for (u32 i : g.dataIndices)
                    list += " " + std::to_string(i);
                std::printf("    TRGD '%s' [%s ]\n", g.name.c_str(), list.c_str());
            }
            for (const m3::IKJoint& j : original.ikJoints)
                std::printf("    IKJT %u %s -> %u %s up %.3f down %.3f speed %.3f goal %.3f deps %zu\n", j.boneIndex1,
                            BoneName(original, j.boneIndex1).c_str(), j.boneIndex2,
                            BoneName(original, j.boneIndex2).c_str(), j.raycastUp, j.raycastDown, j.maxSpeed,
                            j.goalThreshold, j.dependents.size());
        }
        if (dump == "ssgs-fields") {
            for (const m3::Model* m : {&original, &back}) {
                std::printf("[carry] ssgs %s %s fuzzy %zu\n", m == &original ? "was" : "now", path.c_str(),
                            m->fuzzyHitTestObjects.size());
                const auto row = [&](const m3::HitTestShape& h) {
                    std::printf("    type %u bone %u size %.3f %.3f %.3f t %.3f %.3f %.3f verts %zu faces %zu v%d\n",
                                static_cast<u32>(h.shapeType), h.boneIndex, h.sizeX, h.sizeY, h.sizeZ,
                                h.transform.data[3][0], h.transform.data[3][1], h.transform.data[3][2],
                                h.vertexPositions.size(), h.faceIndices.size(), h.getVersion());
                };
                row(m->tightHitTestObject);
                for (const m3::HitTestShape& h : m->fuzzyHitTestObjects)
                    row(h);
            }
        }
        if (dump == "msec-fields") {
            for (const m3::Model* m : {&original, &back}) {
                std::printf("[carry] msec %s %s\n", m == &original ? "was" : "now", path.c_str());
                for (const m3::MeshDivision& d : m->divisions)
                    for (const m3::MeshSection& s : d.msec)
                        std::printf("    node %u [%u/%x id %08x u%d] min %.3f %.3f %.3f max %.3f %.3f %.3f r %.3f | null "
                                    "%.3f %.3f %.3f %.3f\n",
                                    s.nodeIndex, s.bounds.interpType, s.bounds.flags, s.bounds.animId, s.bounds.unused,
                                    s.bounds.initValue.min.x, s.bounds.initValue.min.y, s.bounds.initValue.min.z,
                                    s.bounds.initValue.max.x, s.bounds.initValue.max.y, s.bounds.initValue.max.z,
                                    s.bounds.initValue.radius, s.bounds.nullValue.min.x, s.bounds.nullValue.max.x,
                                    s.bounds.nullValue.max.z, s.bounds.nullValue.radius);
            }
        }
        if (dump == "lite-fields" && !original.lights.empty()) {
            const auto ref3 = [](const m3::AnimRef<Vector3f>& r) {
                char b[128];
                std::snprintf(b, sizeof b, "[%u/%x id %08x %.3f %.3f %.3f | %.3f %.3f %.3f u%d]", r.interpType, r.flags,
                              r.animId, r.initValue.x, r.initValue.y, r.initValue.z, r.nullValue.x, r.nullValue.y,
                              r.nullValue.z, r.unused);
                return std::string(b);
            };
            const auto ref1 = [](const m3::AnimRef<f32>& r) {
                char b[96];
                std::snprintf(b, sizeof b, "[%u/%x id %08x %.3f | %.3f u%d]", r.interpType, r.flags, r.animId,
                              r.initValue, r.nullValue, r.unused);
                return std::string(b);
            };
            for (const m3::Model* m : {&original, &back}) {
                std::printf("[carry] lite %s %s\n", m == &original ? "was" : "now", path.c_str());
                for (const m3::Light& l : m->lights)
                    std::printf("    type %u bone %u flags %x lod %u/%u end %.3f v%d\n      diff %s int %s\n      spec %s "
                                "smul %s\n      decay %s start %s hot %s fall %s\n",
                                static_cast<u32>(l.lightType), l.boneIndex, static_cast<u32>(l.flags), l.lodCut,
                                l.shadowLodCut, l.attenuationEnd, l.getVersion(), ref3(l.diffuseColor).c_str(),
                                ref1(l.intensityMultiplier).c_str(), ref3(l.specularColor).c_str(),
                                ref1(l.specularMultiplier).c_str(), ref1(l.decay).c_str(),
                                ref1(l.attenuationStart).c_str(), ref1(l.hotSpot).c_str(), ref1(l.falloff).c_str());
            }
        }
        if (dump == "att-fields" && !original.attachmentPoints.empty()) {
            for (const m3::Model* m : {&original, &back}) {
                std::printf("[carry] att %s %s addons %zu\n", m == &original ? "was" : "now", path.c_str(),
                            m->attachmentPointAddons.size());
                for (const m3::AttachmentPoint& a : m->attachmentPoints)
                    std::printf("    %08x %-28s bone %u %s v%d\n", a.unknown, a.name.c_str(), a.boneIndex,
                                BoneName(*m, a.boneIndex).c_str(), a.getVersion());
            }
        }
        // A material's first differing word, by name: which field moved.
        if (dump == "mat-words") {
            for (const m3::StandardMaterial& was : original.standardMaterials)
                for (const m3::StandardMaterial& now : back.standardMaterials) {
                    if (now.name != was.name)
                        continue;
                    const std::vector<u8> a = AloneBytes([&](m3::Model& m) { m.standardMaterials = {was}; });
                    const std::vector<u8> b = AloneBytes([&](m3::Model& m) { m.standardMaterials = {now}; });
                    if (a == b)
                        break;
                    usize at = 0;
                    while (at < a.size() && at < b.size() && a[at] == b[at])
                        ++at;
                    at &= ~usize(3);
                    const auto word = [](const std::vector<u8>& v, usize i) {
                        u32 w = 0;
                        if (i + 4 <= v.size())
                            std::memcpy(&w, v.data() + i, 4);
                        return w;
                    };
                    std::printf("[carry] mat-words %s '%s' v%d/%d sizes %zu/%zu at %zu: %08x %08x %08x | %08x %08x %08x\n",
                                path.c_str(), was.name.c_str(), was.getVersion(), now.getVersion(), a.size(), b.size(),
                                at, word(a, at), word(a, at + 4), word(a, at + 8), word(b, at), word(b, at + 4),
                                word(b, at + 8));
                    break;
                }
        }
        if (dump == "bbsc-fields" && !original.billboardBehaviors.empty()) {
            for (const m3::Model* m : {&original, &back}) {
                std::printf("[carry] bbsc %s %s\n", m == &original ? "was" : "now", path.c_str());
                for (const m3::BillboardBehavior& b : m->billboardBehaviors)
                    std::printf("    bone %u %s type %u look %u up %.3f %.3f %.3f %.3f fwd %.3f %.3f %.3f %.3f deps %zu "
                                "v%d\n",
                                b.boneIndex, BoneName(*m, b.boneIndex).c_str(), b.billboardType, b.cameraLookAt,
                                b.up.x, b.up.y, b.up.z, b.up.w, b.forward.x, b.forward.y, b.forward.z, b.forward.w,
                                b.dependents.size(), b.getVersion());
            }
        }
        // The rare records, and which MATM type names a volume noise material.
        if (dump == "rare" && (!original.volumeNoiseMaterials.empty() || !original.hairMaterials.empty() ||
                               !original.viewVolumes.empty() || !original.trailingModels.empty())) {
            std::string types;
            for (const m3::MaterialMap& map : original.materialMaps)
                types += " " + std::to_string(static_cast<u32>(map.materialType)) + ":" +
                         std::to_string(map.materialIndex);
            std::printf("[carry] rare %s VON_ %zu HAI_ %zu VVOL %zu TMD_ %zu MATM%s\n", path.c_str(),
                        original.volumeNoiseMaterials.size(), original.hairMaterials.size(),
                        original.viewVolumes.size(), original.trailingModels.size(), types.c_str());
        }
        // How a volume ties to its attachment, and whether a carrier record
        // has an offset of its own off its bone (S1.0).
        if (dump == "atvl" && !original.attachmentVolumes.empty())
            for (const m3::Model* m : {&original, &back}) {
                const m3::Model& model = *m;
                std::printf("[carry] atvl %s %s\n", m == &original ? "was" : "now", path.c_str());
                for (const m3::AttachmentPoint& point : model.attachmentPoints)
                    std::printf("    ATT_ %-24s bone %u %s\n", point.name.c_str(), point.boneIndex,
                                BoneName(model, point.boneIndex).c_str());
                for (usize v = 0; v < model.attachmentVolumes.size(); ++v) {
                    const m3::AttachmentVolume& volume = model.attachmentVolumes[v];
                    std::printf("    ATVL bone1 %u bone2 %u bone %u (%s) shape %u size %.3f %.3f %.3f t %.3f %.3f "
                                "%.3f addon %u/%u\n",
                                volume.bone1, volume.bone2, volume.boneIndex, BoneName(model, volume.boneIndex).c_str(),
                                static_cast<u32>(volume.shapeType), volume.sizeX, volume.sizeY, volume.sizeZ,
                                volume.transform.data[3][0], volume.transform.data[3][1], volume.transform.data[3][2],
                                v < model.attachmentVolumesAddon0.size() ? model.attachmentVolumesAddon0[v] : 0xFFFFu,
                                v < model.attachmentVolumesAddon1.size() ? model.attachmentVolumesAddon1[v] : 0xFFFFu);
                }
            }
        if (dump == "regn") {
            for (const m3::Model* m : {&original, &back})
                for (const m3::MeshDivision& division : m->divisions)
                    for (const m3::Region& region : division.regions) {
                        std::string palette;
                        for (u32 i = 0; i < region.boneLookupCount && region.firstBoneLookup + i < m->boneLookup.size();
                             ++i)
                            palette += " " + BoneName(*m, m->boneLookup[region.firstBoneLookup + i]).substr(0, 40);
                        std::erase(palette, '\0');
                        const auto bi = m->vertices.getBoneIndices();
                        const auto bw = m->vertices.getBoneWeights();
                        for (u32 v = region.firstVertex; v < region.firstVertex + std::min(region.vertexCount, 2u) &&
                                                         v < bi.size() && v < bw.size();
                             ++v)
                            palette += " [" + std::to_string(bi[v][0]) + "," + std::to_string(bi[v][1]) + " w" +
                                       std::to_string(bw[v][0]) + "," + std::to_string(bw[v][1]) + "]";
                        std::printf("[carry] regn %s verts %u+%u faces %u+%u pairs %u lookup %u+%u:%s\n",
                                    m == &original ? "was" : "now", region.firstVertex, region.vertexCount,
                                    region.firstIndex, region.indexCount, region.boneWeightPairs,
                                    region.firstBoneLookup, region.boneLookupCount, palette.c_str());
                    }
            const std::vector<std::array<u8, 4>> indices = original.vertices.getBoneIndices();
            const std::vector<std::array<u8, 4>> weights = original.vertices.getBoneWeights();
            for (const m3::MeshDivision& division : original.divisions)
                for (const m3::Region& region : division.regions) {
                    u32 outside = 0, heaviest = 0;
                    for (u32 v = region.firstVertex; v < region.firstVertex + region.vertexCount && v < indices.size();
                         ++v)
                        for (int k = 0; k < 4; ++k)
                            if (weights[v][k] > 0 && indices[v][k] >= region.boneLookupCount) {
                                ++outside;
                                heaviest = std::max<u32>(heaviest, weights[v][k]);
                            }
                    u32 lowest = ~0u, highest = 0;
                    for (u32 i = region.firstIndex; i < region.firstIndex + region.indexCount && i < division.faces.size();
                         ++i) {
                        lowest = std::min<u32>(lowest, division.faces[i]);
                        highest = std::max<u32>(highest, division.faces[i]);
                    }
                    std::printf("[carry] regn %s: verts %u+%u, faces %u+%u naming %u..%u, %u bones from %u, pairs %u/%u, "
                                "%u weights past the window (heaviest %u/255)\n",
                                path.c_str(), region.firstVertex, region.vertexCount, region.firstIndex,
                                region.indexCount, lowest, highest, region.boneLookupCount, region.firstBoneLookup,
                                region.boneWeightPairs, region.boneIndexPairs, outside, heaviest);
                }
        }
        if (dump == "bones") {
            const auto describe = [](const m3::Model& m) {
                std::string out = "model flags " + std::to_string(static_cast<u32>(m.flags)) + "\n";
                for (const m3::Bone& b : m.bones) {
                    char line[256];
                    std::snprintf(line, sizeof line, "    %-28s %6x  p %08x/%x r %08x/%x s %08x/%x v %08x/%x\n",
                                  b.name.c_str(), static_cast<u32>(b.flags), b.position.animId, b.position.flags,
                                  b.rotation.animId, b.rotation.flags, b.scale.animId, b.scale.flags,
                                  b.visibility.animId, b.visibility.flags);
                    out += line;
                }
                return out;
            };
            std::printf("[carry] bones %s\n  was: %s  now: %s", path.c_str(), describe(original).c_str(),
                        describe(back).c_str());
        }
        if (dump == "info") {
            const auto describe = [](const m3::Model& m) {
                std::string out = "v" + std::to_string(m.getVersion()) + " bones " + std::to_string(m.bones.size()) +
                                  " verts " + std::to_string(m.vertices.data.size()) + " div";
                for (const m3::MeshDivision& d : m.divisions)
                    out += " [faces " + std::to_string(d.faces.size()) + " regn " + std::to_string(d.regions.size()) +
                           " bat " + std::to_string(d.batches.size()) + " msec " + std::to_string(d.msec.size()) + "]";
                out += " mats " + std::to_string(m.materialMaps.size()) + " proj " +
                       std::to_string(m.projections.size()) + " seqs " + std::to_string(m.sequences.size()) +
                       " stc " + std::to_string(m.subTrackCollections.size());
                return out;
            };
            std::printf("[carry] info %s\n  was: %s\n  now: %s\n", path.c_str(), describe(original).c_str(),
                        describe(back).c_str());
        }

        // The rules the export breaks that the shipped file did not: a name
        // the shipped file already cut short is the game's own.
        const m3::Engine engine = heroes ? m3::Engine::HeroesOfTheStorm : m3::Engine::StarCraft2;
        std::vector<m3::EditorRuleFailure> broken = m3::CheckEditorRules(*exported.model, engine);
        {
            std::vector<std::string> shipped;
            for (const m3::EditorRuleFailure& failure : m3::CheckEditorRules(original, engine))
                shipped.push_back(failure.message);
            std::erase_if(broken, [&](const m3::EditorRuleFailure& failure) {
                return std::find(shipped.begin(), shipped.end(), failure.message) != shipped.end();
            });
        }
        const m3::Model expected = Expected(original, externals);
        for (usize k = 0; k < static_cast<usize>(Kind::Count); ++k) {
            const Kind kind = static_cast<Kind>(k);
            std::string was, now;
            if (kind == Kind::M3a) {
                // The model's own sequences come first in the export.
                std::map<std::string, usize> seenBack;
                for (const m3::Sequence& sequence : original.sequences)
                    ++seenBack[sequence.name];
                for (const m3::Model& external : externals) {
                    std::vector<std::string> names;
                    for (const m3::Sequence& sequence : external.sequences)
                        names.push_back(sequence.name);
                    std::map<std::string, usize> seenOwn;
                    was += LayoutOf(external, names, seenOwn);
                    now += LayoutOf(back, names, seenBack);
                }
            } else if (kind == Kind::Rules) {
                was = "clean";
                now = "clean";
                for (const m3::EditorRuleFailure& failure : broken)
                    now += "|" + failure.rule + ": " + failure.message + "\n";
            } else {
                was = Signature(expected, kind, original.sequences.size(), original);
                now = Signature(back, kind, original.sequences.size(), original);
            }
            const Verdict verdict = Compare(was, now);
            ++totals.counts[k][static_cast<usize>(verdict)];
            if (csv && verdict != Verdict::Absent)
                std::fprintf(csv, "%s,%s,%s\n", path.c_str(), kKindNames[k], kVerdictNames[static_cast<usize>(verdict)]);
            if (dump == std::string(kKindNames[k]) + "-full" && verdict != Verdict::Absent &&
                verdict != Verdict::Same)
                std::printf("[carry] %s %s\n--- was\n%s\n--- now\n%s\n", kKindNames[k], path.c_str(), was.c_str(),
                            now.c_str());
            if (dump == kKindNames[k] && verdict != Verdict::Absent && verdict != Verdict::Same) {
                std::printf("[carry] %s %s %s\n%s\n", kKindNames[k], kVerdictNames[static_cast<usize>(verdict)],
                            path.c_str(), FirstDifference(was, now).c_str());
                if (kind == Kind::Ids) {
                    const std::vector<u32> before = AllIds(original), after = AllIds(back);
                    for (u32 id : before)
                        if (!std::binary_search(after.begin(), after.end(), id))
                            std::printf("  lost  %08x %s\n", id, OwnersOf(*bytes, id).c_str());
                    for (u32 id : after)
                        if (!std::binary_search(before.begin(), before.end(), id))
                            std::printf("  gained %08x %s\n", id, OwnersOf(written, id).c_str());
                }
            }
            const bool claimed = std::find(kClaimed.begin(), kClaimed.end(), kind) != kClaimed.end();
            if (claimed && verdict != Verdict::Absent && verdict != Verdict::Same) {
                CAPTURE(path, kKindNames[k], kVerdictNames[static_cast<usize>(verdict)]);
                CHECK(verdict == Verdict::Same);
            }
        }
    }
    if (csv)
        std::fclose(csv);

    const f64 seconds =
        std::chrono::duration<f64>(std::chrono::steady_clock::now() - started).count();
    std::printf("[carry] %u files in %.1f s (%.1f ms each), %u unread, %u failed\n", totals.files, seconds,
                totals.files ? 1000.0 * seconds / totals.files : 0.0, totals.unread, totals.failed);
    for (const auto& [why, count] : failures)
        std::printf("[carry]   failed: %s x%u\n", why.c_str(), count);
    std::printf("[carry] %-5s %8s %8s %8s %8s\n", "kind", "same", "differs", "lost", "gained");
    for (usize k = 0; k < static_cast<usize>(Kind::Count); ++k) {
        const auto& row = totals.counts[k];
        std::printf("[carry] %-5s %8u %8u %8u %8u\n", kKindNames[k], row[static_cast<usize>(Verdict::Same)],
                    row[static_cast<usize>(Verdict::Differs)], row[static_cast<usize>(Verdict::Lost)],
                    row[static_cast<usize>(Verdict::Gained)]);
    }
    REQUIRE(totals.files > 0);
}

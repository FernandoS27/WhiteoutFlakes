#include "edit/merge_plan.h"

#include "edit/anim_edits.h"
#include "edit/anim_mirror.h"
#include "edit/material_edits.h"
#include "edit/scene_edits.h"

#include <whiteout/models/wem/anim/crossing.h>
#include <whiteout/models/wem/anim/detach.h>
#include <whiteout/models/wem/anim/rests.h>
#include <whiteout/models/wem/anim/track_read.h>

#include <algorithm>
#include <cctype>
#include <cmath>
#include <cstring>
#include <set>

namespace whiteout::flakes::edit {

namespace {

constexpr f32 kPi = 3.14159265f;

std::string Lower(std::string text) {
    for (char& c : text)
        c = static_cast<char>(std::tolower(static_cast<unsigned char>(c)));
    return text;
}

bool IsAnimation(const wem::Clip& clip, u32 model) {
    return clip.model == model && !wem::IsGlobalLoop(clip);
}

/// The kinds a merge can show and hide: what the export writes a visibility for.
/// Under StarCraft II a bone's and a helper's too: there a bone hides what it
/// gates and everything under it.
bool HasVisibility(wem::NodeKind kind, bool starcraft) {
    if (starcraft && (kind == wem::NodeKind::Bone || kind == wem::NodeKind::Helper))
        return true;
    switch (kind) {
    case wem::NodeKind::Light:
    case wem::NodeKind::Attachment:
    case wem::NodeKind::ParticleEmitter:
    case wem::NodeKind::RibbonEmitter:
    case wem::NodeKind::Wc3ParticleEmitter1:
    case wem::NodeKind::Wc3ParticleEmitter2:
    case wem::NodeKind::Wc3RibbonEmitter:
    case wem::NodeKind::Wc3CornEmitter:
    case wem::NodeKind::Sc2ParticleEmitter:
    case wem::NodeKind::Sc2RibbonEmitter:
    case wem::NodeKind::M2ParticleEmitter:
    case wem::NodeKind::M2RibbonEmitter:
        return true;
    default:
        return false;
    }
}

bool Rigged(wem::NodeKind kind) {
    return kind == wem::NodeKind::Bone || kind == wem::NodeKind::Helper;
}

/// The node a StarCraft II mesh's first section is drawn by, or `kInvalidNode`
/// for one drawn always: what hides it in the game.
u32 GateOf(const wem::Model& model, u32 mesh) {
    if (mesh >= model.meshes.size() || model.meshes[mesh].sections.empty())
        return wem::kInvalidNode;
    const i64 gate = model.meshes[mesh].sections.front().native.value(wem::kSectionVisibilityNode,
                                                                       wem::kSectionAlwaysDrawn);
    return gate >= 0 && gate != wem::kSectionAlwaysDrawn && static_cast<u64>(gate) < model.nodes.size()
               ? static_cast<u32>(gate)
               : wem::kInvalidNode;
}

/// A Warcraft III emitter, which no StarCraft profile carries.
bool Wc3Emitter(wem::NodeKind kind) {
    return kind == wem::NodeKind::Wc3ParticleEmitter1 || kind == wem::NodeKind::Wc3ParticleEmitter2 ||
           kind == wem::NodeKind::Wc3RibbonEmitter || kind == wem::NodeKind::Wc3CornEmitter;
}

/// The model's Stand: one named just that, or failing it the first whose name
/// starts with it — Anim Transfer's rule.
u32 StandOf(const wem::Document& document, u32 model) {
    u32 prefixed = wem::kInvalidIndex;
    for (u32 c = 0; c < document.clips.size(); ++c) {
        if (!IsAnimation(document.clips[c], model))
            continue;
        const std::string name = Lower(document.clips[c].name);
        if (name == "stand")
            return c;
        if (prefixed == wem::kInvalidIndex && name.rfind("stand", 0) == 0)
            prefixed = c;
    }
    return prefixed;
}

/// The channel a visibility row writes: a section's alpha, a node's visibility.
wem::TrackTarget VisibilityTarget(const VisKey& key, u32 index) {
    wem::TrackTarget target;
    if (key.mesh) {
        target.kind = wem::TrackTarget::Kind::Section;
        target.mesh = index;
        target.sub = 0;
        target.channel = wem::Channel::Alpha;
    } else {
        target.kind = wem::TrackTarget::Kind::Node;
        target.node = index;
        target.sub = 0;
        target.channel = wem::Channel::Visibility;
    }
    return target;
}

const wem::AnimChannel* FindTarget(const wem::Model& model, const wem::TrackTarget& target) {
    for (const wem::AnimChannel& channel : model.animChannels.channels) {
        const wem::TrackTarget& t = channel.target;
        if (t.kind != target.kind || t.channel != target.channel)
            continue;
        if (t.kind == wem::TrackTarget::Kind::Section && t.mesh == target.mesh)
            return &channel;
        if (t.kind == wem::TrackTarget::Kind::Node && t.node == target.node && t.sub == target.sub)
            return &channel;
    }
    return nullptr;
}

f32 ValueOf(const std::vector<u8>& value, wem::geom::AttrType type) {
    if (type == wem::geom::AttrType::F32 && value.size() == sizeof(f32)) {
        f32 v;
        std::memcpy(&v, value.data(), sizeof(f32));
        return v;
    }
    if (type == wem::geom::AttrType::U32 && value.size() == sizeof(u32)) {
        u32 v;
        std::memcpy(&v, value.data(), sizeof(u32));
        return static_cast<f32>(v);
    }
    return value.empty() ? 1.0f : static_cast<f32>(value.front());
}

std::vector<u8> ValueBytes(f32 v, wem::geom::AttrType type) {
    if (type == wem::geom::AttrType::U32) {
        const u32 u = v >= 0.5f ? 1u : 0u;
        std::vector<u8> out(sizeof(u32));
        std::memcpy(out.data(), &u, sizeof(u32));
        return out;
    }
    std::vector<u8> out(sizeof(f32));
    std::memcpy(out.data(), &v, sizeof(f32));
    return out;
}

/// Whether @p key shows in @p clip at its first frame: its keys there, else
/// what an animation that does not key it plays.
bool ShowsAt(const wem::Document& document, u32 model, const VisKey& key, u32 clip) {
    const wem::Model& owner = document.models[model];
    const wem::AnimChannel* channel = FindTarget(owner, VisibilityTarget(key, key.index));
    if (!channel) {
        if (key.mesh && key.index < owner.meshes.size() && !owner.meshes[key.index].sections.empty())
            return wem::SectionStaticAlpha(owner.meshes[key.index].sections.front()) >= 0.5f;
        return true;
    }
    if (clip < document.clips.size()) {
        const wem::SubTrack* track = wem::FindSubTrack(document.clips[clip], channel->id);
        if (track && !track->times.empty())
            if (const std::optional<std::vector<u8>> value = wem::ReadTrack(
                    document.clips[clip], *track, channel->valueType, wem::ClipWindow(document.clips[clip], 0, -1)))
                return ValueOf(*value, channel->valueType) >= 0.5f;
    }
    return ValueOf(wem::RestValue(document, model, *channel), channel->valueType) >= 0.5f;
}

/// The loop that drives @p key's visibility, or null.
const wem::Clip* DrivingLoop(const wem::Document& document, u32 model, const VisKey& key) {
    const wem::AnimChannel* channel = FindTarget(document.models[model], VisibilityTarget(key, key.index));
    if (!channel)
        return nullptr;
    const wem::Clip* owner = wem::ClockOwner(document, model, channel->id);
    return owner && wem::IsGlobalLoop(*owner) ? owner : nullptr;
}

std::string UniqueClipName(const std::set<std::string>& taken, const std::string& stem) {
    if (!taken.count(Lower(stem)))
        return stem;
    for (u32 n = 2;; ++n) {
        const std::string name = stem + " " + std::to_string(n);
        if (!taken.count(Lower(name)))
            return name;
    }
}

bool BringsAnimation(const MergePlan& plan) {
    return std::any_of(plan.clips.begin(), plan.clips.end(),
                       [](const MergeClipUse& use) { return use.becomes != ClipBecomes::Skip; });
}

/// @p plan's clip rows and loops: @p keep's hand-made rows, then one row per
/// donor clip left, by @p preset.
void DeriveClips(const wem::Document& ours, u32 model, const DonorModel& donor, MergePlan& plan, const MergePlan* keep,
                 ClipPreset preset) {
    const wem::Document& theirs = *donor.document;
    plan.clips.clear();
    std::set<std::string> taken;
    std::map<std::string, std::string> oursByLower;
    for (const wem::Clip& clip : ours.clips)
        if (IsAnimation(clip, model)) {
            taken.insert(Lower(clip.name));
            oursByLower.emplace(Lower(clip.name), clip.name);
        }
    plan.loops.assign(theirs.clips.size(), 0);
    if (keep)
        for (const MergeClipUse& use : keep->clips)
            if (!use.byDefault && use.donorClip < theirs.clips.size()) {
                plan.clips.push_back(use);
                if (use.becomes == ClipBecomes::New)
                    taken.insert(Lower(use.name));
            }
    for (u32 c = 0; c < theirs.clips.size(); ++c) {
        const wem::Clip& clip = theirs.clips[c];
        if (clip.model != donor.model)
            continue;
        if (wem::IsGlobalLoop(clip)) {
            plan.loops[c] = keep && c < keep->loops.size() ? keep->loops[c] : 1;
            continue;
        }
        if (std::any_of(plan.clips.begin(), plan.clips.end(),
                        [&](const MergeClipUse& use) { return use.donorClip == c; }))
            continue;
        MergeClipUse use;
        use.donorClip = c;
        use.name = clip.name;
        const auto same = oursByLower.find(Lower(clip.name));
        if (preset == ClipPreset::None) {
            use.becomes = ClipBecomes::Skip;
        } else if (same != oursByLower.end()) {
            use.becomes = ClipBecomes::Into;
            use.into = same->second;
        } else if (preset == ClipPreset::StretchOnly) {
            use.becomes = ClipBecomes::Skip;
        } else {
            use.becomes = ClipBecomes::New;
            use.name = UniqueClipName(taken, clip.name);
            taken.insert(Lower(use.name));
        }
        plan.clips.push_back(use);
    }
}

} // namespace

u32 OurNodeNamed(const wem::Model& model, const std::string& name) {
    if (name.empty())
        return wem::kInvalidNode;
    for (u32 n = 0; n < model.nodes.size(); ++n)
        if (!model.nodes.nodes[n].removed && model.nodes.nodes[n].name == name)
            return n;
    return wem::kInvalidNode;
}

u32 OurClipNamed(const wem::Document& document, u32 model, const std::string& name) {
    if (name.empty())
        return wem::kInvalidIndex;
    for (u32 c = 0; c < document.clips.size(); ++c)
        if (IsAnimation(document.clips[c], model) && document.clips[c].name == name)
            return c;
    return wem::kInvalidIndex;
}

// ---- Defaults (§9.3-§9.5) ---------------------------------------------------------

MergePlan DefaultMergePlan(const wem::Document& ours, u32 model, const DonorModel& donor, MergeIntent intent,
                           const MergePlan* keep) {
    MergePlan plan;
    if (keep) {
        plan = *keep;
        plan.nodes.clear();
        plan.meshes.clear();
        plan.slots.clear();
        plan.clips.clear();
        plan.loops.clear();
    } else {
        plan.group = donor.name.empty() ? std::string("Merged") : donor.name;
        plan.profile = ours.defaultProfile;
    }
    plan.intent = intent;
    if (!donor.ok() || model >= ours.models.size() || donor.model >= donor.document->models.size())
        return plan;
    const wem::Document& theirs = *donor.document;
    const wem::Model& our = ours.models[model];
    const wem::Model& their = theirs.models[donor.model];

    // The equivalence, Anim Transfer's own, read from the donor's side.
    const NodeEquivalence map = EquivalenceWithManual(our, their, plan.manual);
    std::vector<u32> donorTo(their.nodes.size(), wem::kInvalidNode);
    std::vector<NodeMatch> tierOf(their.nodes.size(), NodeMatch::None);
    for (u32 t = 0; t < map.source.size(); ++t) {
        const u32 s = map.source[t];
        if (s < donorTo.size() && donorTo[s] == wem::kInvalidNode) {
            donorTo[s] = t;
            tierOf[s] = map.how[t];
        }
    }
    // Our own rig, by the Name tier: a rider and its mount share few names.
    u32 bones = 0;
    u32 named = 0;
    for (u32 s = 0; s < their.nodes.size(); ++s) {
        if (!Rigged(their.nodes.nodes[s].kind))
            continue;
        ++bones;
        named += donorTo[s] != wem::kInvalidNode && tierOf[s] == NodeMatch::Name;
    }
    const bool ourRig = bones > 0 && named * 10 >= bones * 6;
    const bool animationsOnly = intent == MergeIntent::AnimationsOnly;
    bool ourCollision = false;
    bool ourFace = false;
    for (const wem::Node& node : our.nodes.nodes) {
        ourCollision = ourCollision || (!node.removed && node.kind == wem::NodeKind::CollisionShape);
        ourFace = ourFace || (!node.removed && node.kind == wem::NodeKind::Wc3FaceFx);
    }

    plan.meshes.assign(their.meshes.size(), MergeMeshChoice{});
    for (u32 m = 0; m < their.meshes.size(); ++m) {
        plan.meshes[m].bring = !animationsOnly;
        if (keep && m < keep->meshes.size() && !keep->meshes[m].byDefault)
            plan.meshes[m] = keep->meshes[m];
    }
    plan.slots.assign(their.materialSlots.size(), MergeSlotChoice{});
    for (u32 s = 0; s < their.materialSlots.size(); ++s)
        if (keep && s < keep->slots.size() && !keep->slots[s].byDefault)
            plan.slots[s] = keep->slots[s];

    plan.nodes.assign(their.nodes.size(), MergeNodeChoice{});
    for (u32 s = 0; s < their.nodes.size(); ++s) {
        const wem::Node& node = their.nodes.nodes[s];
        MergeNodeChoice& choice = plan.nodes[s];
        const u32 sameNamed = OurNodeNamed(our, node.name);
        switch (node.kind) {
        case wem::NodeKind::Bone:
        case wem::NodeKind::Helper:
            if (donorTo[s] != wem::kInvalidNode && (animationsOnly || (intent == MergeIntent::Everything && ourRig))) {
                choice.action = wem::MergeNodeAction::Into;
                choice.into = our.nodes.nodes[donorTo[s]].name;
                choice.tier = tierOf[s];
            } else if (animationsOnly) {
                choice.action = wem::MergeNodeAction::Skip;
            }
            break;
        case wem::NodeKind::Attachment:
        case wem::NodeKind::Event:
            // The game finds an attachment by name, and an event's name is its code.
            choice.keepName = true;
            if (sameNamed != wem::kInvalidNode && our.nodes.nodes[sameNamed].kind == node.kind) {
                choice.action = wem::MergeNodeAction::Into;
                choice.into = node.name;
                choice.tier = NodeMatch::Name;
            } else if (animationsOnly && node.kind == wem::NodeKind::Attachment) {
                choice.action = wem::MergeNodeAction::Skip;
            }
            break;
        case wem::NodeKind::Camera:
            choice.action = wem::MergeNodeAction::Skip;
            break;
        case wem::NodeKind::Wc3FaceFx:
            // The game opens one actor, the first: ours where we name one.
            if (ourFace || animationsOnly)
                choice.action = wem::MergeNodeAction::Skip;
            break;
        case wem::NodeKind::CollisionShape:
            if (ourCollision || animationsOnly)
                choice.action = wem::MergeNodeAction::Skip;
            break;
        default:
            if (animationsOnly)
                choice.action = wem::MergeNodeAction::Skip;
            break;
        }
    }
    // A bone or helper nothing brought hangs on or rides goes too.
    if (plan.skipUnused) {
        std::vector<u8> needed(their.nodes.size(), 0);
        for (u32 m = 0; m < their.meshes.size(); ++m) {
            if (!plan.meshes[m].bring)
                continue;
            for (const wem::geom::Influence& influence : their.meshes[m].skin.influences)
                if (influence.bone < needed.size())
                    needed[influence.bone] = 1;
            for (const wem::MeshSection& section : their.meshes[m].sections)
                if (section.rigidNode && *section.rigidNode < needed.size())
                    needed[*section.rigidNode] = 1;
        }
        for (u32 s = 0; s < their.nodes.size(); ++s)
            if (!Rigged(their.nodes.nodes[s].kind) && plan.nodes[s].action != wem::MergeNodeAction::Skip)
                needed[s] = 1;
        for (u32 s = static_cast<u32>(their.nodes.size()); s-- > 0;) {
            const u32 parent = their.nodes.nodes[s].parent;
            if (needed[s] && parent < needed.size() && parent != s)
                needed[parent] = 1;
        }
        for (u32 s = 0; s < their.nodes.size(); ++s)
            if (Rigged(their.nodes.nodes[s].kind) && plan.nodes[s].action == wem::MergeNodeAction::Add && !needed[s])
                plan.nodes[s].action = wem::MergeNodeAction::Skip;
    }
    for (u32 s = 0; s < their.nodes.size(); ++s)
        if (keep && s < keep->nodes.size() && !keep->nodes[s].byDefault)
            plan.nodes[s] = keep->nodes[s];

    // Clips: one use each, as the preset says.
    DeriveClips(ours, model, donor, plan, keep,
                intent == MergeIntent::PartsOnly ? ClipPreset::None : plan.clipPreset);
    return plan;
}

void ApplyClipPreset(const wem::Document& ours, u32 model, const DonorModel& donor, MergePlan& plan,
                     ClipPreset preset) {
    plan.clipPreset = preset;
    if (!donor.ok() || model >= ours.models.size())
        return;
    // Only the loops are kept: every row goes back to the preset.
    MergePlan kept;
    kept.loops = plan.loops;
    DeriveClips(ours, model, donor, plan, &kept, plan.intent == MergeIntent::PartsOnly ? ClipPreset::None : preset);
}

// ---- The visibility grid ------------------------------------------------------------

VisibilityGrid ResolveVisibility(const wem::Document& ours, u32 model, const DonorModel& donor,
                                 const MergePlan& plan) {
    VisibilityGrid grid;
    if (model >= ours.models.size())
        return grid;
    const wem::Model& our = ours.models[model];
    const bool hasDonor = donor.ok() && donor.model < donor.document->models.size();
    // Under StarCraft II a gated mesh hides by its gate, whose row names it:
    // two rows cannot drive one bone.
    const bool starcraft = wem::IsStarCraft(plan.profile);
    std::map<u32, std::string> oursGated;
    std::map<u32, std::string> theirsGated;
    const auto gated = [&](const wem::Model& owner, u32 m, std::map<u32, std::string>& names) {
        const u32 gate = starcraft ? GateOf(owner, m) : wem::kInvalidNode;
        if (gate == wem::kInvalidNode || !HasVisibility(owner.nodes.nodes[gate].kind, true) ||
            owner.nodes.nodes[gate].removed)
            return false;
        std::string& listed = names[gate];
        listed += listed.empty() ? owner.meshes[m].name : ", " + owner.meshes[m].name;
        return true;
    };
    const auto named = [](const wem::Node& node, u32 n, const std::map<u32, std::string>& names) {
        const auto found = names.find(n);
        return found == names.end() ? node.name : node.name + " (" + found->second + ")";
    };

    const auto addRow = [&](const wem::Document& document, u32 owner, VisKey key, std::string name,
                            wem::NodeKind kind) {
        VisRow row;
        row.key = key;
        row.name = std::move(name);
        row.kind = kind;
        if (const wem::Clip* loop = DrivingLoop(document, owner, key)) {
            row.disabled = "merge.vis.loop_driven";
            row.loop = loop->name;
        }
        grid.rows.push_back(std::move(row));
    };
    for (u32 m = 0; m < our.meshes.size(); ++m)
        if (!gated(our, m, oursGated))
            addRow(ours, model, VisKey{false, true, m}, our.meshes[m].name, wem::NodeKind::Helper);
    for (u32 n = 0; n < our.nodes.size(); ++n) {
        const wem::Node& node = our.nodes.nodes[n];
        if (!node.removed && HasVisibility(node.kind, starcraft))
            addRow(ours, model, VisKey{false, false, n}, named(node, n, oursGated), node.kind);
    }
    if (hasDonor) {
        const wem::Model& their = donor.document->models[donor.model];
        for (u32 m = 0; m < their.meshes.size(); ++m)
            if ((m >= plan.meshes.size() || plan.meshes[m].bring) && !gated(their, m, theirsGated))
                addRow(*donor.document, donor.model, VisKey{true, true, m}, their.meshes[m].name,
                       wem::NodeKind::Helper);
        for (u32 n = 0; n < their.nodes.size(); ++n) {
            const wem::Node& node = their.nodes.nodes[n];
            const wem::MergeNodeAction action =
                n < plan.nodes.size() ? plan.nodes[n].action : wem::MergeNodeAction::Add;
            if (HasVisibility(node.kind, starcraft) && action == wem::MergeNodeAction::Add)
                addRow(*donor.document, donor.model, VisKey{true, false, n}, named(node, n, theirsGated),
                       node.kind);
        }
    }

    for (u32 c = 0; c < ours.clips.size(); ++c) {
        if (!IsAnimation(ours.clips[c], model))
            continue;
        const std::string& name = ours.clips[c].name;
        grid.columns.push_back(VisColumn{false, c});
        grid.columnNames.push_back(name);
        grid.fed.push_back(std::any_of(plan.clips.begin(), plan.clips.end(), [&](const MergeClipUse& use) {
            return use.becomes == ClipBecomes::Into && use.into == name;
        }));
    }
    for (u32 u = 0; u < plan.clips.size(); ++u) {
        if (plan.clips[u].becomes != ClipBecomes::New)
            continue;
        grid.columns.push_back(VisColumn{true, u});
        grid.columnNames.push_back(plan.clips[u].name);
        grid.fed.push_back(1);
    }

    const bool brings = BringsAnimation(plan);
    const u32 stand = StandOf(ours, model);
    grid.cells.resize(grid.rows.size() * grid.columns.size());
    for (u32 r = 0; r < grid.rows.size(); ++r) {
        const VisRow& row = grid.rows[r];
        // Ours as our Stand shows it, read once per row.
        const bool standShows = !row.key.donor && ShowsAt(ours, model, row.key, stand);
        for (u32 c = 0; c < grid.columns.size(); ++c) {
            const VisColumn& column = grid.columns[c];
            VisCell& cell = grid.cells[r * grid.columns.size() + c];
            if (row.disabled)
                continue;
            const auto found = plan.overrides.find({row.key, column});
            if (found != plan.overrides.end() && found->second.state != VisState::Policy) {
                cell.state = found->second.state;
                cell.follow = found->second.follow;
                cell.overridden = true;
                continue;
            }
            if (row.key.donor) {
                if (column.isNew || grid.fed[c]) {
                    cell.state = VisState::Own;
                } else if (plan.donorInOurs == DonorVisPolicy::Shown) {
                    cell.state = VisState::Shown;
                } else if (plan.donorInOurs == DonorVisPolicy::Hidden) {
                    cell.state = VisState::Hidden;
                } else {
                    // A prop that brings no animation shows wherever ours play.
                    cell.state = brings ? VisState::Hidden : VisState::Shown;
                }
            } else if (!column.isNew) {
                cell.state = VisState::Own;
            } else if (plan.oursInDonor == OursVisPolicy::Shown) {
                cell.state = VisState::Shown;
            } else if (plan.oursInDonor == OursVisPolicy::Hidden) {
                cell.state = VisState::Hidden;
            } else {
                cell.state = standShows ? VisState::Shown : VisState::Hidden;
            }
        }
    }
    return grid;
}

// ---- The review ---------------------------------------------------------------------

MergeReview ReviewMergePlan(const wem::Document& ours, u32 model, const DonorModel& donor, const MergePlan& plan) {
    MergeReview review;
    if (!donor.ok() || model >= ours.models.size() || donor.model >= donor.document->models.size())
        return review;
    const wem::Model& our = ours.models[model];
    const wem::Model& their = donor.document->models[donor.model];

    f32 height = our.bounds.valid() ? our.bounds.maximum.z - our.bounds.minimum.z : 0.0f;
    if (!(height > 1e-3f))
        height = 100.0f;
    u32 cameraAdded = wem::kInvalidIndex;
    bool oursHasCamera = false;
    for (const wem::Node& node : our.nodes.nodes)
        oursHasCamera = oursHasCamera || (!node.removed && node.kind == wem::NodeKind::Camera);
    std::vector<u32> moved; // Our nodes a Transfer or a Pair drives.
    for (u32 s = 0; s < plan.nodes.size() && s < their.nodes.size(); ++s) {
        const MergeNodeChoice& choice = plan.nodes[s];
        const wem::Node& node = their.nodes.nodes[s];
        switch (choice.action) {
        case wem::MergeNodeAction::Add:
            ++review.nodesAdded;
            if (node.kind == wem::NodeKind::Camera && !choice.asHelper && cameraAdded == wem::kInvalidIndex)
                cameraAdded = s;
            break;
        case wem::MergeNodeAction::Skip:
            ++review.nodesSkipped;
            break;
        case wem::MergeNodeAction::Into: {
            ++review.nodesInto;
            const u32 target = OurNodeNamed(our, choice.into);
            if (target == wem::kInvalidNode) {
                review.warnings.push_back({MergeWarningKind::Stale, s, choice.into});
                break;
            }
            if (node.kind == wem::NodeKind::Attachment || node.kind == wem::NodeKind::Event)
                review.warnings.push_back({MergeWarningKind::ByName, s, node.name});
            if (Rigged(node.kind) && choice.motion != MergeMotion::None)
                moved.push_back(target);
            if (Rigged(node.kind) && choice.motion == MergeMotion::Pair) {
                const wem::Transform a = their.nodes.worldBind(s);
                const wem::Transform b = our.nodes.worldBind(target);
                const f32 apart = (a.translation - b.translation).length() / height;
                const f32 dot = std::min(1.0f, std::abs(a.rotation.x * b.rotation.x + a.rotation.y * b.rotation.y +
                                                        a.rotation.z * b.rotation.z + a.rotation.w * b.rotation.w));
                const f32 degrees = 2.0f * std::acos(dot) * 180.0f / kPi;
                if (apart > 0.01f || degrees > 1.0f)
                    review.warnings.push_back({MergeWarningKind::PairBind, s, node.name, std::max(degrees, apart)});
            }
            break;
        }
        }
    }
    if (cameraAdded != wem::kInvalidIndex && !oursHasCamera)
        review.warnings.push_back({MergeWarningKind::Portrait, cameraAdded});
    if (!plan.attachTo.empty() && OurNodeNamed(our, plan.attachTo) == wem::kInvalidNode)
        review.warnings.push_back({MergeWarningKind::Stale, wem::kInvalidIndex, plan.attachTo});
    for (u32 m = 0; m < plan.meshes.size(); ++m)
        review.meshes += plan.meshes[m].bring;

    std::map<std::string, u32> landings;
    for (u32 u = 0; u < plan.clips.size(); ++u) {
        const MergeClipUse& use = plan.clips[u];
        if (use.becomes == ClipBecomes::Skip) {
            ++review.clipsSkipped;
            continue;
        }
        if (use.becomes == ClipBecomes::New) {
            ++review.clipsNew;
            continue;
        }
        ++review.clipsInto;
        const u32 target = OurClipNamed(ours, model, use.into);
        if (target == wem::kInvalidIndex) {
            review.warnings.push_back({MergeWarningKind::Stale, u, use.into, 0.0f, /*use=*/true});
            continue;
        }
        if (!moved.empty())
            review.warnings.push_back({MergeWarningKind::Overwrites, u, use.into, static_cast<f32>(moved.size())});
        if (++landings[use.into] == 2 && !moved.empty())
            review.warnings.push_back({MergeWarningKind::Conflict, u, use.into});
        if (use.fit == ClipFit::AsIs && use.donorClip < donor.document->clips.size()) {
            const f32 past = use.offset + donor.document->clips[use.donorClip].duration - ours.clips[target].duration;
            if (past > 1e-3f)
                review.warnings.push_back({MergeWarningKind::Cut, u, use.into, past});
        }
    }
    for (u32 c = 0; c < plan.loops.size(); ++c)
        review.loops += plan.loops[c];

    const VisibilityGrid grid = ResolveVisibility(ours, model, donor, plan);
    for (u32 r = 0; r < grid.rows.size(); ++r) {
        if (grid.rows[r].disabled) {
            review.warnings.push_back({MergeWarningKind::LoopDriven, r, grid.rows[r].name});
            continue;
        }
        for (u32 c = 0; c < grid.columns.size(); ++c) {
            const VisCell& cell = grid.at(r, c);
            if (cell.overridden)
                ++review.overrides;
            else if (cell.state == VisState::Hidden)
                ++review.hiddenByPolicy;
        }
    }

    // What a StarCraft model takes differently, found as the window opens.
    const bool starcraft = wem::IsStarCraft(plan.profile);
    if (starcraft) {
        u32 emitters = 0;
        u32 first = wem::kInvalidIndex;
        for (u32 s = 0; s < their.nodes.size(); ++s) {
            if (their.nodes.nodes[s].removed || !Wc3Emitter(their.nodes.nodes[s].kind) ||
                (s < plan.nodes.size() && plan.nodes[s].action != wem::MergeNodeAction::Add))
                continue;
            if (emitters++ == 0)
                first = s;
        }
        if (emitters != 0)
            review.warnings.push_back({MergeWarningKind::EmittersAsHelpers, first, {}, static_cast<f32>(emitters)});
        u32 madd = 0;
        if (plan.profile == wem::ProfileId::Sc2)
            for (const wem::ProfileMaterialSet& set : their.profileSets)
                for (const wem::Material& material : set.materials)
                    if (const auto* block = std::get_if<wem::native::M3Material>(&material.Native()))
                        madd += block->holdsDataDriven();
        if (madd != 0)
            review.warnings.push_back({MergeWarningKind::MaddConverted, wem::kInvalidIndex, {}, static_cast<f32>(madd)});
    }
    if (!their.physics.empty() || !their.poseStages.empty()) {
        const bool carried = starcraft && their.nodes.rig == wem::RigConvention::ExplicitBind &&
                             wem::IsStarCraft(donor.document->defaultProfile);
        review.warnings.push_back({carried ? MergeWarningKind::PhysicsCarried : MergeWarningKind::PhysicsLeft});
    }

    // The merge's own refusals, asked before a merge rather than after: two
    // rigs of different conventions (the Workshop restates a donor, so only a
    // damaged one), and a native Diablo III material in a set the model's
    // profiles keep. An `.m3` block names its textures by path and merges.
    if (their.nodes.rig != our.nodes.rig) {
        review.refused = true;
        review.warnings.push_back({MergeWarningKind::RigMismatch});
    }
    bool materials = false;
    const wem::ProfileMask declared = ours.declaredMask();
    for (const wem::ProfileMaterialSet& set : their.profileSets) {
        if (!wem::HasProfile(declared, set.profile))
            continue;
        for (const wem::Material& material : set.materials)
            materials = materials || material.nativeKind() == wem::NativeKind::D3;
    }
    if (materials) {
        review.refused = true;
        review.warnings.push_back({MergeWarningKind::Refused});
    }
    return review;
}

// ---- The merge ---------------------------------------------------------------------

namespace {

/// @p from's keys and events moved into @p to, replacing a channel @p to
/// already keys; the extents joined.
void Splice(wem::Document& document, u32 from, u32 to) {
    wem::Clip incoming = document.clips[from];
    wem::Clip& target = document.clips[to];
    if (target.containers.empty())
        target.containers.emplace_back();
    for (wem::SubTrackContainer& container : incoming.containers)
        for (wem::SubTrack& track : container.subTracks) {
            for (wem::SubTrackContainer& own : target.containers)
                std::erase_if(own.subTracks, [&](const wem::SubTrack& t) { return t.channel == track.channel; });
            target.containers.front().subTracks.push_back(std::move(track));
        }
    target.events.insert(target.events.end(), incoming.events.begin(), incoming.events.end());
    std::stable_sort(target.events.begin(), target.events.end(),
                     [](const wem::ClipEvent& a, const wem::ClipEvent& b) { return a.time < b.time; });
    if (incoming.bounds.valid()) {
        wem::GrowExtent(target.bounds, incoming.bounds.minimum);
        wem::GrowExtent(target.bounds, incoming.bounds.maximum);
        wem::FinishExtent(target.bounds);
    }
}

/// @p clip keys @p channel with @p value throughout, in place of what it had.
void KeyConstant(wem::Document& document, u32 clip, const wem::AnimChannel& channel, f32 value) {
    wem::Clip& target = document.clips[clip];
    if (target.containers.empty())
        target.containers.emplace_back();
    for (wem::SubTrackContainer& container : target.containers)
        std::erase_if(container.subTracks, [&](const wem::SubTrack& t) { return t.channel == channel.id; });
    wem::SubTrack track;
    track.channel = channel.id;
    track.interp = wem::Interpolation::Step;
    track.times = {0.0f};
    track.values = ValueBytes(value, channel.valueType);
    target.containers.front().subTracks.push_back(std::move(track));
}

/// The visibility channel @p target names, declared when the model has none.
const wem::AnimChannel& EnsureChannel(wem::Model& model, const wem::TrackTarget& target) {
    if (const wem::AnimChannel* found = FindTarget(model, target))
        return *found;
    wem::AnimChannel made;
    made.id = model.animChannels.nextFreeId();
    made.target = target;
    made.valueType = wem::geom::AttrType::F32;
    model.animChannels.add(made);
    return *model.animChannels.find(made.id);
}

} // namespace

MergeOutcome ApplyMergePlanTo(wem::Document& ours, u32 model, const DonorModel& donor, const MergePlan& plan,
                              std::optional<u32> onlyUse) {
    MergeOutcome outcome;
    outcome.landed.assign(plan.clips.size(), wem::kInvalidIndex);
    if (!donor.ok() || model >= ours.models.size() || donor.model >= donor.document->models.size()) {
        outcome.refusal = "merge.refused.failed";
        return outcome;
    }
    const u32 from = donor.model;
    const VisibilityGrid grid = ResolveVisibility(ours, model, donor, plan);
    const auto active = [&](u32 u) {
        return u < plan.clips.size() && plan.clips[u].becomes != ClipBecomes::Skip && (!onlyUse || *onlyUse == u) &&
               plan.clips[u].donorClip < donor.document->clips.size() &&
               IsAnimation(donor.document->clips[plan.clips[u].donorClip], from);
    };

    // 1. The donor's clips as each use wants them: mirrored, reversed, fitted.
    wem::Document prepared = *donor.document;
    // A Heroes material is a MADD, of which StarCraft II ships none: each goes
    // in as the standard material its restore draws (§9 Q3).
    if (plan.profile == wem::ProfileId::Sc2)
        for (const wem::ProfileMaterialSet& set : std::vector<wem::ProfileMaterialSet>(prepared.models[from].profileSets))
            for (u32 m = 0; m < set.materials.size(); ++m) {
                const auto* block = std::get_if<wem::native::M3Material>(&set.materials[m].Native());
                if (!block || !block->holdsDataDriven())
                    continue;
                const MaddRestore restore = RestoreMadd(*block);
                if (restore.state != MaddRestore::State::Refused &&
                    ApplyM3MaterialBlock(prepared, from, set.profile, m, restore.standard))
                    ++outcome.maddConverted;
            }
    const wem::ReadRule rule = wem::RuleOf(wem::GameOf(ours.defaultProfile));
    std::vector<u32> useClip(plan.clips.size(), wem::kInvalidIndex);
    std::vector<u32> destination(plan.clips.size(), wem::kInvalidIndex);
    std::set<wem::skinning::MirrorAxis> declared;
    for (u32 u = 0; u < plan.clips.size(); ++u) {
        if (!active(u))
            continue;
        const MergeClipUse& use = plan.clips[u];
        if (use.becomes == ClipBecomes::Into) {
            destination[u] = OurClipNamed(ours, model, use.into);
            if (destination[u] == wem::kInvalidIndex)
                continue;
        }
        if (DuplicateClip(prepared, from, use.donorClip, "\x01merge " + std::to_string(u)).empty())
            continue;
        const u32 c = static_cast<u32>(prepared.clips.size() - 1);
        useClip[u] = c;
        if (prepared.clips[c].readRule != rule) {
            wem::Diagnostics diagnostics;
            const u32 one[] = {c};
            wem::ConvertClips(prepared, one, rule, diagnostics);
        }
        if (use.mirror) {
            if (declared.insert(use.axis).second)
                DeclareMirrorPairs(prepared.models[from], use.axis);
            MirrorClip(prepared, from, c, use.axis);
        }
        if (use.reverse)
            ReverseClip(prepared, from, c);
        if (use.becomes == ClipBecomes::Into) {
            const f32 length = ours.clips[destination[u]].duration;
            if (use.fit == ClipFit::Stretch) {
                SetClipDuration(prepared, from, c, length, true);
            } else {
                wem::Clip& clip = prepared.clips[c];
                const f32 offset = std::max(use.offset, 0.0f);
                if (offset > 0.0f) {
                    for (wem::SubTrackContainer& container : clip.containers)
                        for (wem::SubTrack& track : container.subTracks)
                            for (f32& t : track.times)
                                t += offset;
                    for (wem::ClipEvent& event : clip.events)
                        event.time += offset;
                    clip.duration += offset;
                }
                SetClipDuration(prepared, from, c, length, false);
            }
        }
    }

    // 2. The parts, and the prepared clips as new clips of ours.
    const wem::Model& their = prepared.models[from];
    wem::MergeOptions options;
    options.name = plan.group;
    options.matchUnits = plan.matchUnits;
    options.profile = plan.profile;
    const wem::Model& our = ours.models[model];
    options.groupParent = OurNodeNamed(our, plan.attachTo);
    const u32 nodeCount = their.nodes.size();
    options.nodes.assign(nodeCount, wem::MergeNodeAction::Add);
    options.into.assign(nodeCount, wem::kInvalidNode);
    options.parent.assign(nodeCount, wem::kInvalidNode);
    options.keepName.assign(nodeCount, 0);
    options.pair.assign(nodeCount, 0);
    options.asHelper.assign(nodeCount, 0);
    for (u32 s = 0; s < nodeCount && s < plan.nodes.size(); ++s) {
        const MergeNodeChoice& choice = plan.nodes[s];
        options.nodes[s] = choice.action;
        if (choice.action == wem::MergeNodeAction::Into) {
            options.into[s] = OurNodeNamed(our, choice.into);
            options.pair[s] = choice.motion == MergeMotion::Pair ||
                              (!Rigged(their.nodes.nodes[s].kind) && choice.motion != MergeMotion::None);
        }
        options.parent[s] = OurNodeNamed(our, choice.parent);
        options.keepName[s] = choice.keepName;
        options.asHelper[s] = choice.asHelper;
    }
    options.meshes.assign(their.meshes.size(), 1);
    for (u32 m = 0; m < their.meshes.size() && m < plan.meshes.size(); ++m)
        options.meshes[m] = plan.meshes[m].bring;
    options.slots.assign(their.materialSlots.size(), wem::kInvalidIndex);
    for (u32 s = 0; s < their.materialSlots.size() && s < plan.slots.size(); ++s)
        if (!plan.slots[s].into.empty())
            options.slots[s] = our.slotIndex(plan.slots[s].into);
    options.clips.assign(prepared.clips.size(), 0);
    options.clipNames.assign(prepared.clips.size(), std::string());
    for (u32 c = 0; c < prepared.clips.size() && c < plan.loops.size(); ++c)
        if (prepared.clips[c].model == from && wem::IsGlobalLoop(prepared.clips[c]))
            options.clips[c] = !onlyUse && plan.loops[c] != 0;
    for (u32 u = 0; u < plan.clips.size(); ++u) {
        if (useClip[u] == wem::kInvalidIndex)
            continue;
        options.clips[useClip[u]] = 1;
        options.clipNames[useClip[u]] =
            plan.clips[u].becomes == ClipBecomes::New ? plan.clips[u].name : prepared.clips[useClip[u]].name;
    }
    outcome.parts = wem::MergeModel(ours, model, prepared, from, options);
    if (!outcome.parts.ok) {
        outcome.refusal = "merge.refused.failed";
        return outcome;
    }
    std::vector<u32> landed(plan.clips.size(), wem::kInvalidIndex);
    for (u32 u = 0; u < plan.clips.size(); ++u)
        if (useClip[u] != wem::kInvalidIndex)
            landed[u] = outcome.parts.clipOf[useClip[u]];

    // 3. Each Into into its clip of ours, and the clip it came as gone again.
    std::vector<u32> spent;
    for (u32 u = 0; u < plan.clips.size(); ++u) {
        if (landed[u] == wem::kInvalidIndex || destination[u] == wem::kInvalidIndex)
            continue;
        Splice(ours, landed[u], destination[u]);
        spent.push_back(landed[u]);
    }
    std::sort(spent.begin(), spent.end());
    for (u32 i = static_cast<u32>(spent.size()); i-- > 0;)
        ours.clips.erase(ours.clips.begin() + spent[i]);
    for (u32 u = 0; u < plan.clips.size(); ++u) {
        if (destination[u] != wem::kInvalidIndex) {
            outcome.landed[u] = landed[u] == wem::kInvalidIndex ? wem::kInvalidIndex : destination[u];
            continue;
        }
        if (landed[u] == wem::kInvalidIndex)
            continue;
        const u32 below =
            static_cast<u32>(std::lower_bound(spent.begin(), spent.end(), landed[u]) - spent.begin());
        outcome.landed[u] = landed[u] - below;
    }

    // 4. Transfer: the bake drives what it pairs; a pair's keys came with the
    // parts, and the bake poses those nodes from them.
    NodeEquivalence map;
    map.source.assign(ours.models[model].nodes.size(), wem::kInvalidNode);
    map.how.assign(map.source.size(), NodeMatch::None);
    bool transfers = false;
    for (u32 s = 0; s < nodeCount && s < plan.nodes.size(); ++s) {
        const MergeNodeChoice& choice = plan.nodes[s];
        if (choice.action != wem::MergeNodeAction::Into || choice.motion != MergeMotion::Transfer ||
            !Rigged(their.nodes.nodes[s].kind))
            continue;
        const u32 t = outcome.parts.nodeOf[s];
        if (t >= map.source.size())
            continue;
        map.source[t] = s;
        map.how[t] = choice.tier == NodeMatch::None ? NodeMatch::Manual : choice.tier;
        transfers = true;
    }
    if (transfers)
        for (u32 u = 0; u < plan.clips.size(); ++u) {
            if (useClip[u] == wem::kInvalidIndex || outcome.landed[u] == wem::kInvalidIndex)
                continue;
            AnimTransferOptions transfer = plan.transfer;
            transfer.clips = {useClip[u]};
            transfer.into = {outcome.landed[u]};
            transfer.carryInto = {static_cast<u8>(plan.clips[u].becomes == ClipBecomes::New)};
            transfer.carryVisibility = false;
            transfer.mode = TransferMode::Add;
            const AnimTransferReport report = TransferAnimations(ours, model, prepared, from, map, transfer);
            outcome.transferredKeys += report.keys;
        }

    // 5. Visibility, the grid's cells as keys: the one writer of them here.
    {
        wem::Model& host = ours.models[model];
        const auto hostIndex = [&](const VisKey& key) -> u32 {
            if (!key.donor)
                return key.index;
            const std::vector<u32>& of = key.mesh ? outcome.parts.meshOf : outcome.parts.nodeOf;
            return key.index < of.size() ? of[key.index] : wem::kInvalidIndex;
        };
        const auto hostClip = [&](const VisColumn& column) -> u32 {
            return column.isNew ? (column.index < outcome.landed.size() ? outcome.landed[column.index]
                                                                        : wem::kInvalidIndex)
                                : column.index;
        };
        // Under StarCraft II a donor mesh that gates on the group's helper is
        // keyed alone: its own gate, which `toM3` raises for a keyed section.
        if (wem::IsStarCraft(plan.profile))
            for (u32 r = 0; r < grid.rows.size(); ++r) {
                const VisRow& row = grid.rows[r];
                const u32 index = hostIndex(row.key);
                if (row.disabled || !row.key.donor || !row.key.mesh || index >= host.meshes.size())
                    continue;
                bool keyed = false;
                for (u32 c = 0; c < grid.columns.size(); ++c)
                    keyed = keyed || grid.at(r, c).state != VisState::Own;
                if (!keyed)
                    continue;
                for (wem::MeshSection& section : host.meshes[index].sections)
                    if (section.native.value(wem::kSectionVisibilityNode, wem::kSectionAlwaysDrawn) ==
                        static_cast<i64>(outcome.parts.group))
                        section.native.set(wem::kSectionVisibilityNode, wem::kSectionAlwaysDrawn);
            }
        // Hidden and Follow first: a key written makes a channel keyed
        // elsewhere, which is what a Shown cell then reads.
        for (const bool shown : {false, true})
            for (u32 r = 0; r < grid.rows.size(); ++r) {
                const VisRow& row = grid.rows[r];
                const u32 index = hostIndex(row.key);
                if (row.disabled || index == wem::kInvalidIndex ||
                    (row.key.mesh ? index >= host.meshes.size() : index >= host.nodes.size()))
                    continue;
                const wem::TrackTarget target = VisibilityTarget(row.key, index);
                for (u32 c = 0; c < grid.columns.size(); ++c) {
                    const VisCell& cell = grid.at(r, c);
                    const u32 clip = hostClip(grid.columns[c]);
                    if (clip >= ours.clips.size() || cell.state == VisState::Own)
                        continue;
                    if (!shown && cell.state == VisState::Hidden) {
                        KeyConstant(ours, clip, EnsureChannel(host, target), 0.0f);
                        ++outcome.visibilityKeys;
                    } else if (!shown && cell.state == VisState::Follow) {
                        // Declared first: a declaration can move the table under a pointer into it.
                        const wem::AnimChannel& channel = EnsureChannel(host, target);
                        const u32 channelId = channel.id;
                        const wem::geom::AttrType valueType = channel.valueType;
                        const u32 followed = hostIndex(cell.follow);
                        const wem::AnimChannel* source =
                            followed == wem::kInvalidIndex ? nullptr
                                                           : FindTarget(host, VisibilityTarget(cell.follow, followed));
                        if (!source)
                            continue;
                        const wem::SubTrack* track = wem::FindSubTrack(ours.clips[clip], source->id);
                        if (!track || track->times.empty() || source->valueType != valueType)
                            continue;
                        wem::SubTrack copy = *track;
                        copy.channel = channelId;
                        wem::Clip& into = ours.clips[clip];
                        for (wem::SubTrackContainer& container : into.containers)
                            std::erase_if(container.subTracks,
                                          [&](const wem::SubTrack& t) { return t.channel == channelId; });
                        if (into.containers.empty())
                            into.containers.emplace_back();
                        into.containers.front().subTracks.push_back(std::move(copy));
                        ++outcome.visibilityKeys;
                    } else if (shown && cell.state == VisState::Shown) {
                        const wem::AnimChannel* channel = FindTarget(host, target);
                        if (!channel)
                            continue; // Nothing keys it, and it shows.
                        const wem::SubTrack* track = wem::FindSubTrack(ours.clips[clip], channel->id);
                        const bool keyedHere = track && !track->times.empty();
                        if (!keyedHere && ValueOf(wem::RestValue(ours, model, *channel), channel->valueType) >= 0.5f)
                            continue;
                        KeyConstant(ours, clip, *channel, 1.0f);
                        ++outcome.visibilityKeys;
                    }
                }
            }
    }

    // 6. Ours that nothing landed on, when asked: last first.
    if (plan.clearUnfed && !onlyUse) {
        std::vector<u8> fed(ours.clips.size(), 0);
        for (const u32 at : outcome.landed)
            if (at < fed.size())
                fed[at] = 1;
        std::vector<u32> removed;
        for (u32 c = static_cast<u32>(ours.clips.size()); c-- > 0;) {
            if (!IsAnimation(ours.clips[c], model) || fed[c])
                continue;
            RemoveClip(ours, model, c);
            removed.push_back(c);
            ++outcome.removed;
        }
        for (u32& at : outcome.landed) {
            if (at == wem::kInvalidIndex)
                continue;
            at -= static_cast<u32>(std::count_if(removed.begin(), removed.end(), [&](u32 c) { return c < at; }));
        }
    }
    outcome.ok = true;
    return outcome;
}

SceneImageEdit ApplyMergePlan(wem::Document& document, u32 model, const DonorModel& donor, const MergePlan& plan,
                              MergeOutcome* outcome) {
    SceneImageEdit edit;
    auto before = std::make_shared<const wem::Document>(document);
    MergeOutcome merged = ApplyMergePlanTo(document, model, donor, plan);
    if (outcome)
        *outcome = merged;
    if (!merged.ok) {
        // A refusal past the append left the document half-written.
        document = *before;
        return edit;
    }
    edit.model = model;
    edit.before = std::move(before);
    edit.after = std::make_shared<const wem::Document>(document);
    const wem::Model& was = edit.before->models[model];
    const wem::Model& is = edit.after->models[model];
    edit.addsNodes = is.nodes.size() != was.nodes.size();
    edit.addsMeshes = is.meshes.size() != was.meshes.size();
    edit.addsMaterials = is.materialSlots.size() != was.materialSlots.size() ||
                         edit.after->textures.size() != edit.before->textures.size();
    edit.addsClips = true;
    return edit;
}

} // namespace whiteout::flakes::edit

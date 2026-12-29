#include "edit/mesh_edits.h"

#include "edit/index_selection.h"

#include <whiteout/models/wem/converters.h>
#include <whiteout/models/wem/meshes/remove.h>
#include <whiteout/models/wem/nodes/emitters.h>
#include <whiteout/models/wem/reflect_bytes.h>
#include <whiteout/models/wem/skinning/quantize.h>

#include <algorithm>
#include <optional>
#include <set>
#include <tuple>
#include <variant>

namespace whiteout::flakes::edit {

namespace {

const wem::MdxConverter& Converter() {
    static const wem::MdxConverter converter;
    return converter;
}

bool Picked(const std::vector<u32>& picked, u32 mesh) {
    return std::binary_search(picked.begin(), picked.end(), mesh);
}

/// A section's visibility gate, with "no gate" stored and omitted alike.
std::optional<i64> GateOf(const wem::MeshSection& section) {
    const wem::NativeBag::Entry* entry = section.native.find(wem::kSectionVisibilityNode);
    if (entry == nullptr || entry->value == wem::kSectionAlwaysDrawn)
        return std::nullopt;
    return entry->value;
}

/// The `Section` channels of @p mesh: the ids of every one, by channel kind.
std::vector<const wem::AnimChannel*> SectionChannels(const wem::Model& model, u32 mesh) {
    std::vector<const wem::AnimChannel*> out;
    for (const wem::AnimChannel& channel : model.animChannels.channels)
        if (channel.target.kind == wem::TrackTarget::Kind::Section && channel.target.mesh == mesh)
            out.push_back(&channel);
    return out;
}

/// Every sub-track @p channel has in @p model's clips, in clip and container
/// order, with its channel id taken out so two channels' keys compare.
std::vector<wem::SubTrack> KeysOf(const wem::Document& document, u32 model, u32 channel) {
    std::vector<wem::SubTrack> out;
    for (const wem::Clip& clip : document.clips) {
        if (clip.model != model)
            continue;
        for (const wem::SubTrackContainer& container : clip.containers) {
            for (const wem::SubTrack& track : container.subTracks) {
                if (track.channel != channel)
                    continue;
                wem::SubTrack copy = track;
                copy.channel = 0;
                out.push_back(std::move(copy));
            }
        }
    }
    return out;
}

/// Whether an absorbed mesh's animation is lost to the merge: some channel of
/// it is keyed, and the primary's same channel is not keyed the same way. A
/// sword that fades with the body, on the same keys, loses nothing.
bool KeysDiffer(const wem::Document& document, u32 model, u32 absorbed, u32 primary) {
    const wem::Model& m = document.models[model];
    for (const wem::AnimChannel* channel : SectionChannels(m, absorbed)) {
        const std::vector<wem::SubTrack> keys = KeysOf(document, model, channel->id);
        if (keys.empty())
            continue;
        const wem::AnimChannel* same = nullptr;
        for (const wem::AnimChannel* other : SectionChannels(m, primary))
            if (other->target.channel == channel->target.channel &&
                other->target.sub == channel->target.sub)
                same = other;
        if (same == nullptr)
            return true;
        const std::vector<wem::SubTrack> theirs = KeysOf(document, model, same->id);
        if (theirs.size() != keys.size())
            return true;
        for (usize i = 0; i < keys.size(); ++i)
            if (!wem::SameReflected(keys[i], theirs[i]))
                return true;
    }
    return false;
}

} // namespace

// ---- A mesh's fields ------------------------------------------------------------

MeshProps CaptureMeshProps(const wem::Mesh& mesh) {
    MeshProps props;
    props.lodLevel = mesh.lodLevel;
    props.name = mesh.name;
    props.meshName = mesh.name;
    if (mesh.sections.empty())
        return props;
    const wem::MeshSection& section = mesh.sections.front();
    props.tint = Converter().geosetTint(section);
    props.flags = Converter().geosetFlags(section);
    props.selectionGroup = section.selectionGroup;
    props.name = section.name;
    return props;
}

void WriteMeshFields(wem::Mesh& mesh, const MeshProps& was, MeshProps props, bool alphaWritten) {
    if (alphaWritten && props.tint.hidden == was.tint.hidden)
        props.tint.hidden = props.tint.alpha <= 0.0f;
    mesh.lodLevel = props.lodLevel;
    // A rename is the form's; any other write leaves both names alone, which
    // an `.m3` mesh keeps apart (MSH-7).
    if (props.name != was.name) {
        mesh.name = props.name;
        if (!mesh.sections.empty())
            mesh.sections.front().name = props.name;
    } else if (props.meshName != was.meshName) {
        mesh.name = props.meshName;
    }
    // Every section takes what moved and keeps the rest of its own (MSH-6);
    // a bit of a flag word is a field. Only what moved is written: a field
    // written back unchanged would re-order the bag.
    const u32 selectionBits = props.flags.selection ^ was.flags.selection;
    const u32 animationBits = props.flags.animation ^ was.flags.animation;
    for (wem::MeshSection& section : mesh.sections) {
        const wem::GeosetTint had = Converter().geosetTint(section);
        wem::GeosetTint tint = had;
        if (props.tint.color != was.tint.color)
            tint.color = props.tint.color;
        if (alphaWritten || props.tint.alpha != was.tint.alpha)
            tint.alpha = props.tint.alpha;
        if (props.tint.hidden != was.tint.hidden)
            tint.hidden = props.tint.hidden;
        if (tint != had)
            Converter().setGeosetTint(section, tint);
        const wem::GeosetFlags held = Converter().geosetFlags(section);
        wem::GeosetFlags flags = held;
        flags.selection = (flags.selection & ~selectionBits) | (props.flags.selection & selectionBits);
        flags.animation = (flags.animation & ~animationBits) | (props.flags.animation & animationBits);
        if (flags != held)
            Converter().setGeosetFlags(section, flags);
        if (props.selectionGroup != was.selectionGroup)
            section.selectionGroup = props.selectionGroup;
    }
}

void ApplyMeshProps(wem::Mesh& mesh, const MeshProps& props) {
    WriteMeshFields(mesh, CaptureMeshProps(mesh), props, false);
}

std::vector<MeshPropsEdit::Change> CaptureMeshPropsOf(const wem::Model& model,
                                                     const std::vector<u32>& meshes) {
    std::vector<MeshPropsEdit::Change> out;
    for (const u32 m : meshes) {
        if (m >= model.meshes.size())
            continue;
        MeshPropsEdit::Change change;
        change.mesh = m;
        change.before = CaptureMeshProps(model.meshes[m]);
        change.sectionsBefore = model.meshes[m].sections;
        out.push_back(std::move(change));
    }
    return out;
}

MeshPropsEdit MakeMeshPropsEdit(const wem::Model& model,
                                std::vector<MeshPropsEdit::Change> captured) {
    MeshPropsEdit edit;
    for (MeshPropsEdit::Change& change : captured) {
        if (change.mesh >= model.meshes.size())
            continue;
        change.after = CaptureMeshProps(model.meshes[change.mesh]);
        change.sectionsAfter = model.meshes[change.mesh].sections;
        bool moved = change.after != change.before || change.sectionsAfter.size() != change.sectionsBefore.size();
        for (usize s = 0; s < change.sectionsAfter.size() && !moved; ++s)
            moved = !wem::SameReflected(change.sectionsAfter[s], change.sectionsBefore[s]);
        if (moved)
            edit.changes.push_back(std::move(change));
    }
    return edit;
}

namespace {

/// One side of a props entry: the mesh's own fields, and its sections whole.
void PutProps(wem::Document& document, u32 model, const MeshPropsEdit::Change& change, bool after) {
    if (model >= document.models.size() || change.mesh >= document.models[model].meshes.size())
        return;
    wem::Mesh& mesh = document.models[model].meshes[change.mesh];
    const MeshProps& props = after ? change.after : change.before;
    const std::vector<wem::MeshSection>& sections = after ? change.sectionsAfter : change.sectionsBefore;
    if (sections.size() != mesh.sections.size()) {
        ApplyMeshProps(mesh, props);
        return;
    }
    mesh.sections = sections;
    mesh.name = props.meshName;
    mesh.lodLevel = props.lodLevel;
}

} // namespace

void Undo(wem::Document& document, const MeshPropsEdit& edit, u32 model) {
    for (const MeshPropsEdit::Change& change : edit.changes)
        PutProps(document, model, change, false);
}

void Redo(wem::Document& document, const MeshPropsEdit& edit, u32 model) {
    for (const MeshPropsEdit::Change& change : edit.changes)
        PutProps(document, model, change, true);
}

// ---- The mesh axis ---------------------------------------------------------------

MeshAxisState CaptureMeshAxis(const wem::Model& model) {
    MeshAxisState state;
    const auto& channels = model.animChannels.channels;
    for (u32 i = 0; i < channels.size(); ++i) {
        if (channels[i].target.kind == wem::TrackTarget::Kind::Section)
            state.sections.push_back({i, channels[i].target.mesh, channels[i].target.sub});
        if (channels[i].target.kind == wem::TrackTarget::Kind::Physics)
            state.physicsChannels.push_back({i, channels[i].target.sub});
    }
    state.physics = model.physics;
    for (const wem::PoseStage& stage : model.poseStages)
        state.stageCloths.push_back(stage.cloth);
    for (u32 n = 0; n < model.nodes.size(); ++n) {
        const wem::NodePayload& payload = model.nodes.nodes[n].payload;
        if (const auto* bone = std::get_if<wem::BonePayload>(&payload))
            state.gates.push_back({n, bone->gateMesh});
        if (const auto* emitter = std::get_if<wem::Sc2ParticleEmitterPayload>(&payload))
            state.shapes.push_back({n, emitter->shapeSections});
        if (const wem::NativeBag::Entry* raw = model.nodes.nodes[n].native.find("geosetId"))
            state.rawGeosets.push_back({n, raw->value});
    }
    return state;
}

void RestoreMeshAxis(wem::Model& model, const MeshAxisState& state) {
    auto& channels = model.animChannels.channels;
    for (const MeshAxisState::Section& s : state.sections) {
        if (s.channel < channels.size()) {
            channels[s.channel].target.mesh = s.mesh;
            channels[s.channel].target.sub = s.sub;
        }
    }
    for (const MeshAxisState::PhysicsChannel& s : state.physicsChannels)
        if (s.channel < channels.size() && channels[s.channel].target.kind == wem::TrackTarget::Kind::Physics)
            channels[s.channel].target.sub = s.sub;
    model.physics = state.physics;
    for (usize i = 0; i < state.stageCloths.size() && i < model.poseStages.size(); ++i)
        model.poseStages[i].cloth = state.stageCloths[i];
    for (const MeshAxisState::RawGeoset& raw : state.rawGeosets)
        if (raw.node < model.nodes.size())
            model.nodes.nodes[raw.node].native.set("geosetId", raw.value);
    for (const MeshAxisState::Gate& g : state.gates)
        if (g.node < model.nodes.size())
            if (auto* bone = std::get_if<wem::BonePayload>(&model.nodes.nodes[g.node].payload))
                bone->gateMesh = g.mesh;
    for (const MeshAxisState::Shape& s : state.shapes)
        if (s.node < model.nodes.size())
            if (auto* emitter =
                    std::get_if<wem::Sc2ParticleEmitterPayload>(&model.nodes.nodes[s.node].payload))
                emitter->shapeSections = s.sections;
}

// ---- Merge -------------------------------------------------------------------------

void Undo(wem::Document& document, const MeshMergeEdit& edit, u32 model) {
    if (model >= document.models.size() || edit.keep >= edit.meshRemap.size())
        return;
    wem::Model& m = document.models[model];
    // The merged mesh out, then every input back at the index it had: the
    // meshes between them never moved relative to each other.
    const u32 merged = edit.meshRemap[edit.keep];
    if (merged < m.meshes.size())
        m.meshes.erase(m.meshes.begin() + merged);
    for (usize i = 0; i < edit.meshes.size() && i < edit.before.size(); ++i)
        m.meshes.insert(m.meshes.begin() + std::min<usize>(edit.meshes[i], m.meshes.size()),
                        edit.before[i]);
    RestoreMeshAxis(m, edit.axisBefore);
}

void Redo(wem::Document& document, const MeshMergeEdit& edit, u32 model) {
    if (model >= document.models.size() || edit.keep >= document.models[model].meshes.size())
        return;
    wem::Model& m = document.models[model];
    m.meshes[edit.keep] = edit.after;
    for (usize i = edit.meshes.size(); i-- > 0;)
        if (edit.meshes[i] != edit.keep && edit.meshes[i] < m.meshes.size())
            m.meshes.erase(m.meshes.begin() + edit.meshes[i]);
    RestoreMeshAxis(m, edit.axisAfter);
}

const char* MergeRefusalKey(MergeRefusal refusal) {
    switch (refusal) {
    case MergeRefusal::Count:
        return "edit.mesh.merge.refused.count";
    case MergeRefusal::Lod:
        return "edit.mesh.merge.refused.lod";
    case MergeRefusal::Sections:
        return "edit.mesh.merge.refused.sections";
    case MergeRefusal::Gate:
        return "edit.mesh.merge.refused.gate";
    case MergeRefusal::Vertices:
        return "edit.mesh.merge.refused.vertices";
    case MergeRefusal::Groups:
        return "edit.mesh.merge.refused.groups";
    case MergeRefusal::Palette:
        return "edit.mesh.merge.refused.palette";
    case MergeRefusal::Other:
        return "edit.mesh.merge.refused.other";
    case MergeRefusal::None:
        break;
    }
    return "";
}

MergeCheck CanMerge(const wem::Document& document, u32 model, const IndexSelection& meshes,
                    wem::ProfileId profile, u32 targetVersion) {
    MergeCheck check;
    const std::vector<u32>& picked = meshes.Items();
    if (picked.size() < 2 || model >= document.models.size()) {
        check.refusal = MergeRefusal::Count;
        return check;
    }
    const wem::Model& m = document.models[model];
    const u32 keep = meshes.Primary();
    if (keep >= m.meshes.size() || !Picked(picked, keep)) {
        check.refusal = MergeRefusal::Count;
        return check;
    }
    // WEM's own refusals, asked here so each has its sentence.
    for (const u32 i : picked) {
        if (i >= m.meshes.size()) {
            check.refusal = MergeRefusal::Other;
            return check;
        }
        if (m.meshes[i].lodLevel != m.meshes[keep].lodLevel) {
            check.refusal = MergeRefusal::Lod;
            return check;
        }
        if (m.meshes[i].sections.size() > 1) {
            check.refusal = MergeRefusal::Sections;
            return check;
        }
    }
    const auto gateOfMesh = [&](u32 i) {
        return m.meshes[i].sections.empty() ? std::nullopt : GateOf(m.meshes[i].sections.front());
    };
    for (const u32 i : picked) {
        if (gateOfMesh(i) != gateOfMesh(keep)) {
            check.refusal = MergeRefusal::Gate;
            return check;
        }
    }

    // A trial merge on a copy, and what the export would say writing it.
    wem::Model trial = m;
    const wem::MeshMergeResult result = wem::MergeMeshesInto(trial, picked, keep);
    if (!result.ok || result.merged >= trial.meshes.size()) {
        check.refusal = MergeRefusal::Other;
        return check;
    }
    // A game that writes no `.mdx` (version 0) is not held to its limits: a
    // StarCraft II mesh has no 256 bone groups to run out of (X18).
    if (targetVersion == 0)
        return check;
    const wem::Mesh& merged = trial.meshes[result.merged];
    u32 written = 0;
    const wem::Diagnostics said =
        Converter().checkGeoset(document, model, merged, profile, targetVersion, &written);
    if (said.countOf(wem::DiagCode::IndexWidthExceeded) != 0) {
        check.refusal = MergeRefusal::Vertices;
        check.count = static_cast<i32>(written);
        return check;
    }
    if (said.countOf(wem::DiagCode::BonePaletteLimit) != 0) {
        // The counts the sentence names, off the merged skin.
        std::set<u32> bones;
        for (u32 v = 0; v < merged.skin.vertexCount(); ++v) {
            for (const wem::geom::Influence& influence : merged.skin.forVertex(v)) {
                if (influence.weight > 0.0f)
                    bones.insert(influence.bone);
            }
        }
        if (targetVersion <= 800) {
            // The classic limit is on the QUANTIZER's groups, which is what the
            // export warned about: one raw set can snap to several groups and
            // several to one, so the raw sets can be at or under 256 while the
            // groups are past it (§12.2).
            std::vector<std::vector<wem::geom::Influence>> vertices(merged.skin.vertexCount());
            for (u32 v = 0; v < merged.skin.vertexCount(); ++v) {
                const std::span<const wem::geom::Influence> held = merged.skin.forVertex(v);
                vertices[v].assign(held.begin(), held.end());
            }
            wem::skinning::ClassicLimits unlimited;
            unlimited.maxBones = wem::Profile(wem::ProfileId::Wc3Classic).maxBoneInfluences;
            unlimited.maxGroups = ~0u;
            const std::span<const u16> pins =
                merged.attributes.get<u16>(wem::geom::names::kClassicBones, wem::geom::Domain::Vertex);
            const wem::skinning::ClassicSkin classic =
                wem::skinning::QuantizeClassic(vertices, pins, unlimited);
            check.refusal = MergeRefusal::Groups;
            check.count = static_cast<i32>(classic.groups.size());
            return check;
        }
        check.refusal = MergeRefusal::Palette;
        check.count = static_cast<i32>(bones.size());
        return check;
    }
    return check;
}

std::vector<u32> GeosetsWithoutMaterial(const wem::Model& model,
                                        const std::vector<std::vector<u32>>& geosetsOfMesh,
                                        const std::vector<std::vector<u32>>& sectionsOfMesh) {
    const usize slots = model.materialSlots.size();
    std::vector<u32> out;
    for (u32 m = 0; m < model.meshes.size() && m < geosetsOfMesh.size(); ++m) {
        const std::vector<wem::MeshSection>& sections = model.meshes[m].sections;
        for (u32 g = 0; g < geosetsOfMesh[m].size(); ++g) {
            const u32 s = m < sectionsOfMesh.size() && g < sectionsOfMesh[m].size() ? sectionsOfMesh[m][g] : g;
            if (s >= sections.size() || sections[s].materialSlot >= slots)
                out.push_back(geosetsOfMesh[m][g]);
        }
    }
    return out;
}

i32 AnimationsKeyingMesh(const wem::Document& document, u32 model, u32 mesh) {
    if (model >= document.models.size())
        return 0;
    std::vector<u32> ids;
    for (const wem::AnimChannel* channel : SectionChannels(document.models[model], mesh))
        ids.push_back(channel->id);
    if (ids.empty())
        return 0;
    i32 count = 0;
    for (const wem::Clip& clip : document.clips) {
        if (clip.model != model)
            continue;
        bool keys = false;
        for (const wem::SubTrackContainer& container : clip.containers)
            for (const wem::SubTrack& track : container.subTracks)
                keys = keys || std::find(ids.begin(), ids.end(), track.channel) != ids.end();
        count += keys ? 1 : 0;
    }
    return count;
}

std::vector<MergeDifference> MergeDifferences(const wem::Document& document, u32 model,
                                              const IndexSelection& meshes) {
    std::vector<MergeDifference> out;
    if (model >= document.models.size())
        return out;
    const wem::Model& m = document.models[model];
    const u32 keep = meshes.Primary();
    if (keep >= m.meshes.size())
        return out;
    const MeshProps primary = CaptureMeshProps(m.meshes[keep]);
    const u32 primarySlot =
        m.meshes[keep].sections.empty() ? 0u : m.meshes[keep].sections.front().materialSlot;
    for (const u32 i : meshes.Items()) {
        if (i == keep || i >= m.meshes.size())
            continue;
        const MeshProps props = CaptureMeshProps(m.meshes[i]);
        const u32 slot = m.meshes[i].sections.empty() ? 0u : m.meshes[i].sections.front().materialSlot;
        const auto add = [&](MergeDifference::Kind kind) {
            MergeDifference d;
            d.mesh = i;
            d.kind = kind;
            out.push_back(d);
            return &out.back();
        };
        if (slot != primarySlot) {
            MergeDifference* d = add(MergeDifference::Kind::Material);
            d->from = slot;
            d->to = primarySlot;
        }
        if (props.tint.color != primary.tint.color)
            add(MergeDifference::Kind::Colour);
        if (props.tint.alpha != primary.tint.alpha)
            add(MergeDifference::Kind::Alpha);
        if (props.tint.hidden != primary.tint.hidden)
            add(MergeDifference::Kind::Hidden);
        if (props.flags != primary.flags || props.selectionGroup != primary.selectionGroup)
            add(MergeDifference::Kind::Flags);
        // Either way round: the absorbed mesh's keys lost, or the primary's
        // coming to play on a mesh that had other keys or none (MRG-4).
        if (KeysDiffer(document, model, i, keep) || KeysDiffer(document, model, keep, i))
            add(MergeDifference::Kind::Keyed)->count =
                std::max(AnimationsKeyingMesh(document, model, i), AnimationsKeyingMesh(document, model, keep));
        i32 links = 0;
        for (const wem::Node& node : m.nodes.nodes)
            if (const auto* bone = std::get_if<wem::BonePayload>(&node.payload))
                links += bone->gateMesh == i ? 1 : 0;
        if (links > 0)
            add(MergeDifference::Kind::Links)->count = links;
    }
    return out;
}

MeshMergeEdit MergeMeshes(wem::Document& document, u32 model, const IndexSelection& meshes) {
    MeshMergeEdit edit;
    if (model >= document.models.size())
        return edit;
    wem::Model& m = document.models[model];
    const std::vector<u32>& picked = meshes.Items();
    const u32 keep = meshes.Primary();
    if (picked.size() < 2 || !Picked(picked, keep))
        return edit;
    std::vector<wem::Mesh> before;
    for (const u32 i : picked) {
        if (i >= m.meshes.size())
            return edit;
        before.push_back(m.meshes[i]);
    }
    MeshAxisState axisBefore = CaptureMeshAxis(m);
    const wem::MeshMergeResult result = wem::MergeMeshesInto(m, picked, keep);
    if (!result.ok)
        return edit;
    edit.meshes = picked;
    edit.keep = keep;
    edit.before = std::move(before);
    edit.after = m.meshes[result.merged];
    edit.meshRemap = result.meshRemap;
    edit.axisBefore = std::move(axisBefore);
    edit.axisAfter = CaptureMeshAxis(m);
    return edit;
}

// ---- Delete (§7.5) ------------------------------------------------------------------

MeshRemoveEdit RemoveMeshes(wem::Document& document, u32 model, std::vector<u32> meshes) {
    MeshRemoveEdit edit;
    if (model >= document.models.size() || meshes.empty())
        return edit;
    wem::Model& m = document.models[model];
    std::sort(meshes.begin(), meshes.end());
    meshes.erase(std::unique(meshes.begin(), meshes.end()), meshes.end());
    std::vector<u8> drop(m.meshes.size(), 0);
    for (const u32 i : meshes) {
        if (i >= m.meshes.size())
            return {};
        drop[i] = 1;
        edit.before.push_back(m.meshes[i]);
    }
    // What `wem::RemoveMeshes` is about to erase, read while it is all still
    // there: the `Section` channels of the meshes that go, and the sub-tracks
    // that drive them. It reports them; it cannot give them back.
    for (u32 c = 0; c < m.animChannels.channels.size(); ++c) {
        const wem::AnimChannel& channel = m.animChannels.channels[c];
        if (channel.target.kind != wem::TrackTarget::Kind::Section ||
            channel.target.mesh >= drop.size() || drop[channel.target.mesh] == 0)
            continue;
        edit.channels.push_back({c, channel});
        for (u32 k = 0; k < document.clips.size(); ++k) {
            const wem::Clip& clip = document.clips[k];
            if (clip.model != model)
                continue;
            for (u32 b = 0; b < clip.containers.size(); ++b)
                for (u32 s = 0; s < clip.containers[b].subTracks.size(); ++s)
                    if (clip.containers[b].subTracks[s].channel == channel.id)
                        edit.tracks.push_back({k, b, s, clip.containers[b].subTracks[s]});
        }
    }
    edit.axisBefore = CaptureMeshAxis(m);
    wem::Diagnostics diagnostics;
    if (wem::RemoveMeshes(document, model, drop, diagnostics) == 0)
        return {};
    edit.meshes = std::move(meshes);
    edit.meshRemap.assign(drop.size(), wem::kInvalidIndex);
    for (u32 i = 0, kept = 0; i < drop.size(); ++i)
        if (drop[i] == 0)
            edit.meshRemap[i] = kept++;
    edit.axisAfter = CaptureMeshAxis(m);
    return edit;
}

void Undo(wem::Document& document, const MeshRemoveEdit& edit, u32 model) {
    if (model >= document.models.size())
        return;
    wem::Model& m = document.models[model];
    // The meshes first and ascending: each goes back at the index it had, and
    // the ones before it are already in place by then.
    for (usize i = 0; i < edit.meshes.size() && i < edit.before.size(); ++i)
        m.meshes.insert(m.meshes.begin() + std::min<usize>(edit.meshes[i], m.meshes.size()),
                        edit.before[i]);
    // Then the channels, by the same rule -- `MeshAxisState` names a channel by
    // its INDEX, so the table has to be the table it was before the axis is
    // restored -- and then the sub-tracks that drove them.
    for (const MeshRemoveEdit::Channel& channel : edit.channels) {
        std::vector<wem::AnimChannel>& table = m.animChannels.channels;
        table.insert(table.begin() + std::min<usize>(channel.at, table.size()), channel.channel);
    }
    // Each sub-track at the place it held, ascending, whatever channel it drove:
    // taken channel by channel they would go back in the channels' order, which
    // need not be the file's (MDL-2).
    std::vector<const MeshRemoveEdit::Track*> order;
    for (const MeshRemoveEdit::Track& track : edit.tracks)
        order.push_back(&track);
    std::sort(order.begin(), order.end(), [](const MeshRemoveEdit::Track* a, const MeshRemoveEdit::Track* b) {
        return std::tie(a->clip, a->container, a->at) < std::tie(b->clip, b->container, b->at);
    });
    for (const MeshRemoveEdit::Track* held : order) {
        const MeshRemoveEdit::Track& track = *held;
        if (track.clip >= document.clips.size())
            continue;
        wem::Clip& clip = document.clips[track.clip];
        if (track.container >= clip.containers.size())
            continue;
        std::vector<wem::SubTrack>& tracks = clip.containers[track.container].subTracks;
        tracks.insert(tracks.begin() + std::min<usize>(track.at, tracks.size()), track.track);
    }
    RestoreMeshAxis(m, edit.axisBefore);
}

void Redo(wem::Document& document, const MeshRemoveEdit& edit, u32 model) {
    if (model >= document.models.size())
        return;
    wem::Model& m = document.models[model];
    // The same order the removal ran in: the channels and their sub-tracks, by
    // id, then the meshes highest first so no index moves under the next.
    std::vector<u32> ids;
    for (const MeshRemoveEdit::Channel& channel : edit.channels)
        ids.push_back(channel.channel.id);
    wem::EraseChannels(document, model, ids);
    for (usize i = edit.meshes.size(); i-- > 0;)
        if (edit.meshes[i] < m.meshes.size())
            m.meshes.erase(m.meshes.begin() + edit.meshes[i]);
    RestoreMeshAxis(m, edit.axisAfter);
}

bool SameLodExport(const wem::LodExport& a, const wem::LodExport& b) {
    return a.generate == b.generate && a.ratios == b.ratios && a.lockBorders == b.lockBorders &&
           a.sourceHadLevels == b.sourceHadLevels;
}

bool HasOwnLodExport(const wem::LodExport& setting) {
    wem::LodExport former;
    former.ratios = {1.00f, 0.88f, 0.71f};
    return !SameLodExport(setting, wem::LodExport{}) && !SameLodExport(setting, former);
}

LodExportEdit SetLodExport(wem::Document& document, u32 model, const wem::LodExport& after) {
    LodExportEdit edit;
    if (model >= document.models.size())
        return edit;
    wem::LodExport& held = document.models[model].lodExport;
    edit.before = held;
    edit.after = after;
    if (edit.empty())
        return edit;
    held = after;
    return edit;
}

void Undo(wem::Document& document, const LodExportEdit& edit, u32 model) {
    if (model < document.models.size())
        document.models[model].lodExport = edit.before;
}

void Redo(wem::Document& document, const LodExportEdit& edit, u32 model) {
    if (model < document.models.size())
        document.models[model].lodExport = edit.after;
}

} // namespace whiteout::flakes::edit

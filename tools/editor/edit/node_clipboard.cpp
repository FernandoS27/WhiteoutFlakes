#include "edit/node_clipboard.h"

#include "edit/anim_edits.h"
#include "edit/edit_session.h"
#include "edit/element_edits.h"
#include "edit/element_selection.h"
#include "edit/material_edits.h"
#include "edit/node_create.h"
#include "edit/node_edits.h"

#include <whiteout/models/wem/anim/detach.h>
#include <whiteout/models/wem/anim/track_read.h>
#include <whiteout/models/wem/geometry/modelling.h>
#include <whiteout/models/wem/materials/ops.h>
#include <whiteout/models/wem/native/m3_native.h>
#include <whiteout/models/wem/nodes/references.h>
#include <whiteout/models/wem/reflect_bytes.h>
#include <whiteout/models/wem/retarget.h>
#include <whiteout/models/wem/scene_ops.h>

#include <algorithm>
#include <cctype>
#include <cmath>
#include <cstring>
#include <map>
#include <numeric>
#include <optional>
#include <span>
#include <string_view>
#include <utility>
#include <variant>

namespace whiteout::flakes::edit {

namespace {

namespace geom = ::whiteout::models::wem::geom;

constexpr u32 kNone = wem::kInvalidIndex;

/// @p used grown by the slots a composite among their materials draws with.
void AddCompositeSlots(const wem::Model& model, std::vector<u8>& used) {
    for (bool grew = true; grew;) {
        grew = false;
        for (const wem::ProfileMaterialSet& set : model.profileSets)
            for (u32 s = 0; s < used.size() && s < set.slotBindings.size(); ++s) {
                if (used[s] == 0)
                    continue;
                for (const u32 material : set.slotBindings[s].byLook) {
                    const auto* block = material < set.materials.size()
                                            ? std::get_if<wem::native::M3Material>(&set.materials[material].Native())
                                            : nullptr;
                    const auto* composite = block ? std::get_if<wem::native::M3Composite>(&block->body) : nullptr;
                    if (!composite)
                        continue;
                    for (const wem::native::M3CompositeSection& section : composite->sections)
                        if (section.materialIndex < used.size() && used[section.materialIndex] == 0) {
                            used[section.materialIndex] = 1;
                            grew = true;
                        }
                }
            }
    }
}

/// A composite's sections, which name slots, through @p slots; the sync state
/// carried over as the Scene Merger carries it.
void RenumberComposite(wem::Material& material, const std::vector<u32>& slots) {
    const auto* found = std::get_if<wem::native::M3Material>(&material.Native());
    if (!found || !std::holds_alternative<wem::native::M3Composite>(found->body))
        return;
    wem::native::M3Material block = *found;
    for (wem::native::M3CompositeSection& section : std::get<wem::native::M3Composite>(block.body).sections)
        section.materialIndex = section.materialIndex < slots.size() ? slots[section.materialIndex] : kNone;
    const wem::NativeSync sync = material.sync();
    if (sync == wem::NativeSync::NativeAuthoritative) {
        material.SetNativeAuthoritative(std::move(block));
    } else {
        material.SetNativeInSync(std::move(block));
        if (sync == wem::NativeSync::CommonEdited)
            material.MutableCommon();
    }
}

bool SameSchema(const std::vector<wem::PoseSchema>& a, const std::vector<wem::PoseSchema>& b) {
    return a.size() == b.size() && std::equal(a.begin(), a.end(), b.begin(), [](const auto& x, const auto& y) {
               return x.name == y.name && x.space == y.space && x.inverse == y.inverse && x.storage == y.storage;
           });
}

bool NearIdentity(const wem::Transform& t) {
    constexpr f32 kEps = 1e-6f;
    const auto near = [](f32 a, f32 b) { return std::fabs(a - b) <= kEps; };
    const Quaternion& q = t.rotation;
    return near(t.translation.x, 0) && near(t.translation.y, 0) && near(t.translation.z, 0) &&
           near(std::fabs(q.w), 1) && near(t.scale.x, 1) && near(t.scale.y, 1) && near(t.scale.z, 1);
}

/// One key element of an explicit rig's transform channel, its parent's frame
/// changed by @p frame: a translation as a point, a Hermite tangent as a
/// direction, a rotation turned. A scale is the node's own and stays.
void RebaseElement(u8* element, wem::Channel channel, bool point, const wem::Transform& frame) {
    if (channel == wem::Channel::Translation) {
        Vector3f v;
        std::memcpy(&v, element, sizeof(v));
        v = frame.rotation.rotate_vector(v * frame.scale);
        if (point)
            v = v + frame.translation;
        std::memcpy(element, &v, sizeof(v));
    } else if (channel == wem::Channel::Rotation) {
        Quaternion q;
        std::memcpy(&q, element, sizeof(q));
        q = (frame.rotation * q).normalized();
        std::memcpy(element, &q, sizeof(q));
    }
}

bool Rebases(const wem::AnimChannel& channel) {
    const wem::Channel what = channel.target.channel;
    return (what == wem::Channel::Translation && channel.valueType == geom::AttrType::F32x3) ||
           (what == wem::Channel::Rotation && channel.valueType == geom::AttrType::Quat);
}

void RebaseTrack(wem::SubTrack& track, const wem::AnimChannel& channel, const wem::Transform& frame) {
    const u32 size = geom::AttrTypeSize(channel.valueType);
    const u32 per = wem::ValuesPerKey(track.interp);
    if (!track.wellSized(channel.valueType))
        return;
    for (usize key = 0; key < track.keyCount(); ++key)
        for (u32 slot = 0; slot < per; ++slot)
            RebaseElement(track.values.data() + (key * per + slot) * size, channel.target.channel,
                          slot == 0 || track.interp != wem::Interpolation::Hermite, frame);
}

/// @p track's keys a clip of @p ms holds: none past its end, which on an MDX
/// window would key the next sequence's.
bool CutAtEnd(wem::SubTrack& track, geom::AttrType type, u32 ms) {
    const usize size = wem::ValuesPerKey(track.interp) * geom::AttrTypeSize(type);
    if (size == 0 || !track.wellSized(type))
        return !track.times.empty();
    const bool tcb = track.tcb.size() == track.times.size() * 3;
    usize kept = 0;
    for (usize k = 0; k < track.times.size(); ++k) {
        if (wem::Milliseconds(track.times[k]) > ms)
            continue;
        track.times[kept] = track.times[k];
        std::memmove(track.values.data() + kept * size, track.values.data() + k * size, size);
        if (tcb)
            std::copy_n(track.tcb.begin() + static_cast<std::ptrdiff_t>(k * 3), 3,
                        track.tcb.begin() + static_cast<std::ptrdiff_t>(kept * 3));
        ++kept;
    }
    track.times.resize(kept);
    track.values.resize(kept * size);
    if (tcb)
        track.tcb.resize(kept * 3);
    return kept != 0;
}

/// Our node named @p name among the first @p count, or none.
u32 NodeNamed(const wem::NodeTree& tree, const std::string& name, u32 count) {
    if (name.empty())
        return wem::kInvalidNode;
    for (u32 n = 0; n < count && n < tree.size(); ++n)
        if (!tree.nodes[n].removed && tree.nodes[n].name == name)
            return n;
    return wem::kInvalidNode;
}

bool SameName(const std::string& a, const std::string& b) {
    return a.size() == b.size() && std::equal(a.begin(), a.end(), b.begin(), [](char x, char y) {
               return std::tolower(static_cast<unsigned char>(x)) == std::tolower(static_cast<unsigned char>(y));
           });
}

/// Our clip @p from lands in: the animation of its name, or a global loop of
/// its length, its own name first.
u32 ClipFor(const wem::Document& document, u32 model, const wem::Clip& from) {
    const bool loop = wem::IsGlobalLoop(from);
    u32 named = kNone;
    u32 anyLoop = kNone;
    for (u32 c = 0; c < document.clips.size(); ++c) {
        const wem::Clip& clip = document.clips[c];
        if (clip.model != model || wem::IsGlobalLoop(clip) != loop)
            continue;
        if (loop && wem::ClipMs(clip) != wem::ClipMs(from))
            continue;
        if (clip.name == from.name)
            return c;
        if (named == kNone && (loop || SameName(clip.name, from.name)))
            named = c;
        if (anyLoop == kNone && loop)
            anyLoop = c;
    }
    return named != kNone ? named : anyLoop;
}

std::string UniqueClipName(const wem::Document& document, u32 model, const std::string& name) {
    const auto taken = [&](const std::string& candidate) {
        return std::any_of(document.clips.begin(), document.clips.end(),
                           [&](const wem::Clip& clip) { return clip.model == model && clip.name == candidate; });
    };
    std::string candidate = name;
    for (u32 n = 2; taken(candidate); ++n)
        candidate = name + " " + std::to_string(n);
    return candidate;
}

/// The name a pasted node takes: its own while no node has it, else Copy's
/// (`UniqueNodeName`; an attachment the first point the game reads).
std::string PastedName(const wem::NodeTree& tree, const wem::Node& node, wem::ProfileId profile) {
    if (!NodeNameTaken(tree, node.name))
        return node.name;
    if (node.kind == wem::NodeKind::Attachment)
        for (const char* point : AttachmentPointNames(profile))
            if (!NodeNameTaken(tree, point))
                return point;
    return UniqueNodeName(tree, node.name);
}

/// The profile a set for @p to is derived from, as the Scene Merger picks it:
/// a Warcraft III sibling of its shading first, then the donor's own.
wem::ProfileId DeriveSource(const wem::Document& donor, wem::ProfileId to) {
    const wem::Model& model = donor.models.front();
    if (wem::IsWc3(to))
        for (const bool same : {true, false})
            for (const wem::ProfileId sibling :
                 {wem::ProfileId::Wc3Reforged, wem::ProfileId::Wc3Definitive, wem::ProfileId::Wc3Classic})
                if (sibling != to && wem::SameShading(sibling, to) == same && model.setFor(sibling))
                    return sibling;
    if (model.setFor(donor.defaultProfile))
        return donor.defaultProfile;
    return model.profileSets.empty() ? wem::ProfileId::Count : model.profileSets.front().profile;
}

/// Whether @p name is the one an importer gives a slot from its place alone
/// (`material_<n>`, `fromMdx` and `fromM3`).
bool PositionalSlotName(const std::string& name) {
    constexpr std::string_view kStem = "material_";
    if (name.size() <= kStem.size() || name.compare(0, kStem.size(), kStem) != 0)
        return false;
    return std::all_of(name.begin() + kStem.size(), name.end(), [](char c) { return c >= '0' && c <= '9'; });
}

/// The material @p set binds at @p slot by default, or none.
u32 BoundAt(const wem::ProfileMaterialSet& set, u32 slot) {
    return slot < set.slotBindings.size() && set.slotBindings[slot].bound(set.defaultLook)
               ? set.slotBindings[slot].byLook[set.defaultLook]
               : kNone;
}

/// Whether our slot @p ours draws as @p donor's @p slot in every set of ours:
/// the same material, whatever either is called.
bool SameMaterials(const wem::Model& model, u32 ours, const wem::Model& donor, u32 slot) {
    bool any = false;
    for (const wem::ProfileMaterialSet& set : model.profileSets) {
        const wem::ProfileMaterialSet* theirs = donor.setFor(set.profile);
        const u32 a = BoundAt(set, ours);
        const u32 b = theirs ? BoundAt(*theirs, slot) : kNone;
        if ((a == kNone) != (b == kNone))
            return false;
        if (a == kNone)
            continue;
        wem::Material named = theirs->materials[b];
        named.name = set.materials[a].name;
        if (!wem::SameReflected(set.materials[a], named))
            return false;
        any = true;
    }
    return any;
}

/// Our slot that draws as @p donor's @p slot, its own name first, so a second
/// paste of one emitter shares the first one's material.
u32 SameSlot(const wem::Model& ours, const wem::Model& donor, u32 slot) {
    const u32 named = ours.slotIndex(donor.materialSlots[slot]);
    if (named != kNone && SameMaterials(ours, named, donor, slot))
        return named;
    for (u32 s = 0; s < ours.materialSlots.size(); ++s)
        if (s != named && SameMaterials(ours, s, donor, slot))
            return s;
    return kNone;
}

/// @p mesh without the sections no face of it draws, its faces renumbered to
/// those left: old section -> new (`kNone` for one dropped), or empty when it
/// dropped none. A section is never dropped from a mesh with no faces.
std::vector<u32> DropFacelessSections(wem::Mesh& mesh) {
    std::vector<u32> faces(mesh.sections.size(), 0);
    for (const u32 s : std::as_const(mesh).faceSections())
        if (s < faces.size())
            ++faces[s];
    if (std::find(faces.begin(), faces.end(), 0u) == faces.end() ||
        std::count(faces.begin(), faces.end(), 0u) == static_cast<std::ptrdiff_t>(faces.size()))
        return {};
    std::vector<u32> remap(faces.size(), kNone);
    std::vector<wem::MeshSection> sections;
    std::vector<wem::native::M3MeshSection> bounds;
    const bool parallel = mesh.sc2Bounds.size() == mesh.sections.size();
    for (u32 s = 0; s < faces.size(); ++s) {
        if (faces[s] == 0)
            continue;
        remap[s] = static_cast<u32>(sections.size());
        sections.push_back(std::move(mesh.sections[s]));
        if (parallel)
            bounds.push_back(mesh.sc2Bounds[s]);
    }
    for (u32& s : mesh.editFaceSections())
        s = s < remap.size() && remap[s] != kNone ? remap[s] : 0u;
    mesh.sections = std::move(sections);
    if (parallel)
        mesh.sc2Bounds = std::move(bounds);
    return remap;
}

/// @p nodes and @p meshes of @p model as the clipboard holds them: what both
/// Copies take.
NodeClipboard Copy(const wem::Document& document, u32 model, const std::vector<u32>& nodes,
                   std::vector<CopiedMesh> meshes, u64 session) {
    NodeClipboard clip;
    if (model >= document.models.size())
        return clip;
    const wem::Model& source = document.models[model];
    const wem::NodeTree& tree = source.nodes;
    std::vector<u32> sources;
    for (const u32 n : nodes)
        if (n < tree.size() && !tree.nodes[n].removed)
            sources.push_back(n);
    std::sort(sources.begin(), sources.end());
    sources.erase(std::unique(sources.begin(), sources.end()), sources.end());
    std::erase_if(meshes, [](const CopiedMesh& taken) { return taken.mesh.faceCount() == 0; });
    if (sources.empty() && meshes.empty())
        return clip;
    std::vector<u32> placeOf(tree.size(), kNone);
    for (u32 i = 0; i < sources.size(); ++i)
        placeOf[sources[i]] = i;
    const auto copied = [&](u32 n) { return n < placeOf.size() && placeOf[n] != kNone; };

    clip.session = session;
    clip.model = model;
    clip.sourceNodes = sources;
    wem::Document& out = clip.document;
    out.profiles = document.profiles;
    out.defaultProfile = document.defaultProfile;
    out.assetProfile = document.assetProfile;
    out.space = document.space;
    out.unitScale = document.unitScale;
    out.textures = document.textures;
    clip.sourceTextures.resize(out.textures.size());
    std::iota(clip.sourceTextures.begin(), clip.sourceTextures.end(), 0u);
    wem::Model& kept = out.models.emplace_back();
    kept.nodes.rig = tree.rig;
    kept.nodes.poseSchema = tree.poseSchema;
    kept.nodes.authoritativePose = tree.authoritativePose;

    const usize count = sources.size();
    clip.parents.resize(count);
    clip.parentWorld.assign(count, wem::Transform::identity());
    clip.links.resize(count);
    clip.sourceParents.assign(count, wem::kInvalidNode);
    for (usize i = 0; i < count; ++i) {
        wem::Node node = tree.nodes[sources[i]];
        const u32 parent = node.parent;
        if (copied(parent)) {
            node.parent = placeOf[parent];
        } else {
            node.parent = wem::kInvalidNode;
            if (parent < tree.size()) {
                clip.sourceParents[i] = parent;
                clip.parents[i] = tree.nodes[parent].name;
                clip.parentWorld[i] = tree.worldBind(parent);
            }
        }
        wem::ForEachNodeLink(node, [&](u32& link, wem::EmitterLink) {
            std::string name;
            if (copied(link)) {
                link = placeOf[link];
            } else {
                if (link < tree.size())
                    name = tree.nodes[link].name;
                link = wem::kInvalidNode;
            }
            clip.links[i].push_back(std::move(name));
        });
        // The clipboard holds no groups: a pasted node joins none.
        node.group = wem::kInvalidIndex;
        kept.nodes.add(std::move(node));
    }
    // The meshes, naming those nodes by their place here, without a section
    // none of the copied faces draws (CLP-12).
    std::vector<u32> meshOf(source.meshes.size(), kNone);
    std::vector<std::vector<u32>> sectionsOf;
    for (CopiedMesh& taken : meshes) {
        taken.mesh.invalidateConnectivity(); // the face set, as a file holds it
        wem::ForEachMeshNodeReference(taken.mesh, kNone, [&](wem::NodeReference, u32& node, u32, u32) {
            node = copied(node) ? placeOf[node] : wem::kInvalidNode;
        });
        if (taken.source < meshOf.size())
            meshOf[taken.source] = static_cast<u32>(kept.meshes.size());
        sectionsOf.push_back(DropFacelessSections(taken.mesh));
        clip.sourceMeshes.push_back(taken.source);
        kept.meshes.push_back(std::move(taken.mesh));
    }
    // The raw `geosetId` an MDX bone keeps names a mesh: in a mesh copy, the
    // clipboard's, or none when it was not copied (CLP-4).
    for (wem::Node& node : kept.meshes.empty() ? std::span<wem::Node>() : std::span<wem::Node>(kept.nodes.nodes))
        if (const wem::NativeBag::Entry* raw = node.native.find("geosetId"); raw && raw->value >= 0) {
            const u32 at = raw->value < static_cast<i64>(meshOf.size()) ? meshOf[static_cast<usize>(raw->value)] : kNone;
            node.native.set("geosetId", at == kNone ? static_cast<i64>(0xFFFFFFFFu) : static_cast<i64>(at));
        }

    // The slots their payloads and drawn sections name, every look's
    // material in every set.
    std::vector<u8> used(source.materialSlots.size(), 0);
    for (const wem::Node& node : kept.nodes.nodes)
        wem::ForEachMaterialLink(node.payload, [&](const u32& slot) {
            if (slot < used.size())
                used[slot] = 1;
        });
    for (const wem::Mesh& mesh : kept.meshes)
        for (const u32 s : mesh.faceSections())
            if (s < mesh.sections.size() && mesh.sections[s].materialSlot < used.size())
                used[mesh.sections[s].materialSlot] = 1;
    AddCompositeSlots(source, used);
    std::vector<u32> slotOf(used.size(), kNone);
    for (u32 s = 0; s < used.size(); ++s) {
        if (used[s] == 0)
            continue;
        slotOf[s] = static_cast<u32>(kept.materialSlots.size());
        kept.materialSlots.push_back(source.materialSlots[s]);
        clip.sourceSlots.push_back(s);
    }
    for (const wem::ProfileMaterialSet& set : source.profileSets) {
        wem::ProfileMaterialSet& own = kept.profileSets.emplace_back();
        own.profile = set.profile;
        own.looks = set.looks;
        own.defaultLook = set.defaultLook;
        own.native = set.native;
        own.resizeBindings(kept.materialSlots.size());
        std::vector<u32> materialOf(set.materials.size(), kNone);
        for (u32 s = 0; s < slotOf.size() && s < set.slotBindings.size(); ++s) {
            if (slotOf[s] == kNone)
                continue;
            std::vector<u32>& to = own.slotBindings[slotOf[s]].byLook;
            const std::vector<u32>& from = set.slotBindings[s].byLook;
            for (usize look = 0; look < from.size() && look < to.size(); ++look) {
                const u32 material = from[look];
                if (material >= set.materials.size())
                    continue;
                if (materialOf[material] == kNone) {
                    materialOf[material] = static_cast<u32>(own.materials.size());
                    own.materials.push_back(set.materials[material]);
                }
                to[look] = materialOf[material];
            }
        }
        for (wem::Material& material : own.materials)
            RenumberComposite(material, slotOf);
    }
    for (wem::Node& node : kept.nodes.nodes)
        wem::ForEachMaterialLink(node.payload, [&](u32& slot) { slot = slot < slotOf.size() ? slotOf[slot] : kNone; });
    for (wem::Mesh& mesh : kept.meshes)
        for (wem::MeshSection& section : mesh.sections)
            section.materialSlot = section.materialSlot < slotOf.size() ? slotOf[section.materialSlot] : kNone;

    // Their channels and their slots'; physics and stages stay with the model.
    for (const wem::AnimChannel& channel : source.animChannels.channels) {
        wem::AnimChannel copy = channel;
        if (channel.target.kind == wem::TrackTarget::Kind::Node) {
            if (!copied(channel.target.node))
                continue;
            copy.target.node = placeOf[channel.target.node];
        } else if (channel.target.kind == wem::TrackTarget::Kind::Section) {
            if (channel.target.mesh >= meshOf.size() || meshOf[channel.target.mesh] == kNone)
                continue;
            copy.target.mesh = meshOf[channel.target.mesh];
            if (const std::vector<u32>& sections = sectionsOf[copy.target.mesh]; !sections.empty()) {
                if (channel.target.sub >= sections.size() || sections[channel.target.sub] == kNone)
                    continue;
                copy.target.sub = sections[channel.target.sub];
            }
        } else if (wem::IsMaterialTarget(channel.target.kind)) {
            const u32 slot = channel.target.material.slot;
            if (slot >= slotOf.size() || slotOf[slot] == kNone)
                continue;
            copy.target.material.slot = slotOf[slot];
        } else if (channel.target.kind == wem::TrackTarget::Kind::Native) {
            // An `.m3` mesh's own stream, its animated bounds, which the mesh
            // names by id and the export writes back whole (CLP-3).
            const bool named = channel.id != 0 && std::any_of(kept.meshes.begin(), kept.meshes.end(), [&](const wem::Mesh& mesh) {
                return std::any_of(mesh.sc2Bounds.begin(), mesh.sc2Bounds.end(),
                                   [&](const auto& bounds) { return bounds.bounds.animId == channel.id; });
            });
            if (!named)
                continue;
        } else {
            continue;
        }
        kept.animChannels.add(copy);
    }

    // Each animation with their keys and events alone, on its own timeline:
    // the paste puts them in another model's animation, or another window.
    for (const wem::Clip& from : document.clips) {
        if (from.model != model)
            continue;
        wem::Clip clipCopy;
        clipCopy.name = from.name;
        clipCopy.model = 0;
        clipCopy.duration = from.duration;
        clipCopy.looping = from.looping;
        clipCopy.flags = from.flags;
        clipCopy.native = from.native;
        clipCopy.readRule = from.readRule;
        bool any = false;
        for (const wem::SubTrackContainer& container : from.containers) {
            wem::SubTrackContainer& to = clipCopy.containers.emplace_back();
            to.name = container.name;
            to.priority = container.priority;
            to.concurrent = container.concurrent;
            to.native = container.native;
            for (const wem::SubTrack& track : container.subTracks)
                if (kept.animChannels.find(track.channel))
                    to.subTracks.push_back(track);
        }
        for (const wem::ClipEvent& event : from.events) {
            if (!copied(event.node))
                continue;
            wem::ClipEvent copy = event;
            copy.node = placeOf[event.node];
            clipCopy.events.push_back(std::move(copy));
        }
        wem::DetachClip(kept.animChannels, clipCopy);
        any = !clipCopy.events.empty();
        for (const wem::SubTrackContainer& container : clipCopy.containers)
            any = any || !container.subTracks.empty();
        if (any)
            out.clips.push_back(std::move(clipCopy));
    }

    // The textures nothing taken names.
    for (u32 t = static_cast<u32>(out.textures.size()); t-- > 0;)
        if (wem::CountTextureReferencers(out, t).total() == 0 && wem::RemoveTexture(out, t, kNone).removed)
            clip.sourceTextures.erase(clip.sourceTextures.begin() + t);
    return clip;
}

/// Our bones, in tree order.
std::vector<u32> BonesOf(const wem::NodeTree& tree) {
    std::vector<u32> bones;
    for (u32 n = 0; n < tree.size(); ++n)
        if (!tree.nodes[n].removed && tree.nodes[n].kind == wem::NodeKind::Bone)
            bones.push_back(n);
    return bones;
}

/// Our bone named @p name, exactly first, else as a file's case-blind lookup
/// would find it; none when there is none.
u32 BoneNamed(const wem::NodeTree& tree, const std::vector<u32>& bones, const std::string& name) {
    u32 blind = wem::kInvalidNode;
    for (const u32 b : bones) {
        if (tree.nodes[b].name == name)
            return b;
        if (blind == wem::kInvalidNode && SameName(tree.nodes[b].name, name))
            blind = b;
    }
    return blind;
}

/// Where @p mesh's points stand, middle of their box: a new bone's place.
Vector3f MiddleOf(const wem::Mesh& mesh) {
    const std::span<const Vector3f> points =
        mesh.attributes.get<const Vector3f>(geom::names::kPosition, geom::Domain::Vertex);
    if (points.empty())
        return Vector3f{0, 0, 0};
    Vector3f low = points.front();
    Vector3f high = points.front();
    for (const Vector3f& p : points) {
        low = Vector3f{std::min(low.x, p.x), std::min(low.y, p.y), std::min(low.z, p.z)};
        high = Vector3f{std::max(high.x, p.x), std::max(high.y, p.y), std::max(high.z, p.z)};
    }
    return (low + high) * 0.5f;
}

/// @p mesh's nodes through @p nodeOf, its clipboard's to ours: an influence on
/// none is dropped and two on one bone become one, a gate or a root on none is
/// cleared, as a removal clears them.
void RenameNodes(wem::Mesh& mesh, const std::vector<u32>& nodeOf) {
    const auto to = [&](u32 node) { return node < nodeOf.size() ? nodeOf[node] : wem::kInvalidNode; };
    wem::ForEachMeshNodeReference(mesh, kNone, [&](wem::NodeReference row, u32& node, u32, u32) {
        if (row != wem::NodeReference::Influence)
            node = to(node);
    });
    std::erase_if(mesh.sc2Bounds, [](const wem::native::M3MeshSection& b) { return b.nodeIndex == wem::kInvalidNode; });
    if (mesh.skin.empty())
        return;
    geom::SkinBinding skin;
    skin.offsets.push_back(0);
    std::vector<geom::Influence> vertex;
    for (u32 v = 0; v < mesh.skin.vertexCount(); ++v) {
        vertex.clear();
        for (const geom::Influence& influence : mesh.skin.forVertex(v)) {
            const u32 bone = to(influence.bone);
            if (bone == wem::kInvalidNode)
                continue;
            const auto same = std::find_if(vertex.begin(), vertex.end(),
                                           [&](const geom::Influence& i) { return i.bone == bone; });
            if (same != vertex.end())
                same->weight += influence.weight;
            else
                vertex.push_back({bone, influence.weight});
        }
        skin.appendVertex(vertex);
    }
    skin.sortByWeight();
    mesh.skin = std::move(skin);
}

} // namespace

NodeClipboard& SharedNodeClipboard() {
    static NodeClipboard clipboard;
    return clipboard;
}

NodeClipboard CopyNodesToClipboard(const wem::Document& document, u32 model, const std::vector<u32>& nodes,
                                   u64 session) {
    return Copy(document, model, nodes, {}, session);
}

bool CopyToClipboard(const EditSession& session, const std::vector<u32>& nodes) {
    NodeClipboard clip = CopyNodesToClipboard(session.Document(), session.ModelIndex(), nodes, session.Serial());
    if (clip.empty())
        return false;
    SharedNodeClipboard() = std::move(clip);
    return true;
}

NodeClipboard CopyMeshesToClipboard(const wem::Document& document, u32 model, std::vector<CopiedMesh> meshes,
                                    u64 session) {
    if (model >= document.models.size())
        return {};
    // The bones they are skinned to and every node above those: a copy of the
    // chains rides as the originals do.
    const wem::NodeTree& tree = document.models[model].nodes;
    std::vector<u8> chain(tree.size(), 0);
    for (const CopiedMesh& taken : meshes)
        wem::ForEachMeshNodeReference(taken.mesh, kNone, [&](wem::NodeReference, const u32& node, u32, u32) {
            for (u32 n = node; n < tree.size() && chain[n] == 0; n = tree.nodes[n].parent)
                chain[n] = 1;
        });
    std::vector<u32> nodes;
    for (u32 n = 0; n < chain.size(); ++n)
        if (chain[n] != 0)
            nodes.push_back(n);
    return Copy(document, model, nodes, std::move(meshes), session);
}

bool CopyToClipboard(const ElementScope& scope, MeshLevel level) {
    const EditSession& session = scope.session;
    const wem::Document& document = session.Document();
    const u32 model = session.ModelIndex();
    if (model >= document.models.size())
        return false;
    const wem::Model& source = document.models[model];
    std::vector<CopiedMesh> meshes;
    if (level == MeshLevel::Mesh) {
        for (const u32 m : session.MeshPicks().Items())
            if (m < source.meshes.size())
                meshes.push_back({m, source.meshes[m]});
    } else if (level == MeshLevel::Polygon) {
        for (const u32 m : SelectedMeshes(scope, level)) {
            const PreparedMesh* view = scope.views.Of(m);
            const ElementSelection* picks = session.ElementPicks().Find(m);
            if (!view || !picks || m >= source.meshes.size())
                continue;
            // Detach's clone, on a copy of the view the selection numbers.
            wem::Mesh seen = view->View(source, m);
            geom::ElementSet faces;
            faces.faces = picks->polygons.Items();
            CopiedMesh taken{m, {}};
            const geom::ModelPlan plan = geom::PlanDetach(seen, faces, taken.mesh, true);
            if (plan.refusal == geom::ModelRefusal::AllFaces)
                taken.mesh = source.meshes[m];
            else if (plan.refused())
                continue;
            meshes.push_back(std::move(taken));
        }
    }
    NodeClipboard clip = CopyMeshesToClipboard(document, model, std::move(meshes), session.Serial());
    if (clip.empty())
        return false;
    SharedNodeClipboard() = std::move(clip);
    return true;
}

bool PasteAsks(const NodeClipboard& clip, u64 session, u32 model) {
    if (clip.empty() || (clip.session == session && clip.model == model))
        return false;
    return clip.UsesMaterials() || !MeshBones(clip).empty();
}

std::vector<u32> MeshBones(const NodeClipboard& clip) {
    std::vector<u32> bones;
    if (clip.document.models.empty())
        return bones;
    const wem::Model& kept = clip.document.models.front();
    std::vector<u8> named(kept.nodes.size(), 0);
    for (const wem::Mesh& mesh : kept.meshes)
        wem::ForEachMeshNodeReference(mesh, kNone, [&](wem::NodeReference, const u32& node, u32, u32) {
            if (node < named.size())
                named[node] = 1;
        });
    for (u32 n = 0; n < named.size(); ++n)
        if (named[n] != 0)
            bones.push_back(n);
    return bones;
}

std::vector<u32> GuessBones(const NodeClipboard& clip, const wem::Document& document, u32 model) {
    std::vector<u32> guess;
    if (clip.document.models.empty() || model >= document.models.size())
        return guess;
    const wem::NodeTree& theirs = clip.document.models.front().nodes;
    const wem::NodeTree& tree = document.models[model].nodes;
    const std::vector<u32> bones = BonesOf(tree);
    // Where each stood, in our units.
    const f32 factor = wem::RescaleFactorBetween(clip.document.defaultProfile, document.defaultProfile);
    guess.assign(theirs.size(), wem::kInvalidNode);
    for (const u32 n : MeshBones(clip)) {
        guess[n] = BoneNamed(tree, bones, theirs.nodes[n].name);
        if (guess[n] != wem::kInvalidNode)
            continue;
        // A mesh copy's chains reach the root: its world there is where it stood.
        const Vector3f at = theirs.worldBind(n).translation * factor;
        f32 best = 0.0f;
        for (const u32 b : bones) {
            const Vector3f d = tree.worldBind(b).translation - at;
            const f32 distance = d.x * d.x + d.y * d.y + d.z * d.z;
            if (guess[n] == wem::kInvalidNode || distance < best) {
                guess[n] = b;
                best = distance;
            }
        }
    }
    return guess;
}

PasteBones DefaultBones(const NodeClipboard& clip, const wem::Document& document, u32 model) {
    if (clip.document.models.empty() || model >= document.models.size())
        return PasteBones::Copy;
    const wem::NodeTree& theirs = clip.document.models.front().nodes;
    const wem::NodeTree& tree = document.models[model].nodes;
    const std::vector<u32> bones = BonesOf(tree);
    const std::vector<u32> named = MeshBones(clip);
    const bool all = !named.empty() && std::all_of(named.begin(), named.end(), [&](u32 n) {
        return BoneNamed(tree, bones, theirs.nodes[n].name) != wem::kInvalidNode;
    });
    if (all)
        return PasteBones::Assign;
    // Bones another rig stores their way cannot be copied in (the paste
    // refuses): the nearest of ours, else a bone of its own (CLP-5).
    if (!named.empty() && theirs.rig != tree.rig)
        return bones.empty() ? PasteBones::NewBone : PasteBones::Assign;
    return PasteBones::Copy;
}

PasteReview ReviewPaste(const NodeClipboard& clip, const wem::Document& document, u32 model) {
    PasteReview review;
    if (clip.empty())
        return review;
    const wem::Model& kept = clip.document.models.front();
    review.nodes = kept.nodes.size();
    review.meshes = static_cast<u32>(kept.meshes.size());
    review.slots = static_cast<u32>(kept.materialSlots.size());
    review.textures = static_cast<u32>(clip.document.textures.size());
    for (const wem::TextureRef& texture : clip.document.textures)
        review.texturesHere += FindTexture(document, texture) != kNone ? 1 : 0;
    if (model < document.models.size())
        for (const std::string& name : kept.materialSlots)
            review.slotsHere += document.models[model].slotIndex(name) != kNone ? 1 : 0;
    return review;
}

PasteOutcome Paste(EditSession& session, const NodeClipboard& clip, const PasteOptions& options) {
    PasteOutcome outcome;
    wem::Document& document = session.Document();
    const u32 model = session.ModelIndex();
    if (clip.empty() || model >= document.models.size() || !session.Nodes()) {
        outcome.refusal = clip.HasMeshes() ? "mesh.paste.refused.empty" : "node.paste.refused.empty";
        return outcome;
    }
    const bool home = clip.session == session.Serial() && clip.model == model;
    // A mesh copy's nodes are its bones, brought into another model only as
    // copies; back home the meshes go on the bones they came from.
    const bool meshCopy = clip.HasMeshes();
    const bool bringNodes = !meshCopy || (!home && options.bones == PasteBones::Copy);
    if (bringNodes && !clip.document.models.front().nodes.nodes.empty() &&
        document.models[model].nodes.rig != clip.document.models.front().nodes.rig) {
        outcome.refusal = "node.paste.refused.rig";
        return outcome;
    }
    const PasteMaterials materials = options.materials;
    const bool bring = !home && materials == PasteMaterials::Copy;
    wem::Document donor = clip.document;
    std::vector<wem::Transform> parentWorld = clip.parentWorld;
    u32 baseTextures = static_cast<u32>(document.textures.size());

    if (!home) {
        // Another game's units, as a merge restates its model.
        const f32 factor = wem::RescaleFactorBetween(donor.defaultProfile, document.defaultProfile);
        if (factor != 1.0f && wem::RescaleScene(donor, factor).rescale.ok)
            for (wem::Transform& world : parentWorld)
                world.translation = world.translation * factor;
    }
    if (!home && bringNodes) {
        // A kind none of our profiles runs is a helper, as a merge makes it.
        wem::Model& kept = donor.models.front();
        std::vector<u8> demoted(kept.nodes.size(), 0);
        for (u32 n = 0; n < kept.nodes.size(); ++n) {
            wem::Node& node = kept.nodes.nodes[n];
            const bool carried = std::any_of(document.profiles.begin(), document.profiles.end(),
                                             [&](wem::ProfileId p) { return wem::CarriesNodeKind(p, node.kind); });
            if (carried)
                continue;
            node.kind = wem::NodeKind::Helper;
            node.resetPayloadForKind();
            demoted[n] = 1;
            ++outcome.demoted;
        }
        std::erase_if(kept.animChannels.channels, [&](const wem::AnimChannel& channel) {
            const wem::TrackTarget& target = channel.target;
            return target.kind == wem::TrackTarget::Kind::Node && target.node < demoted.size() &&
                   demoted[target.node] != 0 && target.channel != wem::Channel::Translation &&
                   target.channel != wem::Channel::Rotation && target.channel != wem::Channel::Scale;
        });
    }
    if (bring && !donor.models.front().materialSlots.empty()) {
        // Materials in exactly our profiles: one derived where it has none.
        for (const wem::ProfileId profile : document.profiles) {
            if (donor.models.front().setFor(profile))
                continue;
            const wem::ProfileId from = DeriveSource(donor, profile);
            if (from == wem::ProfileId::Count)
                break;
            donor.declare(from);
            wem::DeriveProfile(donor, from, profile);
        }
    }
    std::vector<wem::TextureRef> newTextures;
    if (bring && !donor.textures.empty()) {
        // Its table after a copy of ours, then each entry we already have
        // folded into ours, so every index it holds is one of ours.
        wem::Document folded;
        folded.textures = document.textures;
        folded.profiles = document.profiles;
        folded.defaultProfile = document.defaultProfile;
        wem::Diagnostics diagnostics;
        if (wem::AppendDocument(folded, std::move(donor), diagnostics) == kNone) {
            outcome.refusal = "node.paste.refused.materials";
            return outcome;
        }
        for (u32 t = static_cast<u32>(folded.textures.size()); t-- > baseTextures;) {
            const u32 twin = FindTexture(document, folded.textures[t]);
            if (twin != kNone)
                wem::RemoveTexture(folded, t, twin);
            else if (wem::CountTextureReferencers(folded, t).total() == 0)
                wem::RemoveTexture(folded, t, kNone);
        }
        newTextures.assign(folded.textures.begin() + baseTextures, folded.textures.end());
        donor = std::move(folded);
    }
    // A copied bone's raw `geosetId` names a clipboard mesh: the one it becomes
    // here, the meshes going in after ours in their order (CLP-4).
    if (meshCopy && bringNodes) {
        const i64 base = static_cast<i64>(document.models[model].meshes.size());
        const i64 count = static_cast<i64>(donor.models.front().meshes.size());
        for (wem::Node& node : donor.models.front().nodes.nodes)
            if (const wem::NativeBag::Entry* raw = node.native.find("geosetId"); raw && raw->value >= 0 && raw->value < count)
                node.native.set("geosetId", base + raw->value);
    }
    const wem::Model& kept = donor.models.front();
    wem::Model& ours = document.models[model];

    // Where each of its slots and textures lands without bringing it: the
    // same index back home while it still names the same thing, else ours of
    // the same name or file.
    std::vector<u32> slotOf(kept.materialSlots.size(), kNone);
    std::vector<u32> textureOf;
    if (!bring) {
        for (u32 s = 0; s < slotOf.size(); ++s) {
            const u32 back = home && s < clip.sourceSlots.size() ? clip.sourceSlots[s] : kNone;
            // A name an importer made from the slot's place ("material_1")
            // names a place, not a material: another model's slot 1 is another
            // material, and a link to it would draw the wrong one (CLP-1).
            slotOf[s] = back < ours.materialSlots.size() && ours.materialSlots[back] == kept.materialSlots[s] ? back
                        : PositionalSlotName(kept.materialSlots[s])                                            ? kNone
                                                                       : ours.slotIndex(kept.materialSlots[s]);
        }
        textureOf.resize(donor.textures.size(), kNone);
        for (u32 t = 0; t < textureOf.size(); ++t) {
            const u32 back = home && t < clip.sourceTextures.size() ? clip.sourceTextures[t] : kNone;
            textureOf[t] = back < document.textures.size() && wem::SameReflected(document.textures[back], donor.textures[t])
                               ? back
                               : FindTexture(document, donor.textures[t]);
        }
    }

    // Where each animation lands; a global loop we have none of the length of
    // is made.
    std::vector<u32> clipOf(donor.clips.size(), kNone);
    std::vector<NewClip> loops;
    std::vector<u32> loopOf;
    const auto carried = [&](const wem::Clip& clip) {
        bool any = bringNodes && !clip.events.empty();
        for (const wem::SubTrackContainer& container : clip.containers)
            for (const wem::SubTrack& track : container.subTracks) {
                const wem::AnimChannel* channel = kept.animChannels.find(track.channel);
                any = any || (channel && ((bringNodes && channel->target.kind == wem::TrackTarget::Kind::Node) ||
                                          channel->target.kind == wem::TrackTarget::Kind::Section ||
                                          (bring && wem::IsMaterialTarget(channel->target.kind))));
            }
        return any;
    };
    for (u32 c = 0; c < donor.clips.size(); ++c) {
        const wem::Clip& from = donor.clips[c];
        clipOf[c] = ClipFor(document, model, from);
        if (clipOf[c] != kNone || !wem::IsGlobalLoop(from) || !carried(from))
            continue;
        NewClip spec;
        spec.name = UniqueClipName(document, model, from.name);
        spec.duration = from.duration;
        spec.globalLoop = true;
        loops.push_back(std::move(spec));
        loopOf.push_back(c);
    }

    const bool own = !session.GroupOpen();
    if (own)
        session.BeginGroup("Paste");
    const auto fail = [&](const char* why) {
        if (own)
            session.AbortGroup();
        outcome = {};
        outcome.refusal = why;
        return outcome;
    };

    for (const wem::TextureRef& texture : newTextures) {
        TextureAddEdit add;
        add.texture = static_cast<u32>(document.textures.size());
        add.value = texture;
        document.textures.push_back(texture);
        session.Commit(std::move(add));
        ++outcome.textures;
    }
    for (usize i = 0; i < loops.size(); ++i) {
        ClipAddEdit add = AddClip(document, model, loops[i]);
        if (add.empty())
            continue;
        clipOf[loopOf[i]] = static_cast<u32>(document.clips.size() - 1);
        session.Commit(std::move(add));
        ++outcome.loops;
    }

    // A sub-track into our clip and container, cut at its end; false when
    // nothing of it is left or there is no clip for it.
    const auto landTrack = [&](u32 c, u32 k, wem::SubTrack& track, geom::AttrType type, u32& clipOut,
                               u32& containerOut) {
        const u32 to = clipOf[c];
        if (to == kNone || document.clips[to].containers.empty()) {
            ++outcome.keysLeft;
            return false;
        }
        const wem::Clip& clipTo = document.clips[to];
        clipOut = to;
        containerOut = k < clipTo.containers.size() ? k : 0;
        return CutAtEnd(track, type, wem::ClipMs(clipTo));
    };

    if (bring) {
        // A slot whose material ours already is shares ours; the rest are
        // numbered after ours first, so a composite names them as it is made.
        std::vector<u8> fresh(kept.materialSlots.size(), 0);
        u32 nextSlot = static_cast<u32>(ours.materialSlots.size());
        for (u32 s = 0; s < slotOf.size(); ++s) {
            slotOf[s] = SameSlot(ours, kept, s);
            if (slotOf[s] == kNone) {
                slotOf[s] = nextSlot++;
                fresh[s] = 1;
            }
        }
        for (u32 s = 0; s < kept.materialSlots.size(); ++s) {
            if (fresh[s] == 0)
                continue;
            MaterialAddEdit add;
            add.slot = slotOf[s];
            add.name = ours.slotIndex(kept.materialSlots[s]) == kNone ? kept.materialSlots[s]
                                                                      : CopyMaterialName(ours, kept.materialSlots[s]);
            ours.materialSlots.push_back(add.name);
            for (wem::ProfileMaterialSet& set : ours.profileSets) {
                set.resizeBindings(ours.materialSlots.size());
                const wem::ProfileMaterialSet* theirs = kept.setFor(set.profile);
                const u32 bound = theirs ? BoundAt(*theirs, s) : kNone;
                if (bound == kNone)
                    continue;
                wem::Material material = theirs->materials[bound];
                material.name = add.name;
                RenumberComposite(material, slotOf);
                add.materials.push_back({set.profile, material});
                const u32 index = static_cast<u32>(set.materials.size());
                set.materials.push_back(std::move(material));
                for (u32& look : set.slotBindings[add.slot].byLook)
                    look = index;
            }
            // Its own keys, under ids ours has never declared.
            std::map<u32, u32> idOf;
            u32 next = ours.animChannels.nextFreeId();
            for (const wem::AnimChannel& channel : kept.animChannels.channels) {
                if (!wem::IsMaterialTarget(channel.target.kind) || channel.target.material.slot != s)
                    continue;
                const wem::ProfileMaterialSet* set = ours.setFor(channel.target.material.profile);
                if (!set || channel.target.material.look >= set->slotBindings[add.slot].byLook.size())
                    continue;
                wem::AnimChannel copy = channel;
                copy.id = next++;
                copy.target.material.slot = add.slot;
                idOf[channel.id] = copy.id;
                add.channels.push_back(copy);
                ours.animChannels.add(copy);
            }
            for (u32 c = 0; c < donor.clips.size(); ++c)
                for (u32 k = 0; k < donor.clips[c].containers.size(); ++k)
                    for (const wem::SubTrack& track : donor.clips[c].containers[k].subTracks) {
                        const auto id = idOf.find(track.channel);
                        if (id == idOf.end())
                            continue;
                        wem::SubTrack copy = track;
                        copy.channel = id->second;
                        u32 to = kNone, container = 0;
                        if (!landTrack(c, k, copy, kept.animChannels.find(track.channel)->valueType, to, container))
                            continue;
                        document.clips[to].containers[container].subTracks.push_back(copy);
                        add.tracks.push_back({to, container, std::move(copy)});
                    }
            session.Commit(std::move(add));
            ++outcome.slots;
        }
    }

    // The nodes, then the meshes: everything they name is there. A mesh
    // copy's bones are none of them unless they are copied.
    wem::NodeTree& tree = ours.nodes;
    const u32 first = tree.size();
    const u32 count = bringNodes ? kept.nodes.size() : 0u;
    const u32 firstMesh = static_cast<u32>(ours.meshes.size());
    const bool sameSchema = SameSchema(tree.poseSchema, kept.nodes.poseSchema);
    const bool explicitRig = tree.rig == wem::RigConvention::ExplicitBind;
    std::vector<std::optional<wem::Transform>> frames(count);
    for (u32 i = 0; i < count; ++i) {
        wem::Node node = kept.nodes.nodes[i];
        if (node.parent < count) {
            node.parent = first + node.parent;
        } else {
            const u32 back = home ? clip.sourceParents[i] : wem::kInvalidNode;
            node.parent = back < first && tree.nodes[back].name == clip.parents[i] ? back
                                                                                     : NodeNamed(tree, clip.parents[i], first);
            // Where it stood: its local against the parent it hangs from now.
            if (!(home && node.parent == back)) {
                const wem::Transform to =
                    node.parent < first ? tree.worldBind(node.parent) : wem::Transform::identity();
                const wem::Transform frame = wem::Compose(wem::Inverse(to), parentWorld[i]);
                if (!NearIdentity(frame)) {
                    node.local = wem::Compose(frame, node.local);
                    frames[i] = frame;
                }
            }
        }
        const std::string named = PastedName(tree, node, document.defaultProfile);
        // A record that is a bone of the file too names it by its own name
        // once the one it had is taken here.
        const std::string bone = node.native.text(wem::kNodeM3BoneName);
        if (!bone.empty() && (named != node.name || NodeNameTaken(tree, bone)))
            std::erase_if(node.native.entries,
                          [](const wem::NativeBag::Entry& entry) { return entry.name == wem::kNodeM3BoneName; });
        node.name = named;
        u32 walked = 0;
        wem::ForEachNodeLink(node, [&](u32& link, wem::EmitterLink) {
            const std::string& name = walked < clip.links[i].size() ? clip.links[i][walked] : std::string();
            ++walked;
            link = link < count ? first + link : NodeNamed(tree, name, first);
        });
        if (bring) {
            wem::ForEachMaterialLink(node.payload, [&](u32& slot) { slot = slot < slotOf.size() ? slotOf[slot] : kNone; });
        } else {
            wem::ForEachMaterialLink(node.payload, [&](u32& slot) {
                const u32 was = slot;
                slot = slot < slotOf.size() ? slotOf[slot] : kNone;
                outcome.unlinked += was != kNone && slot == kNone ? 1 : 0;
            });
            wem::ForEachTextureLink(node.payload, [&](u32& texture) {
                const u32 was = texture;
                texture = texture < textureOf.size() ? textureOf[texture] : kNone;
                outcome.unlinked += was != kNone && texture == kNone ? 1 : 0;
            });
        }
        if (!home) {
            // What names another document's meshes, models and loops.
            if (auto* attachment = std::get_if<wem::AttachmentPayload>(&node.payload)) {
                attachment->model = kNone;
                std::erase_if(node.native.entries,
                              [](const wem::NativeBag::Entry& entry) { return entry.name == "mdxAttachmentId"; });
            } else if (auto* bone = std::get_if<wem::BonePayload>(&node.payload)) {
                // The mesh it gates, when that came along.
                const auto gate = std::find(clip.sourceMeshes.begin(), clip.sourceMeshes.end(), bone->gateMesh);
                bone->gateMesh = gate != clip.sourceMeshes.end()
                                     ? firstMesh + static_cast<u32>(gate - clip.sourceMeshes.begin())
                                     : kNone;
            } else if (auto* particle = std::get_if<wem::Sc2ParticleEmitterPayload>(&node.payload)) {
                particle->shapeSections.clear();
            } else if (auto* event = std::get_if<wem::EventPayload>(&node.payload)) {
                event->id = 0xFFFFFFFFu;
            }
            node.skin.poseDeltas.clear();
            node.skin.poseSources.clear();
            if ((node.profiles & document.declaredMask()) == 0)
                node.profiles = wem::kAllProfiles;
        }
        if (!sameSchema) {
            node.poses.clear();
            node.poseMatrices.clear();
        } else if (frames[i]) {
            for (usize p = 0; p < node.poses.size() && p < tree.poseSchema.size(); ++p) {
                const wem::PoseSchema& row = tree.poseSchema[p];
                if (row.space != wem::PoseSpace::ParentRelative)
                    continue;
                const wem::Transform value = row.inverse ? wem::Inverse(node.poses[p]) : node.poses[p];
                const wem::Transform moved = wem::Compose(*frames[i], value);
                node.poses[p] = row.inverse ? wem::Inverse(moved) : moved;
                if (p < node.poseMatrices.size() && row.storage == wem::PoseStorage::Matrix)
                    node.poseMatrices[p] = wem::ToMatrix(node.poses[p]);
            }
        }
        tree.add(std::move(node));
    }
    for (u32 n = first; n < tree.size(); ++n) {
        wem::Node& node = tree.nodes[n];
        if (!sameSchema && node.kind == wem::NodeKind::Bone && !tree.poseSchema.empty()) {
            // Seeded from where it stands, as a new bone is.
            node.poses.assign(tree.poseSchema.size(), wem::Transform::identity());
            bool matrix = false;
            for (usize p = 0; p < tree.poseSchema.size(); ++p) {
                const wem::PoseSchema& row = tree.poseSchema[p];
                const wem::Transform value = row.space == wem::PoseSpace::Model ? tree.worldBind(n) : node.local;
                node.poses[p] = row.inverse ? wem::Inverse(value) : value;
                matrix = matrix || row.storage == wem::PoseStorage::Matrix;
            }
            if (matrix) {
                node.poseMatrices.resize(node.poses.size());
                for (usize p = 0; p < node.poses.size(); ++p)
                    node.poseMatrices[p] = wem::ToMatrix(node.poses[p]);
            }
        }
        // §9.3: the exporter reads the pivot.
        if (tree.rig == wem::RigConvention::PivotRelative)
            node.pivot = tree.worldBind(n).translation;
    }

    NodeCopyEdit copy;
    copy.first = first;
    std::map<u32, u32> idOf;
    u32 next = ours.animChannels.nextFreeId();
    for (const wem::AnimChannel& channel : kept.animChannels.channels) {
        if (channel.target.kind != wem::TrackTarget::Kind::Node || channel.target.node >= count)
            continue;
        wem::AnimChannel made = channel;
        made.id = next++;
        made.target.node = first + channel.target.node;
        // An explicit rig keys the whole local, so the keys cross with it.
        if (explicitRig && frames[channel.target.node] && Rebases(channel) &&
            made.initValue.size() == geom::AttrTypeSize(channel.valueType))
            RebaseElement(made.initValue.data(), channel.target.channel, true, *frames[channel.target.node]);
        idOf[channel.id] = made.id;
        ours.animChannels.add(made);
        copy.channels.push_back(std::move(made));
    }
    for (u32 c = 0; c < donor.clips.size(); ++c) {
        for (u32 k = 0; k < donor.clips[c].containers.size(); ++k)
            for (const wem::SubTrack& track : donor.clips[c].containers[k].subTracks) {
                const auto id = idOf.find(track.channel);
                if (id == idOf.end())
                    continue;
                const wem::AnimChannel& channel = *kept.animChannels.find(track.channel);
                wem::SubTrack moved = track;
                moved.channel = id->second;
                if (explicitRig && frames[channel.target.node] && Rebases(channel))
                    RebaseTrack(moved, channel, *frames[channel.target.node]);
                u32 to = kNone, container = 0;
                if (!landTrack(c, k, moved, channel.valueType, to, container))
                    continue;
                document.clips[to].containers[container].subTracks.push_back(moved);
                copy.tracks.push_back(CopiedTrack{to, container, std::move(moved)});
            }
        for (const wem::ClipEvent& event : donor.clips[c].events) {
            if (event.node >= count)
                continue;
            if (clipOf[c] == kNone) {
                ++outcome.keysLeft;
                continue;
            }
            wem::ClipEvent landed = event;
            landed.node = first + event.node;
            // The importer names an event after its node, and the paste keeps
            // that true when the node took another name.
            if (landed.name == kept.nodes.nodes[event.node].name)
                landed.name = tree.nodes[landed.node].name;
            document.clips[clipOf[c]].events.push_back(landed);
            copy.events.push_back(CopiedEvent{clipOf[c], std::move(landed)});
        }
    }
    copy.nodes.assign(tree.nodes.begin() + first, tree.nodes.end());
    for (u32 n = first; n < tree.size(); ++n)
        outcome.made.push_back(n);
    if (count != 0 && !session.Commit(std::move(copy)))
        return fail("node.paste.refused.empty");

    if (meshCopy) {
        // Which of ours each of its nodes is: its copy, back home the one it
        // was, or the one picked.
        std::vector<u32> nodeOf(kept.nodes.size(), wem::kInvalidNode);
        for (u32 i = 0; i < nodeOf.size(); ++i) {
            if (bringNodes) {
                nodeOf[i] = first + i;
            } else if (home) {
                const u32 back = i < clip.sourceNodes.size() ? clip.sourceNodes[i] : wem::kInvalidNode;
                nodeOf[i] = back < first && tree.nodes[back].name == kept.nodes.nodes[i].name
                                ? back
                                : NodeNamed(tree, kept.nodes.nodes[i].name, first);
            } else if (options.bones == PasteBones::Assign && i < options.assigned.size()) {
                const u32 to = options.assigned[i];
                nodeOf[i] = to < first && !tree.nodes[to].removed ? to : wem::kInvalidNode;
            }
        }
        // A bone that is no longer here -- deleted since the copy -- hands its
        // vertices to the nearest node above it that is: dropped, they would
        // weigh nothing (CLP-8). The copy holds every node above its bones.
        for (u32 i = 0; i < nodeOf.size(); ++i) {
            if (nodeOf[i] != wem::kInvalidNode || bringNodes)
                continue;
            u32 up = kept.nodes.nodes[i].parent;
            for (u32 guard = 0; up < nodeOf.size() && nodeOf[up] == wem::kInvalidNode && guard < nodeOf.size(); ++guard)
                up = kept.nodes.nodes[up].parent;
            if (up < nodeOf.size())
                nodeOf[i] = nodeOf[up];
        }
        const bool newBones = !home && options.bones == PasteBones::NewBone;
        // The `.m3` streams the meshes name, under ids ours has never declared,
        // so each pasted mesh names its own (CLP-3).
        std::map<u32, u32> nativeIdOf;
        {
            u32 next = ours.animChannels.nextFreeId();
            for (const wem::AnimChannel& channel : kept.animChannels.channels)
                if (channel.target.kind == wem::TrackTarget::Kind::Native)
                    nativeIdOf[channel.id] = next++;
        }
        MeshGeometryEdit add;
        add.level = MeshLevel::Mesh;
        add.selectionBefore = session.ElementPicks();
        add.selectionAfter = add.selectionBefore;
        for (const wem::Mesh& from : kept.meshes) {
            wem::Mesh mesh = from;
            for (auto& bounds : mesh.sc2Bounds)
                if (const auto id = nativeIdOf.find(bounds.bounds.animId); id != nativeIdOf.end())
                    bounds.bounds.animId = id->second;
            if (newBones) {
                // A bone at its middle, and every vertex on it alone.
                const std::string stem = mesh.name.empty() ? std::string("Bone") : "Bone_" + mesh.name;
                NodeDraft draft = BeginDraft(CreateTool::Bone, tree, wem::kInvalidNode,
                                             NodeNameTaken(tree, stem) || stem.size() > kMaxNodeNameBytes
                                                 ? UniqueNodeName(tree, stem)
                                                 : stem,
                                             session.DrawnProfile());
                draft.node.local.translation = MiddleOf(mesh);
                NodeAddEdit bone = AddNode(tree, std::move(draft.node));
                if (bone.empty())
                    return fail("mesh.paste.refused.empty");
                const u32 made = bone.node;
                session.Commit(std::move(bone));
                outcome.made.push_back(made);
                RenameNodes(mesh, std::vector<u32>(kept.nodes.size(), made));
                const geom::Influence one{made, 1.0f};
                mesh.skin = {};
                mesh.skin.offsets.push_back(0);
                for (u32 v = 0; v < mesh.vertexCount(); ++v)
                    mesh.skin.appendVertex(std::span<const geom::Influence>(&one, 1));
            } else {
                RenameNodes(mesh, nodeOf);
            }
            std::vector<u32> faces(mesh.sections.size(), 0);
            for (const u32 s : mesh.faceSections())
                if (s < faces.size())
                    ++faces[s];
            for (u32 s = 0; s < mesh.sections.size(); ++s) {
                wem::MeshSection& section = mesh.sections[s];
                const u32 was = section.materialSlot;
                section.materialSlot = was < slotOf.size() ? slotOf[was] : kNone;
                outcome.unlinked += !bring && faces[s] != 0 && was != kNone && section.materialSlot == kNone ? 1 : 0;
                if (!home && (section.profiles & document.declaredMask()) == 0)
                    section.profiles = wem::kAllProfiles;
            }
            mesh.recomputeBounds();
            const u32 at = static_cast<u32>(ours.meshes.size());
            ours.meshes.push_back(std::move(mesh));
            add.changes.push_back({at, nullptr, std::make_shared<const wem::Mesh>(ours.meshes.back())});
            outcome.meshes.push_back(at);
        }
        if (!session.Commit(std::move(add)))
            return fail("mesh.paste.refused.empty");

        // Their own keys, a geoset's alpha and colour, under ids ours has
        // never declared: one entry over the clips they land in.
        std::vector<u32> landing;
        for (u32 c = 0; c < donor.clips.size(); ++c)
            if (clipOf[c] != kNone)
                landing.push_back(clipOf[c]);
        const AnimCapture capture = CaptureClips(document, model, landing);
        std::map<u32, u32> sectionIdOf;
        for (const wem::AnimChannel& channel : kept.animChannels.channels) {
            if (channel.target.kind != wem::TrackTarget::Kind::Native)
                continue;
            wem::AnimChannel made = channel;
            made.id = nativeIdOf[channel.id];
            sectionIdOf[channel.id] = made.id;
            ours.animChannels.add(std::move(made));
        }
        u32 nextId = ours.animChannels.nextFreeId();
        for (const wem::AnimChannel& channel : kept.animChannels.channels) {
            if (channel.target.kind != wem::TrackTarget::Kind::Section || channel.target.mesh >= outcome.meshes.size())
                continue;
            wem::AnimChannel made = channel;
            made.id = nextId++;
            made.target.mesh = outcome.meshes[channel.target.mesh];
            sectionIdOf[channel.id] = made.id;
            ours.animChannels.add(std::move(made));
        }
        for (u32 c = 0; c < donor.clips.size(); ++c)
            for (u32 k = 0; k < donor.clips[c].containers.size(); ++k)
                for (const wem::SubTrack& track : donor.clips[c].containers[k].subTracks) {
                    const auto id = sectionIdOf.find(track.channel);
                    if (id == sectionIdOf.end())
                        continue;
                    wem::SubTrack moved = track;
                    moved.channel = id->second;
                    u32 to = kNone, container = 0;
                    if (landTrack(c, k, moved, kept.animChannels.find(track.channel)->valueType, to, container))
                        document.clips[to].containers[container].subTracks.push_back(std::move(moved));
                }
        AnimEdit keys = DiffClips(document, model, capture);
        if (!keys.empty())
            session.Commit(std::move(keys));
        session.MeshPicks().SetAll(outcome.meshes);
    } else {
        session.Selection().SetAll(outcome.made);
    }
    if (own)
        session.EndGroup();
    outcome.ok = true;
    return outcome;
}

PasteOutcome PasteNodes(EditSession& session, const NodeClipboard& clip, PasteMaterials materials) {
    PasteOptions options;
    options.materials = materials;
    return Paste(session, clip, options);
}

} // namespace whiteout::flakes::edit

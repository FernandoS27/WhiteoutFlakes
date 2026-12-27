#include "io/m2/m2_wem_export.h"

#include "io/m2/m2_model_adapter.h"

#include <whiteout/models/m2/sequence_loader.h>
#include <whiteout/models/wem/converters.h>
#include <whiteout/models/wem/inline_models.h>
#include <whiteout/models/wem/materials/ops.h>
#include <whiteout/models/wem/reflect_bytes.h>
#include <whiteout/models/wem/scene_ops.h>

#include <algorithm>
#include <cstdlib>
#include <cstring>
#include <iterator>
#include <optional>
#include <span>
#include <string>
#include <utility>
#include <variant>
#include <vector>

namespace whiteout::flakes::io {

namespace m2n = ::whiteout::m2;
namespace wem = ::whiteout::models::wem;

namespace {

/// The `.m2` header version the block records.
///
/// `m2::Model` does not carry one — the parser consumes it and keeps nothing —
/// and neither does the adapter, so the writer states the parser's own default.
/// A caller that knows better cannot say so today; when the adapter starts
/// keeping the version, this is the one line that changes.
constexpr u32 kM2SourceVersion = 274;

/// Every array of @p track at its sequence's own place, by the client's rule
/// that an index past the end reads array 0.
template <class T>
void LevelClips(m2n::AnimationTrack<T>& track, usize clips) {
    const bool hadKeys = !track.timestamps.empty();
    while (track.timestamps.size() < clips) {
        track.timestamps.push_back(hadKeys ? track.timestamps[0] : std::vector<u32>{});
        track.values.push_back(hadKeys ? track.values[0] : std::vector<T>{});
    }
}

constexpr u16 kNoGlobalLoop = 0xFFFF;

// One track of the model with @p parent's arrays for @p played appended after
// its @p own.
template <class T>
void AppendParentClips(m2n::AnimationTrack<T>& track, const m2n::AnimationTrack<T>* parent, usize own,
                       std::span<const u32> played) {
    if (track.globalSequenceId != kNoGlobalLoop)
        return; // a global loop plays over every clip already
    const bool hadKeys = !track.timestamps.empty();
    LevelClips(track, own);
    const bool fromParent = parent && parent->globalSequenceId == kNoGlobalLoop && !parent->timestamps.empty();
    if (!hadKeys && fromParent)
        track.interpolationType = parent->interpolationType;
    for (const u32 p : played) {
        const usize at = fromParent && p < parent->timestamps.size() ? p : 0;
        track.timestamps.push_back(fromParent ? parent->timestamps[at] : std::vector<u32>{});
        track.values.push_back(fromParent && at < parent->values.size() ? parent->values[at] : std::vector<T>{});
    }
    // Lazy-load bookkeeping has nothing left to find: the keys are all here.
    track.timestampRefs.clear();
    track.valueRefs.clear();
}

/// An SKPD child plays its parent skeleton's clips (M2_FLAGS_RE.md §3.15), and
/// a `.wem` names no parent, so they go in as the child's own, posed as 12.1
/// poses them: the parent's bone of the same index, the child's pivots.
m2n::Model WithParentClips(const M2ModelAdapter& adapter) {
    m2n::Model model = adapter.SourceModel();
    for (u32 s = 0; s < model.sequences.size(); ++s)
        if (m2n::sequenceKeysPending(model, s))
            m2n::loadSequence(model, s);
    const std::vector<u32> played = adapter.ParentSequencesPlayed();
    if (played.empty() || !model.parentSkeleton)
        return model;
    for (const u32 p : played) {
        if (m2n::parentSequenceKeysPending(model, p))
            m2n::loadParentSequence(model, p);
    }
    const auto& parent = *model.parentSkeleton;
    const usize own = model.sequences.size();
    for (usize i = 0; i < model.bones.size(); ++i) {
        auto& bone = model.bones[i];
        const m2n::Bone* from = i < parent.bones.size() ? &parent.bones[i] : nullptr;
        AppendParentClips(bone.translation, from ? &from->translation : nullptr, own, played);
        AppendParentClips(bone.rotation, from ? &from->rotation : nullptr, own, played);
        AppendParentClips(bone.scale, from ? &from->scale : nullptr, own, played);
    }
    for (const u32 p : played)
        model.sequences.push_back(parent.sequences[p]);
    return model;
}

/// The keys of clip @p from in every clip, as long as each lasts.
template <class T>
void HoldClip(m2n::AnimationTrack<T>& track, usize from, const std::vector<m2n::Sequence>& clips) {
    if (track.globalSequenceId != kNoGlobalLoop || track.timestamps.empty())
        return;
    LevelClips(track, clips.size());
    const std::vector<u32> times = track.timestamps[from];
    const std::vector<T> values = track.values[from];
    for (usize s = 0; s < clips.size(); ++s) {
        if (s == from)
            continue;
        usize keys = times.empty() ? 0 : 1;
        while (keys < std::min(times.size(), values.size()) && times[keys] <= clips[s].duration)
            ++keys;
        track.timestamps[s].assign(times.begin(), times.begin() + static_cast<std::ptrdiff_t>(keys));
        track.values[s].assign(values.begin(), values.begin() + static_cast<std::ptrdiff_t>(keys));
    }
}

/// A hand that holds something plays HandsClosed whatever the body plays
/// (M2ModelAdapter::SetClosedHands), its fingers whole; no clip of a file says
/// that of a bone, so each takes the pose.
void HoldClosedHands(m2n::Model& model, const M2ModelAdapter& adapter) {
    const std::vector<i32>& fingers = adapter.ClosedFingers();
    if (fingers.empty())
        return;
    usize closed = 0;
    while (closed < model.sequences.size() && model.sequences[closed].id != M2ModelAdapter::kHandsClosed)
        ++closed;
    for (usize hops = 0; closed < model.sequences.size() && hops < 8 &&
                         (static_cast<u32>(model.sequences[closed].flags) &
                          static_cast<u32>(m2n::SequenceFlag::IsAlias)) != 0;
         ++hops)
        closed = model.sequences[closed].aliasNext;
    if (closed >= model.sequences.size())
        return;
    std::vector<bool> held(model.bones.size(), false);
    for (usize b = 0; b < model.bones.size(); ++b) {
        const i32 parent = model.bones[b].parentBoneId;
        held[b] = std::find(fingers.begin(), fingers.end(), static_cast<i32>(b)) != fingers.end() ||
                  (parent >= 0 && static_cast<usize>(parent) < b && held[static_cast<usize>(parent)]);
        if (!held[b])
            continue;
        HoldClip(model.bones[b].translation, closed, model.sequences);
        HoldClip(model.bones[b].rotation, closed, model.sequences);
        HoldClip(model.bones[b].scale, closed, model.sequences);
    }
}

/// @p model across its own y: a held item's mirrored twin. A document places a
/// model by a turn and a scale, which no mirror is.
void MirrorAcrossY(m2n::Model& model) {
    const auto flip = [](Vector3f& v) { v.y = -v.y; };
    const auto flipKeys = [&](m2n::AnimationTrack<Vector3f>& track) {
        for (std::vector<Vector3f>& keys : track.values)
            std::for_each(keys.begin(), keys.end(), flip);
    };
    const auto flipBox = [](m2n::Extent& box) {
        std::swap(box.minimum.y, box.maximum.y);
        box.minimum.y = -box.minimum.y;
        box.maximum.y = -box.maximum.y;
    };
    for (m2n::Vertex& vertex : model.vertices) {
        flip(vertex.position);
        flip(vertex.normal);
    }
    for (m2n::SkinProfile& skin : model.skinProfiles)
        for (usize i = 0; i + 2 < skin.indices.size(); i += 3)
            std::swap(skin.indices[i + 1], skin.indices[i + 2]);
    for (m2n::Bone& bone : model.bones) {
        flip(bone.pivot);
        flipKeys(bone.translation);
        for (std::vector<m2n::CompatQuaternion>& keys : bone.rotation.values)
            for (m2n::CompatQuaternion& key : keys) {
                // Packed from -1 at 0 to 1 at 65535: the other end is the negative.
                key.x = static_cast<u16>(0xFFFF - key.x);
                key.z = static_cast<u16>(0xFFFF - key.z);
            }
    }
    const auto flipAll = [&](auto& records) {
        for (auto& record : records)
            flip(record.position);
    };
    flipAll(model.attachments);
    flipAll(model.events);
    flipAll(model.lights);
    flipAll(model.ribbonEmitters);
    // A ribbon widens along its bone's y, which the mirror turns round.
    for (m2n::RibbonEmitter& ribbon : model.ribbonEmitters)
        std::swap(ribbon.heightAbove, ribbon.heightBelow);
    flipAll(model.particleEmitters);
    for (m2n::ParticleEmitter& emitter : model.particleEmitters) {
        flip(emitter.windVector);
        // A packed key's second byte is the pull along y.
        if ((static_cast<u32>(emitter.flags) & static_cast<u32>(m2n::ParticleFlag::CompressedGravity)) != 0)
            for (std::vector<f32>& keys : emitter.gravity.values)
                for (f32& key : keys) {
                    i8 packed[4];
                    std::memcpy(packed, &key, sizeof key);
                    packed[1] = static_cast<i8>(packed[1] == -128 ? 127 : -packed[1]);
                    std::memcpy(&key, packed, sizeof key);
                }
    }
    flipBox(model.bounding);
    flipBox(model.collision);
}

constexpr const char* kComposed = "composed_";

/// Write what the *spawn* resolved into the slots the file leaves blank.
///
/// A World of Warcraft creature names none of its own skins: the slot carries a
/// texture *type* (11/12/13 for a creature, 1/6/8 for a character) and the game
/// fills it from the display record at spawn. `fromM2` sees only the parsed
/// model, so those refs come back keyed on nothing and the document draws
/// white — which is exactly what a `.wem` must not do, since its whole premise
/// is that it names its own textures.
///
/// `slotType` keeps the texture type, so a host that wants to restyle the model
/// still knows the slot. `replaceableId` is cleared once the key is concrete:
/// every generic reader (`FlattenSurface`, the glTF exporter) takes a nonzero
/// id for a slot that names no file, and would leave the skin out.
void BakeReplaceables(wem::Document& document, const M2ModelAdapter& adapter, wem::Diagnostics& diagnostics) {
    const std::span<const std::string> resolved = adapter.ReplaceableTextures();
    for (usize i = 0; i < document.textures.size(); ++i) {
        wem::TextureRef& ref = document.textures[i];
        if (wem::KeyKind(ref.key) != wem::TextureKeyKind::None || ref.slotType == 0)
            continue;
        const std::string key = ref.slotType < resolved.size() ? resolved[ref.slotType] : std::string();
        if (key.empty()) {
            const std::vector<M2ComposedTexture>& sheets = adapter.ComposedTextures();
            if (std::any_of(sheets.begin(), sheets.end(),
                            [&](const M2ComposedTexture& sheet) { return sheet.textureType == ref.slotType; })) {
                ref.path = kComposed + std::to_string(ref.slotType) + ".png";
                ref.replaceableId = 0;
                continue;
            }
            // Nothing to key on. Saying so beats a silently white model.
            diagnostics.warn(wem::DiagCode::TextureUnresolved,
                             "texture type " + std::to_string(ref.slotType) +
                                 " is filled by the game and nothing resolved it; "
                                 "the slot is written blank",
                             wem::ElementRef(wem::ElementKind::Texture, static_cast<u32>(i)));
            continue;
        }
        // `#<id>` is ContentRef::Describe's spelling of a fileDataID, which is
        // what WowReplaceableTextures hands back for retail content; anything
        // else is a path.
        if (key.size() > 1 && key[0] == '#') {
            ref.key = wem::TextureFileDataId{static_cast<u32>(std::strtoul(key.c_str() + 1, nullptr, 10))};
        } else {
            ref.key = wem::TexturePath{key};
            ref.path = key;
        }
        ref.replaceableId = 0;
    }
}

/// Each section of the model whose `skinSectionId` the actor's visible set
/// leaves out is flagged hidden, never dropped. Nothing for a model with no set.
void HideUndrawnSections(wem::Document& document, const M2ModelAdapter& adapter) {
    const std::vector<u16>* drawn = adapter.VisibleGeosets();
    if (drawn == nullptr || document.models.empty())
        return;
    for (wem::Mesh& mesh : document.models.front().meshes) {
        for (wem::MeshSection& section : mesh.sections) {
            const i64 id = section.native.value("skinSectionId", -1);
            if (id >= 0 && !std::binary_search(drawn->begin(), drawn->end(), static_cast<u16>(id)))
                section.flags |= wem::SectionFlags::Hidden;
        }
    }
    // The import appended the emitters' nodes in the emitters' order.
    usize emitter = 0;
    for (wem::Node& node : document.models.front().nodes.nodes)
        if (node.kind == wem::NodeKind::M2ParticleEmitter && !adapter.EmitterVisible(emitter++))
            node.flags |= wem::NodeFlags::Hidden;
}

/// A particle emitter whose colour index is 11..13 takes the creature
/// display's particle colours, resolved at spawn like its skins. The adapter's
/// emitter configs already carry them, in emitter order — the order the
/// import appended the nodes in.
void BakeParticleColors(wem::Document& document, M2ModelAdapter& adapter) {
    if (document.models.empty())
        return;
    const auto configs = adapter.GetM2ParticleConfigs();
    usize emitter = 0;
    for (wem::Node& node : document.models.front().nodes.nodes) {
        auto* payload = std::get_if<wem::M2ParticleEmitterPayload>(&node.payload);
        if (payload == nullptr)
            continue;
        const usize index = emitter++;
        if (index >= configs.size() ||
            renderer::M2ParticleColorOverride::SlotOf(static_cast<i32>(payload->colorIndex)) < 0 ||
            configs[index].colorValues.size() != payload->colors.size())
            continue;
        payload->colors = configs[index].colorValues;
    }
}

u32 AttachmentNode(const wem::NodeTree& tree, u32 id) {
    for (u32 n = 0; n < tree.size(); ++n)
        if (tree.nodes[n].kind == wem::NodeKind::Attachment && tree.nodes[n].native.value("m2AttachmentId", -1) == id)
            return n;
    return wem::kInvalidNode;
}

/// @p child, posed bone for bone from the character, onto the character's own
/// bones. What an item only offers to others, its attachments, stays behind.
void WearOnSkeleton(wem::Document& document, wem::Document child, const M2ModelAdapter::Worn& worn,
                    wem::Diagnostics& diagnostics) {
    const wem::NodeTree& tree = child.models.front().nodes;
    wem::MergeOptions options;
    options.name = worn.name;
    options.matchUnits = false;
    options.profile = wem::ProfileId::Wow;
    options.nodes.assign(tree.size(), wem::MergeNodeAction::Add);
    options.into.assign(tree.size(), wem::kInvalidNode);
    for (u32 n = 0; n < tree.size(); ++n) {
        if (n < worn.parentBone.size() && worn.parentBone[n] >= 0) {
            options.nodes[n] = wem::MergeNodeAction::Into;
            options.into[n] = static_cast<u32>(worn.parentBone[n]);
        } else if (tree.nodes[n].kind == wem::NodeKind::Attachment || tree.nodes[n].kind == wem::NodeKind::Event ||
                   tree.nodes[n].kind == wem::NodeKind::Camera) {
            options.nodes[n] = wem::MergeNodeAction::Skip;
        }
    }
    diagnostics.append(wem::MergeModel(document, 0, std::move(child), 0, options).diagnostics);
}

/// @p child as a model of its own, on a point of the character's that holds it.
/// The point, which WriteIn turns into a helper once it has done its work.
u32 HangAt(wem::Document& document, wem::Document child, const M2ModelAdapter::Worn& worn,
           wem::Diagnostics& diagnostics) {
    wem::RenumberM2Tracks(child, document);
    const u32 model = wem::AppendDocument(document, std::move(child), diagnostics);
    if (model == wem::kInvalidIndex)
        return wem::kInvalidNode;
    wem::NodeTree& tree = document.models.front().nodes;
    wem::Node point;
    point.name = worn.name;
    point.kind = wem::NodeKind::Attachment;
    point.resetPayloadForKind();
    point.parent = worn.attachment ? AttachmentNode(tree, static_cast<u32>(*worn.attachment)) : wem::kInvalidNode;
    // The mirror is in the model by now (MirrorAcrossY).
    point.local = wem::FromMatrix(worn.mirrored ? Matrix44f::scaling({1.0f, -1.0f, 1.0f}) * worn.pose : worn.pose);
    point.pivot = point.local.translation;
    if (point.parent != wem::kInvalidNode)
        point.pivot = point.pivot + tree.nodes[point.parent].pivot;
    point.poses.push_back(point.local);
    std::get<wem::AttachmentPayload>(point.payload).model = model;
    return tree.add(std::move(point));
}

/// The models hung at @p points copied into the first and removed, @p sets and
/// up of the anim sets with them: every format and the editor then have the
/// character whole.
void WriteIn(wem::Document& document, const std::vector<u32>& points, usize sets, wem::Diagnostics& diagnostics) {
    diagnostics.append(wem::InlineAttachedModels(document, 0).diagnostics);
    for (const u32 n : points) {
        // The rest this rig states is a place: what hung there has the turn.
        wem::Node& point = document.models.front().nodes.nodes[n];
        point.kind = wem::NodeKind::Helper;
        point.resetPayloadForKind();
        point.local.rotation = Quaternion{0, 0, 0, 1};
        point.local.scale = {1, 1, 1};
        point.poses.assign(point.poses.size(), point.local);
    }
    document.models.resize(1);
    std::erase_if(document.clips, [](const wem::Clip& clip) { return clip.model != 0; });
    document.animSets.resize(std::min(sets, document.animSets.size()));
}

/// Two worn pieces name one picture, or a piece one of the body's: once each.
void FoldEqualTextures(wem::Document& document) {
    for (u32 t = static_cast<u32>(document.textures.size()); t-- > 1;) {
        const wem::TextureRef& one = document.textures[t];
        if (wem::KeyKind(one.key) == wem::TextureKeyKind::None && !one.path.starts_with(kComposed))
            continue;
        const auto end = document.textures.begin() + static_cast<std::ptrdiff_t>(t);
        const auto first = std::find_if(document.textures.begin(), end,
                                        [&](const wem::TextureRef& ref) { return wem::SameReflected(ref, one); });
        if (first != end)
            wem::RemoveTexture(document, t, static_cast<u32>(first - document.textures.begin()));
    }
}

wem::Result<wem::Document> Convert(M2ModelAdapter& adapter, bool mirrored) {
    m2n::Model model = WithParentClips(adapter);
    HoldClosedHands(model, adapter);
    if (mirrored)
        MirrorAcrossY(model);
    wem::Result<wem::Document> converted = wem::M2Converter{}.fromM2(model, kM2SourceVersion);
    if (!converted.ok())
        return converted;
    wem::Document& document = *converted.value;
    wem::Diagnostics& diagnostics = converted.diagnostics;
    BakeReplaceables(document, adapter, diagnostics);
    BakeParticleColors(document, adapter);
    HideUndrawnSections(document, adapter);

    const usize sets = document.animSets.size();
    std::vector<u32> points;
    for (const M2ModelAdapter::Worn& worn : adapter.WornModels()) {
        if (!worn.model)
            continue;
        wem::Result<wem::Document> child = Convert(*worn.model, worn.mirrored);
        diagnostics.append(child.diagnostics);
        if (!child.ok())
            continue;
        if (worn.onSkeleton)
            WearOnSkeleton(document, child.take(), worn, diagnostics);
        else if (const u32 point = HangAt(document, child.take(), worn, diagnostics); point != wem::kInvalidNode)
            points.push_back(point);
    }
    if (!points.empty())
        WriteIn(document, points, sets, diagnostics);
    if (!adapter.WornModels().empty())
        FoldEqualTextures(document);
    return converted;
}

} // namespace

wem::Result<wem::Document> M2ToDocument(M2ModelAdapter& adapter) {
    return Convert(adapter, false);
}

void SettleComposedSheets(wem::Document& document, const M2ModelAdapter& adapter,
                          std::map<u32, ::whiteout::textures::Texture>* media, wem::Diagnostics& diagnostics) {
    namespace tx = ::whiteout::textures;
    for (usize i = 0; i < document.textures.size(); ++i) {
        wem::TextureRef& ref = document.textures[i];
        if (wem::KeyKind(ref.key) != wem::TextureKeyKind::None || !ref.path.starts_with(kComposed))
            continue;
        const std::vector<M2ComposedTexture>& sheets = adapter.ComposedTextures();
        const auto sheet = std::find_if(sheets.begin(), sheets.end(), [&](const M2ComposedTexture& s) {
            return s.textureType == ref.slotType && s.width != 0 &&
                   s.rgba.size() == static_cast<usize>(s.width) * s.height * 4;
        });
        if (media != nullptr && sheet != sheets.end()) {
            tx::Texture pixels = tx::Texture::create2D(tx::PixelFormat::RGBA8, sheet->width, sheet->height, 1);
            std::copy(sheet->rgba.begin(), sheet->rgba.end(), pixels.mipData(0).begin());
            media->insert_or_assign(static_cast<u32>(i), std::move(pixels));
            continue;
        }
        ref.path.clear();
        ref.replaceableId = ref.slotType;
        diagnostics.warn(wem::DiagCode::TextureUnresolved,
                         "texture type " + std::to_string(ref.slotType) +
                             " is composed by the game and no file holds it; the slot is written blank",
                         wem::ElementRef(wem::ElementKind::Texture, static_cast<u32>(i)));
    }
}

} // namespace whiteout::flakes::io

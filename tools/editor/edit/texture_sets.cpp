#include "edit/texture_sets.h"

#include "edit/anim_edits.h"
#include "edit/edit_session.h"
#include "edit/material_edits.h"

#include <whiteout/models/wem/anim/rests.h>
#include <whiteout/models/wem/native/mdx_native.h>
#include <whiteout/models/wem/profile.h>

#include <algorithm>
#include <cctype>
#include <charconv>
#include <cstring>
#include <iterator>
#include <utility>
#include <variant>

namespace whiteout::flakes::edit {

namespace {

using wem::kInvalidIndex;

/// Where a layer's block is: the material's index in its set, and the block.
struct LayerAt {
    u32 material = kInvalidIndex;
    const wem::native::MdxMaterial* block = nullptr;
};

/// The block of layer @p layer, where the layer has map @p map.
LayerAt FindLayer(const wem::Document& document, u32 model, wem::ProfileId profile, u32 slot, u32 layer, u32 map) {
    if (model >= document.models.size() || map >= wem::kLayerTextureSlots)
        return {};
    const wem::Model& source = document.models[model];
    const wem::ProfileMaterialSet* set = source.setFor(profile);
    const wem::Material* resolved = wem::Resolve(source, slot, profile);
    if (!set || !resolved)
        return {};
    const auto* block = std::get_if<wem::native::MdxMaterial>(&resolved->Native());
    if (!block || layer >= block->layers.size())
        return {};
    // Every layer has a colour map; the rest are an HD layer's sub-textures.
    if (map != 0 && map >= block->layers[layer].subTextures.size())
        return {};
    return {static_cast<u32>(resolved - set->materials.data()), block};
}

/// Key @p key's value: the first element of its stride, whatever the track's
/// interpolation gave it room for.
u32 KeyTexture(const wem::SubTrack& track, usize key) {
    const usize stride = wem::ValuesPerKey(track.interp) * sizeof(u32);
    u32 value = kInvalidIndex;
    if ((key + 1) * stride <= track.values.size())
        std::memcpy(&value, track.values.data() + key * stride, sizeof(value));
    return value;
}

void SetKeyTexture(wem::SubTrack& track, usize key, u32 texture) {
    const usize stride = wem::ValuesPerKey(track.interp) * sizeof(u32);
    if ((key + 1) * stride <= track.values.size())
        std::memcpy(track.values.data() + key * stride, &texture, sizeof(texture));
}

/// Whether @p clip plays its key at @p seconds: a loop any of them, an
/// animation the ones inside its own window (a clip still on the MDX timeline
/// carries its neighbours' bracket keys).
bool Plays(const wem::Clip& clip, f32 seconds) {
    return IsGlobalLoop(clip) || (seconds >= -1e-4f && seconds <= clip.duration + 1e-4f);
}

/// The frames of a loop @p total long keyed by @p track: each key shows until
/// the next, and the last until the loop comes round to the first.
std::vector<LoopFrame> FramesOf(const wem::SubTrack& track, u32 total) {
    struct Key {
        u32 ms;
        u32 texture;
    };
    std::vector<Key> keys;
    for (usize k = 0; k < track.times.size(); ++k) {
        const u32 ms = Milliseconds(track.times[k]);
        // A key at or past the end is never reached: the clock wraps before it.
        if (total == 0 || ms < total)
            keys.push_back({ms, KeyTexture(track, k)});
    }
    std::vector<LoopFrame> frames;
    for (usize k = 0; k < keys.size(); ++k) {
        const u32 until = k + 1 < keys.size() ? keys[k + 1].ms : total + keys.front().ms;
        // Two keys on one millisecond: the earlier never shows.
        if (until > keys[k].ms)
            frames.push_back({keys[k].texture, until - keys[k].ms});
    }
    return frames;
}

u32 IndexOf(const wem::Document& document, const wem::Clip* clip) {
    return clip ? static_cast<u32>(clip - document.clips.data()) : kInvalidIndex;
}

std::string LoopName(const wem::Model& model, u32 slot, u32 layer, u32 map) {
    // A clip's name is the file's, not the interface's: plain words.
    constexpr const char* kMaps[] = {"", " normal", " ORM", " emissive", " team colour", " environment"};
    const std::string name = slot < model.materialSlots.size() ? model.materialSlots[slot] : std::to_string(slot);
    return name + " layer " + std::to_string(layer) + (map < std::size(kMaps) ? kMaps[map] : "") + " textures";
}

constexpr const char* kNoSuchMap =
    "the material has no such layer in the profile being edited, or the layer no such texture slot: only an HD "
    "layer has its six";

/// Take back what a verb applied before it was refused, newest first.
void Unwind(wem::Document& document, u32 model, std::vector<EditStep>& steps) {
    for (auto step = steps.rbegin(); step != steps.rend(); ++step)
        UndoEdit(document, *step, model);
    steps.clear();
}

bool SameTexture(const wem::TextureRef& a, const wem::TextureRef& b) {
    return a.path == b.path && a.replaceableId == b.replaceableId && a.flags == b.flags;
}

/// The entry @p texture names now: itself where the table still has it as it
/// was, else the entry over the same image.
u32 Resolved(const wem::Document& document, const wem::TextureRef& texture) {
    for (u32 t = 0; t < document.textures.size(); ++t)
        if (SameTexture(document.textures[t], texture))
            return t;
    return FindTexture(document, texture);
}

} // namespace

wem::TrackTarget TextureTrack(wem::ProfileId profile, u32 slot, u32 layer, u32 map) {
    wem::TrackTarget target;
    target.kind = wem::TrackTarget::Kind::MaterialLayer;
    target.material.profile = profile;
    target.material.slot = slot;
    target.material.look = 0;
    target.sub = layer;
    target.channel = wem::LayerTextureChannel(map);
    return target;
}

bool IsTextureTrack(const wem::TrackTarget& target, wem::geom::AttrType type) {
    // A StarCraft II layer keys a cell of its one texture (`LAYR` currentFrame).
    return target.kind == wem::TrackTarget::Kind::MaterialLayer && !wem::IsStarCraft(target.material.profile) &&
           wem::LayerTextureSlot(target.channel) != kInvalidIndex && target.sub != wem::kWholeMaterial &&
           type == wem::geom::AttrType::U32;
}

TextureSetView TextureSetOf(const wem::Document& document, u32 model, wem::ProfileId profile, u32 slot, u32 layer,
                            u32 map) {
    TextureSetView view;
    const LayerAt at = FindLayer(document, model, profile, slot, layer, map);
    if (!at.block)
        return view;
    view.valid = true;
    view.texture = MapOfLayer(at.block->layers[layer], map);
    view.members.push_back({view.texture, 0, 0});
    const wem::AnimChannel* channel = FindChannel(document.models[model], TextureTrack(profile, slot, layer, map));
    if (!channel || channel->valueType != wem::geom::AttrType::U32)
        return view;
    view.channel = channel->id;
    // One clock per channel (ANIM §1.4): the first clip keying it decides
    // whether the track is a global loop's or the animations'.
    const wem::Clip* owner = wem::ClockOwner(document, model, channel->id);
    if (!owner)
        return view;
    if (IsGlobalLoop(*owner)) {
        view.kind = TextureSetKind::Loop;
        view.loop = IndexOf(document, owner);
        const wem::SubTrack* own = FindSubTrack(*owner, channel->id);
        for (const wem::SubTrackContainer& container : owner->containers)
            for (const wem::SubTrack& track : container.subTracks)
                view.loopCompany += &track != own ? 1u : 0u;
        view.loopCompany += static_cast<u32>(owner->events.size());
        view.frames = FramesOf(*own, ClipMs(*owner));
        return view;
    }
    view.kind = TextureSetKind::Keyed;
    for (const wem::Clip& clip : document.clips) {
        if (clip.model != model || IsGlobalLoop(clip))
            continue;
        const wem::SubTrack* track = FindSubTrack(clip, channel->id);
        if (!track)
            continue;
        std::vector<u32> counted;
        for (usize k = 0; k < track->times.size(); ++k) {
            if (!Plays(clip, track->times[k]))
                continue;
            const u32 texture = KeyTexture(*track, k);
            auto member = std::find_if(view.members.begin(), view.members.end(),
                                       [&](const SetMember& each) { return each.texture == texture; });
            if (member == view.members.end())
                member = view.members.insert(view.members.end(), SetMember{texture, 0, 0});
            ++member->keys;
            ++view.keys;
            if (std::find(counted.begin(), counted.end(), texture) == counted.end()) {
                counted.push_back(texture);
                ++member->clips;
            }
        }
        view.clips += counted.empty() ? 0u : 1u;
    }
    return view;
}

u32 LoopMs(std::span<const LoopFrame> frames) {
    u32 total = 0;
    for (const LoopFrame& frame : frames)
        total += frame.ms;
    return total;
}

std::vector<std::string> NumberedPaths(const std::string& first, u32 count) {
    const auto digit = [&](usize at) { return std::isdigit(static_cast<unsigned char>(first[at])) != 0; };
    const usize folder = first.find_last_of("/\\");
    const usize name = folder == std::string::npos ? 0 : folder + 1;
    usize end = first.find_last_of('.');
    if (end == std::string::npos || end < name)
        end = first.size();
    // The last number of the file's own name: a frame's number is followed by
    // the extension, or by what the map is (`_0007_Normal`). A folder's is
    // never the file's.
    while (end > name && !digit(end - 1))
        --end;
    usize begin = end;
    while (begin > name && digit(begin - 1))
        --begin;
    // Eighteen digits is as far as a 64-bit count reaches without wrapping.
    const usize width = end - begin;
    if (width == 0 || width > 18)
        return {};
    unsigned long long start = 0;
    std::from_chars(first.data() + begin, first.data() + end, start);
    std::vector<std::string> paths;
    paths.reserve(count);
    for (u32 i = 0; i < count; ++i) {
        std::string number = std::to_string(start + i);
        if (number.size() < width)
            number.insert(0, width - number.size(), '0');
        paths.push_back(first.substr(0, begin) + number + first.substr(end));
    }
    return paths;
}

bool NumberedPathLess(const std::string& a, const std::string& b) {
    const auto digit = [](char c) { return std::isdigit(static_cast<unsigned char>(c)) != 0; };
    usize i = 0;
    usize j = 0;
    while (i < a.size() && j < b.size()) {
        if (digit(a[i]) && digit(b[j])) {
            // Two numbers: without their leading zeroes the longer is the larger.
            usize iEnd = i;
            usize jEnd = j;
            while (iEnd < a.size() && digit(a[iEnd]))
                ++iEnd;
            while (jEnd < b.size() && digit(b[jEnd]))
                ++jEnd;
            usize iFrom = i;
            usize jFrom = j;
            while (iFrom + 1 < iEnd && a[iFrom] == '0')
                ++iFrom;
            while (jFrom + 1 < jEnd && b[jFrom] == '0')
                ++jFrom;
            if (iEnd - iFrom != jEnd - jFrom)
                return iEnd - iFrom < jEnd - jFrom;
            if (const int order = a.compare(iFrom, iEnd - iFrom, b, jFrom, jEnd - jFrom); order != 0)
                return order < 0;
            i = iEnd;
            j = jEnd;
            continue;
        }
        const int x = std::tolower(static_cast<unsigned char>(a[i]));
        const int y = std::tolower(static_cast<unsigned char>(b[j]));
        if (x != y)
            return x < y;
        ++i;
        ++j;
    }
    // One is the other's start: the shorter first, and equal ones by their bytes.
    if (a.size() - i != b.size() - j)
        return a.size() - i < b.size() - j;
    return a < b;
}

TextureSetEdit SetTextureLoop(wem::Document& document, u32 model, wem::ProfileId profile, u32 slot, u32 layer,
                              u32 map, std::span<const LoopFrame> frames, std::string* why) {
    const auto refused = [&](const char* reason) {
        if (why)
            *why = reason;
        return TextureSetEdit{};
    };
    const LayerAt at = FindLayer(document, model, profile, slot, layer, map);
    if (!at.block)
        return refused(kNoSuchMap);
    if (frames.empty())
        return refused("a loop needs at least one frame");
    for (const LoopFrame& frame : frames) {
        if (frame.texture >= document.textures.size())
            return refused("a frame names a texture the document does not hold");
        if (frame.ms == 0)
            return refused("a frame shows for at least a millisecond");
    }
    const wem::TrackTarget target = TextureTrack(profile, slot, layer, map);
    if (const wem::AnimChannel* channel = FindChannel(document.models[model], target);
        channel && channel->valueType != wem::geom::AttrType::U32)
        return refused("the layer's texture track is not a whole number's");
    const TextureSetView view = TextureSetOf(document, model, profile, slot, layer, map);
    if (view.kind == TextureSetKind::Loop && view.texture == frames.front().texture &&
        std::equal(view.frames.begin(), view.frames.end(), frames.begin(), frames.end()))
        return {};

    TextureSetEdit edit;
    // A keyed set's keys run on the animations' clocks, and a track has one.
    if (view.kind == TextureSetKind::Keyed)
        if (AnimEdit none = SetController(document, model, view.channel, Controller::None); !none.empty())
            edit.steps.emplace_back(std::move(none));

    // The still: what plays where nothing reads the track.
    if (view.texture != frames.front().texture) {
        wem::native::MdxMaterial block = *at.block;
        SetMapOfLayer(block.layers[layer], map, frames.front().texture);
        MaterialValueEdit still = SetMaterialBlock(document, model, profile, at.material, block, {}, why);
        if (still.empty()) {
            Unwind(document, model, edit.steps);
            return {};
        }
        edit.steps.emplace_back(std::move(still));
    }

    const u32 total = LoopMs(frames);
    const bool looped = view.kind == TextureSetKind::Loop;
    // A loop with company keeps its length: the other tracks are timed on it.
    const bool stays = looped && (view.loopCompany == 0 || ClipMs(document.clips[view.loop]) == total);
    u32 loop = view.loop;
    if (!stays) {
        NewClip made;
        made.name = LoopName(document.models[model], slot, layer, map);
        made.duration = static_cast<f32>(total) / 1000.0f;
        made.globalLoop = true;
        ClipAddEdit added = AddClip(document, model, made);
        if (added.empty()) {
            Unwind(document, model, edit.steps);
            return {};
        }
        edit.steps.emplace_back(std::move(added));
        loop = static_cast<u32>(document.clips.size() - 1);
    }

    std::vector<u32> written{loop};
    if (looped && view.loop != loop)
        written.push_back(view.loop);
    const AnimCapture capture = CaptureClips(document, model, written);
    wem::Model& owner = document.models[model];
    if (!FindChannel(owner, target)) {
        wem::AnimChannel made;
        made.id = owner.animChannels.nextFreeId();
        made.target = target;
        made.valueType = wem::geom::AttrType::U32;
        owner.animChannels.add(made);
    }
    const u32 channel = FindChannel(owner, target)->id;

    wem::SubTrack track;
    track.channel = channel;
    track.interp = wem::Interpolation::Step;
    u32 at_ms = 0;
    for (const LoopFrame& frame : frames) {
        track.times.push_back(static_cast<f32>(at_ms) / 1000.0f);
        const usize offset = track.values.size();
        track.values.resize(offset + sizeof(u32));
        std::memcpy(track.values.data() + offset, &frame.texture, sizeof(u32));
        at_ms += frame.ms;
    }
    // Out of the loop it leaves, and in place where it stays.
    if (looped && view.loop != loop)
        for (wem::SubTrackContainer& container : document.clips[view.loop].containers)
            std::erase_if(container.subTracks, [&](const wem::SubTrack& each) { return each.channel == channel; });
    wem::Clip& clip = document.clips[loop];
    if (ClipMs(clip) != total)
        clip.duration = static_cast<f32>(total) / 1000.0f;
    wem::SubTrack* held = nullptr;
    for (wem::SubTrackContainer& container : clip.containers)
        for (wem::SubTrack& each : container.subTracks)
            held = each.channel == channel ? &each : held;
    if (held) {
        *held = std::move(track);
    } else {
        if (clip.containers.empty())
            clip.containers.emplace_back().concurrent = true;
        clip.containers.front().subTracks.push_back(std::move(track));
    }
    if (AnimEdit keys = DiffClips(document, model, capture); !keys.empty())
        edit.steps.emplace_back(std::move(keys));
    return edit;
}

TextureSetEdit AppendLoopFrames(wem::Document& document, u32 model, wem::ProfileId profile, u32 slot, u32 layer,
                                u32 map, std::span<const std::string> paths, u32 flags, u32 ms, std::string* why) {
    const TextureSetView view = TextureSetOf(document, model, profile, slot, layer, map);
    if (!view.valid || paths.empty()) {
        if (why)
            *why = !view.valid ? kNoSuchMap : "no texture was named";
        return {};
    }
    TextureSetEdit edit;
    std::vector<LoopFrame> frames = view.kind == TextureSetKind::Loop ? view.frames : std::vector<LoopFrame>{};
    for (const std::string& path : paths) {
        wem::TextureRef texture;
        texture.path = path;
        texture.flags = flags;
        // A duplicate is found, not made (§5.1).
        u32 index = FindTexture(document, texture);
        if (index == kInvalidIndex) {
            TextureAddEdit added = AddTexture(document, texture);
            if (added.empty()) {
                Unwind(document, model, edit.steps);
                return {};
            }
            index = added.texture;
            edit.steps.emplace_back(std::move(added));
        }
        frames.push_back({index, ms});
    }
    TextureSetEdit loop = SetTextureLoop(document, model, profile, slot, layer, map, frames, why);
    if (loop.empty()) {
        Unwind(document, model, edit.steps);
        return {};
    }
    for (EditStep& step : loop.steps)
        edit.steps.push_back(std::move(step));
    return edit;
}

TextureSetEdit ClearTextureSet(wem::Document& document, u32 model, wem::ProfileId profile, u32 slot, u32 layer,
                               u32 map) {
    TextureSetEdit edit;
    const TextureSetView view = TextureSetOf(document, model, profile, slot, layer, map);
    if (!view.valid || view.kind == TextureSetKind::Single)
        return edit;
    AnimEdit none = SetController(document, model, view.channel, Controller::None);
    if (none.empty())
        return edit;
    edit.steps.emplace_back(std::move(none));
    // The loop was the set's own: with the frames gone nothing runs on it.
    if (view.kind == TextureSetKind::Loop && view.loopCompany == 0)
        if (ClipRemoveEdit removed = RemoveClip(document, model, view.loop); !removed.empty())
            edit.steps.emplace_back(std::move(removed));
    return edit;
}

TextureSetEdit ReplaceSetTexture(wem::Document& document, u32 model, wem::ProfileId profile, u32 slot, u32 layer,
                                 u32 map, u32 from, u32 to) {
    TextureSetEdit edit;
    const LayerAt at = FindLayer(document, model, profile, slot, layer, map);
    if (!at.block || from == to || to >= document.textures.size())
        return edit;
    const TextureSetView view = TextureSetOf(document, model, profile, slot, layer, map);
    if (view.texture == from) {
        wem::native::MdxMaterial block = *at.block;
        SetMapOfLayer(block.layers[layer], map, to);
        if (MaterialValueEdit own = SetMaterialBlock(document, model, profile, at.material, block); !own.empty())
            edit.steps.emplace_back(std::move(own));
    }
    if (view.channel == kNoChannel)
        return edit;
    // Every clip with a key naming it, and which of them PLAY one: a clip
    // still on the MDX timeline carries its neighbours' bracket keys too, and
    // one left naming the texture would keep it in use where nothing shows it.
    std::vector<u32> naming;
    std::vector<u32> playing;
    for (u32 c = 0; c < document.clips.size(); ++c) {
        const wem::Clip& clip = document.clips[c];
        const wem::SubTrack* track = clip.model == model ? FindSubTrack(clip, view.channel) : nullptr;
        bool names = false;
        bool plays = false;
        for (usize k = 0; track && k < track->times.size(); ++k) {
            if (KeyTexture(*track, k) != from)
                continue;
            names = true;
            plays = plays || Plays(clip, track->times[k]);
        }
        if (names)
            naming.push_back(c);
        if (plays)
            playing.push_back(c);
    }
    if (naming.empty())
        return edit;
    const AnimCapture capture = CaptureClips(document, model, naming);
    for (const u32 c : naming) {
        // A change to what an animation plays takes it off the MDX timeline
        // first, as every key edit does (ANIM §1.5).
        if (!IsGlobalLoop(document.clips[c]) && std::find(playing.begin(), playing.end(), c) != playing.end())
            Detach(document, model, c);
        for (wem::SubTrackContainer& container : document.clips[c].containers)
            for (wem::SubTrack& track : container.subTracks)
                if (track.channel == view.channel)
                    for (usize k = 0; k < track.times.size(); ++k)
                        if (KeyTexture(track, k) == from)
                            SetKeyTexture(track, k, to);
    }
    if (AnimEdit keys = DiffClips(document, model, capture); !keys.empty())
        edit.steps.emplace_back(std::move(keys));
    return edit;
}

bool CommitTextureSet(EditSession& session, TextureSetEdit edit, std::string label) {
    if (edit.empty())
        return false;
    // Groups never nest: a command run by MCP is inside its own already.
    const bool own = !session.GroupOpen() && edit.steps.size() > 1;
    if (own)
        session.BeginGroup(std::move(label));
    bool committed = false;
    for (EditStep& step : edit.steps)
        committed = session.Commit(std::move(step)) || committed;
    if (own)
        session.EndGroup();
    return committed;
}

// ---- What a keyed set is offered -------------------------------------------------

const TextureSetStaging::Entry* TextureSetStaging::Find(const wem::Model& model, wem::ProfileId profile, u32 slot,
                                                        u32 layer, u32 map) const {
    if (slot >= model.materialSlots.size())
        return nullptr;
    for (const Entry& entry : entries_)
        if (entry.profile == profile && entry.layer == layer && entry.map == map &&
            entry.slot == model.materialSlots[slot])
            return &entry;
    return nullptr;
}

TextureSetStaging::Entry* TextureSetStaging::Find(const wem::Model& model, wem::ProfileId profile, u32 slot,
                                                  u32 layer, u32 map) {
    return const_cast<Entry*>(std::as_const(*this).Find(model, profile, slot, layer, map));
}

bool TextureSetStaging::Staged(const wem::Model& model, wem::ProfileId profile, u32 slot, u32 layer, u32 map) const {
    return Find(model, profile, slot, layer, map) != nullptr;
}

void TextureSetStaging::Stage(const wem::Model& model, wem::ProfileId profile, u32 slot, u32 layer, u32 map) {
    if (slot >= model.materialSlots.size() || Find(model, profile, slot, layer, map))
        return;
    Entry entry;
    entry.profile = profile;
    entry.slot = model.materialSlots[slot];
    entry.layer = layer;
    entry.map = map;
    entries_.push_back(std::move(entry));
}

void TextureSetStaging::Drop(const wem::Model& model, wem::ProfileId profile, u32 slot, u32 layer, u32 map) {
    if (const Entry* entry = Find(model, profile, slot, layer, map))
        entries_.erase(entries_.begin() + (entry - entries_.data()));
}

std::vector<u32> TextureSetStaging::Offered(const wem::Document& document, u32 model, wem::ProfileId profile,
                                            u32 slot, u32 layer, u32 map) const {
    std::vector<u32> offered;
    if (model >= document.models.size())
        return offered;
    const Entry* entry = Find(document.models[model], profile, slot, layer, map);
    if (!entry)
        return offered;
    for (const wem::TextureRef& texture : entry->textures) {
        // One the table lost is no longer offered.
        const u32 index = Resolved(document, texture);
        if (index != kInvalidIndex && std::find(offered.begin(), offered.end(), index) == offered.end())
            offered.push_back(index);
    }
    return offered;
}

void TextureSetStaging::Offer(const wem::Document& document, u32 model, wem::ProfileId profile, u32 slot, u32 layer,
                              u32 map, u32 texture) {
    if (model >= document.models.size() || texture >= document.textures.size())
        return;
    Stage(document.models[model], profile, slot, layer, map);
    Entry* entry = Find(document.models[model], profile, slot, layer, map);
    if (!entry)
        return;
    const wem::TextureRef& offered = document.textures[texture];
    if (std::none_of(entry->textures.begin(), entry->textures.end(),
                     [&](const wem::TextureRef& each) { return SameTexture(each, offered); }))
        entry->textures.push_back(offered);
}

void TextureSetStaging::Withdraw(const wem::Document& document, u32 model, wem::ProfileId profile, u32 slot,
                                 u32 layer, u32 map, u32 texture) {
    if (model >= document.models.size())
        return;
    if (Entry* entry = Find(document.models[model], profile, slot, layer, map))
        std::erase_if(entry->textures,
                      [&](const wem::TextureRef& each) { return Resolved(document, each) == texture; });
}

void TextureSetStaging::Remap(const wem::Model& model, wem::ProfileId profile, u32 slot, std::span<const u32> remap) {
    if (slot >= model.materialSlots.size())
        return;
    const std::string& name = model.materialSlots[slot];
    for (Entry& entry : entries_)
        if (entry.profile == profile && entry.slot == name)
            entry.layer = entry.layer < remap.size() ? remap[entry.layer] : kInvalidIndex;
    std::erase_if(entries_, [](const Entry& entry) { return entry.layer == kInvalidIndex; });
}

std::vector<u32> SetTextures(const TextureSetView& view, std::span<const u32> offered) {
    std::vector<u32> textures;
    for (const SetMember& member : view.members)
        textures.push_back(member.texture);
    for (const u32 texture : offered)
        if (std::find(textures.begin(), textures.end(), texture) == textures.end())
            textures.push_back(texture);
    return textures;
}

} // namespace whiteout::flakes::edit

#include "sequence_video.h"

#include "export_text.h"
#include "ogv_video.h"
#include "texture_bakes.h"
#include "texture_io.h"

#include <whiteout/models/m3/structures.h>
#include <whiteout/models/wem/anim/rests.h>
#include <whiteout/models/wem/anim/track_read.h>
#include <whiteout/models/wem/meshes/remove.h>
#include <whiteout/models/wem/native/m3_material.h>
#include <whiteout/textures/texture.h>

#include <algorithm>
#include <cmath>
#include <cstring>
#include <iterator>
#include <string>
#include <utility>

namespace whiteout::flakes {

namespace {

namespace wem = ::whiteout::models::wem;
namespace tx = ::whiteout::textures;
using wem::kInvalidIndex;

// Theora's 0..63; the sequences are small, so they can afford the top end.
constexpr int kVideoQuality = 56;
constexpr u32 kVideoMaxSide = 512;
constexpr f32 kVideoMaxFps = 60.0f;

/// A texture-index track: what drives a layer map's texture.
bool IsSequence(const wem::AnimChannel& channel) {
    return channel.target.kind == wem::TrackTarget::Kind::MaterialLayer &&
           wem::LayerTextureSlot(channel.target.channel) != kInvalidIndex &&
           channel.target.sub != wem::kWholeMaterial && channel.valueType == wem::geom::AttrType::U32;
}

/// The material @p ref names, to change.
wem::Material* ResolveMutable(wem::Model& model, const wem::MaterialChannelRef& ref) {
    const wem::Material* found = wem::Resolve(model, ref.slot, ref.profile, ref.look);
    wem::ProfileMaterialSet* set = model.setFor(ref.profile);
    if (found == nullptr || set == nullptr || found < set->materials.data() ||
        found >= set->materials.data() + set->materials.size())
        return nullptr;
    return &set->materials[static_cast<usize>(found - set->materials.data())];
}

/// The input of map @p map (0 the colour map, 1..5 an HD layer's normal, ORM,
/// emissive, team colour and environment) of layer @p ordinal.
template <class Common>
auto* MapInput(Common& common, u32 ordinal, u32 map) {
    if (auto* pbr = common.pbr()) {
        constexpr wem::PbrSlot kSlots[] = {wem::PbrSlot::BaseColor, wem::PbrSlot::Normal,
                                           wem::PbrSlot::Orm,       wem::PbrSlot::Emissive,
                                           wem::PbrSlot::TeamColorMask, wem::PbrSlot::Environment};
        decltype(&pbr->slots.front().second) found = nullptr;
        if (map < std::size(kSlots))
            for (auto& [slot, input] : pbr->slots)
                if (slot == kSlots[map])
                    found = &input;
        return found;
    }
    return map == 0 ? common.inputAt(ordinal) : nullptr;
}

struct Key {
    u32 ms = 0;
    u32 texture = kInvalidIndex;
};

/// @p track's keys inside a loop @p loopMs long, in time order.
std::vector<Key> KeysOf(const wem::SubTrack& track, u32 loopMs) {
    std::vector<Key> keys;
    const usize stride = wem::ValuesPerKey(track.interp) * sizeof(u32);
    for (usize k = 0; k < track.times.size(); ++k) {
        const u32 ms = wem::Milliseconds(track.times[k]);
        if ((k + 1) * stride > track.values.size() || (loopMs != 0 && ms >= loopMs))
            continue; // a key at the loop's end is never reached: the clock wraps first
        Key key{ms, kInvalidIndex};
        std::memcpy(&key.texture, track.values.data() + k * stride, sizeof(u32));
        keys.push_back(key);
    }
    std::stable_sort(keys.begin(), keys.end(), [](const Key& a, const Key& b) { return a.ms < b.ms; });
    return keys;
}

/// The texture showing at @p ms: the last key at or before it, or, before the
/// first, the loop's last.
u32 TextureAt(const std::vector<Key>& keys, f64 ms) {
    u32 texture = keys.back().texture;
    for (const Key& key : keys)
        if (static_cast<f64>(key.ms) <= ms)
            texture = key.texture;
    return texture;
}

/// The keys of a global loop's track @p channel, and the loop's length; none
/// when the track is the animations'.
std::vector<Key> LoopKeys(const wem::Document& document, u32 model, const wem::AnimChannel& channel, u32& loopMs) {
    const wem::Clip* owner = wem::ClockOwner(document, model, channel.id);
    if (owner == nullptr || !wem::IsGlobalLoop(*owner))
        return {};
    const wem::SubTrack* track = wem::FindSubTrack(*owner, channel.id);
    if (track == nullptr || track->channel != channel.id)
        return {};
    loopMs = wem::ClipMs(*owner);
    return loopMs == 0 ? std::vector<Key>{} : KeysOf(*track, loopMs);
}

/// The shortest step between @p keys round a loop @p loopMs long, the wrap's
/// included.
u32 ShortestStep(const std::vector<Key>& keys, u32 loopMs) {
    u32 step = loopMs;
    for (usize k = 0; k < keys.size(); ++k) {
        const u32 next = k + 1 < keys.size() ? keys[k + 1].ms : loopMs + keys.front().ms;
        if (next > keys[k].ms)
            step = std::min(step, next - keys[k].ms);
    }
    return std::max(step, 1u);
}

/// Whether @p channel is a flipbook's frame track (`KeyFlipbookFrames`): its
/// keys are cells, not textures.
bool IsFlipbookFrames(const wem::Document& document, const wem::Model& model, const wem::AnimChannel& channel) {
    if (channel.target.channel != wem::Channel::TextureIndex)
        return false;
    const wem::MaterialChannelRef& ref = channel.target.material;
    const wem::Material* bound = wem::Resolve(model, ref.slot, ref.profile, ref.look);
    const wem::CompositeBody* body = bound != nullptr ? bound->Common().composite() : nullptr;
    if (body == nullptr || channel.target.sub >= body->layers.size())
        return false;
    const u32 texture = body->layers[channel.target.sub].input.texture;
    return texture < document.textures.size() && FlipbookRows(document.textures[texture].path) != 0;
}

/// @p texture's pixels at @p width by @p height, RGBA8.
std::vector<u8> FrameOf(const tx::Texture& texture, u32 width, u32 height) {
    if (texture.width() == width && texture.height() == height) {
        const std::span<const u8> level = texture.mipData(0);
        return std::vector<u8>(level.begin(), level.begin() + static_cast<isize>(usize{width} * height * 4));
    }
    std::vector<u8> out(usize{width} * height * 4);
    for (u32 y = 0; y < height; ++y)
        for (u32 x = 0; x < width; ++x) {
            const Vector2f uv{(static_cast<f32>(x) + 0.5f) / static_cast<f32>(width),
                              (static_cast<f32>(y) + 0.5f) / static_cast<f32>(height)};
            const std::array<f32, 4> c = SampleBilinear(texture, uv, true, true);
            for (u32 k = 0; k < 4; ++k)
                out[(usize{y} * width + x) * 4 + k] =
                    static_cast<u8>(std::clamp(std::lround(c[k] * 255.0f), 0L, 255L));
        }
    return out;
}

std::string VideoPath(const std::string& still) {
    const std::string path = export_text::ForwardSlashes(still);
    const usize dot = path.find_last_of('.');
    const usize slash = path.find_last_of('/');
    const bool extended = dot != std::string::npos && (slash == std::string::npos || dot > slash);
    return (extended ? path.substr(0, dot) : path) + ".ogv";
}

bool IsVideoPath(const std::string& path) {
    return export_text::Lower(path).ends_with(".ogv");
}

bool SamePath(const std::string& a, const std::string& b) {
    return export_text::Lower(export_text::ForwardSlashes(a)) == export_text::Lower(export_text::ForwardSlashes(b));
}

/// The path the video of @p still goes by: its stem's, numbered past one
/// taken (two rates of one strip are two files).
std::string UniqueVideoPath(const wem::Document& document, const std::string& still) {
    const std::string first = VideoPath(still);
    const auto taken = [&](const std::string& path) {
        return std::any_of(document.textures.begin(), document.textures.end(),
                           [&](const wem::TextureRef& ref) { return SamePath(ref.path, path); });
    };
    std::string path = first;
    for (u32 n = 2; taken(path); ++n)
        path = first.substr(0, first.size() - 4) + "_" + std::to_string(n) + ".ogv";
    return path;
}

/// Whether @p video is a name `UniqueVideoPath` gives @p still's video.
bool NamedAfter(const std::string& video, const std::string& still) {
    const std::string stem = export_text::Lower(VideoPath(still)).substr(0, VideoPath(still).size() - 4);
    const std::string path = export_text::Lower(export_text::ForwardSlashes(video));
    if (!IsVideoPath(path) || !path.starts_with(stem))
        return false;
    const std::string number = path.substr(stem.size(), path.size() - 4 - stem.size());
    return number.empty() ||
           (number.size() > 1 && number[0] == '_' &&
            std::all_of(number.begin() + 1, number.end(), [](char c) { return c >= '0' && c <= '9'; }));
}

} // namespace

void SettleSequenceStills(wem::Document& document) {
    for (u32 m = 0; m < document.models.size(); ++m) {
        wem::Model& model = document.models[m];
        for (const wem::AnimChannel& channel : model.animChannels.channels) {
            if (!IsSequence(channel) || IsFlipbookFrames(document, model, channel))
                continue;
            u32 loopMs = 0;
            const std::vector<Key> keys = LoopKeys(document, m, channel, loopMs);
            if (keys.empty())
                continue;
            const u32 first = TextureAt(keys, 0.0);
            wem::Material* material = ResolveMutable(model, channel.target.material);
            if (material == nullptr || first >= document.textures.size())
                continue;
            const u32 map = wem::LayerTextureSlot(channel.target.channel);
            const wem::TextureInput* now = MapInput(material->Common(), channel.target.sub, map);
            if (now != nullptr && now->texture != first)
                MapInput(material->MutableCommon(), channel.target.sub, map)->texture = first;
        }
    }
}

std::map<u32, SequenceVideo> CrossTextureSequences(wem::Document& document, io::IContentProvider* provider,
                                                   wem::Diagnostics& diagnostics, wem::ProfileId only) {
    std::map<u32, SequenceVideo> videos;
    if (provider == nullptr || !HasVideoCodec())
        return videos;
    // Each strip once: the textures of its frames and its rate name a video.
    std::map<std::pair<std::vector<u32>, u32>, u32> made;
    std::map<u32, std::optional<tx::Texture>> decoded;
    u32 stilled = 0;
    for (u32 m = 0; m < document.models.size(); ++m) {
        std::vector<u32> gone;
        for (usize c = 0; c < document.models[m].animChannels.channels.size(); ++c) {
            const wem::AnimChannel channel = document.models[m].animChannels.channels[c];
            if (!IsSequence(channel) || (only != wem::ProfileId::Count && channel.target.material.profile != only) ||
                IsFlipbookFrames(document, document.models[m], channel))
                continue;
            gone.push_back(channel.id);
            u32 loopMs = 0;
            const std::vector<Key> keys = LoopKeys(document, m, channel, loopMs);
            // A `.m3` block names its textures by path, out of the swap's reach.
            const wem::MaterialChannelRef& ref = channel.target.material;
            const wem::Material* bound = wem::Resolve(document.models[m], ref.slot, ref.profile, ref.look);
            if (wem::LayerTextureSlot(channel.target.channel) != 0 || keys.empty() ||
                (bound != nullptr && bound->nativeKind() == wem::NativeKind::M3)) {
                ++stilled;
                continue;
            }
            const f32 fps =
                std::clamp(std::round(1000.0f / static_cast<f32>(ShortestStep(keys, loopMs))), 1.0f, kVideoMaxFps);
            const u32 count = std::max<u32>(1, static_cast<u32>(std::lround(static_cast<f64>(loopMs) * fps / 1000.0)));
            // Each frame shows what the track shows at its middle.
            std::vector<u32> strip(count);
            for (u32 i = 0; i < count; ++i)
                strip[i] = TextureAt(keys, (static_cast<f64>(i) + 0.5) * 1000.0 / fps);
            const u32 still = strip.front();
            if (std::all_of(strip.begin(), strip.end(), [&](u32 t) { return t == still; }) ||
                still >= document.textures.size())
                continue;

            const auto key = std::make_pair(strip, static_cast<u32>(fps * 1000.0f));
            u32 video = kInvalidIndex;
            if (const auto known = made.find(key); known != made.end()) {
                video = known->second;
            } else {
                // Every frame at the largest's size, halved to the cap.
                u32 width = 0, height = 0;
                bool readable = true;
                for (u32 t : strip) {
                    auto [at, fresh] = decoded.try_emplace(t);
                    if (fresh)
                        at->second = t < document.textures.size()
                                         ? DecodeRgba8(*provider, document.textures[t])
                                         : std::nullopt;
                    if (!at->second) {
                        diagnostics.warn(wem::DiagCode::TextureUnresolved,
                                         "a frame of the texture sequence starting at '" +
                                             wem::Describe(document.textures[still]) +
                                             "' did not decode; the sequence keeps its first frame");
                        readable = false;
                        break;
                    }
                    width = std::max(width, at->second->width());
                    height = std::max(height, at->second->height());
                }
                made.emplace(key, kInvalidIndex);
                if (!readable || width == 0 || height == 0)
                    continue;
                while ((width > kVideoMaxSide || height > kVideoMaxSide) && width > 1 && height > 1) {
                    width /= 2;
                    height /= 2;
                }
                VideoFrames frames;
                frames.width = width;
                frames.height = height;
                frames.fps = fps;
                for (u32 t : strip)
                    frames.rgba.push_back(FrameOf(*decoded[t], width, height));
                std::string problem;
                SequenceVideo out;
                out.bytes = EncodeOgv(frames, kVideoQuality, problem);
                if (out.bytes.empty()) {
                    diagnostics.warn(wem::DiagCode::Unspecified,
                                     "the texture sequence starting at '" + wem::Describe(document.textures[still]) +
                                         "' did not encode as a video (" + problem + "); it keeps its first frame");
                    continue;
                }
                out.fps = fps;
                out.frames = count;
                out.still = still;
                wem::TextureRef ref;
                ref.path = UniqueVideoPath(document, document.textures[still].path);
                ref.key = wem::TexturePath{ref.path};
                document.textures.push_back(std::move(ref));
                video = static_cast<u32>(document.textures.size() - 1);
                made[key] = video;
                videos.emplace(video, std::move(out));
                diagnostics.info(wem::DiagCode::LossyKindConversion,
                                 "the texture sequence starting at '" + wem::Describe(document.textures[still]) +
                                     "' plays as a video: " + std::to_string(count) + " frame(s) at " +
                                     std::to_string(static_cast<int>(fps)) + " fps, " + std::to_string(width) + "x" +
                                     std::to_string(height));
            }
            if (video == kInvalidIndex)
                continue;

            // The layer the track drives takes the video. A coverage layer a
            // fold makes of it keeps the still (StateVideoLayers): a video has
            // no alpha.
            wem::Material* material = ResolveMutable(document.models[m], channel.target.material);
            const wem::TextureInput* input =
                material != nullptr ? MapInput(material->Common(), channel.target.sub, 0) : nullptr;
            if (input != nullptr && input->texture == still)
                MapInput(material->MutableCommon(), channel.target.sub, 0)->texture = video;
        }
        if (!gone.empty())
            wem::EraseChannels(document, m, gone);
    }
    if (stilled != 0)
        diagnostics.info(wem::DiagCode::FlipbookDropped,
                         std::to_string(stilled) +
                             " texture sequence(s) keyed by the animations, or on a map other than the colour "
                             "map, keep their first texture: StarCraft II switches no textures, and a video "
                             "plays on its own clock and has no alpha");
    return videos;
}

namespace {

/// The path each video goes by now, and its still's.
struct NamedVideo {
    const SequenceVideo* video;
    std::string still;
};

std::map<std::string, NamedVideo> VideosByPath(const wem::Document& document,
                                               const std::map<u32, SequenceVideo>& videos) {
    std::map<std::string, NamedVideo> byPath;
    for (const auto& [index, video] : videos)
        if (index < document.textures.size())
            byPath.emplace(export_text::Lower(export_text::ForwardSlashes(document.textures[index].path)),
                           NamedVideo{&video, video.still < document.textures.size()
                                                  ? document.textures[video.still].path
                                                  : std::string{}});
    return byPath;
}

/// @p material's layers that name a video play it (@p videoFlag); see
/// `StateVideoLayers`. The written model's and a block's alike.
template <class Material, class Flag>
void StateMaterial(Material& material, const std::map<std::string, NamedVideo>& byPath, Flag videoFlag) {
    const auto named = [&](const auto& layer) -> const NamedVideo* {
        const std::string path = export_text::Lower(export_text::ForwardSlashes(std::string(layer.texturePath.c_str())));
        if (!IsVideoPath(path))
            return nullptr;
        const auto it = byPath.find(path);
        return it != byPath.end() ? &it->second : nullptr;
    };
    // The slots that show a colour play the video, as Blizzard's diffuse and
    // specular do; a mask, a normal or a gloss reads the still.
    for (auto* slot : {&material.diffuseLayer, &material.decalLayer, &material.specularLayer,
                       &material.emissiveLayer1, &material.emissiveLayer2}) {
        const NamedVideo* video = *slot ? named(**slot) : nullptr;
        if (video == nullptr)
            continue;
        auto& layer = **slot;
        layer.flags = layer.flags | videoFlag;
        layer.aviFrameRate = static_cast<u32>(std::lround(video->video->fps));
        layer.aviStart = 0;
        layer.aviStop = 0xFFFFFFFFu;
        layer.aviLoop = 0;
        layer.aviSync = 0;
        layer.aviPlay.initValue = 1;
        layer.aviPlay.nullValue = 0;
        layer.aviRestart.initValue = 0;
        layer.aviRestart.nullValue = 0;
    }
    for (auto* slot : {&material.glossLayer, &material.environmentLayer, &material.environmentMaskLayer,
                       &material.alphaLayer1, &material.alphaLayer2, &material.normalLayer, &material.heightLayer,
                       &material.lightMapLayer, &material.ambientOcclusionLayer, &material.normalBlend1MaskLayer,
                       &material.normalBlend2MaskLayer, &material.normalBlend1Layer, &material.normalBlend2Layer}) {
        if (*slot)
            if (const NamedVideo* video = named(**slot); video != nullptr && !video->still.empty())
                (*slot)->texturePath = video->still;
    }
}

} // namespace

void AdoptDocumentVideos(const wem::Document& document, io::IContentProvider* provider,
                         std::map<u32, SequenceVideo>& videos) {
    if (provider == nullptr)
        return;
    for (u32 t = 0; t < document.textures.size(); ++t) {
        const std::string& path = document.textures[t].path;
        if (!IsVideoPath(path) || videos.contains(t))
            continue;
        std::optional<TextureFile> file = ReadTextureFile(*provider, ContentRefForKey(path));
        SequenceVideo video;
        video.fps = file ? OgvFrameRate(file->bytes) : 0.0f;
        if (video.fps <= 0.0f)
            continue;
        video.bytes = std::move(file->bytes);
        // Its own name first, then a numbered one.
        for (u32 s = 0; s < document.textures.size() && video.still == kInvalidIndex; ++s)
            if (!IsVideoPath(document.textures[s].path) && SamePath(VideoPath(document.textures[s].path), path))
                video.still = s;
        for (u32 s = 0; s < document.textures.size() && video.still == kInvalidIndex; ++s)
            if (!IsVideoPath(document.textures[s].path) && NamedAfter(path, document.textures[s].path))
                video.still = s;
        videos.emplace(t, std::move(video));
    }
}

void StateVideoLayers(::whiteout::m3::Model& model, const wem::Document& document,
                      const std::map<u32, SequenceVideo>& videos) {
    if (videos.empty())
        return;
    const std::map<std::string, NamedVideo> byPath = VideosByPath(document, videos);
    for (::whiteout::m3::StandardMaterial& material : model.standardMaterials)
        StateMaterial(material, byPath, ::whiteout::m3::TextureLayerFlag::Video);
}

void StateVideoBlocks(wem::Document& document, wem::ProfileId profile, const std::map<u32, SequenceVideo>& videos) {
    if (videos.empty())
        return;
    const std::map<std::string, NamedVideo> byPath = VideosByPath(document, videos);
    for (wem::Model& model : document.models) {
        wem::ProfileMaterialSet* set = model.setFor(profile);
        if (set == nullptr)
            continue;
        for (wem::Material& material : set->materials) {
            const auto* block = std::get_if<wem::native::M3Material>(&material.Native());
            const auto* standard = block != nullptr ? std::get_if<wem::native::M3Standard>(&block->body) : nullptr;
            if (standard == nullptr)
                continue;
            wem::native::M3Material stated = *block;
            StateMaterial(std::get<wem::native::M3Standard>(stated.body), byPath,
                          wem::native::M3TextureLayerFlag::Video);
            // The block is what is written; the common view never held a video's play state.
            material.SetNativeAuthoritative(std::move(stated));
        }
    }
}

LoopStrip StripOf(const wem::Document& document, u32 model, const wem::AnimChannel& channel, u32 maxFrames) {
    u32 loopMs = 0;
    const std::vector<Key> keys = LoopKeys(document, model, channel, loopMs);
    if (keys.empty() || maxFrames == 0)
        return {};
    const u32 steps = std::max<u32>(1, static_cast<u32>(std::lround(static_cast<f64>(loopMs) /
                                                                     ShortestStep(keys, loopMs))));
    u32 count = 1;
    while (count * 2 <= std::min(steps, maxFrames))
        count *= 2;
    LoopStrip strip;
    for (u32 i = 0; i < count; ++i)
        strip.textures.push_back(TextureAt(keys, (static_cast<f64>(i) + 0.5) * loopMs / count));
    if (std::all_of(strip.textures.begin(), strip.textures.end(),
                    [&](u32 t) { return t == strip.textures.front(); }))
        return {};
    strip.loopMs = loopMs;
    return strip;
}

void KeyFlipbookFrames(wem::Document& document, u32 model, u32 channelId, u32 ordinal, u32 count) {
    const wem::Clip* owner = wem::ClockOwner(document, model, channelId);
    if (owner == nullptr || count == 0)
        return;
    wem::Clip& clip = document.clips[static_cast<usize>(owner - document.clips.data())];
    const f32 loop = static_cast<f32>(wem::ClipMs(clip)) / 1000.0f;
    for (wem::SubTrackContainer& container : clip.containers)
        for (wem::SubTrack& track : container.subTracks) {
            if (track.channel != channelId)
                continue;
            track.interp = wem::Interpolation::Step;
            track.times.clear();
            track.values.clear();
            track.tcb.clear();
            for (u32 i = 0; i < count; ++i) {
                track.times.push_back(loop * static_cast<f32>(i) / static_cast<f32>(count));
                const u8* bytes = reinterpret_cast<const u8*>(&i);
                track.values.insert(track.values.end(), bytes, bytes + sizeof(u32));
            }
        }
    for (wem::AnimChannel& channel : document.models[model].animChannels.channels)
        if (channel.id == channelId) {
            channel.target.channel = wem::Channel::TextureIndex;
            channel.target.sub = ordinal;
            channel.initValue.assign(sizeof(u32), 0);
        }
}

u32 CopyChannel(wem::Document& document, u32 model, u32 channelId) {
    wem::AnimChannelTable& table = document.models[model].animChannels;
    const wem::AnimChannel* from = table.find(channelId);
    if (from == nullptr)
        return kInvalidIndex;
    wem::AnimChannel copy = *from;
    copy.id = table.nextFreeId();
    table.add(copy);
    for (wem::Clip& clip : document.clips) {
        if (clip.model != model)
            continue;
        for (wem::SubTrackContainer& container : clip.containers) {
            const usize count = container.subTracks.size();
            for (usize i = 0; i < count; ++i)
                if (container.subTracks[i].channel == channelId) {
                    wem::SubTrack track = container.subTracks[i];
                    track.channel = copy.id;
                    container.subTracks.push_back(std::move(track));
                }
        }
    }
    for (wem::TrackSet& set : document.models[model].trackSets)
        if (set.contains(channelId))
            set.channels.push_back(copy.id);
    return copy.id;
}

std::string FlipbookPath(const std::string& stem, u32 rows) {
    return stem + "_flipbook" + std::to_string(rows) + ".dds";
}

u32 FlipbookRows(const std::string& path) {
    const std::string lower = export_text::Lower(export_text::ForwardSlashes(path));
    const usize dot = lower.find_last_of('.');
    const usize mark = lower.rfind("_flipbook");
    if (dot == std::string::npos || mark == std::string::npos || mark + 9 >= dot ||
        lower.find('/', mark) != std::string::npos)
        return 0;
    u32 rows = 0;
    for (usize i = mark + 9; i < dot; ++i) {
        if (lower[i] < '0' || lower[i] > '9' || rows > 255)
            return 0;
        rows = rows * 10 + static_cast<u32>(lower[i] - '0');
    }
    return rows <= 255 ? rows : 0; // the game reads the grid as bytes
}

namespace {

template <class Material>
bool StateFlipbooks(Material& material) {
    bool stated = false;
    for (auto* slot : {&material.diffuseLayer, &material.decalLayer, &material.specularLayer, &material.glossLayer,
                       &material.emissiveLayer1, &material.emissiveLayer2, &material.environmentLayer,
                       &material.environmentMaskLayer, &material.alphaLayer1, &material.alphaLayer2,
                       &material.normalLayer, &material.heightLayer, &material.lightMapLayer,
                       &material.ambientOcclusionLayer, &material.normalBlend1MaskLayer,
                       &material.normalBlend2MaskLayer, &material.normalBlend1Layer, &material.normalBlend2Layer}) {
        if (!*slot)
            continue;
        const u32 rows = FlipbookRows(std::string((*slot)->texturePath.c_str()));
        if (rows == 0 || ((*slot)->flipbookRows == rows && (*slot)->flipbookColumns == 1))
            continue;
        (*slot)->flipbookRows = rows;
        (*slot)->flipbookColumns = 1;
        stated = true;
    }
    return stated;
}

} // namespace

void StateFlipbookLayers(::whiteout::m3::Model& model) {
    for (::whiteout::m3::StandardMaterial& material : model.standardMaterials)
        StateFlipbooks(material);
}

void StateFlipbookBlocks(wem::Document& document, wem::ProfileId profile) {
    for (wem::Model& model : document.models) {
        wem::ProfileMaterialSet* set = model.setFor(profile);
        if (set == nullptr)
            continue;
        for (wem::Material& material : set->materials) {
            const auto* block = std::get_if<wem::native::M3Material>(&material.Native());
            if (block == nullptr || !std::holds_alternative<wem::native::M3Standard>(block->body))
                continue;
            wem::native::M3Material stated = *block;
            if (StateFlipbooks(std::get<wem::native::M3Standard>(stated.body)))
                material.SetNativeAuthoritative(std::move(stated));
        }
    }
}

} // namespace whiteout::flakes

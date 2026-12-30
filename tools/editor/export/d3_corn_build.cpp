#include "d3_corn_build.h"

#include "baked_texture.h"
#include "d3_corn_sheet.h"
#include "d3_corn_writer.h"
#include "texture_bakes.h"
#include "texture_codec.h"
#include "texture_io.h"

#include "whiteout/flakes/content_provider.h"
#include "whiteout/flakes/util/path_utf8.h"

#if WDX_ENABLE_D3
#include "io/d3/d3_effect_resolver.h"
#include "io/d3/d3_model_adapter.h"
#include "io/d3/d3_particle_adapter.h"
#include "io/d3/d3_sno_cache.h"
#include "renderer/profiles/diablo3/d3_particle_shading.h"

#include <whiteout/sno/d3/native/types.h>
#endif

#include <whiteout/models/wem/anim/track_read.h>
#include <whiteout/models/wem/geometry/render_view.h>
#include <whiteout/models/wem/nodes/emitters.h>

#include <algorithm>
#include <array>
#include <cctype>
#include <cmath>
#include <cstring>
#include <functional>
#include <map>
#include <memory>
#include <optional>
#include <set>
#include <tuple>

namespace whiteout::flakes {

namespace wem = ::whiteout::models::wem;

#if WDX_ENABLE_D3

namespace {

namespace fs = std::filesystem;
namespace d3n = ::whiteout::sno::d3::native;
namespace pd3 = ::whiteout::flakes::renderer::particle::d3;
namespace tx = ::whiteout::textures;
namespace geom = ::whiteout::models::wem::geom;

constexpr u32 kNone = 0xFFFFFFFFu;
constexpr i32 kGroupActor = 1;
constexpr i32 kGroupEffectGroup = 14;
constexpr i32 kGroupParticle = 27;
constexpr i32 kGroupTextures = 44;
constexpr i32 kTriggerSpawn = 0;
constexpr i32 kTriggerAttached = 25;
constexpr i32 kTriggerPlayGroup = 16;
/// `ClipEvent::extra`'s mark that d3_anim packed it (trigger, group, kind,
/// chance a byte each).
constexpr u32 kTriggerPacked = 0x80u;
/// The MDX node name's limit.
constexpr std::size_t kMaxNodeName = 80;

bool IEquals(std::string_view a, std::string_view b) {
    return a.size() == b.size() && std::equal(a.begin(), a.end(), b.begin(), [](char x, char y) {
               return std::tolower(static_cast<unsigned char>(x)) == std::tolower(static_cast<unsigned char>(y));
           });
}

/// A place the staged document says to play something (§3).
struct Site {
    u32 model = 0;
    /// What it rides: its attach point, its emitter node, or the hardpoint a
    /// clip event names (`kInvalidNode`: the model's origin).
    u32 node = wem::kInvalidNode;
    /// The hardpoint as the event spells it.
    std::string hardpoint;
    i32 group = 0;
    i32 handle = -1;
    i32 trigger = kTriggerSpawn;
    /// The rest of the trigger (d3_anim's `WriteTriggerNatives`): the chance
    /// out of 255, the delays in ticks, the stop key, the driver override.
    i32 chance = 255;
    i32 delayTicks = 0;
    i32 delayRangeTicks = 0;
    u32 key = 0;
    bool driverOverride = false;
    f32 driverT = 1.0f;
    /// A clip event's clip and time; `kNone` for one that plays from the start.
    u32 clip = kNone;
    f32 time = 0.0f;
};

/// @p site's trigger details off the bag the import wrote them to.
void ReadTrigger(const wem::NativeBag& bag, Site& site) {
    site.delayTicks = static_cast<i32>(bag.value("d3DelayTicks", 0));
    site.delayRangeTicks = static_cast<i32>(bag.value("d3DelayRangeTicks", 0));
    site.key = static_cast<u32>(bag.value("d3Key", 0));
    site.driverOverride = bag.find("d3DriverT") != nullptr;
    site.driverT = wem::Milli(bag, "d3DriverT", 1.0f);
}

std::vector<Site> FindSites(const wem::Document& doc) {
    std::vector<Site> sites;
    for (u32 m = 0; m < doc.models.size(); ++m) {
        const wem::NodeTree& tree = doc.models[m].nodes;
        for (u32 n = 0; n < tree.size(); ++n) {
            const wem::Node& node = tree.nodes[n];
            if (node.removed)
                continue;
            Site site;
            site.model = m;
            site.node = n;
            if (const auto* attach = std::get_if<wem::AttachmentPayload>(&node.payload)) {
                const i32 group = static_cast<i32>(attach->asset.group);
                if (attach->asset.id == wem::AssetKey::kNoId ||
                    (group != kGroupParticle && group != kGroupEffectGroup))
                    continue;
                site.group = group;
                site.handle = static_cast<i32>(attach->asset.id);
                site.trigger = static_cast<i32>(
                    node.native.value("d3TriggerType", group == kGroupEffectGroup ? kTriggerPlayGroup : kTriggerSpawn));
                site.chance = static_cast<i32>(node.native.value("d3Chance", 255));
                ReadTrigger(node.native, site);
                if (node.parent < tree.size())
                    site.hardpoint = tree.nodes[node.parent].name;
                sites.push_back(std::move(site));
            } else if (node.kind == wem::NodeKind::ParticleEmitter) {
                const auto& particle = std::get<wem::ParticlePayload>(node.payload);
                if (particle.system.id == wem::AssetKey::kNoId ||
                    static_cast<i32>(particle.system.group) != kGroupParticle)
                    continue;
                site.group = kGroupParticle;
                site.handle = static_cast<i32>(particle.system.id);
                sites.push_back(std::move(site));
            }
        }
    }
    // The clip events: their trigger, group and chance ride `extra`.
    std::set<std::tuple<u32, u32, i32, i32, i32>> seen;
    for (u32 c = 0; c < doc.clips.size(); ++c) {
        const wem::Clip& clip = doc.clips[c];
        if (wem::IsGlobalLoop(clip) || clip.model >= doc.models.size())
            continue;
        for (const wem::ClipEvent& event : clip.events) {
            if ((event.extra & kTriggerPacked) == 0)
                continue;
            const i32 trigger = static_cast<i32>(event.extra & 0x7Fu);
            const i32 group = static_cast<i32>((event.extra >> 8) & 0xFFu);
            const u32 chance = (event.extra >> 24) & 0xFFu;
            if (chance == 0)
                continue;
            // A clip's actor spawn too: the import inlines only an actor's own.
            const bool spawn = (trigger == kTriggerSpawn || trigger == kTriggerAttached) &&
                               (group == kGroupParticle || group == kGroupActor);
            const bool play = trigger == kTriggerPlayGroup && group == kGroupEffectGroup;
            if (!spawn && !play && !io::d3::IsD3StopTrigger(trigger))
                continue;
            // One effect at one frame of one clip is one site, however often
            // the clip's permutations repeat it.
            const i32 ms = static_cast<i32>(event.time * 1000.0f);
            if (!seen.insert({c, event.node, static_cast<i32>(event.value), ms, trigger}).second)
                continue;
            Site site;
            site.model = clip.model;
            site.node = event.node < doc.models[clip.model].nodes.size() ? event.node : wem::kInvalidNode;
            site.hardpoint = event.name;
            site.group = group;
            site.handle = static_cast<i32>(event.value);
            site.trigger = trigger;
            site.chance = static_cast<i32>(chance);
            ReadTrigger(event.native, site);
            site.clip = c;
            site.time = event.time;
            sites.push_back(std::move(site));
        }
    }
    return sites;
}

/// A `.prt` as the effect draws it, built once per export.
struct System {
    std::shared_ptr<pd3::EmitterDesc> desc;
    D3CornSystem drawn;
    std::string refusal;
};

/// Which node of @p tree an expanded item rides: the site's own for "Don't
/// Override" (and the site's own hardpoint), the origin for the root
/// spellings, else the attach point of that name.
u32 TargetOf(const wem::NodeTree& tree, const Site& site, const std::string& name, bool& missing) {
    missing = false;
    if (name.empty() || IEquals(name, "Don't Override") || IEquals(name, site.hardpoint))
        return site.node;
    if (io::d3::IsD3RootHardpoint(name))
        return wem::kInvalidNode;
    for (u32 n = 0; n < tree.size(); ++n)
        if (tree.nodes[n].kind == wem::NodeKind::Attachment && IEquals(tree.nodes[n].name, name))
            return n;
    missing = true;
    return site.node;
}

/// A bone a model's surface is skinned to (§5.7): its slice `[from, from +
/// share)` of a surface emission, and the box its triangles fill about its
/// pivot, in the export's units.
struct SurfaceBone {
    u32 node = wem::kInvalidNode;
    f32 from = 0.0f;
    f32 share = 0.0f;
    Vector3f lo{0, 0, 0};
    Vector3f hi{0, 0, 0};
};

/// The bones @p model's drawn surface is skinned to, the heaviest
/// @p maxBones of them. The engine draws a sub-object uniformly, then a
/// triangle by area within it (`SampleEmitMeshPoint`); here a section is a
/// sub-object, and a triangle belongs to its first corner's heaviest bone.
std::vector<SurfaceBone> SurfaceBones(const wem::Model& model, std::size_t maxBones = 8) {
    struct Gather {
        f32 share = 0.0f;
        Vector3f lo{0, 0, 0};
        Vector3f hi{0, 0, 0};
        bool any = false;
    };
    std::map<u32, Gather> bones;
    std::vector<std::map<u32, f32>> sectionAreas;
    std::vector<std::pair<u32, std::array<Vector3f, 3>>> corners; // per triangle, its bone
    for (const wem::Mesh& mesh : model.meshes) {
        if (mesh.lodLevel != 0 && mesh.lodLevel != wem::kAllLods)
            continue;
        const geom::RenderMesh view = geom::BuildRenderMesh(mesh, geom::RenderMeshDesc::Standard());
        const std::vector<Vector3f> positions = view.vertices.getPositions();
        for (const geom::RenderRange& range : view.ranges) {
            const std::optional<u32> rigid =
                range.section < mesh.sections.size() ? mesh.sections[range.section].rigidNode : std::nullopt;
            std::map<u32, f32>& areas = sectionAreas.emplace_back();
            for (u32 i = range.firstIndex; i + 2 < range.firstIndex + range.indexCount; i += 3) {
                const u32 a = view.indices[i], b = view.indices[i + 1], c = view.indices[i + 2];
                if (a >= positions.size() || b >= positions.size() || c >= positions.size())
                    continue;
                u32 bone = rigid ? *rigid : wem::kInvalidNode;
                if (!rigid && a < view.vertexToWemVertex.size()) {
                    const u32 w = view.vertexToWemVertex[a];
                    if (w < mesh.skin.vertexCount() && !mesh.skin.forVertex(w).empty())
                        bone = mesh.skin.forVertex(w)[0].bone;
                }
                if (bone >= model.nodes.size())
                    continue;
                const Vector3f& p = positions[a];
                const Vector3f& q = positions[b];
                const Vector3f& r = positions[c];
                const Vector3f e0{q.x - p.x, q.y - p.y, q.z - p.z};
                const Vector3f e1{r.x - p.x, r.y - p.y, r.z - p.z};
                const Vector3f n{e0.y * e1.z - e0.z * e1.y, e0.z * e1.x - e0.x * e1.z, e0.x * e1.y - e0.y * e1.x};
                areas[bone] += 0.5f * std::sqrt(n.x * n.x + n.y * n.y + n.z * n.z);
                corners.push_back({bone, {p, q, r}});
            }
        }
    }
    std::erase_if(sectionAreas, [](const std::map<u32, f32>& areas) {
        f32 total = 0.0f;
        for (const auto& [bone, area] : areas)
            total += area;
        return !(total > 0.0f);
    });
    for (const std::map<u32, f32>& areas : sectionAreas) {
        f32 total = 0.0f;
        for (const auto& [bone, area] : areas)
            total += area;
        for (const auto& [bone, area] : areas)
            bones[bone].share += area / total / static_cast<f32>(sectionAreas.size());
    }
    for (const auto& [bone, tri] : corners) {
        Gather& g = bones[bone];
        for (const Vector3f& p : tri) {
            g.lo = g.any ? Vector3f{std::min(g.lo.x, p.x), std::min(g.lo.y, p.y), std::min(g.lo.z, p.z)} : p;
            g.hi = g.any ? Vector3f{std::max(g.hi.x, p.x), std::max(g.hi.y, p.y), std::max(g.hi.z, p.z)} : p;
            g.any = true;
        }
    }
    std::vector<SurfaceBone> out;
    for (const auto& [bone, g] : bones) {
        if (!(g.share > 0.0f))
            continue;
        const Vector3f& pivot = model.nodes.nodes[bone].pivot;
        out.push_back({bone, 0.0f, g.share, {g.lo.x - pivot.x, g.lo.y - pivot.y, g.lo.z - pivot.z},
                       {g.hi.x - pivot.x, g.hi.y - pivot.y, g.hi.z - pivot.z}});
    }
    std::sort(out.begin(), out.end(), [](const SurfaceBone& a, const SurfaceBone& b) { return a.share > b.share; });
    if (out.size() > maxBones)
        out.resize(maxBones);
    f32 total = 0.0f;
    for (const SurfaceBone& s : out)
        total += s.share;
    f32 from = 0.0f;
    for (SurfaceBone& s : out) {
        s.share /= total;
        s.from = from;
        from += s.share;
    }
    return out;
}

/// Choice @p choice of @p items down to the expansion's stand-in: its first
/// member of greatest weight.
void CollapseChoice(std::vector<io::d3::ResolvedEffect>& items, i32 choice) {
    i32 best = -1;
    i32 bestWeight = -1;
    for (const io::d3::ResolvedEffect& r : items) {
        if (r.choice == choice && r.choiceWeight > bestWeight) {
            best = r.choiceMember;
            bestWeight = r.choiceWeight;
        }
    }
    std::erase_if(items, [&](const io::d3::ResolvedEffect& r) { return r.choice == choice && r.choiceMember != best; });
    for (io::d3::ResolvedEffect& r : items)
        if (r.choice == choice)
            r.choice = -1;
}

std::string FileSafe(const std::string& name) {
    std::string out;
    for (const char c : name) {
        const unsigned char u = static_cast<unsigned char>(c);
        if (std::isalnum(u) != 0 && u < 0x80)
            out += static_cast<char>(std::tolower(u));
        else if (!out.empty() && out.back() != '_')
            out += '_';
    }
    while (!out.empty() && out.back() == '_')
        out.pop_back();
    return out;
}

/// The visibility of an actor a clip's effect group spawns (§13): shown from
/// @p from to @p to in its clip, hidden in every other.
void AddVisibility(wem::Document& doc, u32 model, u32 node, u32 siteClip, f32 from, f32 to) {
    wem::Model& m = doc.models[model];
    wem::AnimChannel channel;
    channel.id = m.animChannels.nextFreeId();
    channel.target.kind = wem::TrackTarget::Kind::Node;
    channel.target.node = node;
    channel.target.channel = wem::Channel::Visibility;
    channel.valueType = wem::geom::AttrType::F32;
    for (u32 c = 0; c < doc.clips.size(); ++c) {
        wem::Clip& clip = doc.clips[c];
        if (clip.model != model || wem::IsGlobalLoop(clip))
            continue;
        std::vector<f32> times{0.0f};
        std::vector<f32> values{0.0f};
        if (c == siteClip) {
            const f32 duration = std::max(clip.duration, 0.0f);
            const f32 shown = std::clamp(from, 0.0f, duration);
            if (shown > 0.0f) {
                times.push_back(shown);
                values.push_back(1.0f);
            } else {
                values[0] = 1.0f;
            }
            if (to < duration) {
                times.push_back(std::max(to, shown));
                values.push_back(0.0f);
            }
        }
        wem::SubTrack sub;
        sub.channel = channel.id;
        sub.interp = wem::Interpolation::Step;
        sub.times = times;
        sub.values.resize(values.size() * sizeof(f32));
        std::memcpy(sub.values.data(), values.data(), sub.values.size());
        if (clip.containers.empty())
            clip.containers.emplace_back();
        clip.containers[0].subTracks.push_back(std::move(sub));
    }
    m.animChannels.add(channel);
}

/// A clip's stop of the spawns that carry its key (§4).
struct ClipStop {
    u32 model = 0;
    u32 clip = kNone;
    f32 time = 0.0f;
    i32 type = 0;
    u32 key = 0;
};

/// The trigger lane of a clip site's node (§4): `-1` in every other sequence;
/// in its own `0` up to the event and a ramp `1 → 2` from it to the end, held
/// at @p stopValue from @p stopTime when a stop comes before the end.
void AddTriggerLane(wem::Document& doc, u32 model, u32 node, u32 siteClip, f32 time, f32 stopTime = -1.0f,
                    f32 stopValue = 0.0f) {
    wem::Model& m = doc.models[model];
    wem::AnimChannel channel;
    channel.id = m.animChannels.nextFreeId();
    channel.target.kind = wem::TrackTarget::Kind::Node;
    channel.target.node = node;
    channel.target.channel = wem::Channel::EmitterProperty;
    channel.target.sub = wem::EmitterPropertySub(static_cast<u32>(wem::Wc3CornProperty::EmissionRate));
    channel.valueType = wem::geom::AttrType::F32;
    for (u32 c = 0; c < doc.clips.size(); ++c) {
        wem::Clip& clip = doc.clips[c];
        if (clip.model != model || wem::IsGlobalLoop(clip))
            continue;
        std::vector<f32> times;
        std::vector<f32> values;
        if (c == siteClip) {
            const f32 duration = std::max(clip.duration, 0.0f);
            const f32 at = std::clamp(time, 0.0f, duration);
            if (at > 0.0f) {
                const f32 step = std::min(0.001f, at * 0.5f);
                times = {0.0f, at - step, at};
                values = {0.0f, 0.0f, 1.0f};
            } else {
                times = {0.0f};
                values = {1.0f};
            }
            const auto ramp = [&](f32 t) { return 1.0f + (t - at) / std::max(duration, 0.0001f); };
            if (stopTime > at && stopTime < duration) {
                const f32 step = std::min(0.001f, (stopTime - at) * 0.5f);
                times.push_back(stopTime - step);
                values.push_back(ramp(stopTime - step));
                times.push_back(stopTime);
                values.push_back(stopValue);
                times.push_back(duration);
                values.push_back(stopValue);
            } else if (duration > at) {
                times.push_back(duration);
                values.push_back(ramp(duration));
            }
        } else {
            times = {0.0f};
            values = {-1.0f};
        }
        wem::SubTrack sub;
        sub.channel = channel.id;
        sub.interp = wem::Interpolation::Linear;
        sub.times = times;
        sub.values.resize(values.size() * sizeof(f32));
        std::memcpy(sub.values.data(), values.data(), sub.values.size());
        if (clip.containers.empty())
            clip.containers.emplace_back();
        clip.containers[0].subTracks.push_back(std::move(sub));
    }
    m.animChannels.add(channel);
}

} // namespace

void CrossD3EffectsToCorn(wem::Document& staged, const CornBuildContext& context, io::IContentProvider& provider,
                          f32 rescale, std::string_view look, std::vector<D3ChildActor>* children,
                          wem::Diagnostics& diagnostics) {
    const std::vector<Site> sites = FindSites(staged);
    if (sites.empty())
        return;

    io::D3SnoCache cache(&provider);
    const std::string fxFolder = context.modelStem + "_fx";
    const f32 simScale = rescale / 100.0f;

    // Decoded textures, each once.
    std::map<i32, std::optional<tx::Texture>> decoded;
    const D3CornTextureFetch fetch = [&](i32 sno) -> const tx::Texture* {
        auto [it, fresh] = decoded.try_emplace(sno);
        if (fresh) {
            wem::TextureRef ref;
            ref.key = wem::TextureSnoId{static_cast<u32>(kGroupTextures), static_cast<u32>(sno)};
            it->second = DecodeRgba8(provider, ref);
        }
        return it->second ? &*it->second : nullptr;
    };

    // An actor's own `.mdx` beside the model, exported after it (§13), as the
    // effects and the model name it.
    const auto childActor = [&](i32 sno, const std::string& name, bool facing) {
        const std::string file = context.modelStem + "_" + FileSafe(name) + ".mdx";
        const auto known =
            std::find_if(children->begin(), children->end(), [&](const D3ChildActor& c) { return c.sno == sno; });
        if (known == children->end())
            children->push_back({sno, name, file, facing});
        else
            known->facesCamera = known->facesCamera && facing;
        return file;
    };

    // Every `.prt` once: its desc, its material resolved and baked, the sheet
    // written beside the effects; or, where its particles are actors, the
    // actor's model.
    std::map<i32, System> systems;
    // The sheets written, by file: another system's may be one of them, dimmed.
    std::vector<std::pair<std::string, tx::Texture>> sheets;
    const auto systemOf = [&](i32 sno) -> System& {
        auto [it, fresh] = systems.try_emplace(sno);
        System& s = it->second;
        if (!fresh)
            return s;
        const std::shared_ptr<const d3n::Particle> prt = cache.Particle(sno);
        if (!prt) {
            s.refusal = "it did not load";
            return s;
        }
        s.desc = io::d3::BuildD3EmitterDesc(*prt, sno, &cache);
        s.drawn.desc = s.desc;
        if (s.desc->SpawnsChildActors()) {
            const std::string actorName = cache.NameOf(s.desc->snoActor);
            if (children != nullptr && !actorName.empty())
                s.drawn.actorModel = childActor(s.desc->snoActor, actorName,
                                                s.desc->renderMode == pd3::PrtRenderMode::CameraGated);
            s.refusal = D3CornRefusal(s.drawn);
            return s;
        }
        renderer::profiles::diablo3::D3ResolveParticleMaterial(*prt, &cache, s.desc->d3mat);
        D3CornSheetBake bake = BakeD3CornSheet(s.desc->d3mat, fetch);
        s.drawn.sheet = std::move(bake.sheet);
        s.refusal = D3CornRefusal(s.drawn);
        if (!s.refusal.empty() || !bake.pixels)
            return s;
        for (const auto& [path, pixels] : sheets)
            if (const std::optional<f32> gain = D3CornSheetGain(pixels, *bake.pixels)) {
                s.drawn.texturePath = path;
                s.drawn.sheet.colourGain *= *gain;
                return s;
            }
        const std::string file = "d3_" + std::to_string(sno) + ".dds";
        s.drawn.texturePath = fxFolder + "/" + file;
        sheets.emplace_back(s.drawn.texturePath, *bake.pixels);
        if (context.writeTexture) {
            const EncodedTexture made = EncodeBaked(BakedTexture(
                std::move(*bake.pixels), tx::PixelFormat::BC3,
                {tx::TextureKind::Diffuse, tx::TextureKind::TransparencyMask, false}));
            if (!made || !WriteFileCreatingDirs(context.outputDir / fxFolder / io::FsPathFromUtf8(file), made.bytes))
                diagnostics.warn(wem::DiagCode::TextureUnresolved,
                                 "the sheet of Diablo III particle system " + std::to_string(sno) + " was not written");
        }
        return s;
    };

    // One effect per (site, the node its items ride, their stop key): a stop
    // bends one node's lane, so what it ends shares a node.
    struct Effect {
        u32 model = 0;
        u32 node = wem::kInvalidNode;
        u32 clip = kNone;
        f32 time = 0.0f;
        u32 key = 0;
        /// Trigger 0's spawns, which a stop of their key finds; 25's it does not.
        bool tracked = false;
        D3CornEffect effect;
        std::map<i32, u32> systemIndex;
        std::string name;
    };
    std::vector<Effect> effects;
    std::vector<ClipStop> stops;
    // An actor a group spawns, waiting for its attachment (§13): on which node,
    // shown from when to when in which clip.
    struct ChildAttach {
        u32 model = 0;
        u32 node = wem::kInvalidNode;
        u32 clip = kNone;
        f32 from = 0.0f;
        f32 to = 1.0e9f;
        u32 key = 0;
        bool tracked = false;
        std::string file;
        std::string name;
    };
    std::vector<ChildAttach> childAttaches;
    std::set<std::string> notes;
    u32 refused = 0;
    u32 actors = 0;
    const std::string generatedFolder = context.writeTexture ? fxFolder : std::string();

    const auto systemSlot = [&](Effect& e, i32 sno) {
        auto [slot, added] = e.systemIndex.try_emplace(sno, static_cast<u32>(e.effect.systems.size()));
        if (added)
            e.effect.systems.push_back(systemOf(sno).drawn);
        return slot->second;
    };
    // A `.prt`'s own events (§5.6): each spawn of a drawable system is a child
    // launch of the one whose message starts it, its owner the system (3000,
    // 3002) or each of its particles (3500, 3501).
    // A system split over its surface's bones starts its own system-owned
    // children from one of its launches only (@p systemMessages).
    std::function<void(Effect&, u32, i32, int, std::vector<i32>&, bool)> addChildren =
        [&](Effect& e, u32 parent, i32 sno, int depth, std::vector<i32>& path, bool systemMessages) {
            const std::string owner = "Diablo III particle system " + std::to_string(sno) + ": ";
            for (const pd3::PrtEvent& ev : systemOf(sno).desc->events) {
                if (io::d3::IsD3StopTrigger(ev.triggerType)) {
                    notes.insert(owner + "the stops among its own events are not written");
                    continue;
                }
                if (ev.snoParticle < 0)
                    continue;
                const bool bySystem = ev.message == pd3::kPrtMsgSpawned || ev.message == pd3::kPrtMsgStopping;
                const bool byParticle = ev.message == pd3::kPrtMsgParticleBorn || ev.message == pd3::kPrtMsgParticleDied;
                if (!bySystem && !byParticle) {
                    notes.insert(owner + "what its release starts is not written");
                    continue;
                }
                if (bySystem && !systemMessages)
                    continue;
                // A weather particle fires no events (`Emitter::Retire`).
                if (byParticle && systemOf(sno).desc->systemType == pd3::SystemType::Weather)
                    continue;
                // A delayed 3501 never spawns: its owner is gone when it is due.
                // Nothing stops a clip-less effect, so its 3002 never comes.
                if ((ev.message == pd3::kPrtMsgParticleDied && ev.delay > 0.0f) ||
                    (ev.message == pd3::kPrtMsgStopping && !e.effect.laned))
                    continue;
                if (depth >= 3 || std::find(path.begin(), path.end(), ev.snoParticle) != path.end()) {
                    notes.insert(owner + "its events nest too deep; the deepest are not written");
                    continue;
                }
                const System& child = systemOf(ev.snoParticle);
                if (!child.refusal.empty()) {
                    ++refused;
                    notes.insert("Diablo III particle system " + std::to_string(ev.snoParticle) +
                                 " is not written: " + child.refusal);
                    continue;
                }
                D3CornLaunch launch;
                launch.system = systemSlot(e, ev.snoParticle);
                launch.delay = ev.delay;
                launch.parent = static_cast<i32>(parent);
                launch.message = ev.message;
                // A particle's child stays where it was born; a system's rides
                // what its owner rides unless it was placed and left.
                launch.detached = byParticle || ev.triggerType == kTriggerAttached ||
                                  e.effect.launches[parent].detached;
                launch.ownerStep = byParticle && !ev.driverOverride;
                launch.driverT = ev.driverOverride ? ev.driverT : 0.0f;
                e.effect.launches.push_back(launch);
                const u32 index = static_cast<u32>(e.effect.launches.size() - 1);
                path.push_back(ev.snoParticle);
                addChildren(e, index, ev.snoParticle, depth + 1, path, true);
                path.pop_back();
            }
        };
    // Each model's surface, by the bones it is skinned to, once.
    std::map<u32, std::vector<SurfaceBone>> surfaces;
    const auto surfaceOf = [&](u32 model) -> const std::vector<SurfaceBone>& {
        auto [it, fresh] = surfaces.try_emplace(model);
        if (fresh)
            it->second = SurfaceBones(staged.models[model]);
        return it->second;
    };

    for (const Site& site : sites) {
        d3n::TriggerEvent event{};
        event.eTriggerType = site.trigger;
        event.tPayload.eSnoGroup = site.group;
        event.tPayload.dwNameHandle = site.handle;
        event.tConditions.nChance = site.chance;
        event.tConditions.tmDelayMin = site.delayTicks;
        event.tConditions.tmDelayRange = site.delayRangeTicks;
        event.dwUnknown34 = static_cast<i32>(site.key);
        event.dwUnknown170 = site.driverOverride ? 1 : 0;
        event.flUnknown174 = site.driverT;
        event.tHardpoint0.szName = site.hardpoint;
        std::vector<io::d3::ResolvedEffect> items;
        io::d3::ExpandD3TriggerEvent(event, cache, look, items, true);

        const wem::NodeTree& tree = staged.models[site.model].nodes;
        // A choice is drawn in one effect, so its members must ride one node;
        // one that spreads over two takes the stand-in, its heaviest member.
        {
            std::map<i32, std::set<u32>> nodesOf;
            for (const io::d3::ResolvedEffect& item : items) {
                bool missing = false;
                if (item.choice < 0)
                    continue;
                nodesOf[item.choice].insert(TargetOf(tree, site, item.hardpoint, missing));
                // A surface's system rides several bones, and an actor is an
                // attachment, which shows on its keys and not on a draw.
                if ((item.kind == io::d3::ResolvedEffect::Kind::Particle && systemOf(item.sno).desc &&
                     systemOf(item.sno).desc->SamplesModelSurface()) ||
                    item.kind == io::d3::ResolvedEffect::Kind::Actor)
                    nodesOf[item.choice].insert(wem::kInvalidNode - 1);
            }
            for (const auto& [choice, nodes] : nodesOf) {
                if (nodes.size() < 2)
                    continue;
                notes.insert("a weighted effect group spreads over two hardpoints; its heaviest item always plays");
                CollapseChoice(items, choice);
            }
        }

        std::map<std::tuple<u32, u32, bool>, std::size_t> byNode;
        for (const io::d3::ResolvedEffect& item : items) {
            if (item.kind == io::d3::ResolvedEffect::Kind::Actor) {
                // Its own `.mdx` beside the model, played by an attachment on
                // its hardpoint (§13).
                const std::string actorName = cache.NameOf(item.sno);
                if (children == nullptr || actorName.empty()) {
                    ++actors;
                    continue;
                }
                const std::string file = childActor(item.sno, actorName, false);
                if (item.chance < 0.999f)
                    notes.insert("the actor '" + actorName + "' always shows; its chance is not rolled");
                bool missing = false;
                ChildAttach a;
                a.model = site.model;
                a.node = TargetOf(tree, site, item.hardpoint, missing);
                a.clip = site.clip;
                a.from = site.time + static_cast<f32>(item.tmDelayMin) / 60.0f;
                // Trigger 0 rides the hardpoint until its clip ends or a stop of
                // its key; 25 is left in the world for its duration.
                a.tracked = item.triggerType == kTriggerSpawn;
                if (!a.tracked && item.tmDuration > 0)
                    a.to = a.from + static_cast<f32>(item.tmDuration) / 60.0f;
                a.key = item.key;
                a.file = file;
                a.name = actorName;
                childAttaches.push_back(std::move(a));
                continue;
            }
            if (item.kind == io::d3::ResolvedEffect::Kind::Stop) {
                if (site.clip != kNone)
                    stops.push_back({site.model, site.clip, site.time + static_cast<f32>(item.tmDelayMin) / 60.0f,
                                     item.triggerType, item.key});
                continue;
            }
            if (item.kind != io::d3::ResolvedEffect::Kind::Particle)
                continue;
            System& system = systemOf(item.sno);
            if (!system.refusal.empty()) {
                ++refused;
                notes.insert("Diablo III particle system " + std::to_string(item.sno) + " is not written: " +
                             system.refusal);
                continue;
            }
            // Where it plays: its hardpoint, or for one that samples the model's
            // surface each bone that surface is skinned to, its share of the
            // emission from the box of its triangles (§5.7).
            std::vector<std::pair<u32, const SurfaceBone*>> targets;
            if (system.desc->SamplesModelSurface()) {
                for (const SurfaceBone& bone : surfaceOf(site.model))
                    targets.emplace_back(bone.node, &bone);
            }
            if (targets.empty()) {
                bool missing = false;
                targets.emplace_back(TargetOf(tree, site, item.hardpoint, missing), nullptr);
                if (missing)
                    notes.insert("hardpoint '" + item.hardpoint + "' is not in the model; its effects play at '" +
                                 site.hardpoint + "'");
            }
            const bool tracked = item.triggerType == kTriggerSpawn;
            for (std::size_t t = 0; t < targets.size(); ++t) {
                const u32 node = targets[t].first;
                const SurfaceBone* bone = targets[t].second;
                auto [where, fresh] = byNode.try_emplace({node, item.key, tracked}, effects.size());
                if (fresh) {
                    Effect& e = effects.emplace_back();
                    e.model = site.model;
                    e.node = node;
                    e.clip = site.clip;
                    e.time = site.time;
                    e.key = item.key;
                    e.tracked = tracked;
                    e.effect.laned = site.clip != kNone;
                    e.effect.simScale = simScale;
                    e.effect.generatedFolder = generatedFolder;
                    e.name = node < tree.size() ? tree.nodes[node].name : std::string("origin");
                }
                Effect& e = effects[where->second];
                D3CornLaunch launch;
                launch.system = systemSlot(e, item.sno);
                launch.delay = static_cast<f32>(item.tmDelayMin) / 60.0f;
                launch.delaySpread = static_cast<f32>(std::max(0, item.tmDelayRange)) / 60.0f;
                launch.chance = item.chance;
                launch.detached = item.triggerType == kTriggerAttached;
                launch.driverT = item.driverT;
                launch.choice = item.choice;
                launch.member = item.choiceMember;
                launch.weight = item.choiceWeight;
                if (bone != nullptr) {
                    launch.surface = true;
                    launch.shareFrom = bone->from;
                    launch.share = bone->share;
                    launch.surfaceLo = bone->lo;
                    launch.surfaceHi = bone->hi;
                }
                e.effect.launches.push_back(launch);
                std::vector<i32> path{item.sno};
                addChildren(e, static_cast<u32>(e.effect.launches.size() - 1), item.sno, 1, path, t == 0);
            }
        }
    }
    if (actors != 0)
        notes.insert(std::to_string(actors) + " actor(s) an effect group spawns are not written");

    // The actors, each an attachment naming its own `.mdx`, on its hardpoint
    // and about its pivot; a clip's shows for its window (§13).
    for (std::size_t i = 0; i < childAttaches.size(); ++i) {
        const ChildAttach& a = childAttaches[i];
        wem::NodeTree& tree = staged.models[a.model].nodes;
        wem::Node node;
        node.name = ("D3ACT_" + FileSafe(a.name) + "_" + std::to_string(i)).substr(0, kMaxNodeName);
        node.kind = wem::NodeKind::Attachment;
        node.resetPayloadForKind();
        std::get<wem::AttachmentPayload>(node.payload).asset.path = a.file;
        node.parent = a.node;
        if (a.node < tree.size())
            node.pivot = tree.nodes[a.node].pivot;
        const u32 index = tree.add(std::move(node));
        if (a.clip == kNone)
            continue;
        f32 to = a.to;
        for (const ClipStop& s : stops)
            if (a.tracked && s.model == a.model && s.clip == a.clip && s.key == a.key && s.time > a.from)
                to = std::min(to, s.time);
        AddVisibility(staged, a.model, index, a.clip, a.from, to);
    }

    // The draw order (§5.5). Diablo III sorts systems by their depth, which
    // ties for the ones a node starts, and leaves those in the order they
    // started; the game sorts PopcornFX draws by DrawOrder and then by their
    // bounds' depth (`SortViewDrawCalls`). So each takes its rank among the
    // systems its node starts in its clip.
    std::map<std::tuple<u32, u32, u32>, u32> nextRank;
    for (Effect& e : effects)
        for (D3CornLaunch& launch : e.effect.launches)
            launch.drawOrder = nextRank[{e.model, e.node, e.clip}]++;

    // The bundles, one per distinct text.
    std::vector<CfxBundle> bundles;
    std::vector<u32> bundleOf(effects.size(), kNone);
    std::set<std::string> names;
    for (std::size_t i = 0; i < effects.size(); ++i) {
        D3CornBundleText text = WriteD3CornBundle(effects[i].effect);
        for (const D3CornSystem& system : effects[i].effect.systems)
            for (const std::string& note : text.notes)
                notes.insert("Diablo III particle system " + std::to_string(system.desc->snoId) + ": " + note);
        const u64 hash = ContentHash(text.files);
        for (u32 b = 0; b < bundles.size(); ++b)
            if (bundles[b].contentHash == hash)
                bundleOf[i] = b;
        if (bundleOf[i] != kNone)
            continue;
        CfxBundle bundle;
        const std::string base = "d3_" + FileSafe(effects[i].name) + "_" +
                                 std::to_string(effects[i].effect.systems.front().desc->snoId);
        bundle.name = base;
        for (u32 k = 2; names.count(bundle.name) != 0; ++k)
            bundle.name = base + "_" + std::to_string(k);
        names.insert(bundle.name);
        bundle.files = std::move(text.files);
        bundle.generated = text.generated;
        bundle.contentHash = hash;
        bundleOf[i] = static_cast<u32>(bundles.size());
        bundles.push_back(std::move(bundle));
    }
    for (const std::string& note : notes)
        diagnostics.info(wem::DiagCode::LossyKindConversion, note);
    if (bundles.empty())
        return;

    const CornEffects built =
        BuildCornEffects(bundles, D3CfxLibrary(), context,
                         {"no Diablo III effect is written", "its Diablo III effect is not written"}, diagnostics);

    // The nodes: on the hardpoint, about its pivot (staging made every node's
    // frame turn about its pivot), the trigger lane for a clip's.
    u32 placed = 0;
    for (std::size_t i = 0; i < effects.size(); ++i) {
        const Effect& e = effects[i];
        const std::optional<CornEffectUse>& use = built.uses[bundleOf[i]];
        if (!use)
            continue;
        wem::NodeTree& tree = staged.models[e.model].nodes;
        wem::Node node;
        node.name = ("D3FX_" + e.name + "_" + std::to_string(placed)).substr(0, kMaxNodeName);
        node.kind = wem::NodeKind::Wc3CornEmitter;
        node.resetPayloadForKind();
        auto& corn = std::get<wem::Wc3CornEmitterPayload>(node.payload);
        PlayCornEffect(corn, *use);
        node.parent = e.node;
        if (e.node < tree.size())
            node.pivot = tree.nodes[e.node].pivot;
        const u32 index = tree.add(std::move(node));
        if (e.effect.laned) {
            // The first stop of its key after its event in its clip: 7 at once,
            // 1 and 26 wound down (the pool's `Stop`).
            const ClipStop* first = nullptr;
            for (const ClipStop& s : stops)
                if (e.tracked && s.model == e.model && s.clip == e.clip && s.key == e.key && s.time > e.time &&
                    (first == nullptr || s.time < first->time))
                    first = &s;
            if (first != nullptr)
                AddTriggerLane(staged, e.model, index, e.clip, e.time, first->time,
                               first->type == io::d3::kD3TriggerStopNow ? -1.0f : 0.5f);
            else
                AddTriggerLane(staged, e.model, index, e.clip, e.time);
        }
        HoldCornColour(staged, e.model, index, use->lane);
        ++placed;
    }
    diagnostics.info(wem::DiagCode::LossyKindConversion,
                     std::to_string(sites.size()) + " Diablo III effect site(s): " + std::to_string(placed) +
                         " PopcornFX node(s) over " + std::to_string(built.built) + " effect(s)" +
                         (built.files < built.built ? " in " + std::to_string(built.files) + " file(s)" : "") + "; " +
                         std::to_string(refused) + " system(s) not written (" + CornSyrupName() + ")");
}

void ForEachD3ChildActor(io::IContentProvider& provider, const std::vector<D3ChildActor>& children,
                         const std::function<void(const D3ChildActor&, renderer::model::IModelSource&)>& exportOne,
                         wem::Diagnostics& diagnostics) {
    io::D3SnoCache cache(&provider);
    for (const D3ChildActor& child : children) {
        const auto actor = io::D3ModelAdapter::LoadActorBySno(child.sno, cache, /*lazyClips=*/false);
        if (!actor) {
            diagnostics.warn(wem::DiagCode::AssetUnresolved,
                             "the actor '" + child.name + "' an effect group spawns did not load; '" + child.file +
                                 "' is not written");
            continue;
        }
        exportOne(child, *actor);
    }
}

#else

void CrossD3EffectsToCorn(wem::Document&, const CornBuildContext&, io::IContentProvider&, f32, std::string_view,
                          std::vector<D3ChildActor>*, wem::Diagnostics& diagnostics) {
    diagnostics.info(wem::DiagCode::LossyKindConversion, "this build reads no Diablo III effects");
}

void ForEachD3ChildActor(io::IContentProvider&, const std::vector<D3ChildActor>&,
                         const std::function<void(const D3ChildActor&, renderer::model::IModelSource&)>&,
                         wem::Diagnostics&) {}

#endif

} // namespace whiteout::flakes

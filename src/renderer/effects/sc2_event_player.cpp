#include "renderer/effects/sc2_event_player.h"

#include "renderer/assets/asset_manager.h"
#include "renderer/model/actor_manager.h"
#include "renderer/model/model_instance.h"
#include "renderer/model/model_loader.h"
#include "renderer/render_service.h"
#include "renderer/scene_manager.h"
#include "whiteout/flakes/event_data.h"
#include "whiteout/flakes/sound_emitter.h"

#if WDX_ENABLE_M3
#include "renderer/profiles/sc2_heroes/sc2_event_data.h"
#include "renderer/profiles/sc2_heroes/sc2_light_rig.h"
#include "renderer/profiles/sc2_heroes/sc2_model_catalog.h"
#endif

#include <algorithm>
#include <cctype>
#include <cmath>
#include <cstdio>
#include <optional>

namespace whiteout::flakes::renderer::effects {

using model::EventObjectConfig;

namespace {

bool StartsWithAnyCase(std::string_view name, std::string_view word) {
    return name.size() >= word.size() &&
           std::equal(word.begin(), word.end(), name.begin(), [](char a, char b) {
               return std::tolower(static_cast<unsigned char>(a)) == std::tolower(static_cast<unsigned char>(b));
           });
}

} // namespace

void Sc2EventPlayer::Fire(u32 actor, const EventObjectConfig& cfg, const Matrix44f& world, i32 nowMs,
                          ISoundEmitter* sounds) {
    using Control = assets::AssetManager::VideoControl;
    if (cfg.name == "Evt_Sound") {
        if (sounds && !cfg.id.empty())
            PlaySound(cfg.id, world, *sounds);
    } else if (cfg.name == "Evt_Splat") {
        // Empty names nothing; the game asks whether the file is there first.
        if (!cfg.id.empty())
            Spawn(actor, "Assets/Splats/" + cfg.id, world, nowMs);
    } else if (cfg.name == "Evt_Spawn") {
        if (!cfg.id.empty())
            Spawn(actor, cfg.id, world, nowMs);
    } else if (cfg.name == "Evt_MoviePause") {
        rs_.Assets().ControlVideos(cfg.id, Control::Pause);
    } else if (cfg.name == "Evt_MoviePlay") {
        rs_.Assets().ControlVideos(cfg.id, Control::Play);
    } else if (cfg.name == "Evt_MovieRestart") {
        rs_.Assets().ControlVideos(cfg.id, Control::Restart);
    }
}

void Sc2EventPlayer::PlaySound(const std::string& id, const Matrix44f& world, ISoundEmitter& sounds) {
#if WDX_ENABLE_M3
    // The catalog's index read keeps the sounds; built here if no model or
    // prewarm has built it yet, as a spawn would.
    const profiles::sc2_heroes::Sc2EventData* data = rs_.Loader().Sc2Catalog().Events();
    if (!data) {
        ReportOnce("the game's sounds (no GameData to read)");
        return;
    }
    // The game the model's rigs are lit by first; an id only the other has, from it.
    const usize game = rs_.Loader().Sc2LightRigs().Heroes() ? 1 : 0;
    std::optional<io::Sc2SoundInfo> sound = data->sounds[game].Resolve(id);
    if (!sound)
        sound = data->sounds[1 - game].Resolve(id);
    if (!sound) {
        ReportOnce("sound " + id);
        return;
    }
    // Select is Shuffle by default: any of the files, each with its own volume.
    const io::Sc2SoundFile& file =
        sound->files[std::uniform_int_distribution<usize>(0, sound->files.size() - 1)(rng_)];
    io::SndEntry entry;
    entry.filePaths = {file.path};
    entry.volume = std::pow(10.0f, (sound->volumeDb + file.volumeDb) / 20.0f);
    sounds.Play(entry, {world.data[3][0], world.data[3][1], world.data[3][2]});
#else
    (void)id;
    (void)world;
    (void)sounds;
#endif
}

void Sc2EventPlayer::Spawn(u32 parent, const std::string& path, const Matrix44f& world, i32 nowMs) {
    model::Actor* owner = rs_.Scene().Actors().Find(parent);
    if (!owner)
        return;
    model::Actor* child = rs_.Loader().SpawnSc2EventModel(*owner, path, world);
    if (!child) {
        ReportOnce("model " + path);
        return;
    }
    Spawned s;
    s.parent = parent;
    s.handle = child->handle;
    const std::vector<model::SequenceInfo> seqs = child->animation.Sequences();
    i32 start = nowMs;
    for (const char* name : {"Birth", "Stand", "Death"}) {
        for (usize i = 0; i < seqs.size(); ++i) {
            if (!StartsWithAnyCase(seqs[i].name, name))
                continue;
            const i32 length = std::max(seqs[i].endMs - seqs[i].startMs, 1);
            s.parts.push_back({static_cast<i32>(i), start, length});
            start += length;
            break;
        }
    }
    // A model named none of the three plays its first animation once.
    if (s.parts.empty())
        s.parts.push_back({0, nowMs, seqs.empty() ? 1000 : std::max(seqs[0].endMs - seqs[0].startMs, 1)});
    child->animation.SetActiveSequenceIndex(s.parts[0].sequence);
    child->animation.SetBirthTimeMs(s.parts[0].startMs);
    spawned_.push_back(std::move(s));
}

void Sc2EventPlayer::Tick(i32 nowMs) {
    for (auto it = spawned_.begin(); it != spawned_.end();) {
        model::Actor* child = rs_.Scene().Actors().Find(it->handle);
        if (!child) { // its parent took it with it
            it = spawned_.erase(it);
            continue;
        }
        usize at = it->at;
        while (at < it->parts.size() && nowMs >= it->parts[at].startMs + it->parts[at].lengthMs)
            ++at;
        if (at >= it->parts.size()) {
            rs_.Loader().DestroyActor(it->handle);
            it = spawned_.erase(it);
            continue;
        }
        if (at != it->at) {
            it->at = at;
            child->animation.SetActiveSequenceIndex(it->parts[at].sequence);
            child->animation.SetBirthTimeMs(it->parts[at].startMs);
        }
        ++it;
    }
}

void Sc2EventPlayer::RemoveSpawnsOf(u32 parentActor) {
    for (auto it = spawned_.begin(); it != spawned_.end();) {
        if (it->parent != parentActor) {
            ++it;
            continue;
        }
        rs_.Loader().DestroyActor(it->handle);
        it = spawned_.erase(it);
    }
}

void Sc2EventPlayer::Clear() {
    for (const Spawned& s : spawned_)
        rs_.Loader().DestroyActor(s.handle);
    spawned_.clear();
}

void Sc2EventPlayer::ReportOnce(const std::string& what) {
    if (reported_.insert(what).second)
        std::fprintf(stderr, "[sc2 events] nothing to play for %s\n", what.c_str());
}

} // namespace whiteout::flakes::renderer::effects

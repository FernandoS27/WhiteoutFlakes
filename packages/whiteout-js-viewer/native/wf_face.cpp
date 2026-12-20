// Browser host for the shared FrostFace player. JS resolves and fetches bytes.
#include "wf_web_internal.h"

#include "whiteout/flakes/sound_emitter.h"
#include "whiteout/flakes/event_data.h"

#include <emscripten/emscripten.h>
#include <frostface/wfd/document.h>

#include <cctype>
#include <set>

using namespace whiteout::flakes;
using wf_web::WfRenderer;

namespace {

std::string FaceKey(std::string_view path) {
    std::string key(path);
    for (char& c : key)
        c = c == '\\' ? '/' : static_cast<char>(std::tolower(static_cast<unsigned char>(c)));
    constexpr std::string_view ingame = ".animset_ingame";
    if (key.ends_with(ingame))
        key.resize(key.size() - 7);
    return key;
}

EM_JS(double, CallFaceVoice, (u32 id, const char* method, int value), {
    const voices = Module.wfFaceVoices;
    const voice = voices?.get(id);
    if (!voice) return 0;
    const command = UTF8ToString(method);
    if (command === 'dispose') {
        voice.stop();
        voices.delete(id);
        return 0;
    }
    return voice[command](value) ?? 0;
});

class WebFaceVoice final : public renderer::IVoice {
public:
    explicit WebFaceVoice(u32 id) : id_(id) {}
    ~WebFaceVoice() override { CallFaceVoice(id_, "dispose", 0); }
    void Start() override { CallFaceVoice(id_, "start", 0); }
    void Pause() override { CallFaceVoice(id_, "pause", 0); }
    void Resume() override { CallFaceVoice(id_, "resume", 0); }
    void Stop() override { CallFaceVoice(id_, "stop", 0); }
    f64 Position() const override { return CallFaceVoice(id_, "position", 0); }
    f64 Length() const override { return CallFaceVoice(id_, "length", 0); }
    bool Ended() const override { return CallFaceVoice(id_, "ended", 0) != 0; }
    void SetMuted(bool muted) override { CallFaceVoice(id_, "mute", muted); }

private:
    u32 id_;
};

} // namespace

namespace wf_web {

void TickFaces(WfRenderer* h, float dt) {
    const auto playback = h->renderer.Playback();
    for (auto it = h->faces.begin(); it != h->faces.end();) {
        auto actor = h->renderer.Actor(it->first);
        if (!actor.IsValid()) {
            it = h->faces.erase(it);
            continue;
        }
        if (it->second->player.Playing()) {
            face::ActorViewTarget target(actor);
            it->second->player.Tick(dt, playback.IsPaused(),
                                    playback.GetTimeScale() * actor.PlaybackSpeed(), target);
        }
        ++it;
    }
}

} // namespace wf_web

extern "C" {

EMSCRIPTEN_KEEPALIVE
const char* wf_face_rig_candidate(WfRenderer* h, u32 actorId, int index) {
    const std::string path = h->renderer.Actor(actorId).FaceRigPath();
    if (path.empty() || index < 0)
        return "";
    auto candidates = face::Warcraft3RigCandidates(path);
    if (static_cast<usize>(index) >= candidates.size())
        return "";
    h->faceCandidate = std::move(candidates[index]);
    return h->faceCandidate.c_str();
}

EMSCRIPTEN_KEEPALIVE
const char* wf_face_dialogue_sets(WfRenderer* h) {
    std::set<std::string> paths;
    for (const auto& row : io::ListDialogueRows())
        paths.insert(row.set);
    h->faceCandidate.clear();
    for (const auto& path : paths) {
        h->faceCandidate += path;
        h->faceCandidate += '\n';
    }
    return h->faceCandidate.c_str();
}

EMSCRIPTEN_KEEPALIVE
const char* wf_face_rig_name(WfRenderer* h, u32 actorId) {
    const auto it = h->faces.find(actorId);
    h->faceCandidate = it == h->faces.end() ? "" : it->second->player.Rig()->RigName();
    return h->faceCandidate.c_str();
}

EMSCRIPTEN_KEEPALIVE
int wf_face_load(WfRenderer* h, u32 actorId, const char* rigPath, const u8* rigBytes, u32 rigSize,
                 const char* setPath, const u8* setBytes, u32 setSize) {
    auto actor = h->renderer.Actor(actorId);
    auto& error = wf_web::g_lastError;
    error.clear();
    if (!actor.IsValid()) {
        error = "The model instance is gone";
        return -1;
    }
    auto rig = face::ReadFaceRig(rigPath, {rigBytes, rigSize}, &error);
    if (!rig)
        return -1;
    auto loaded = std::make_unique<wf_web::ActorFace>();
    if (setSize) {
        loaded->set = face::ReadFaceDocument(setPath, {setBytes, setSize}, &error);
        if (!loaded->set)
            return -1;
        const std::string key = FaceKey(setPath);
        std::vector<io::DialogueRow> rows;
        if (key.ends_with(".animset")) {
            for (auto& row : io::ListDialogueRows())
                if (FaceKey(row.set) == key)
                    rows.push_back(std::move(row));
        }
        for (const auto& group : loaded->set->groups) {
            for (const auto& line : group.lines) {
                bool listed = false;
                for (const auto& row : rows) {
                    if (FaceKey(row.group) == FaceKey(group.name) && FaceKey(row.line) == FaceKey(line.name)) {
                        loaded->lines.push_back({row.label, group.name, line.name, setPath, row.voice});
                        listed = true;
                    }
                }
                if (!listed)
                    loaded->lines.push_back({line.name, group.name, line.name, setPath, line.audio});
            }
        }
    } else {
        for (const auto& set : rig->ownSets)
            loaded->lines.insert(loaded->lines.end(), set.lines.begin(), set.lines.end());
    }
    face::ActorViewTarget target(actor);
    if (!loaded->player.Bind(std::move(rig), target)) {
        error = "Face rig does not bind to this model";
        return -1;
    }
    if (const auto old = h->faces.find(actorId); old != h->faces.end())
        old->second->player.Clear(target);
    const int count = static_cast<int>(loaded->lines.size());
    h->faces.insert_or_assign(actorId, std::move(loaded));
    return count;
}

EMSCRIPTEN_KEEPALIVE
const char* wf_face_line(WfRenderer* h, u32 actorId, u32 index, int field) {
    const auto it = h->faces.find(actorId);
    if (it == h->faces.end() || index >= it->second->lines.size())
        return "";
    const auto& line = it->second->lines[index];
    if (field == 2)
        return line.voice.c_str();
    if (field == 3)
        return line.label.c_str();
    return field == 1 ? line.group.c_str() : line.line.c_str();
}

EMSCRIPTEN_KEEPALIVE
int wf_face_play(WfRenderer* h, u32 actorId, u32 index, u32 voiceId) {
    const auto it = h->faces.find(actorId);
    auto actor = h->renderer.Actor(actorId);
    if (!actor.IsValid() || it == h->faces.end() || index >= it->second->lines.size())
        return 0;
    face::ActorViewTarget target(actor);
    auto& face = *it->second;
    std::unique_ptr<renderer::IVoice> voice;
    if (voiceId)
        voice = std::make_unique<WebFaceVoice>(voiceId);
    return face.player.Play(face.lines[index], face.set, std::move(voice), false, target);
}

EMSCRIPTEN_KEEPALIVE
void wf_face_stop(WfRenderer* h, u32 actorId) {
    const auto it = h->faces.find(actorId);
    if (it != h->faces.end())
        it->second->player.Stop();
}

} // extern "C"

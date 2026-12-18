#include "features/face_preview.h"

#include "audio_decode.h"
#include "documents/document.h"
#include "documents/document_manager.h"
#include "documents/playback_controller.h"
#include "face/face_actor.h"
#include "face/face_library.h"
#include "features/face_files.h"
#include "features/sc2_animation_files.h"
#include "io/file_content_provider.h"
#include "io/load_task.h"
#include "io/storage/storage_paths.h"
#include "renderer/model/model_instance.h"
#include "renderer/render_service.h"
#include "renderer/scene_manager.h"
#include "settings_ini.h"
#include "whiteout/flakes/content_provider.h"
#include "whiteout/flakes/event_data.h"
#include "whiteout/flakes/sound_emitter.h"
#include "whiteout/flakes/util/path_utf8.h"

#include <algorithm>
#include <cctype>
#include <chrono>
#include <fstream>
#include <future>
#include <iterator>
#include <optional>
#include <system_error>

namespace whiteout::flakes {

namespace {

namespace model = renderer::model;
using face::FaceGame;

constexpr std::string_view kIndexTaskTitle = "Finding facial animation lines";

bool SameNoCase(std::string_view a, std::string_view b) {
    return a.size() == b.size() && std::equal(a.begin(), a.end(), b.begin(), [](char x, char y) {
               return std::tolower(static_cast<unsigned char>(x)) == std::tolower(static_cast<unsigned char>(y));
           });
}

/// The game whose face files a model reads, by its format.
std::optional<FaceGame> GameOf(const std::filesystem::path& model) {
    const std::string ext = io::PathToUtf8(model.extension());
    if (SameNoCase(ext, ".mdx") || SameNoCase(ext, ".mdl"))
        return FaceGame::Warcraft3;
    if (SameNoCase(ext, ".m3"))
        return FaceGame::StarCraft2;
    return std::nullopt;
}

std::string FileName(std::string_view path) {
    const usize slash = path.find_last_of("/\\");
    return std::string(slash == std::string_view::npos ? path : path.substr(slash + 1));
}

std::string WithExtension(std::string_view path, std::string_view ext) {
    const usize slash = path.find_last_of("/\\");
    const usize dot = path.rfind('.');
    const bool has = dot != std::string_view::npos && (slash == std::string_view::npos || dot > slash);
    return std::string(path.substr(0, has ? dot : path.size())) + std::string(ext);
}

std::vector<u8> ReadLoose(const std::filesystem::path& path) {
    std::error_code ec;
    if (!std::filesystem::is_regular_file(path, ec))
        return {};
    std::ifstream in(path, std::ios::binary);
    return in ? std::vector<u8>(std::istreambuf_iterator<char>(in), std::istreambuf_iterator<char>())
              : std::vector<u8>{};
}

/// What an index was built from: a different install or build reads as stale.
/// Empty for a storage this cannot name, which is then indexed every session.
std::string StampOf(FaceGame game, io::IContentProvider* provider) {
    auto* files = dynamic_cast<io::FileContentProvider*>(provider);
    if (!files)
        return {};
    std::string stamp = game == FaceGame::Warcraft3 ? "warcraft3" : "starcraft2";
    stamp += '|' + std::to_string(static_cast<u32>(files->Game())) + '|' + files->CascProductCode();
    std::vector<std::string> roots = files->OpenCascRoots();
    if (roots.empty())
        roots.push_back(files->InstallPath());
    for (const std::string& root : roots) {
        stamp += '|' + root;
        std::error_code ec;
        const auto when = std::filesystem::last_write_time(io::FsPathFromUtf8(root) / ".build.info", ec);
        if (!ec)
            stamp += '@' + std::to_string(when.time_since_epoch().count());
    }
    return stamp;
}

/// The language a storage's voices are in (`enUS`); empty when it is no
/// install this can read that from.
std::string SpeechLocaleOf(io::IContentProvider* provider) {
    auto* files = dynamic_cast<io::FileContentProvider*>(provider);
    if (!files)
        return {};
    const std::vector<std::string> roots = files->OpenCascRoots();
    return io::CascSpeechLocale(roots.empty() ? files->InstallPath() : roots.front(), files->CascProductCode());
}

std::filesystem::path IndexFile(FaceGame game) {
    return SettingsIniPath().parent_path() / "face" /
           (game == FaceGame::Warcraft3 ? "warcraft3-lines.txt" : "starcraft2-lines.txt");
}

/// The renderer's own actor, as FaceActor drives a model.
class ViewerFaceTarget final : public face::IFaceTarget {
public:
    explicit ViewerFaceTarget(model::Actor& actor) : actor_(actor) {}

    i32 FindNode(std::string_view name) const override {
        if (!actor_.render.skeleton)
            return -1;
        const auto& names = actor_.render.skeleton->nodeNames;
        for (usize i = 0; i < names.size(); ++i)
            if (names[i] == name)
                return static_cast<i32>(i);
        return -1;
    }
    i32 FindSequence(std::string_view name) const override {
        if (name.empty() || !actor_.animation.HasSource())
            return -1;
        const auto sequences = actor_.animation.Sequences();
        for (usize i = 0; i < sequences.size(); ++i)
            if (face::SameSequenceName(sequences[i].name, name))
                return static_cast<i32>(i);
        return -1;
    }
    u32 Play(i32 sequence, f32 weight) override {
        if (!actor_.animation.HasSource())
            return 0;
        renderer::animation::PlayDesc d;
        d.sequence = sequence;
        d.weight = weight;
        d.loop = true;
        d.blendInMs = 0;
        d.blendOutMs = -1;
        // Its handle is held here, and only this stops it.
        d.persistent = true;
        return actor_.animation.Playlist().Play(d, actor_.cursor.actorTimeMs);
    }
    void Retune(u32 play, f32 weight) override {
        actor_.animation.Playlist().Retune(play, weight, 1.0f, true);
    }
    void Stop(u32 play, bool fade) override {
        actor_.animation.Playlist().Stop(play, fade ? -1 : 0, actor_.cursor.actorTimeMs);
    }
    void SetPose(const FacePose& pose) override {
        // Assigned, so a pose set every frame reuses its storage.
        if (actor_.facePose)
            *actor_.facePose = pose;
        else
            actor_.facePose = pose;
    }
    void ClearPose() override {
        actor_.facePose.reset();
    }

private:
    model::Actor& actor_;
};

class FacePreviewImpl final : public FacePreview {
public:
    FacePreviewImpl(renderer::RenderService& service, io::LoadTaskRunner& tasks, DocumentManager& documents,
                    PlaybackController& playback, Sc2AnimationFiles* sc2)
        : service_(service), tasks_(tasks), documents_(documents), playback_(playback), sc2_(sc2) {}

    // At shutdown, when the scenes may already be gone: the voice alone.
    ~FacePreviewImpl() override {
        pending_.reset();
        face_.Release();
    }

    Status Current() const override {
        Status s = status_;
        s.indexing = rig_ && IndexOf(rig_->game) && IndexOf(rig_->game)->building;
        if (s.stage == Stage::Indexing || s.indexing) {
            const io::ProgressSnapshot snap = tasks_.Poll();
            if (snap.title == kIndexTaskTitle && !snap.indeterminate) {
                s.fraction = snap.fraction;
                s.fractionKnown = true;
            }
        }
        return s;
    }

    const std::vector<std::string>& LineLabels() const override {
        return labels_;
    }
    i32 Selected() const override {
        return selected_;
    }
    void Select(i32 line) override {
        if (line >= 0 && line < static_cast<i32>(lines_.size()))
            selected_ = line;
    }

    bool Play() override {
        error_.clear();
        model::Actor* actor = BoundActor();
        if (!actor || !rig_ || selected_ < 0 || selected_ >= static_cast<i32>(lines_.size()))
            return false;
        const face::FaceLine& line = lines_[static_cast<usize>(selected_)];
        io::IContentProvider* provider = Provider();

        std::shared_ptr<const frostface::wfd::Document> set;
        if (!line.set.empty()) {
            // Lines of one set are often played one after another.
            if (setPath_ != line.set || !set_) {
                set_ = provider ? face::ReadSet(*provider, rig_->game, line.set) : nullptr;
                setPath_ = line.set;
            }
            if (!set_) {
                error_ = line.set + ": not found";
                return false;
            }
            set = set_;
        }

        pending_.reset();
        std::vector<u8> bytes = ReadVoice(line, provider);
        if (bytes.empty()) {
            ViewerFaceTarget target(*actor);
            if (!face_.Play(line, std::move(set), nullptr, authoredSync_, target)) {
                error_ = line.label + ": not in its set";
                return false;
            }
            return true;
        }
        // Decoded off the frame: a long line is seconds of samples.
        Pending p;
        p.line = line;
        p.set = std::move(set);
        p.authored = authoredSync_;
        p.voice = std::async(std::launch::async, [&sound = service_.Sound(), bytes = std::move(bytes)] {
            return sound.OpenVoice(bytes);
        });
        pending_ = std::move(p);
        return true;
    }

    void Stop() override {
        pending_.reset();
        face_.Stop();
    }
    bool Playing() const override {
        return face_.Playing() || pending_.has_value();
    }
    const std::string& LastError() const override {
        return error_;
    }

    bool Muted() const override {
        return face_.Muted();
    }
    void SetMuted(bool muted) override {
        face_.SetMuted(muted);
    }
    bool HasAuthoredSync() const override {
        return rig_ && rig_->authored != nullptr;
    }
    bool AuthoredSync() const override {
        return authoredSync_;
    }
    void SetAuthoredSync(bool on) override {
        authoredSync_ = on;
    }

    bool OpenWfd(const std::filesystem::path& path) override {
        error_.clear();
        if (!BoundActor())
            return false;
        std::string why;
        std::shared_ptr<const face::FaceRigFile> rig = face::ReadWfdRig(path, &why);
        if (!rig) {
            error_ = io::PathToUtf8(path.filename()) + ": " + why;
            return false;
        }
        wfd_ = std::move(rig);
        wfdFolder_ = path.parent_path();
        wfdKey_ = key_;
        rebind_ = true;
        return true;
    }

    bool CanOpenWfd() const override {
        const model::Actor* actor = BoundActor();
        return actor && actor->render.skeleton && !actor->render.skeleton->nodeNames.empty();
    }

    std::shared_ptr<const face::FaceRigFile> BoundRig() const override {
        return rig_;
    }

    void Tick(f32 dt) override {
        Document* doc = documents_.Active();
        model::Actor* actor = doc ? playback_.FocusActor() : nullptr;
        const Key key = actor ? Key{doc->scene, doc->state.focusActor, actor} : Key{};
        if (!(key == key_) || rebind_) {
            Unbind();
            key_ = key;
            rebind_ = false;
            if (actor)
                Bind(*doc, *actor);
        }
        if (!actor || !rig_)
            return;
        ViewerFaceTarget target(*actor);
        if (pending_ && pending_->voice.wait_for(std::chrono::seconds(0)) == std::future_status::ready) {
            Pending p = std::move(*pending_);
            pending_.reset();
            if (!face_.Play(p.line, std::move(p.set), p.voice.get(), p.authored, target))
                error_ = p.line.label + ": not in its set";
        }
        const renderer::SceneManager& scene = service_.SceneAt(doc->scene);
        face_.Tick(dt, scene.IsPaused(), scene.GetTimeScale(), target);
    }

private:
    struct Key {
        renderer::SceneId scene = 0;
        u32 actor = 0;
        const model::Actor* at = nullptr;
        bool operator==(const Key&) const = default;
    };

    struct GameIndex {
        std::shared_ptr<const face::LineIndex> index;
        std::string stamp;
        bool building = false;
    };

    struct Pending {
        face::FaceLine line;
        std::shared_ptr<const frostface::wfd::Document> set;
        bool authored = false;
        std::future<std::unique_ptr<renderer::IVoice>> voice;
    };

    const GameIndex* IndexOf(FaceGame game) const {
        return game == FaceGame::Wfd ? nullptr : &indexes_[game == FaceGame::Warcraft3 ? 0 : 1];
    }
    GameIndex& IndexFor(FaceGame game) {
        return indexes_[game == FaceGame::Warcraft3 ? 0 : 1];
    }

    /// The bound actor, while it is still the one bound.
    model::Actor* BoundActor() const {
        if (!key_.at)
            return nullptr;
        model::Actor* actor = service_.SceneAt(key_.scene).Actors().Find(key_.actor);
        return actor == key_.at ? actor : nullptr;
    }

    io::IContentProvider* Provider() const {
        if (const Document* doc = documents_.Active(); doc && doc->scene == key_.scene && doc->provider)
            return doc->provider.get();
        return service_.SceneAt(key_.scene).ActiveContentProvider();
    }

    void Unbind() {
        pending_.reset();
        if (model::Actor* actor = BoundActor()) {
            ViewerFaceTarget target(*actor);
            face_.Clear(target);
        } else {
            face_.Release();
        }
        rig_.reset();
        lines_.clear();
        labels_.clear();
        selected_ = 0;
        set_.reset();
        setPath_.clear();
        status_ = {};
        error_.clear();
        game_.reset();
    }

    void Bind(const Document& doc, model::Actor& actor) {
        // A WFD opened on another actor is that actor's alone.
        if (wfd_ && !(wfdKey_ == key_))
            wfd_.reset();
        std::shared_ptr<const face::FaceRigFile> rig;
        if (wfd_) {
            rig = wfd_;
        } else {
            game_ = GameOf(doc.state.modelPath);
            const std::string named = actor.render.skeleton ? actor.render.skeleton->faceRig : std::string();
            // A `.wem` of Warcraft III's names its actor as an `.mdx` does.
            if (!game_ && !named.empty())
                game_ = FaceGame::Warcraft3;
            std::string why;
            // A WFD the model names, or one beside it under its name, which
            // wins over a catalog's face: this program's own, saved for it.
            if (face::IsWfdPath(named) || named.empty())
                rig = BesideWfd(doc, named, &why);
            io::IContentProvider* provider = Provider();
            if (!rig && why.empty()) {
                if (!game_ || !provider)
                    return;
                if (*game_ == FaceGame::Warcraft3) {
                    if (named.empty())
                        return;
                    const auto candidates = face::Warcraft3RigCandidates(named);
                    rig = face::ReadRig(*provider, FaceGame::Warcraft3, candidates, &why);
                    if (!rig && why.empty())
                        why = named + ": not found";
                } else {
                    bool waiting = false;
                    rig = ReadSc2Rig(doc, *provider, &why, &waiting);
                    if (waiting) {
                        status_.stage = Stage::Indexing;
                        return;
                    }
                }
            }
            if (!rig) {
                if (!why.empty()) {
                    status_.stage = Stage::Failed;
                    status_.detail = why;
                }
                return;
            }
        }

        ViewerFaceTarget target(actor);
        status_.rig = rig->path;
        if (!face_.Bind(rig, target)) {
            status_.stage = Stage::Failed;
            status_.detail = JoinMissing();
            return;
        }
        rig_ = std::move(rig);
        status_.stage = Stage::Ready;
        status_.detail = JoinMissing();
        if (rig_->game != FaceGame::Wfd)
            EnsureIndex(rig_->game);
        FillLines();
    }

    /// The WFD @p named beside the model, or with none the model's own name's
    /// `.wfd` or `.wfd.json` there. Null with @p why empty for none.
    std::shared_ptr<const face::FaceRigFile> BesideWfd(const Document& doc, const std::string& named,
                                                       std::string* why) {
        const std::filesystem::path folder = FaceFolderOf(doc.state);
        std::vector<std::filesystem::path> tries;
        if (!named.empty()) {
            tries.push_back(folder / io::FsPathFromUtf8(named));
        } else if (!folder.empty()) {
            const std::string stem = FaceStemOf(doc.state);
            tries = {folder / io::FsPathFromUtf8(stem + ".wfd"), folder / io::FsPathFromUtf8(stem + ".wfd.json")};
        }
        for (const std::filesystem::path& path : tries) {
            std::error_code ec;
            if (folder.empty() || !std::filesystem::is_regular_file(path, ec))
                continue;
            std::shared_ptr<const face::FaceRigFile> rig = face::ReadWfdRig(path, why);
            if (rig)
                wfdFolder_ = path.parent_path();
            else
                *why = io::PathToUtf8(path.filename()) + ": " + *why;
            return rig;
        }
        if (!named.empty())
            *why = named + ": not found";
        return nullptr;
    }

    /// StarCraft II: the catalog's `FacialController` in the model's own mod,
    /// else the model's name there, else the `.fxa` beside the model. One in
    /// another mod is found by its file name in the index, and @p waiting says
    /// the index is needed first. Null with @p why empty for no face.
    std::shared_ptr<const face::FaceRigFile> ReadSc2Rig(const Document& doc, io::IContentProvider& provider,
                                                        std::string* why, bool* waiting) {
        const std::string model = io::PathToUtf8(doc.state.modelPath);
        const std::string facial = sc2_ ? sc2_->FacialController() : std::string();
        std::vector<std::string> tries = face::StarCraft2RigCandidates(model, facial, SpeechLocaleOf(&provider));
        // Only a model the catalog gives a face is worth indexing the storage for.
        const bool named = !facial.empty();
        tries.push_back(WithExtension(model, ".fxa"));
        if (auto rig = face::ReadRig(provider, FaceGame::StarCraft2, tries, why); rig || !why->empty() || !named)
            return rig;
        const GameIndex& g = IndexFor(FaceGame::StarCraft2);
        if (!g.index || g.stamp != StampOf(FaceGame::StarCraft2, &provider)) {
            EnsureIndex(FaceGame::StarCraft2);
            *waiting = true;
            return nullptr;
        }
        std::vector<std::string> found;
        for (const std::string& path : tries)
            if (std::string stored = g.index->RigFileNamed(FileName(path)); !stored.empty())
                found.push_back(std::move(stored));
        auto rig = face::ReadRig(provider, FaceGame::StarCraft2, found, why);
        if (!rig && why->empty())
            *why = facial + ": not found";
        return rig;
    }

    std::string JoinMissing() const {
        std::string out;
        for (const std::string& bone : face_.MissingBones())
            out += (out.empty() ? "" : ", ") + bone;
        return out;
    }

    void FillLines() {
        lines_.clear();
        labels_.clear();
        if (!rig_)
            return;
        const GameIndex* g = IndexOf(rig_->game);
        const face::LineIndex* index = g ? g->index.get() : nullptr;
        if (index)
            lines_ = index->LinesFor(rig_->RigName());
        for (face::FaceLine line : rig_->ownLines) {
            // StarCraft II speaks a rig's own line from its sound data.
            if (line.voice.empty() && index)
                line.voice = index->VoiceOf(line.line);
            lines_.push_back(std::move(line));
        }
        labels_.reserve(lines_.size());
        for (const face::FaceLine& line : lines_)
            labels_.push_back(line.label.empty() ? line.group + " / " + line.line : line.label);
        selected_ = std::clamp(selected_, 0, (std::max)(static_cast<i32>(lines_.size()) - 1, 0));
    }

    /// The game's line index: kept, read from disk, or built in a task.
    void EnsureIndex(FaceGame game) {
        io::IContentProvider* provider = Provider();
        if (!provider)
            return;
        GameIndex& g = IndexFor(game);
        const std::string stamp = StampOf(game, provider);
        if (g.building || (g.index && g.stamp == stamp))
            return;
        const std::filesystem::path file = IndexFile(game);
        if (!stamp.empty()) {
            face::LineIndex loaded;
            if (face::LineIndex::Load(file, stamp, loaded)) {
                g.index = std::make_shared<const face::LineIndex>(std::move(loaded));
                g.stamp = stamp;
                return;
            }
        }
        g.building = true;
        auto built = std::make_shared<face::LineIndex>();
        const io::TaskId task = tasks_.Run(
            std::string(kIndexTaskTitle),
            [game, provider, built, file, stamp, locale = SpeechLocaleOf(provider)](io::ProgressMonitor& m) {
                m.Begin(kIndexTaskTitle);
                const face::LineIndex::Progress progress = [&m](usize done, usize total) {
                    if (total)
                        m.SetProgress(static_cast<f64>(done), static_cast<f64>(total));
                };
                const face::LineIndex::Cancelled cancelled = [&m] { return m.Cancelled(); };
                if (game == FaceGame::Warcraft3) {
                    // The dialogue tables name every set and its voices.
                    io::LoadEventDataFiles(provider);
                    *built = face::LineIndex::BuildWarcraft3(*provider, cancelled, progress);
                } else {
                    *built = face::LineIndex::BuildStarCraft2(*provider, locale, cancelled, progress);
                }
                if (!m.Cancelled() && !stamp.empty())
                    built->Save(file, stamp);
                return io::TaskResult::Ok();
            },
            [this, game, built, stamp](const io::TaskOutcome& out) {
                GameIndex& g = IndexFor(game);
                g.building = false;
                if (out.cancelled)
                    return;
                g.index = built;
                g.stamp = stamp;
                // A rig that waited on it binds now; one bound lists its lines.
                if (status_.stage == Stage::Indexing)
                    rebind_ = true;
                else if (rig_ && rig_->game == game)
                    FillLines();
            },
            /*cancellable=*/true,
            // NOT modal: the face's own group reports it, and the model plays meanwhile.
            /*modal=*/false);
        // A document from the Storage Explorer is that provider's only owner.
        if (const Document* doc = documents_.Active(); doc && doc->provider.get() == provider)
            tasks_.Hold(task, doc->provider);
    }

    std::vector<u8> ReadVoice(const face::FaceLine& line, io::IContentProvider* provider) const {
        if (line.voice.empty())
            return {};
        if (rig_->game == FaceGame::Wfd) {
            // Beside the document, as its author has it.
            std::vector<u8> bytes = ReadLoose(wfdFolder_ / io::FsPathFromUtf8(line.voice));
            if (bytes.empty())
                bytes = ReadLoose(io::FsPathFromUtf8(line.voice));
            if (!bytes.empty() || !provider)
                return bytes;
        }
        if (!provider)
            return {};
        // Warcraft III names a sound the way its sound tables do: every art
        // tier's extension, as the game would.
        const std::vector<std::string> candidates = rig_->game == FaceGame::StarCraft2
                                                        ? std::vector<std::string>{line.voice}
                                                        : tools::SoundPathCandidates(line.voice);
        for (const std::string& path : candidates)
            if (std::optional<std::vector<u8>> bytes = provider->ReadFile(path); bytes && !bytes->empty())
                return std::move(*bytes);
        return {};
    }

    renderer::RenderService& service_;
    io::LoadTaskRunner& tasks_;
    DocumentManager& documents_;
    PlaybackController& playback_;
    Sc2AnimationFiles* sc2_;

    face::FaceActor face_;
    std::shared_ptr<const face::FaceRigFile> rig_;
    std::optional<FaceGame> game_;
    Key key_;
    bool rebind_ = false;
    Status status_;
    std::vector<face::FaceLine> lines_;
    std::vector<std::string> labels_;
    i32 selected_ = 0;
    std::string error_;
    bool authoredSync_ = false;

    std::shared_ptr<const frostface::wfd::Document> set_;
    std::string setPath_;
    std::optional<Pending> pending_;

    std::shared_ptr<const face::FaceRigFile> wfd_;
    std::filesystem::path wfdFolder_;
    Key wfdKey_;

    GameIndex indexes_[2];
};

} // namespace

std::unique_ptr<FacePreview> MakeFacePreview(renderer::RenderService& service, io::LoadTaskRunner& tasks,
                                             DocumentManager& documents, PlaybackController& playback,
                                             Sc2AnimationFiles* sc2) {
    return std::make_unique<FacePreviewImpl>(service, tasks, documents, playback, sc2);
}

} // namespace whiteout::flakes

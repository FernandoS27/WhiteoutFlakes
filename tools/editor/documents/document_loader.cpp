#include "documents/document_loader.h"

#include "documents/d4_wardrobe_state.h"
#include "documents/document_manager.h"
#include "documents/model_formats.h"
#include "documents/playback_controller.h"
#include "edit/conform.h"
#include "edit/edit_scope.h"
#include "edit/portrait.h"
#include "localization.h"
#include "session/storage_session.h"
#include "thumbnail_framing.h"

#include "io/file_content_provider.h"
#include "io/load_task.h"
#include "io/storage/storage_paths.h"
#include "io/wem/interchange_import.h"
#include "io/wem/wem_import.h"
#include "io/wem/wem_profiles.h"
#include "renderer/effects/splat_service.h"
#include "renderer/model/corn_effect_source.h"
#include "renderer/model/model_instance.h"
#include "renderer/model/model_loader.h"
#include "renderer/render_service.h"
#include "renderer/scene_manager.h"
#include "whiteout/flakes/event_data.h"
#include "whiteout/flakes/util/path_utf8.h"
#if WDX_ENABLE_D4
#include "io/d4/d4_asset_cache.h"
#include "io/d4/d4_player.h"
#endif
#if WDX_ENABLE_OVERWATCH
#include "io/ow/ow_asset_cache.h"
#include "io/ow/ow_names.h"
#include "io/ow/ow_paths.h"
#endif

#include <whiteout/models/mdx/mdx.h>
#include <whiteout/models/wem/retarget.h>

#include <cstdio>
#include <exception>
#include <filesystem>

namespace whiteout::flakes {

namespace fs = std::filesystem;

namespace {

/// @p state shows the file at @p path now, in @p scene. The destructable picked
/// for the last file's textures, and its blight, were for that one, and whether
/// it is a portrait is a matter of the file's name.
void NamePath(DocumentState& state, renderer::SceneManager& scene, const fs::path& path) {
    if (state.modelPath != path) {
        scene.SetReplaceableRow({});
        scene.SetBlighted(false);
    }
    scene.SetPortrait(edit::IsPortraitModel(path));
    state.modelPath = path;
}

/// The game of a `.m3` @p provider reads out of a storage. Heroes and StarCraft
/// II write one format at overlapping versions, so it is the game of the
/// install it came out of (P8). `Count` for one no install holds.
::whiteout::models::wem::ProfileId GameOfStoredM3(const io::IContentProvider* provider, const std::string& path) {
    using ::whiteout::models::wem::ProfileId;
    const auto* files = dynamic_cast<const io::FileContentProvider*>(provider);
    if (!files || files->Game() != ProductId::Sc2 || io::GetLowerExtension(path) != ".m3")
        return ProfileId::Count;
    const std::string root = files->RootOf(path);
    if (root.empty())
        return ProfileId::Count;
    return files->IsHeroesRoot(root) ? ProfileId::Heroes : ProfileId::Sc2;
}

} // namespace

namespace model = renderer::model;
using ::whiteout::models::wem::ProfileId;

DocumentLoader::DocumentLoader(renderer::RenderService& service, DocumentManager& documents,
                               PlaybackController& playback, StorageSession& session,
                               io::LoadTaskRunner& tasks)
    : service_(service), documents_(documents), playback_(playback), session_(session), tasks_(tasks) {}

bool DocumentLoader::LoadModel(const fs::path& path, std::shared_ptr<const io::D4PlayerDesc> d4Outfit) {
    // A standalone effect has no animation list; File > Open and the CLI both
    // accept one transparently.
    if (IsModelKind(path, ModelKind::Effect))
        return LoadEffect(path);

    // A path with no file behind it may still be a storage-internal one — the
    // CLI names `units/human/footman/footman.mdx` and the shared provider's game
    // storage resolves it. The open itself is the probe: the spawn fails cleanly
    // when nothing resolves, and only then is "file not found" the truth.
    const bool onDisk = fs::exists(path);

    // A `.wem` with nobody to ask: the CLI and a drop both reach here with no
    // dialog in front of them, so the document's own default profile answers —
    // settled before the document opens (see OpenWemAs).
    const ModelFormat* format = FindModelFormat(path);
    if (onDisk && format && IsInterchangeKind(format->kind) && !pendingWemDocument_)
        return OpenWemAs(path, nullptr, ProfileId::Count);

    pendingD4Outfit_ = std::move(d4Outfit);
    const bool opened = OpenDocument(path, /*effect=*/false);
    pendingD4Outfit_.reset();
    if (opened)
        return true;
    if (!onDisk)
        std::fprintf(stderr, "[viewer] file not found: %s\n", io::PathToUtf8(path).c_str());
    return false;
}

bool DocumentLoader::OpenModelAsync(const fs::path& path) {
    if (!fs::exists(path)) {
        std::fprintf(stderr, "[viewer] file not found: %s\n", io::PathToUtf8(path).c_str());
        return false;
    }
    // An interchange file opens as a profile, and nobody here picked one: the
    // document's own answers, as in LoadModel. Opened without one, the scene
    // took no profile's render mode — SD — under the Reforged set it drew.
    const ModelFormat* format = FindModelFormat(path);
    if (format && IsInterchangeKind(format->kind)) {
        ReadWemDocumentAsync(path, [this, path](std::shared_ptr<io::WemDocument> document) {
            if (document)
                OpenWemWhenReady(path, std::move(document), ProfileId::Count);
        });
        return true;
    }
    const bool effect = IsModelKind(path, ModelKind::Effect);

    // The game FIRST: which storage this load needs is decided by the file, so
    // asking about the slot before this would ask about the wrong one.
    session_.FollowModelGame(path, pendingWemProfile_);
    const auto provider = session_.SharedProvider();
    if (!session_.WouldWait(provider))
        return OpenDocument(path, effect);

    session_.PrepareAsync(provider, [this, path, effect] {
        // Opened, failed or cancelled, the document opens either way: a model
        // that needs no storage still loads, and one that does reports its own
        // miss rather than being silently dropped.
        OpenDocument(path, effect);
    });
    return true;
}

bool DocumentLoader::LoadEffect(const fs::path& path) {
    if (!fs::exists(path)) {
        // A game's storage path (a Diablo II Resurrected `.particles` the CLI
        // names): its game's storage reads it, as a model's does.
        const ModelFormat* format = FindModelFormat(path);
        if (format && format->game != ProductId::Wc3 && format->game != ProductId::Neutral) {
            session_.FollowModelGame(path, pendingWemProfile_);
            return OpenStorageDocument(io::PathToUtf8(path), true, session_.SharedProvider());
        }
        std::fprintf(stderr, "[viewer] file not found: %s\n", io::PathToUtf8(path).c_str());
        return false;
    }
    return OpenDocument(path, /*effect=*/true);
}

void DocumentLoader::QueueInitialOpen(const fs::path& path) {
    pendingInitialOpens_.push_back(path);
}

void DocumentLoader::OpenNextQueued(bool tasksBusy) {
    // One per frame and only while nothing else loads, so each gets its own bar
    // instead of racing the one before it.
    if (pendingInitialOpens_.empty() || tasksBusy)
        return;
    const fs::path next = pendingInitialOpens_.front();
    pendingInitialOpens_.erase(pendingInitialOpens_.begin());
    OpenModelAsync(next);
}

// ---- WEM interchange ----------------------------------------------------------------

namespace {

namespace wem = ::whiteout::models::wem;

/// An FBX, OBJ or glTF states its rig with explicit binds, which the editor
/// does not edit (edit_scope.h). Restated once here, as the profile its
/// `Generic` set is drawn as, the tab holds the skeleton every spawn draws; a
/// model with no nodes has nothing to restate but still names a rig. The tab
/// opens in Edit Mode, so what the editor adds is found on this task too.
void RestateAsDrawn(wem::Document& document) {
    wem::RetargetSkeleton(document, edit::DrawnProfile(ProfileId::Generic));
    for (wem::Model& model : document.models)
        model.nodes.rig = wem::RigConvention::PivotRelative;
    edit::ConformForEditing(document);
}

/// The document an interchange file opens as, by its format, its numbers read
/// as @p units when there are any to read.
std::shared_ptr<io::WemDocument> ParseInterchange(const fs::path& path, ModelKind kind,
                                                  std::optional<wem::LengthUnit> units,
                                                  std::string* why = nullptr,
                                                  const io::ParseCancelled& cancelled = {}) {
    std::shared_ptr<io::WemDocument> document;
    switch (kind) {
    case ModelKind::Wem:
        return io::ParseWemFile(path, why);
    case ModelKind::Gltf:
        document = io::ParseGltfFile(path);
        break;
    case ModelKind::Dcc:
        document = io::ParseInterchangeFile(path, cancelled);
        break;
    default:
        return nullptr;
    }
    if (!document || (cancelled && cancelled()))
        return nullptr;
    if (units)
        io::ReadUnitsAs(*document, wem::CentimetresPer(*units));
    RestateAsDrawn(document->document);
    return document;
}

} // namespace

std::shared_ptr<io::WemDocument> DocumentLoader::PeekWemDocument(const fs::path& path, std::string* why) {
    const ModelFormat* format = FindModelFormat(path);
    if (!format || !IsInterchangeKind(format->kind))
        return nullptr;
    return ParseInterchange(path, format->kind, importUnits_, why);
}

void DocumentLoader::ReadWemDocumentAsync(const fs::path& path,
                                          std::function<void(std::shared_ptr<io::WemDocument>)> then) {
    struct Read {
        std::shared_ptr<io::WemDocument> document;
        std::string why;
    };
    const auto read = std::make_shared<Read>();
    const ModelFormat* format = FindModelFormat(path);
    tasks_.Run(
        i18n::Formatted("dialog.open.reading", io::PathToUtf8(path.filename()).c_str()),
        [path, read, kind = format ? format->kind : ModelKind::Effect, units = importUnits_,
         stage = std::string(i18n::tr("dialog.open.reading.stage"))](io::ProgressMonitor& monitor) {
            monitor.Begin(stage);
            read->document =
                ParseInterchange(path, kind, units, &read->why, [&monitor] { return monitor.Cancelled(); });
            return read->document ? io::TaskResult::Ok() : io::TaskResult::Fail(read->why);
        },
        [this, path, read, then = std::move(then)](const io::TaskOutcome& outcome) {
            if (!outcome.cancelled && !read->document)
                Refuse(path, read->why);
            then(outcome.cancelled ? nullptr : std::move(read->document));
        });
}

void DocumentLoader::Refuse(const fs::path& path, const std::string& why) {
    std::fprintf(stderr, "[viewer] '%s' cannot be opened%s%s\n", io::PathToUtf8(path).c_str(),
                 why.empty() ? "" : ": ", why.c_str());
    if (onOpenRefused_)
        onOpenRefused_(path, why);
}

ProfileId DocumentLoader::SettledProfile(const io::WemDocument& document, ProfileId profile) const {
    if (profile == ProfileId::Count)
        profile = preferredWemProfile_;
    return profile == ProfileId::Count ? io::DefaultWemProfile(document.document) : profile;
}

void DocumentLoader::OpenWemWhenReady(const fs::path& path, std::shared_ptr<io::WemDocument> document,
                                      ProfileId profile) {
    profile = SettledProfile(*document, profile);
    session_.FollowModelGame(path, profile);
    const auto provider = session_.SharedProvider();
    if (!session_.WouldWait(provider)) {
        OpenWemAs(path, std::move(document), profile);
        return;
    }
    session_.PrepareAsync(provider, [this, path, document = std::move(document), profile] {
        OpenWemAs(path, document, profile);
    });
}

bool DocumentLoader::OpenWemAs(const fs::path& path, std::shared_ptr<io::WemDocument> document,
                               ProfileId profile) {
    std::string why;
    if (!document)
        document = PeekWemDocument(path, &why);
    if (!document) {
        Refuse(path, why);
        return false;
    }
    profile = SettledProfile(*document, profile);

    // Both before OpenDocument: the game follow inside it needs the profile to
    // know which storage to point the shared provider at. A `.wem` whose textures
    // are fileDataIDs and a provider left on Warcraft III is a silent white load.
    pendingWemDocument_ = std::move(document);
    pendingWemProfile_ = profile;
    const bool ok = OpenDocument(path, /*effect=*/false);
    pendingWemDocument_.reset();
    return ok;
}

bool DocumentLoader::OpenNewWemDocument(std::shared_ptr<io::WemDocument> document,
                                        ProfileId profile, std::string title) {
    if (!document)
        return false;
    // The same two fields every `.wem` open sets, and then the same open: a
    // model authored here differs from one read off disk in having no path,
    // which is the difference between a Save that writes and one that asks.
    pendingWemDocument_ = std::move(document);
    pendingWemProfile_ = profile;
    const bool ok = OpenDocument({}, /*effect=*/false, std::move(title));
    pendingWemDocument_.reset();
    return ok;
}

// ---- Documents ------------------------------------------------------------------------

namespace {

bool IsD2rEffect(std::string_view path) {
    return io::GetLowerExtension(path) == ".particles";
}

// A Diablo II Resurrected effect plays in its game's profile: its scale (the
// simulation's units) and its lighting, as its units do.
void EnterD2rProduct(renderer::RenderService& service) {
    if (service.Scene().Product() == ProductId::D2r)
        return;
    service.Scene().SetProduct(ProductId::D2r);
    service.Settings().MarkRenderModeDirty();
}

} // namespace

std::string DocumentLoader::TitleOf(const fs::path& path, const io::FileContentProvider& from) const {
#if WDX_ENABLE_OVERWATCH
    if (const auto guid = io::OwGuidOfPath(io::PathToUtf8(path)); guid != 0) {
        if (const auto names = from.OverwatchNames())
            if (const std::string_view given = names->PathOf(guid); !given.empty())
                return io::PathToUtf8(io::FsPathFromUtf8(std::string(given)).stem());
        if (auto& cache = service_.Loader().OwCache(); cache.CatalogTried() && cache.Catalog())
            if (const std::string* name = cache.Catalog()->HeroName(guid))
                return *name;
    }
#endif
    return io::PathToUtf8(path.stem());
}

bool DocumentLoader::OpenDocument(const fs::path& path, bool effect, std::string title) {
    session_.FollowModelGame(path, pendingWemProfile_);
    if (title.empty())
        title = TitleOf(path, session_.Provider());
    // All documents share one configured game provider, so the CASC/MPQ/install
    // set is identical across tabs.
    return documents_.Open(session_.SharedProvider(), std::move(title), [&](Document& doc) {
            // SetPE1BasePath on a scene with an external provider updates only the
            // template cache's base path, not the shared provider's: set its local
            // file root directly so sibling textures resolve.
            session_.Provider().SetBasePath(path.parent_path());
            return effect ? LoadEffectInto(doc, path)
                          : LoadModelInto(doc, path, /*opening=*/true);
        });
}

bool DocumentLoader::OpenStorageDocument(const std::string& archivePath, bool effect,
                                         std::shared_ptr<io::IContentProvider> provider,
                                         std::optional<bool> heroes, std::string title, std::string d4Outfit) {
    if (!session_.WouldWait(provider))
        return OpenStorageDocumentNow(archivePath, effect, provider, heroes, title, d4Outfit);
    session_.PrepareAsync(provider, [=, this] {
        OpenStorageDocumentNow(archivePath, effect, provider, heroes, title, d4Outfit);
    });
    return true;
}

bool DocumentLoader::OpenStorageDocumentNow(const std::string& archivePath, bool effect,
                                            std::shared_ptr<io::IContentProvider> provider,
                                            std::optional<bool> heroes, std::string title,
                                            const std::string& d4Outfit) {
    const fs::path apath = io::FsPathFromUtf8(archivePath);
    // The document reads through the EXPLORER's provider, so the model resolves
    // from the storage the user is browsing. It names the file too: the
    // session's own may still be on another game.
    const auto* from = dynamic_cast<const io::FileContentProvider*>(provider.get());
    if (title.empty())
        title = TitleOf(apath, from ? *from : session_.Provider());
    return documents_.Open(provider, std::move(title), [&](Document& doc) {
        service_.Scene().SetPE1BasePath(apath.parent_path());

        // Mode and tier, armed before the spawn so the parse, the SLK loads and
        // the textures resolve through them. An effect has no layers to probe and
        // takes its tier from where it lives; a model's layers and its location
        // decide both (io::Wc3TierForModel).
        Wc3ArtTier tier = io::Wc3TierOfPath(archivePath).value_or(Wc3ArtTier::Classic);
        RenderMode mode = tier == Wc3ArtTier::Classic ? RenderMode::SD : RenderMode::HD;
        if (!effect && provider && IsModelKind(apath, ModelKind::Wc3Model)) {
            mode = ProbeWc3RenderMode(*provider, archivePath);
            tier = io::Wc3TierForModel(archivePath, mode == RenderMode::HD);
        }
        ApplyRenderMode(mode);
        service_.Scene().SetArtTier(tier);

        service_.Loader().RequestClearAll();
        NamePath(doc.state, service_.Scene(), apath);
        if (!effect && io::GetLowerExtension(archivePath) == ".m3")
            doc.state.sourceGame = !heroes   ? GameOfStoredM3(provider.get(), archivePath)
                                   : *heroes ? wem::ProfileId::Heroes
                                             : wem::ProfileId::Sc2;
        if (effect && IsD2rEffect(archivePath))
            EnterD2rProduct(service_);
#if WDX_ENABLE_D4
        if (!d4Outfit.empty()) {
            std::vector<std::string> issues;
            if (const auto* game = service_.Loader().D4Cache().Game())
                doc.state.d4Wardrobe->outfit = io::D4PlayerDesc::ParseFor(*game, archivePath, d4Outfit, &issues);
            for (const std::string& issue : issues)
                std::fprintf(stderr, "[viewer] %s: %s\n", archivePath.c_str(), issue.c_str());
        }
#endif
        model::Actor* hero =
            effect ? service_.Loader().SpawnUnitFromSource(std::make_shared<model::CornEffectSource>(archivePath))
                   : service_.Loader().SpawnUnit(archivePath, Matrix44f::identity(), doc.state.d4Wardrobe->outfit.get());
        if (!hero) {
            std::fprintf(stderr, "[viewer] storage open FAILED for %s\n", archivePath.c_str());
            return false;
        }
        if (effect)
            playback_.OnEffectLoaded(doc.state, hero);
        else
            playback_.OnModelLoaded(doc.state, hero, apath);
        // Whatever is still on a placeholder gets another try, each through
        // the scene that asked for it.
        service_.RetryUnloadedAssets();
        return true;
    });
}

namespace {

// Any layer whose ShaderType is not `SD` is a Reforged HD layer (shipping models
// tag classic-on-HD as `SDOnHD`, which counts), and so is a PopcornFX emitter.
RenderMode RenderModeOfLayers(const whiteout::mdx::Model& model) {
    return tools::IsHdModel(model) ? RenderMode::HD : RenderMode::SD;
}

} // namespace

RenderMode DocumentLoader::ProbeWc3RenderMode(const fs::path& path) const {
    // The mode has to be settled before the spawn, which primes SLK loads, splat
    // prefetches and the BLS shader path under it. Parsing the MDX through
    // WhiteoutLib is enough.
    try {
        whiteout::mdx::Parser parser;
        return RenderModeOfLayers(parser.parse(io::PathToUtf8(path)));
    } catch (const std::exception& e) {
        std::fprintf(stderr, "[viewer] HD-probe parse FAILED for %s: %s (continuing in SD)\n",
                     io::PathToUtf8(path).c_str(), e.what());
    }
    return RenderMode::SD;
}

RenderMode DocumentLoader::ProbeWc3RenderMode(io::IContentProvider& provider,
                                              const std::string& archivePath) const {
    const auto bytes = provider.ReadFile(archivePath);
    if (!bytes) {
        std::fprintf(stderr, "[viewer] HD-probe read FAILED for %s (continuing in SD)\n",
                     archivePath.c_str());
        return RenderMode::SD;
    }
    try {
        const auto format = io::GetLowerExtension(archivePath) == ".mdl"
                                ? whiteout::mdx::MDLXFormat::MDL
                                : whiteout::mdx::MDLXFormat::MDX;
        whiteout::mdx::Parser parser;
        return RenderModeOfLayers(parser.parse(std::span<const u8>(*bytes), format));
    } catch (const std::exception& e) {
        std::fprintf(stderr, "[viewer] HD-probe parse FAILED for %s: %s (continuing in SD)\n",
                     archivePath.c_str(), e.what());
    }
    return RenderMode::SD;
}

bool DocumentLoader::LoadModelInto(Document& doc, const fs::path& path, bool opening) {
    NamePath(doc.state, service_.Scene(), path);
    service_.Scene().SetPE1BasePath(path.parent_path());

    const ModelFormat* format = FindModelFormat(path);
    // A document already in hand IS this tab's model: New has no file at all,
    // and the profile picker holds the `.wem` it parsed. Asking the suffix then
    // would be guessing about bytes that are right here.
    if (pendingWemDocument_ || (format && IsInterchangeKind(format->kind))) {
        // The mode comes from the PROFILE, not a probe: "is this Reforged" is
        // which Warcraft III profile was picked. Every other profile is SD for
        // the reason `.m2` and `.m3` are — its frame is the scene product's.
        // `Generic` names no game and is drawn as its Reforged derive.
        const ProfileId drawn = edit::DrawnProfile(pendingWemProfile_);
        ApplyRenderMode((forceHd_ || io::WemProfileIsHd(drawn)) ? RenderMode::HD : RenderMode::SD);
        // The art tier is the profile's too: the spawn states Definitive's,
        // and a profile that states none gives up a pin this tab was left with.
        if (!io::WemProfileArtTier(drawn))
            service_.Scene().ClearArtTier();
        service_.Loader().RequestClearAll();

        std::shared_ptr<io::WemDocument> document = pendingWemDocument_;
        if (!document && format)
            document = ParseInterchange(path, format->kind, importUnits_);
        if (!document) {
            std::fprintf(stderr, "[viewer] '%s' is not a file this build can read\n",
                         io::PathToUtf8(path).c_str());
            return false;
        }
        // Kept on the document because Edit Mode's gate asks what the tab was
        // OPENED from rather than what adapter is drawing it: a `.wem` of an
        // `.m3` opened as Warcraft III is drawn through an `MdxModelAdapter`
        // too, and that is the retarget EDIT_MODE_DESIGN.md §1.1 forbids.
        // Resolved the same way SpawnWemDocument resolves it, so the two agree.
        doc.state.interchangeDocument = document;
        *doc.state.references = document->document.references;
        doc.state.interchangeProfile =
            pendingWemProfile_ == ::whiteout::models::wem::ProfileId::Count
                ? io::DefaultWemProfile(document->document)
                : pendingWemProfile_;
        // Edit Mode draws what it edits from its own copy: only what it leaves
        // to be viewed is drawn here.
        const bool edited = opening && onInterchangeOpened_ && onInterchangeOpened_();
        model::Actor* hero =
            edited ? playback_.FocusActor() : service_.Loader().SpawnWemDocument(*document, drawn);
        if (!hero) {
            // A new model has no path to name, so it is named by what it calls
            // itself, which is the only name it has.
            std::fprintf(stderr, "[viewer] SpawnWemDocument FAILED for %s\n",
                         path.empty() ? document->name.c_str() : io::PathToUtf8(path).c_str());
            return false;
        }
        playback_.OnModelLoaded(doc.state, hero, path);
        return true;
    }

    if (format && format->kind == ModelKind::ForeignModel) {
        // No BLS layers to probe: HD is a Warcraft III distinction, and a foreign
        // model's frame is chosen by the product its magic names.
        ApplyRenderMode(RenderMode::SD);
    } else {
        // A storage-internal path (the CLI and File ▸ Open both accept one)
        // has no file on disk to parse, so the disk probe fails it into SD and
        // everything below reads through the wrong overlay. Probe it through
        // the provider the document reads, the way the storage-browser open
        // already does.
        const std::string pathUtf8 = io::PathToUtf8(path);
        const bool inStorage = io::HasWc3ModChain(pathUtf8);
        const RenderMode probed = inStorage ? ProbeWc3RenderMode(session_.Provider(), pathUtf8)
                                            : ProbeWc3RenderMode(path);
        const RenderMode mode = forceHd_ ? RenderMode::HD : probed;
        ApplyRenderMode(mode);
        // The mode alone cannot say Definitive — SetRenderMode forwards
        // Classic or Reforged and nothing else — and the tier is what decides
        // WHICH bytes every dependent read resolves to. Without this a `_de`
        // model opened by path latches Reforged for its `.pkb` effects, its
        // attachment models and its textures, and fetches `_hd`'s copy of each
        // of the 812 paths the two tiers share. A loose file on disk names no
        // overlay, so it leaves the tier alone.
        if (inStorage)
            service_.Scene().SetArtTier(io::Wc3TierForModel(pathUtf8, mode == RenderMode::HD));
    }

    service_.Loader().RequestClearAll();
    if (pendingD4Outfit_)
        doc.state.d4Wardrobe->outfit = pendingD4Outfit_;
    model::Actor* hero = service_.Loader().SpawnUnit(io::PathToUtf8(path), Matrix44f::identity(),
                                                     doc.state.d4Wardrobe->outfit.get());
    if (!hero) {
        std::fprintf(stderr, "[viewer] SpawnUnit FAILED for %s\n", io::PathToUtf8(path).c_str());
        // The likeliest cause for a format that can be compiled out, and one
        // "SpawnUnit FAILED" alone sends the reader looking for a corrupt file.
        if (format && !format->compiled)
            std::fprintf(stderr, "[viewer]   %.*s support is not compiled in — configure with -D%.*s=ON\n",
                         static_cast<int>(format->extension.size()), format->extension.data(),
                         static_cast<int>(format->buildOption.size()), format->buildOption.data());
        return false;
    }
    // A game's own path, from the CLI or File > Open; a loose file goes by its version.
    if (opening && !fs::exists(path))
        doc.state.sourceGame = GameOfStoredM3(&session_.Provider(), io::PathToUtf8(path));
    playback_.OnModelLoaded(doc.state, hero, path);
    return true;
}

bool DocumentLoader::LoadEffectInto(Document& doc, const fs::path& path) {
    NamePath(doc.state, service_.Scene(), path);
    const std::string effPath = io::PathToUtf8(path);
    // PopcornFX is Reforged-only content in Warcraft III: always HD, whatever
    // the previous document or the Reforged Graphics toggle. Diablo II
    // Resurrected's is drawn as the Storage Explorer's open of it is.
    const bool d2r = IsD2rEffect(effPath);
    ApplyRenderMode(d2r ? RenderMode::SD : RenderMode::HD);
    // An effect has no material layers to probe, so its tier is where it lives
    // — and in 3.0.0 that is usually `_de`, which ships 1,232 of the install's
    // 2,165 `.pkb` files. It matters even for an effect opened on its own: the
    // diffuse paths inside one are spelled `_DE.w3mod/Textures/...`, the prefix
    // is stripped before the read, and the tier is all that is left to send the
    // retry back to the overlay it came from.
    if (const auto effTier = io::Wc3TierOfPath(effPath);
        effTier && *effTier != Wc3ArtTier::Classic)
        service_.Scene().SetArtTier(*effTier);
    if (d2r)
        EnterD2rProduct(service_);
    // Textures the effect references resolve against its own directory.
    service_.Scene().SetPE1BasePath(path.parent_path());

    service_.Loader().RequestClearAll();
    auto source = std::make_shared<model::CornEffectSource>(effPath);
    model::Actor* hero = service_.Loader().SpawnUnitFromSource(source);
    if (!hero) {
        std::fprintf(stderr, "[viewer] effect spawn FAILED for %s\n", io::PathToUtf8(path).c_str());
        return false;
    }
    playback_.OnEffectLoaded(doc.state, hero);
    return true;
}

bool DocumentLoader::ReloadActiveModel() {
    Document* doc = documents_.Active();
    if (!doc || doc->state.modelPath.empty())
        return false;
    const fs::path path = doc->state.modelPath;
    // A `.wem` reloads as the profile its tab was opened as — Close Editor's
    // way back to Preview — not as whichever file was opened last.
    if (doc->state.interchangeDocument)
        pendingWemProfile_ = doc->state.interchangeProfile;
    return LoadModelInto(*doc, path);
}

void DocumentLoader::RestyleOrReload(const std::function<bool(u32 focusActor)>& restyle) {
    if (!restyle(documents_.ActiveState().focusActor))
        ReloadActiveModel();
}

// ---- Render mode ------------------------------------------------------------------------

void DocumentLoader::SetForceHd(bool on) {
    if (forceHd_ == on)
        return;
    forceHd_ = on;
    // Forcing a mode IS scripting it: while the force stands, the loader must not
    // true the scene up to the parsed template.
    service_.Settings().SetFollowModelRenderMode(!on);
    // Reload so the model re-probes and its dependencies re-resolve under the new
    // overlay. An effect cannot be re-probed as MDX, and a foreign model renders
    // through its own profile — both reloads would change nothing.
    const fs::path& path = documents_.ActiveState().modelPath;
    if (path.empty() || IsModelKind(path, ModelKind::Effect) || IsModelKind(path, ModelKind::ForeignModel))
        return;
    ReloadActiveModel();
}

void DocumentLoader::SetArtTier(std::optional<Wc3ArtTier> tier) {
    if (service_.Settings().GetArtTier() == tier)
        return;
    service_.Settings().SetArtTier(tier);
    // A storage browse may have pinned the scene's own tier; clear it so the new
    // global takes effect.
    service_.Scene().ClearArtTier();
    if (auto* p = service_.Scene().ActiveContentProviderIfAny())
        p->SetArtTier(service_.EffectiveArtTier());
    // Reload so every dependent read re-resolves, with SetForceHd's exemption for
    // a foreign model.
    const fs::path path = documents_.ActiveState().modelPath;
    if (path.empty() || IsModelKind(path, ModelKind::ForeignModel))
        return;
    if (IsModelKind(path, ModelKind::Effect))
        LoadEffect(path);
    else
        ReloadActiveModel();
}

void DocumentLoader::ApplyRenderMode(RenderMode wanted) {
    const bool modeFlipped = service_.EffectiveRenderMode() != wanted;
    // The ACTIVE SCENE owns its mode: the pipeline, the loader's latches and the
    // CASC overlay all read it there. The global follows as the fallback for
    // unsettled scenes and as the ini-persisted preference.
    service_.Scene().SetRenderMode(wanted);
    service_.Settings().SetRenderMode(wanted);
    if (!modeFlipped)
        return;

    // Splat and SLK caches keyed under the old mode move before any event-data
    // fetch resolves under the new one. Nothing cached means nothing to move —
    // forcing the tables in here would open Warcraft III's install for a flip.
    auto* p = service_.Scene().ActiveContentProvider();
    if (!p || !io::IsSplCachePopulated())
        return;
    // Live splats hold refcounts on slots keyed by the old-mode texture.
    service_.Splats().Clear();
    // The tables are kept per mode, so flipping back re-reads no SLKs — only the
    // textures, whose slots are keyed by path alone.
    io::SyncEventDataMode(p, service_.Assets());
}

} // namespace whiteout::flakes

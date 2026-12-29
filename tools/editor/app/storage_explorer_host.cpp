#include "app/storage_explorer_host.h"

#include "app/viewer_tuning.h"
#include "explorer_text.h"
#include "features/wardrobe_text.h"
#include "io/file_content_provider.h"
#include "io/smart/smart_words.h"
#include "io/storage/storage_paths.h"
#include "io/wem/wem_profiles.h"
#include "localization.h"
#include "renderer/render_service.h"
#include "renderer/scene_manager.h"
#include "session/game_profiles.h"
#include "session/storage_session.h"
#include "settings_ini.h"
#include "storage_explorer.h"
#include "storage_explorer_ini.h"

#if WDX_HAVE_FACE
#include "face/face_fit.h"
#endif

namespace whiteout::flakes {

namespace {

using PickKind = StorageExplorerHost::PickKind;

/// The one type a pick of @p kind lists.
io::BrowseType ListedFor(PickKind kind) {
    switch (kind) {
    case PickKind::Effect:
        return io::BrowseType::Effects;
    case PickKind::Model:
        return io::BrowseType::Models;
    case PickKind::FaceFx:
        return io::BrowseType::FaceFx;
    case PickKind::Animation:
        return io::BrowseType::M3Anims;
    case PickKind::Texture:
        break;
    }
    return io::BrowseType::Textures;
}

const char* TitleKeyOf(PickKind kind, bool many) {
    switch (kind) {
    case PickKind::Effect:
        return "storage.picker.effect";
    case PickKind::Model:
        return "storage.picker.model";
    case PickKind::FaceFx:
        return "storage.picker.facefx";
    case PickKind::Animation:
        return "storage.picker.animation";
    case PickKind::Texture:
        break;
    }
    return many ? "storage.picker.textures" : "storage.picker.texture";
}

/// The actor preview reads through FrostFace, where the viewer links it.
void ReadActorsWithFrostFace(tools::StorageExplorer& explorer) {
#if WDX_HAVE_FACE
    explorer.SetActorReader([](std::span<const std::uint8_t> bytes, const std::string& path) {
        return face::ActorBones(bytes, path);
    });
#else
    (void)explorer;
#endif
}

/// Smart Explore's own words in the user's language, and the language the games'
/// names are read in.
io::SmartWords WordsNow() {
    io::SmartWords words;
    for (const io::SmartWordRow& row : io::SmartWordRows())
        words.Set(row.word, i18n::tr(row.key));
    for (const io::SmartNameRow& row : io::SmartNameRows())
        words.SetName(row.english, i18n::tr(row.key));
    if (const std::string_view locale = GameLocaleOf(i18n::Localizer::instance().current()); !locale.empty())
        words.locale = locale;
    return words;
}

} // namespace

StorageExplorerHost::StorageExplorerHost(renderer::RenderService& service, StorageSession& session,
                                         OnActivate onActivate)
    : service_(service), session_(session), onActivate_(std::move(onActivate)) {}

StorageExplorerHost::~StorageExplorerHost() = default;

void StorageExplorerHost::SetOpen(bool on) {
    open_ = on;
    if (!on)
        return;
    if (!explorer_) {
        explorer_ = MakePanel();
        // A double-clicked model opens as a new tab through the explorer's own
        // provider: the viewer wants the path, not the bytes.
        explorer_->SetOnActivate([this](const tools::ActivatedFile& file) { Route(file); });
        // Before Sync, which prefers the restored game over the settings
        // profile: where the panel points is the user's own setting.
        explorer_->RestoreState(LoadStorageExplorerState());
        stateKey_.clear();
    }
    explorer_->Sync(session_.SettingsProfile());
}

std::unique_ptr<tools::StorageExplorer> StorageExplorerHost::MakePanel() {
    tools::SetExplorerTranslator(+[](const char* key) { return i18n::tr(key); });
    auto panel = std::make_unique<tools::StorageExplorer>(service_);
    ReadActorsWithFrostFace(*panel);
    // On a thread of its own, behind the panel's own bar: the viewer stays in use
    // while a game's storage opens.
    panel->SetBackgroundLoading(true);
    panel->SetSmartWords(WordsNow());
    language_ = i18n::Localizer::instance().generation();
    ApplyGameKeys(*panel);
    PrepareWhatItOpens(*panel);
    return panel;
}

void StorageExplorerHost::FollowLanguage() {
    const u32 now = i18n::Localizer::instance().generation();
    if (language_ == now)
        return;
    language_ = now;
    for (tools::StorageExplorer* panel : {explorer_.get(), picker_.get()})
        if (panel)
            panel->SetSmartWords(WordsNow());
}

bool StorageExplorerHost::Loading() const {
    return (open_ && explorer_ && explorer_->Loading()) || (pickerOpen_ && picker_ && picker_->Loading());
}

bool StorageExplorerHost::CellsPlay() const {
    return (open_ && explorer_ && explorer_->CellsPlay()) || (pickerOpen_ && picker_ && picker_->CellsPlay());
}

// A product's install path and (for World of Warcraft, the difference between
// a browse and an empty grid) its listfile, answered per product on demand. The
// live provider is authoritative for the game it serves — Settings ▸ IO edits
// and the session-only keys adopted beside a loose model both land there —
// while the ini is the only record of the games it is not on, which the
// explorer's own combo can still browse.
void StorageExplorerHost::ApplyGameKeys(tools::StorageExplorer& panel) {
    panel.SetGameKeys([this](ProductId game) {
        auto& provider = session_.Provider();
        tools::GameStorageKeys keys;
        if (provider.Game() == game) {
            keys.installPath = provider.InstallPath();
            keys.listfilePath = provider.ListfilePath();
            keys.tactKeyPath = provider.TactKeyPath();
            keys.productCode = provider.CascProductCode();
        } else {
            const IoPathOverrides o = IoPathsInEffect(game);
            keys.installPath = o.installPath;
            keys.listfilePath = o.listfilePath;
            keys.tactKeyPath = o.tactKeyPath;
            keys.productCode = CascProductCodeOf(game, o.ptrBuild);
        }
        return keys;
    });
}

// The panel's listing is there at once; the thumbnails, whose models read their
// game's catalog as any model does, wait for it.
void StorageExplorerHost::PrepareWhatItOpens(tools::StorageExplorer& panel) {
    panel.SetOnOpened([this, &panel] {
        const auto reading = std::make_shared<bool>(true);
        panel.HoldThumbnailsFor(reading);
        for (const auto& provider : panel.ShownProviders())
            session_.PrepareQuietly(provider, [reading] {});
    });
}

void StorageExplorerHost::Shutdown() {
    pick_ = nullptr;
    pickMany_ = nullptr;
    modelPick_ = nullptr;
    explorer_.reset();
    picker_.reset();
}

void StorageExplorerHost::MakePicker() {
    picker_ = MakePanel();
    picker_->SetOnActivate([this](const tools::ActivatedFile& file) { RoutePick(file); });
    picker_->SetOnActivateMany([this](const std::vector<tools::ActivatedFile>& files) { RoutePickMany(files); });
    picker_->SetGameLocked(true);
    picker_->SetTypesLocked(true);
    // Every kind a field may ask for; what it asks for is the box that is ticked.
    picker_->SetOpenTypes(io::BrowseType::Textures | io::BrowseType::Effects | io::BrowseType::Models |
                          io::BrowseType::FaceFx | io::BrowseType::M3Anims);
    // The tree: a pick is a search for one file, and its preview is big enough
    // to tell two textures apart.
    picker_->SetView(tools::ExplorerView::Tree);
}

void StorageExplorerHost::BeginPick(std::function<void(const std::string& listingPath)> onPick,
                                    PickKind kind, models::wem::ProfileId profile) {
    pick_ = std::move(onPick);
    pickMany_ = nullptr;
    ShowPicker(kind, profile, false);
}

void StorageExplorerHost::BeginPickMany(std::function<void(const std::vector<std::string>& listingPaths)> onPick,
                                        PickKind kind, models::wem::ProfileId profile) {
    BeginPickFiles(
        [onPick = std::move(onPick)](const std::vector<tools::ActivatedFile>& files) {
            std::vector<std::string> paths;
            for (const tools::ActivatedFile& file : files)
                paths.push_back(io::ToListingPath(file.path));
            onPick(paths);
        },
        kind, profile);
}

void StorageExplorerHost::BeginPickFiles(std::function<void(const std::vector<tools::ActivatedFile>& files)> onPick,
                                         PickKind kind, models::wem::ProfileId profile) {
    pickMany_ = std::move(onPick);
    pick_ = nullptr;
    ShowPicker(kind, profile, true);
}

void StorageExplorerHost::ShowPicker(PickKind kind, models::wem::ProfileId profile, bool many) {
    pickKind_ = kind;
    pickGame_ = io::ProductForWemProfile(profile);
    pickHeroes_ = profile == models::wem::ProfileId::Heroes;
    if (!picker_)
        MakePicker();
    picker_->SetWindowTitle(std::string(i18n::tr(TitleKeyOf(kind, many))) + "###StoragePicker");
    picker_->SetActivateLabel(i18n::tr("storage.picker.use"));
    picker_->SetMultiSelect(many);
    picker_->SetMultiSelectLabels(i18n::tr("storage.picker.use_many"), i18n::tr("storage.picker.many_hint"));
    pickerOpen_ = true;
    if (!picker_->Opening() && !picker_->IsOpen())
        picker_->OpenGame(pickGame_, pickHeroes_);
    else if (PickerOnGame())
        picker_->Sync(pickGame_); // a listfile set since the last pick still lands
    else
        FollowPickGame();
}

bool StorageExplorerHost::PickerOnGame() const {
    return picker_->IsOpen() && picker_->Game() == pickGame_ && picker_->IsHeroes() == pickHeroes_;
}

void StorageExplorerHost::FollowPickGame() {
    // An open in flight comes back here from NewFrame once there is something of it.
    if (picker_->Opening() || !picker_->IsOpen() || PickerOnGame())
        return;
    if (picker_->OpenGame(pickGame_, pickHeroes_))
        return;
    // Not installed. A fresh panel says so, where this one would go on offering
    // the last game's files.
    MakePicker();
    picker_->OpenGame(pickGame_, pickHeroes_);
}

void StorageExplorerHost::BeginModelPick(std::function<void(const tools::ActivatedFile& file)> onPick) {
    modelPick_ = std::move(onPick);
    SetOpen(true);
}

void StorageExplorerHost::FilterPickerForShot(const std::string& text) {
    if (picker_)
        picker_->SetSearchText(text);
}

void StorageExplorerHost::CancelPick() {
    pick_ = nullptr;
    pickMany_ = nullptr;
    modelPick_ = nullptr;
    pickerOpen_ = false;
}

void StorageExplorerHost::Route(const tools::ActivatedFile& file) {
    if (modelPick_ && !file.isEffect && !file.isTexture) {
        auto pick = std::move(modelPick_);
        modelPick_ = nullptr;
        pick(file);
        return;
    }
    if (onActivate_)
        onActivate_(file);
}

bool StorageExplorerHost::Wanted(const tools::ActivatedFile& file) const {
    switch (pickKind_) {
    case PickKind::Effect:
        return file.kind == tools::StorageFileKind::Pkb;
    case PickKind::Model:
        // A StarCraft II model particle's is an `.m3`; the picker lists one game.
        return file.kind == tools::StorageFileKind::Mdx || file.kind == tools::StorageFileKind::Mdl ||
               file.kind == tools::StorageFileKind::M3;
    case PickKind::FaceFx:
        return file.kind == tools::StorageFileKind::FaceFx;
    case PickKind::Animation:
        return file.kind == tools::StorageFileKind::M3a;
    case PickKind::Texture:
        break;
    }
    return file.isTexture;
}

void StorageExplorerHost::RoutePick(const tools::ActivatedFile& file) {
    // A double-click in a pick of several is a pick of one.
    if (pickMany_) {
        RoutePickMany({file});
        return;
    }
    if (!pick_ || !Wanted(file))
        return;
    // Stored as the game names it: the CASC-native form carries the mod
    // chain, which resolves in this viewer and nowhere else (§5.5).
    auto pick = std::move(pick_);
    pick_ = nullptr;
    pickerOpen_ = false;
    pick(io::ToListingPath(file.path));
}

void StorageExplorerHost::RoutePickMany(const std::vector<tools::ActivatedFile>& files) {
    std::vector<tools::ActivatedFile> wanted;
    for (const tools::ActivatedFile& file : files)
        if (Wanted(file))
            wanted.push_back(file);
    if (!pickMany_ || wanted.empty())
        return;
    auto pick = std::move(pickMany_);
    pickMany_ = nullptr;
    pickerOpen_ = false;
    pick(wanted);
}

void StorageExplorerHost::NewFrame(f32 dt) {
    FollowLanguage();
    if (pickerOpen_ && picker_) {
        // Every frame, because the mask only takes once there is a list; a no-op
        // after that.
        FollowPickGame();
        if (picker_->IsOpen() && !picker_->Opening())
            picker_->SetBrowseTypes(ListedFor(pickKind_));
        picker_->NewFrame(dt);
    }
    if (!open_ || !explorer_)
        return;
    explorer_->NewFrame(dt);
    PollState(dt);
}

void StorageExplorerHost::BuildWindow() {
    if (open_ && explorer_)
        explorer_->BuildWindow(&open_);
    // Closing a panel is one of the ways its pick is cancelled.
    if (!open_)
        modelPick_ = nullptr;
    if (pickerOpen_ && picker_)
        picker_->BuildWindow(&pickerOpen_);
    if (!pickerOpen_) {
        pick_ = nullptr;
        pickMany_ = nullptr;
    }
}

bool StorageExplorerHost::RenderThumbnails(f32 dt) {
    bool rendered = false;
    if (pickerOpen_ && picker_) {
        picker_->RenderThumbnails(dt);
        rendered = true;
    }
    if (open_ && explorer_) {
        explorer_->RenderThumbnails(dt);
        rendered = true;
    }
    return rendered;
}

void StorageExplorerHost::PollState(f32 dt) {
    if (!explorer_->IsOpen() || explorer_->Opening())
        return;
    std::string key = ExplorerStateKey(explorer_->State());
    if (key != stateKey_) {
        stateKey_ = std::move(key);
        saveDelay_ = tuning::kExplorerStateSettleSeconds;
        return;
    }
    if (saveDelay_ <= 0.0f)
        return;
    saveDelay_ -= dt;
    if (saveDelay_ <= 0.0f)
        SaveStorageExplorerState(explorer_->State());
}

} // namespace whiteout::flakes

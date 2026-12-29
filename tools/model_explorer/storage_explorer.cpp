#include "storage_explorer.h"
#include "explorer_draw.h"
#include "explorer_selection.h"
#include "explorer_text.h"
#include "string_util.h"

#include "io/file_content_provider.h"
#include "io/smart/smart_view.h"
#include "io/storage/storage_paths.h"
#if WDX_ENABLE_OVERWATCH
#include "io/ow/ow_names.h"
#endif
#include "renderer/render_pipeline.h"
#include "renderer/render_settings.h"

#include "whiteout/flakes/content_provider.h"
#include "whiteout/flakes/util/path_utf8.h"

#include "gfx/gfx.h"

#include <imgui.h>

#include <nfd.hpp>

#include <algorithm>
#include <cstdio>
#include <utility>

namespace whiteout::flakes::tools {

namespace {

// Icon zoom range. The floor is the point where a thumbnail still reads as a
// model rather than a smudge; the ceiling is about two cells across a default
// panel, past which a grid stops being a grid.
constexpr float kMinIcon = 48.0f;
constexpr float kMaxIcon = 320.0f;

constexpr std::size_t kMaxRecent = 20;
constexpr std::size_t kMaxBack = 200;

} // namespace

StorageExplorer::StorageExplorer(renderer::RenderService& svc) : svc_(svc) {
    // One shared CASC-backed provider for every cell scene. Pool cap is sized
    // above a full screen of cells so scrolling within a folder doesn't recycle
    // (and thus destroy) a scene whose GPU work may still be in flight.
    provider_ = std::make_shared<io::FileContentProvider>();
    pool_ = std::make_unique<ThumbnailPool>(svc_, provider_, /*cap*/ 32, /*res*/ 256);
    // Far larger a cap than the pool's: an image cell costs one small texture
    // and no per-frame work, so keeping a few folders' worth is what makes
    // scrolling back up instant instead of a re-decode.
    textures_ = std::make_unique<TextureThumbnailCache>(svc_, provider_, /*cap*/ 512);
}

StorageExplorer::~StorageExplorer() {
    // The pool's scenes/targets and the cache's textures must be released while
    // the gfx device is still alive; the host guarantees that by destroying us
    // before Pipeline shutdown.
    textures_.reset();
    pool_.reset();
}

std::shared_ptr<io::IContentProvider> StorageExplorer::Provider() const {
    return provider_;
}

// ---------------------------------------------------------------------------
// Opening
// ---------------------------------------------------------------------------

bool StorageExplorer::OpenCasc(const std::string& root) {
    return OpenInternal(root, io::StorageKind::Casc);
}

bool StorageExplorer::OpenStorage(const std::string& root) {
    return OpenInternal(root, std::nullopt);
}

bool StorageExplorer::OpenInternal(const std::string& root, std::optional<io::StorageKind> kind,
                                   std::string productCode) {
    productCode_ = std::move(productCode);
    openedRoot_ = root;
    request_.storage = {root, kind, archiveOverride_, productCode_, listfilePath_, tactKeyPath_};
    request_.smart = true;
    request_.whole = false;
    FindBuilds(root, kind);
    RequestBuilds();
    goingTo_.reset();

    ClearSelection();
    browser_.Close();
    outline_.Clear();
    staged_.clear(); // for a listing that is no more
    back_.clear();
    forward_.clear();
    treeTop_.clear();
    treeScroll_ = 0.0f;
    waiting_.clear();
    notice_.clear();
    lastError_.clear();
    openedEmpty_ = ready_ = checked_ = false;
    // Nothing drawn this frame may still sample them, which only the start of
    // the next one can say.
    Stage([this] {
        pool_->Clear();
        textures_->Clear();
    });
    opening_ = true;
    openingFor_ = 0.0f;

    if (background_) {
        loader_.Start(request_);
        return true;
    }
    std::string error;
    if (!io::LoadStorage(request_, [this](io::StorageContents contents) { Adopt(std::move(contents)); }, error)) {
        OpenFailed(error);
        return false;
    }
    return true;
}

void StorageExplorer::StartLoad() {
    if (background_) {
        loader_.Start(request_);
        return;
    }
    std::string error;
    if (!io::LoadStorage(request_, [this](io::StorageContents contents) { Adopt(std::move(contents)); }, error))
        LoadFailed(error);
}

void StorageExplorer::OpenFailed(const std::string& why) {
    opening_ = ready_ = false;
    browser_.Close();
    ClearSelection();
    waiting_.clear();
    lastError_ = Tx(Say::OpenFailed, openedRoot_) + "\n" + why;
    std::fprintf(stderr, "[explorer] opening '%s' failed: %s\n", openedRoot_.c_str(), why.c_str());
}

void StorageExplorer::Reload() {
    if (!browser_.IsOpen() || !background_)
        return;
    request_.storage.listfilePath = listfilePath_;
    request_.storage.tactKeyPath = tactKeyPath_;
    // Several builds change places in one go; one shows what there is of it.
    request_.whole = !request_.builds.empty();
    loader_.Start(request_);
}

void StorageExplorer::Adopt(io::StorageContents contents) {
    const bool first = opening_;
    const io::StorageListPtr before = browser_.List();
    if (first) {
        opening_ = false;
        const BrowseTarget game{contents.list->info.product, contents.list->info.heroes};
        const bool raw = std::find(raw_.begin(), raw_.end(), game) != raw_.end();
        browser_.SetLook(raw ? io::StorageLook::Raw : io::StorageLook::Smart);
    }
    if (const std::size_t top = static_cast<std::size_t>(treeScroll_); !first && top < outline_.Rows().size())
        treeTop_ = PathOfRow(outline_.Rows()[top]);
    browser_.Show(contents.list, contents.smart,
                  !contents.casc && !contents.buildCascs.empty() ? contents.buildCascs.front() : contents.casc);
    const bool nowReady = contents.opened && !ready_;
    ready_ = contents.opened;
    checked_ = contents.checked;
    // Totals, not the filtered listing: a search left over from the last open
    // must not be read as an empty storage.
    openedEmpty_ = contents.list->files.empty();
    hasPlaceholders_ = contents.smart && std::any_of(contents.smart->folders.begin(), contents.smart->folders.end(),
                                                     [](const io::StorageFolder& folder) {
                                                         return (folder.flags & io::StorageFolder::kPlaceholders) != 0;
                                                     });
    if (first) {
        cards_.Clear();
        SettleOn(contents.list->info);
        buildSources_.clear(); // of another root
    } else if (before && before != contents.list) {
        // The same files under other numbers.
        const auto again = [&](u32 file) {
            return file == kNone ? kNone : contents.list->FindSame(*before, file);
        };
        const auto carry = [&](std::vector<u32>& files) {
            for (u32& file : files)
                file = again(file);
        };
        for (const u32 file : waiting_)
            if (again(file) == kNone && checked_) {
                notice_ = Tx(Say::Gone, std::string(before->Name(file)));
                noticeTip_ = Tx(Say::GoneTip);
            }
        const u32 shown = again(shown_);
        carry(selection_);
        carry(waiting_);
        std::erase(selection_, kNone);
        std::erase(waiting_, kNone);
        selected_ = {selection_.begin(), selection_.end()};
        anchor_ = again(anchor_);
        cards_.Renumber(again);
        contextFile_ = contextFolder_ = variantsOf_ = kNone;
        ShowInPreview(shown != kNone || selection_.empty() ? shown : selection_.back());
    }
    const bool newBuild = FollowBuilds(*contents.list);
    if ((nowReady || newBuild) && onOpened_)
        onOpened_();
    if (!contents.failed.empty()) {
        std::string names;
        for (const std::string& name : contents.failed)
            names += (names.empty() ? "" : ", ") + name;
        notice_ = Tx(Say::BuildNotOpened, names);
        noticeTip_.clear();
    }
    RenameMarks();
    if (restore_)
        ApplyStagedRestore();
    if (contents.complete) {
        restore_.reset();
        if (goingTo_)
            Stage([this, mark = *std::exchange(goingTo_, std::nullopt)] { GoToMark(mark); });
    }
    if (checked_ && !waiting_.empty())
        Stage([this] { HandOver(std::exchange(waiting_, {})); });
}

// Point the panel's own provider at the same game the storage turned out to be.
// Without this every read goes to whichever product the provider defaulted to
// (Warcraft III), which for an `.m2` is not a missing texture but a missing
// *model*: its `.skin` siblings are fileDataIDs only a WoW storage can resolve,
// so the thumbnail never renders at all.
void StorageExplorer::SettleOn(const io::StorageInfo& info) {
    // Game first: the listfile, key list and install path all belong to one
    // product's slot, so setting them before the switch writes them into the
    // wrong one.
    if (info.product != ProductId::Neutral)
        provider_->SetGame(info.product);
    provider_->SetListfilePath(FsPathFromUtf8(listfilePath_));
    provider_->SetTactKeyPath(FsPathFromUtf8(tactKeyPath_));
    // The build that was listed, or a thumbnail reads another one's file.
    provider_->SetCascProductCode(productCode_);
    // For an MpqSet the root IS the install directory the provider searches its
    // MPQ chain under, so the same call serves both generations. A single
    // archive is a file, not a directory; hand the provider the directory
    // holding it so the rest of the load order is still reachable.
    provider_->SetInstallPath(info.kind == io::StorageKind::Mpq
                                  ? PathToUtf8(FsPathFromUtf8(info.root).parent_path())
                                  : info.root);
    // Warcraft III's overlays only exist in a CASC install; a classic
    // MPQ-only one has no mod chain and every overlay lookup in it misses.
    //
    // Reforged and not Definitive, even though Definitive reaches more files:
    // this is only the tier a read falls back to when nothing else has said,
    // and every cell re-arms its own from the path its model came from
    // (ThumbnailPool::Spawn). Leaving the fallback where it has always been
    // keeps a browse of a pre-3.0.0 install, and of every non-Definitive
    // model, resolving exactly as it did.
    const bool browseHd = (info.product == ProductId::Wc3 || info.product == ProductId::Neutral) &&
                          info.kind == io::StorageKind::Casc;
    provider_->SetArtTier(browseHd ? Wc3ArtTier::Reforged : Wc3ArtTier::Classic);
    // Whether a new cell scene stands the Warcraft III lighting up instead of
    // waiting for a model spawn to; and the mode it starts in — which overlay its
    // FIRST read (the parse) resolves through. Same predicate as the provider arm
    // above; the loader trues each cell up from what it parses.
    pool_->SetProduct(info.product);
    pool_->SetDefaultCellMode(browseHd ? renderer::RenderMode::HD : renderer::RenderMode::SD);
    openedKind_ = info.kind;
#if WDX_ENABLE_OVERWATCH
    if (info.product == ProductId::Overwatch)
        listfileStamp_ = io::OwListfileStamp(io::ResolveOwListfile(info.root, listfilePath_));
#endif
    listfileWait_ = 0.0f;
    navAnimT_ = 0.0f; // fade the first listing in
}

void StorageExplorer::FollowListfile(float dt) {
#if WDX_ENABLE_OVERWATCH
    constexpr float kEvery = 2.0f; // seconds
    if (!background_ || !ready_ || loader_.Busy() || browser_.Product() != ProductId::Overwatch)
        return;
    listfileWait_ += dt;
    if (listfileWait_ < kEvery)
        return;
    listfileWait_ = 0.0f;
    const u64 stamp = io::OwListfileStamp(io::ResolveOwListfile(browser_.Root(), listfilePath_));
    if (stamp == listfileStamp_)
        return;
    listfileStamp_ = stamp;
    Reload();
#else
    (void)dt;
#endif
}

void StorageExplorer::SetSmartWords(const io::SmartWords& words) {
    if (words.Hash() == request_.words.Hash())
        return;
    request_.words = words;
    Reload();
}

ExplorerState StorageExplorer::State() const {
    ExplorerState st;
    st.view = view_;
    st.game = browser_.Product();
    st.heroes = browser_.IsHeroes();
    st.browseTypes = browser_.EnabledTypes();
    st.folder = browser_.CurrentPath();
    // The applied filter, not searchText_: mid-debounce the box holds something
    // the user has not finished typing, and a session should not come back to
    // half a word.
    st.filter = browser_.Filter();
    st.selected = shown_ == kNone ? std::string() : browser_.List()->PathOf(shown_);
    // What waits for the rest of the storage is still where the user was.
    if (restore_) {
        if (!restore_->folder.empty())
            st.folder = restore_->folder;
        if (!restore_->selected.empty())
            st.selected = restore_->selected;
    }
    st.iconSize = iconSize_;
    st.treeSplit = treeSplit_;
    st.raw = raw_;
    st.builds = ticked_;
    st.placeholders = browser_.ShowsPlaceholders();
    st.favourites = favourites_;
    st.recent = recent_;
    return st;
}

void StorageExplorer::RestoreState(const ExplorerState& state) {
    // These describe the panel itself and apply whether or not anything is
    // open.
    view_ = state.view;
    SetIconSize(state.iconSize);
    treeSplit_ = state.treeSplit;
    raw_ = state.raw;
    ticked_ = state.builds;
    favourites_ = state.favourites;
    recent_ = state.recent;
    browser_.ShowPlaceholders(state.placeholders);
    // The rest name things inside a storage nobody has opened yet.
    restore_ = state;
}

void StorageExplorer::ApplyStagedRestore() {
    // A folder, filter and selection belong to the storage they were recorded
    // in. If the user opened a different game first, they name nothing here.
    if (restore_->game != ProductId::Neutral && !(Target() == BrowseTarget{restore_->game, restore_->heroes})) {
        restore_.reset();
        return;
    }
    if (Any(restore_->browseTypes))
        browser_.SetEnabledTypes(std::exchange(restore_->browseTypes, io::BrowseType::None));
    if (!restore_->filter.empty())
        SetSearchText(std::exchange(restore_->filter, {}));

    u32 folder = kNone;
    if (!restore_->folder.empty()) {
        folder = browser_.View().FindFolder(restore_->folder);
        if (folder != kNone) {
            browser_.GoTo(folder);
            restore_->folder.clear();
        }
    }
    if (!restore_->selected.empty()) {
        if (const u32 file = browser_.List()->Find(restore_->selected); file != kNone) {
            SelectOnly(file);
            restore_->selected.clear();
        }
    }
    // Where the outline should land. In the tree the grid's folder never moves,
    // so it is the SELECTION that says where the user was; in the grid it is
    // the folder.
    if (view_ == ExplorerView::Tree && shown_ != kNone)
        Reveal(shown_);
    else if (folder != kNone)
        RevealFolder(folder);
}

void StorageExplorer::OpenCascDialog() {
    NFD::UniquePathU8 outPath;
    if (NFD::PickFolder(outPath) == NFD_OKAY && outPath)
        OpenStorage(outPath.get());
}

GameStorageKeys StorageExplorer::ResolveGame(const BrowseTarget& target) const {
    GameStorageKeys keys = gameKeys_ ? gameKeys_(target.game) : GameStorageKeys{};
    if (target.heroes && target.game == ProductId::Sc2) {
        // Heroes has its own override and its own detected root, for the same
        // reason it has its own combo entry: one install path cannot name two
        // installs. A host's Sc2 keys answer for StarCraft II, so the path is
        // replaced outright rather than filled in only when empty.
        keys.installPath = provider_->HotsInstallPath();
        if (keys.installPath.empty())
            keys.installPath = provider_->HotsPath();
        return keys;
    }
    if (keys.installPath.empty())
        keys.installPath = provider_->GamePath(target.game);
    return keys;
}

bool StorageExplorer::OpenGame(ProductId game, bool heroes) {
    const BrowseTarget target{game, heroes && game == ProductId::Sc2};
    const GameStorageKeys keys = ResolveGame(target);
    if (keys.installPath.empty()) {
        lastError_ = Tx(Say::GameNotInstalled, GameLabel(target));
        return false;
    }

    // Before the open, not after: the listfile and key list are part of the
    // CASC open key, so a storage acquired without them stays without them.
    SetCascKeys(keys.listfilePath, keys.tactKeyPath);
    // Auto: a detected Warcraft III root is CASC on Reforged and a directory
    // of MPQs on 1.2x, and the game finder does not distinguish them. Which of
    // the two Sc2 installs this turned out to be is not passed along — the
    // listing reads it off the build config either way.
    return OpenInternal(keys.installPath, std::nullopt, keys.productCode);
}

void StorageExplorer::Sync(ProductId fallback) {
    if (opening_)
        return; // with the keys of a moment ago
    if (!browser_.IsOpen()) {
        // A restored panel remembers which game its own combo was on, which is
        // a more specific answer than the host's current profile.
        const bool restoring = restore_ && restore_->game != ProductId::Neutral;
        const ProductId want = restoring ? restore_->game : fallback;
        // A host's fallback is a ProductId and so cannot ask for Heroes; only a
        // restored panel can, which is the whole reason the flag is persisted.
        if (want != ProductId::Neutral)
            OpenGame(want, restoring && restore_->heroes);
        return;
    }
    // Neutral is a hand-picked folder or a storage whose build config names no
    // product — the host has no settings for it to contribute.
    if (browser_.Product() == ProductId::Neutral)
        return;
    const GameStorageKeys keys = ResolveGame(Target());
    if (keys.listfilePath == listfilePath_ && keys.tactKeyPath == tactKeyPath_ &&
        keys.productCode == productCode_)
        return; // already showing exactly what the host knows
    SetCascKeys(keys.listfilePath, keys.tactKeyPath);
    // The kind it opened as, not CASC: a classic Warcraft III install is a
    // directory of MPQs, and reopening it as CASC here would close a working
    // browse over a listfile change that does not even apply to it.
    //
    // Another listfile is the same storage under other names: the user stays
    // where they are.
    restore_ = State();
    OpenInternal(openedRoot_, openedKind_, keys.productCode);
}

// ---------------------------------------------------------------------------
// Going places
// ---------------------------------------------------------------------------

void StorageExplorer::NavigateTo(const std::string& displayPath) {
    if (!browser_.IsOpen())
        return;
    browser_.NavigateTo(displayPath);
    Listed();
    RevealFolder(browser_.CurrentFolder());
}

void StorageExplorer::Listed() {
    pool_->Clear();
    ClearSelection();
    navAnimT_ = 0.0f; // play the open transition for the new listing
}

void StorageExplorer::Go(const std::string& path) {
    back_.push_back(Here());
    if (back_.size() > kMaxBack)
        back_.erase(back_.begin());
    forward_.clear();
    if (restore_)
        restore_->folder.clear(); // the user went on from there
    browser_.NavigateTo(path);
    Listed();
}

void StorageExplorer::GoUp() {
    if (browser_.CurrentPath().empty())
        return;
    const std::string& path = browser_.CurrentPath();
    const auto cut = path.find_last_of('\\');
    Go(cut == std::string::npos ? std::string() : path.substr(0, cut));
}

void StorageExplorer::GoBack(bool forward) {
    std::vector<Place>& from = forward ? forward_ : back_;
    std::vector<Place>& to = forward ? back_ : forward_;
    if (from.empty())
        return;
    to.push_back(Here());
    const Place place = std::move(from.back());
    from.pop_back();
    Show(place);
}

void StorageExplorer::Show(const Place& place) {
    if (place.look != browser_.Look())
        TakeLook(place.look);
    browser_.NavigateTo(place.path);
    Listed();
}

void StorageExplorer::SetLook(io::StorageLook look) {
    Stage([this, look] { TakeLook(look); });
}

void StorageExplorer::TakeLook(io::StorageLook look) {
    std::erase(raw_, Target());
    if (look == io::StorageLook::Raw)
        raw_.push_back(Target());
    const u32 file = shown_;
    browser_.SetLook(look);
    contextFolder_ = variantsOf_ = kNone;
    pool_->Clear();
    navAnimT_ = 0.0f;
    if (file != kNone)
        Reveal(file);
    else
        RevealFolder(browser_.CurrentFolder());
}

void StorageExplorer::Reveal(u32 file) {
    const u32 item = browser_.ItemOfFile(file, browser_.CurrentFolder());
    if (item == kNone)
        return;
    const u32 folder = browser_.View().FolderOfItem(item);
    browser_.GoTo(folder);
    cards_.TurnTo(browser_.View(), item, file);
    outline_.OpenTo(browser_, folder);
    treeScrollTo_ = OutlineRow{item, item, 0, OutlineRow::Kind::Item};
}

void StorageExplorer::RevealFolder(u32 folder) {
    if (folder == kNone || folder == 0)
        return; // the root is always open
    outline_.OpenTo(browser_, folder);
    treeScrollTo_ = OutlineRow{folder, 0, 0, OutlineRow::Kind::Folder};
}

void StorageExplorer::SetView(ExplorerView view) {
    if (view == view_)
        return;
    view_ = view;
    // Land on what the other view was showing. The two are one browser, and an
    // outline that opened closed at the root would throw away the place the
    // user had already gone to.
    if (!browser_.IsOpen())
        return;
    if (shown_ != kNone)
        Reveal(shown_);
    else
        RevealFolder(browser_.CurrentFolder());
}

// ---------------------------------------------------------------------------
// Selection
// ---------------------------------------------------------------------------

void StorageExplorer::ClearSelection() {
    selection_.clear();
    selected_.clear();
    anchor_ = kNone;
    ShowInPreview(kNone);
}

StorageFileKind StorageExplorer::KindOfFile(u32 file) const {
    return KindOf(browser_.List()->files[file].Type(), browser_.List()->ArchiveName(file));
}

u32 StorageExplorer::VariantShown(u32 item) const {
    const io::StorageView& view = browser_.View();
    if (item == kNone || view.VariantCount(item) == 0)
        return kNone;
    return view.variantStart[item] + (view_ == ExplorerView::Grid ? cards_.VariantOf(view, item) : 0);
}

void StorageExplorer::ShowInPreview(u32 file, u32 variant) {
    shown_ = file;
    shownPath_ = file == kNone ? std::string() : browser_.List()->ArchivePath(file);
    shownDressed_ = DressedOf(file, variant);
    shownKind_ = file == kNone ? StorageFileKind::Mdx : KindOfFile(file);
}

void StorageExplorer::SetMultiSelect(bool on) {
    if (multiSelect_ == on)
        return;
    multiSelect_ = on;
    // Back to one: the file the preview shows is the one that stays.
    if (!on && selection_.size() > 1)
        SelectOnly(shown_);
}

void StorageExplorer::SelectOnly(u32 file, u32 variant) {
    selection_.assign(1, file);
    selected_ = {file};
    anchor_ = file;
    ShowInPreview(file, variant);
}

void StorageExplorer::ClickFile(u32 file, u32 variant, const std::function<std::vector<u32>()>& listed) {
    const ImGuiIO& io = ImGui::GetIO();
    const ClickModifiers mods{multiSelect_ && io.KeyCtrl, multiSelect_ && io.KeyShift};
    notice_.clear();
    waiting_.clear();
    // Only a run needs every file listed.
    const std::vector<u32> files = mods.shift && listed ? listed() : std::vector<u32>{};
    ClickSelect(selection_, anchor_, file, files, mods, kNone);
    selected_ = {selection_.begin(), selection_.end()};
    // The preview shows the one clicked while it is selected, else the last.
    if (IsSelected(file))
        ShowInPreview(file, variant);
    else
        ShowInPreview(selection_.empty() ? kNone : selection_.back());
}

void StorageExplorer::SelectAll(std::vector<u32> listed) {
    if (listed.empty())
        return;
    selected_.clear();
    selection_.clear();
    for (const u32 file : listed)
        if (selected_.insert(file).second)
            selection_.push_back(file);
    if (!IsSelected(shown_))
        ShowInPreview(selection_.front());
}

// ---------------------------------------------------------------------------
// Opening files
// ---------------------------------------------------------------------------

std::string StorageExplorer::TitleOf(u32 file) const {
    const io::StorageView& view = browser_.View();
    if (view.itemTitle.empty())
        return {};
    if (view_ == ExplorerView::Grid)
        for (const u32 item : browser_.CurrentRows().items)
            if (view.FileOf(item) == file)
                return std::string(view.Title(item));
    const auto at = std::find(view.itemFile.begin(), view.itemFile.end(), file);
    return at == view.itemFile.end() ? std::string() : std::string(view.Title(static_cast<u32>(at - view.itemFile.begin())));
}

std::string StorageExplorer::DressedOf(u32 file, u32 variant) const {
    const io::StorageView& view = browser_.View();
    if (file == kNone || view.variantDressed.empty())
        return {};
    if (variant == kNone)
        if (const u32 item = browser_.ItemOfFile(file);
            item != kNone && view.VariantCount(item) != 0 && view.FileOf(item) == file)
            variant = view.variantStart[item];
    return std::string(view.Dressed(variant));
}

ActivatedFile StorageExplorer::ActivatedOf(u32 file, std::shared_ptr<io::IContentProvider> provider) const {
    ActivatedFile af;
    af.path = browser_.List()->ArchivePath(file);
    af.kind = KindOfFile(file);
    af.isEffect = IsEffectKind(af.kind);
    af.isTexture = af.kind == StorageFileKind::Texture;
    af.heroes = IsHeroes();
#if WDX_ENABLE_OVERWATCH
    if (browser_.Product() == ProductId::Overwatch)
        af.title = TitleOf(file);
#endif
    if (const std::string dressed = file == shown_ ? shownDressed_ : DressedOf(file); !dressed.empty()) {
        const std::size_t end = dressed.find('\n');
        af.path = dressed.substr(0, end);
        af.outfit = dressed.substr(end + 1);
        af.title = TitleOf(file);
    }
    af.provider = std::move(provider);
    if (deliverBytes_) {
        if (auto data = SourceOf(file).ReadFile(af.path)) {
            af.bytes = std::move(*data);
            af.hasBytes = true;
        }
    }
    return af;
}

void StorageExplorer::Activate(std::vector<u32> files) {
    if (files.empty())
        return;
    if (checked_) {
        HandOver(files);
        return;
    }
    waiting_ = std::move(files);
    notice_ = Tx(Say::Waiting);
    noticeTip_.clear();
}

void StorageExplorer::HandOver(const std::vector<u32>& files) {
    notice_.clear();
    if (files.empty())
        return;
    if (browser_.Product() != ProductId::Neutral && !gameLocked_) {
        const ExplorerMark mark = MarkOf(files.front());
        std::erase_if(recent_, [&](const ExplorerMark& other) { return other.Same(mark); });
        recent_.insert(recent_.begin(), mark);
        if (recent_.size() > kMaxRecent)
            recent_.resize(kMaxRecent);
    }
    // They leave together, through one provider for each build.
    std::vector<std::shared_ptr<io::IContentProvider>> providers(buildSources_.size() + 1);
    const auto providerOf = [&](u32 file) {
        const std::size_t build = std::min<std::size_t>(browser_.List()->BuildOf(file), buildSources_.size());
        if (!providers[build])
            providers[build] = build == 0 ? DetachedProvider() : ProviderOfBuild(buildSources_[build - 1].product);
        return providers[build];
    };
    if (files.size() == 1 || !onActivateMany_) {
        if (onActivate_)
            onActivate_(ActivatedOf(files.front(), providerOf(files.front())));
        return;
    }
    std::vector<ActivatedFile> out;
    out.reserve(files.size());
    for (const u32 file : files)
        out.push_back(ActivatedOf(file, providerOf(file)));
    onActivateMany_(out);
}

bool StorageExplorer::BuildActivateButton() {
    if (shown_ == kNone)
        return false;
    std::string use = !activateLabel_.empty()                       ? activateLabel_
                      : shownKind_ == StorageFileKind::Texture ? Tx(Say::UseTexture)
                                                               : Tx(Say::OpenInViewer);
    if (selection_.size() > 1 && !activateManyLabel_.empty()) {
        char many[160];
        std::snprintf(many, sizeof(many), activateManyLabel_.c_str(), static_cast<int>(selection_.size()));
        use = many;
    }
    if (ImGui::SmallButton(use.c_str()))
        Activate(selection_.empty() ? std::vector<u32>{shown_} : selection_);
    return true;
}

// ---------------------------------------------------------------------------
// Favourites
// ---------------------------------------------------------------------------

ExplorerMark StorageExplorer::MarkOf(u32 file) const {
    return {Target(), ExplorerMark::Kind::File, browser_.List()->PathOf(file), browser_.List()->IdOf(file)};
}

ExplorerMark StorageExplorer::MarkOfFolder(u32 folder) const {
    return {Target(),
            Look() == io::StorageLook::Smart ? ExplorerMark::Kind::SmartFolder : ExplorerMark::Kind::RawFolder,
            browser_.View().PathOf(folder)};
}

void StorageExplorer::RenameMarks() {
    for (std::vector<ExplorerMark>* marks : {&favourites_, &recent_})
        for (ExplorerMark& mark : *marks)
            if (mark.kind == ExplorerMark::Kind::File && mark.target == Target())
                if (const u32 file = browser_.List()->Find(mark.path, mark.id); file != kNone)
                    mark = MarkOf(file);
}

bool StorageExplorer::IsFavourite(const ExplorerMark& mark) const {
    return std::any_of(favourites_.begin(), favourites_.end(),
                       [&](const ExplorerMark& other) { return other.Same(mark); });
}

void StorageExplorer::ToggleFavourite(const ExplorerMark& mark) {
    if (std::erase_if(favourites_, [&](const ExplorerMark& other) { return other.Same(mark); }) == 0)
        favourites_.push_back(mark);
}

void StorageExplorer::GoToMark(const ExplorerMark& mark) {
    if (TickBuildOf(mark))
        return;
    const io::StorageLook look =
        mark.kind == ExplorerMark::Kind::SmartFolder ? io::StorageLook::Smart : io::StorageLook::Raw;
    if (mark.kind == ExplorerMark::Kind::File) {
        const u32 file = browser_.List()->Find(mark.path, mark.id);
        if (file == kNone) {
            notice_ = Tx(Say::Gone, mark.path);
            noticeTip_.clear();
            return;
        }
        back_.push_back(Here());
        forward_.clear();
        Reveal(file);
        Listed();
        SelectOnly(file);
        return;
    }
    if (look != browser_.Look())
        TakeLook(look);
    const u32 folder = browser_.View().FindFolder(mark.path);
    if (folder == kNone) {
        notice_ = Tx(Say::Gone, mark.path);
        noticeTip_.clear();
        return;
    }
    Go(mark.path);
    RevealFolder(folder);
}

// ---------------------------------------------------------------------------
// The frame
// ---------------------------------------------------------------------------

void StorageExplorer::SetSearchText(const std::string& text) {
    std::snprintf(searchText_, sizeof(searchText_), "%s", text.c_str());
    searchDelay_ = 0.0f; // a host setting it is not typing: apply at once
    browser_.SetFilter(searchText_);
}

void StorageExplorer::SetIconSize(float px) {
    iconSize_ = std::clamp(px, kMinIcon, kMaxIcon);
}

void StorageExplorer::NewFrame(float dt) {
    // The search box's typing debounce, counted down here rather than in
    // BuildSearchBar so a panel the host stopped drawing still settles.
    if (searchDelay_ > 0.0f)
        searchDelay_ = std::max(0.0f, searchDelay_ - dt);

    // What the last frame's UI asked for, BEFORE anything references the
    // (about-to-be-cleared) thumbnails. Clear() waits for the GPU to finish with
    // the old cells' targets first.
    const std::vector<std::function<void()>> steps = std::exchange(staged_, {});
    for (const std::function<void()>& step : steps)
        step();

    if (background_) {
        openingFor_ += dt;
        if (std::optional<io::StorageContents> contents = loader_.Take())
            Adopt(std::move(*contents));
        if (const std::optional<std::string> error = loader_.TakeError())
            LoadFailed(*error);
        FollowListfile(dt);
    }

    provider_->Pump();
    for (const BuildSource& source : buildSources_)
        source.provider->Pump();

    ++frameCounter_;
    pool_->BeginFrame(frameCounter_);
    textures_->BeginFrame(frameCounter_);
}

bool StorageExplorer::Loading() const {
    return loader_.Busy() || (pool_ && pool_->Loading());
}

bool StorageExplorer::CellsPlay() const {
    return pool_ && pool_->AnyShown();
}

renderer::SceneId StorageExplorer::DebugFirstCellScene() const {
    return pool_ ? pool_->DebugFirstCellScene() : 0;
}

void StorageExplorer::RenderThumbnails(float dt) {
    // Images first, and outside the settings guard below: a decode reads bytes
    // and uploads a texture, which touches neither the render settings nor the
    // active scene. Here rather than in BuildWindow because the budget should
    // be spent on what the frame ACTUALLY asked for, which is only known once
    // the draw list is built.
    textures_->EndFrame();

    if (!thumbnailsWaitFor_.expired())
        return;

    // Cell render state (mode, SD-HDR, HD overlay) is each cell SCENE's own
    // now — nothing to save or restore on that axis. What is still global is
    // the display styling: force the floor grid off and clear the cells to
    // the panel background, then put both back for the host's main view.
    auto& s = svc_.Settings();
    const auto savedFlags = s.GetDisplayFlags();
    const std::uint32_t savedBg = s.BackgroundColorRaw();

    auto tf = savedFlags;
    tf.showGrid = false;
    s.SetDisplayFlags(tf);
    const ImVec4 bg = ImGui::GetStyle().Colors[ImGuiCol_WindowBg];
    s.SetBackgroundColor(static_cast<unsigned char>(bg.x * 255.0f),
                         static_cast<unsigned char>(bg.y * 255.0f),
                         static_cast<unsigned char>(bg.z * 255.0f));

    pool_->RenderVisible(dt);

    s.SetDisplayFlags(savedFlags);
    s.SetBackgroundColor(static_cast<unsigned char>(savedBg & 0xFF),
                         static_cast<unsigned char>((savedBg >> 8) & 0xFF),
                         static_cast<unsigned char>((savedBg >> 16) & 0xFF));
}

} // namespace whiteout::flakes::tools

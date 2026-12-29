#pragma once

// StorageExplorer — the embeddable model/storage explorer panel. Browses a CASC
// archive and renders live model/effect thumbnails, each in its own
// RenderService scene + offscreen viewport, as either a grid of icons or a
// tree beside one large preview (ExplorerView). Owns NO window / gfx device / ImGui
// context: a host supplies all three plus a shared RenderService, then drives
// the per-frame contract each frame, in order:
//
//   NewFrame(dt)         — pump the explorer's provider + apply staged nav
//   BuildWindow(&open)   — build the panel window (emits ImGui::Image cmds)
//   RenderThumbnails(dt) — render visible cells into their targets (settings
//                          guarded so the host's main view is untouched)
//
// See STORAGE_EXPLORER_DESIGN.md.

#include "explorer_cards.h"
#include "explorer_outline.h"
#include "explorer_state.h" // ExplorerView, ExplorerState
#include "io/storage/install_builds.h"
#include "io/smart/smart_words.h"
#include "io/storage_browser.h"
#include "io/storage_loader.h"
#include "texture_thumbnail_cache.h"
#include "thumbnail_pool.h"

#include "renderer/render_service.h"
#include "renderer/types.h"
#include "whiteout/flakes/gfx_types.h"

#include <cstdint>
#include <functional>
#include <memory>
#include <optional>
#include <span>
#include <string>
#include <unordered_set>
#include <vector>

struct ImVec2;

namespace whiteout::flakes::io {
class FileContentProvider;
class IContentProvider;
} // namespace whiteout::flakes::io

namespace whiteout::flakes::tools {

// Concrete type of an activated file (a model dialect, an effect dialect, or
// an image). Texture is the one kind that is not drawn as a scene: it has no
// actor, no camera and no animation — the file is already the picture. A
// FaceFX actor has no picture at all: its preview is the bones it binds. Nor has
// an M3a, which is animations for a model it does not name.
// A D2rUnit is drawn as the whole character, as the viewer opens it. A
// D2rEffect is a `.particles`, the PopcornFX bake a `.pkb` is.
enum class StorageFileKind { Mdx, Mdl, Pkb, Pkfx, M2, M3, Texture, Wmo, FaceFx, D2rModel, D2rUnit, D2rEffect, M3a };

// Handed to the activate callback when a file is double-clicked. `path` (the
// CASC-native archive path) and `provider` (the storage it lives in, the
// consumer's own: see DetachedProvider) are always set; `bytes` is filled only when DeliverBytes() is on — the panel reads the
// file synchronously and hands the consumer the content directly.
struct ActivatedFile {
    std::string path;
    StorageFileKind kind = StorageFileKind::Mdx;
    bool isEffect = false;  // kind is Pkb/Pkfx/D2rEffect
    bool isTexture = false; // kind is Texture
    bool heroes = false;    // browsed out of the Heroes install, not StarCraft II's
    std::string title;      // the list's name for a file whose own is an id (Overwatch), or for an outfit
    std::string outfit;     // what the Diablo IV character at `path` wears; empty for a plain open
    std::shared_ptr<io::IContentProvider> provider;
    bool hasBytes = false;
    std::vector<std::uint8_t> bytes;
};

// Everything a host knows about where one product's storage lives: its install
// override, plus the listfile and TACT key list. An empty `installPath` means
// "whatever this machine has detected".
// One storage a host already knows about, offered by name in the File menu.
// A host that has resolved its installs itself — out of its own settings,
// where a game combo driven by BlizzardGameFinder would not look — lists them
// here rather than making the user re-find them with the folder picker. The
// order is the host's; the first is what it opened.
struct NamedRoot {
    std::string label; // "Warcraft III Reforged"
    std::string root;  // the install directory
};

struct GameStorageKeys {
    std::string installPath;
    std::string listfilePath;
    std::string tactKeyPath;
    // Which of the install's builds, as FileContentProvider::CascProductCode.
    std::string productCode;
};

class StorageExplorer {
public:
    // Borrows the host's RenderService. The gfx device must already be up — the
    // ctor creates the thumbnail pool, which allocates offscreen targets.
    explicit StorageExplorer(renderer::RenderService& svc);
    ~StorageExplorer();

    StorageExplorer(const StorageExplorer&) = delete;
    StorageExplorer& operator=(const StorageExplorer&) = delete;

    // Open a CASC archive root; points the explorer's OWN provider at it and
    // clears the thumbnail pool. Returns false + fills LastError() on failure.
    bool OpenCasc(const std::string& root);

    // Open @p root as whatever it actually is (io::StorageBrowser::OpenAuto's
    // rule): a CASC install, a directory of .mpq archives, a single archive,
    // or a loose folder.
    //
    // This is what a host should call when it was handed "the Warcraft III
    // install" and cannot know which generation it got — a Reforged install is
    // CASC, a 1.2x one is four MPQs in a directory, and OpenCasc on the latter
    // fails with a message about a missing .build.info that tells the user
    // nothing they can act on.
    bool OpenStorage(const std::string& root);

    // The host's own MPQ load order, applied to every open from here on.
    //
    // A host that lets the user edit which archives are read - and in what
    // order - has to browse the same set it reads, or the picker offers files
    // the reader behind it will not produce. io::OpenWithArchives is what
    // decides how the list combines with whatever `root` turns out to be;
    // the rule is written out there.
    //
    // Absolute paths, highest priority first. Empty (the default) leaves every
    // open exactly as it was.
    void SetArchiveOverride(std::vector<std::string> files) {
        archiveOverride_ = std::move(files);
    }
    const std::vector<std::string>& ArchiveOverride() const {
        return archiveOverride_;
    }

    // Storages to list by name at the top of the File menu, each opened with
    // OpenStorage. Purely additive: the folder picker stays below them, and a
    // host that sets none gets the menu it had. The entry matching the open
    // root is check-marked, so the menu also answers "which one am I in?".
    void SetNamedRoots(std::vector<NamedRoot> roots) {
        namedRoots_ = std::move(roots);
    }
    const std::vector<NamedRoot>& NamedRoots() const {
        return namedRoots_;
    }

    bool IsOpen() const {
        return browser_.IsOpen();
    }
    // The open succeeded but enumerated nothing browsable — a different state
    // from !IsOpen(), and the one an id-keyed World of Warcraft root opened
    // without a listfile lands in.
    bool IsEmpty() const {
        return openedEmpty_;
    }
    // Jump the browser to a folder (display form, '\\'-separated, "" = root) and
    // clear the thumbnail pool. Lets a host deep-link into a folder on open.
    void NavigateTo(const std::string& displayPath);
    const std::string& Root() const {
        return browser_.Root();
    }
    const std::string& LastError() const {
        return lastError_;
    }

    // Open storages in the background (storage_loader.h): the panel shows the
    // list kept from last time at once, if there is one, and a bar until then.
    // Off, as at first, an open returns when it is done, which is what the
    // headless self-tests want: they have no frames for a bar.
    void SetBackgroundLoading(bool on) {
        background_ = on;
    }

    // An open is under way and there is nothing to show of it yet.
    bool Opening() const {
        return opening_;
    }
    // More is to come of it: the storage behind a kept list, the folders of
    // Smart Explore, or a thumbnail on screen.
    bool Loading() const;
    // A model or an effect plays in a cell on screen.
    bool CellsPlay() const;

    // Smart Explore's words, in the user's language, and the language to read
    // the games' own names in. New ones while a storage is open sort it again.
    void SetSmartWords(const io::SmartWords& words);

    // Files sorted by what they are, or the folders the storage has. Smart is
    // where a game starts, if there is a Smart look at it; which one the user
    // took is remembered for each game.
    void SetLook(io::StorageLook look);
    io::StorageLook Look() const {
        return browser_.Look();
    }

    // ---- Per-frame host contract (call in this order) ----
    void NewFrame(float dt);
    void BuildWindow(bool* pOpen);
    void RenderThumbnails(float dt);

    // Archive path (CASC-native separators) of the last single-clicked file.
    const std::string& Selected() const {
        return shownPath_;
    }

    // Test hook: the scene of the first live thumbnail cell (0 if none). The
    // day/night rig is per scene, so a gate has to make this one active before
    // it can ask whether a preview is lit.
    renderer::SceneId DebugFirstCellScene() const;

    // ---- Which game, and which of its file types ----
    //
    // The two are one control: what a filter even *means* depends on the game
    // open, so the panel offers a game combo and a checkbox per type that game
    // ships (io::BrowseTypesFor). Picking a game opens its detected install.
    // Returns false and fills LastError() when that install is not there.
    //
    // @p heroes picks Heroes of the Storm, which is a browse TARGET rather than
    // a product: it shares ProductId::Sc2 with StarCraft II because it shares a
    // render profile, and the two are separate installs one path cannot name.
    // Ignored for every other game. The browser still reads Sc2 off the build
    // config, so the provider, the profile and the thumbnail pool need nothing.
    bool OpenGame(ProductId game, bool heroes = false);
    ProductId Game() const {
        return browser_.Product();
    }
    // Whether what is open is the Heroes install rather than StarCraft II's.
    // Detected by the browser from the build config, so a hand-picked install
    // directory answers exactly as the combo's own entry does.
    bool IsHeroes() const {
        return browser_.IsHeroes();
    }

    void SetBrowseTypes(io::BrowseType types) {
        browser_.SetEnabledTypes(types);
    }
    // Narrow what the next open WALKS for, not merely what it lists — see
    // io::StorageBrowser::SetOpenTypes. A picker that shows one kind should
    // set this to that kind before opening; SetBrowseTypes alone still pays
    // for the tree it then hides.
    void SetOpenTypes(io::BrowseType types) {
        browser_.SetOpenTypes(types);
    }
    io::BrowseType BrowseTypes() const {
        return browser_.EnabledTypes();
    }
    // Show the game combo + type checkboxes in the panel so the end-user can
    // switch too (default true). Hide it to lock what SetBrowseTypes chose. The
    // search box, the zoom and the view switch are part of the browser itself
    // and stay either way.
    void SetFilterUIVisible(bool on) {
        filterUiVisible_ = on;
    }

    // ---- Picker mode ----
    //
    // A host that browses on behalf of something already tied to one game (a
    // texture field on a Warcraft III model) locks the panel to it: the game is
    // shown but not switchable, and the File menu, which opens other storages,
    // is gone. The host picks the game with OpenGame. Types locked hides the
    // checkboxes and keeps whatever SetBrowseTypes chose.
    void SetGameLocked(bool on) {
        gameLocked_ = on;
    }
    void SetTypesLocked(bool on) {
        typesLocked_ = on;
    }
    // The ImGui window name; a second panel needs its own or the two merge.
    // Unset, it is the panel's own title.
    void SetWindowTitle(std::string title) {
        windowTitle_ = std::move(title);
    }
    // What the preview's activate button says, for every kind ("Use this
    // file"). Empty keeps "Use this texture" / "Open in viewer".
    void SetActivateLabel(std::string label) {
        activateLabel_ = std::move(label);
    }

    // Several files at once, for a host whose pick takes a run of them (a
    // flipbook's frames). Off by default. On, Ctrl+click adds or removes a
    // file, Shift+click takes the run from the last one clicked, Ctrl+A every
    // file listed, and the activate button hands them all to the
    // SetOnActivateMany callback in the order they were selected. A
    // double-click still activates the one file under it.
    void SetMultiSelect(bool on);
    bool MultiSelect() const {
        return multiSelect_;
    }
    // The activate button's label over several files, with one %d for how
    // many ("Use %d files"), and a line under it saying how they are selected.
    // The host's words.
    void SetMultiSelectLabels(std::string activateMany, std::string hint) {
        activateManyLabel_ = std::move(activateMany);
        multiSelectHint_ = std::move(hint);
    }
    std::size_t SelectionCount() const {
        return selection_.size();
    }

    // Which browser the panel shows. The user drives this with the switch in
    // the panel's top-right corner; a host can preselect one. Switching to the
    // tree reveals the folder the grid was in, so the two feel like one
    // browser rather than two places.
    void SetView(ExplorerView view);
    ExplorerView View() const {
        return view_;
    }

    // ---- Session state (see ExplorerState) ----
    //
    // A host that wants the panel to come back as it was reads State() while
    // the panel is open and settled (IsOpen() && !Opening(); anything else
    // describes a panel that is between storages) and hands it to RestoreState
    // once, right after construction and BEFORE Sync - which prefers the
    // restored game over its own fallback.
    ExplorerState State() const;
    void RestoreState(const ExplorerState& state);

    // Free-text filter over the current folder (io::MatchesFilter syntax:
    // substrings, `*`/`?` globs, comma-separated alternatives, `-` to exclude).
    // Same box the panel's own search field drives; applied at once (typing in
    // the box is what waits — see kSearchDebounce).
    void SetSearchText(const std::string& text);
    const char* SearchText() const {
        return searchText_;
    }

    // Grid icon edge length in logical pixels, clamped to [48, 320]. Also the
    // size each thumbnail RENDERS at, so shrinking the icons makes a screenful
    // cheaper rather than merely denser. The user drives this with the panel's
    // zoom slider or Ctrl+wheel over the grid.
    void SetIconSize(float px);
    float IconSize() const {
        return iconSize_;
    }

    // Listfile and TACT key list to open a World of Warcraft install with. Its
    // root is id-keyed: without a listfile a browse of it is *empty*, not
    // merely unnamed. Passing what the host's own provider uses also means the
    // panel shares that storage rather than opening a second one. Applied on
    // the next open.
    void SetCascKeys(std::string listfilePath, std::string tactKeyPath) {
        listfilePath_ = std::move(listfilePath);
        tactKeyPath_ = std::move(tactKeyPath);
        browser_.SetCascKeys(listfilePath_, tactKeyPath_);
    }

    // Where those settings come from, ASKED at the moment a product is opened
    // rather than pushed once. A host acquires them at times it has no reason
    // to tell the panel about — a listfile adopted beside a loose model, an
    // install path typed into its own settings — and they are per product,
    // which the panel's game combo can switch independently of the host. Both
    // are why a one-shot SetCascKeys goes stale: it captures one product's
    // state at one instant. Optional; a host that knows its keys up front can
    // keep calling SetCascKeys.
    using GameKeysCb = std::function<GameStorageKeys(ProductId)>;
    void SetGameKeys(GameKeysCb cb) {
        gameKeys_ = std::move(cb);
    }

    // Reconcile the panel with the host's storage settings. Cheap, idempotent,
    // and meant to be called every time the panel is shown:
    //  - nothing open yet -> open `fallback` (the host's current product);
    //  - already open     -> re-resolve THAT product's keys and reopen only if
    //                        they moved.
    // Where an open panel points is the user's own business (its game combo and
    // folder picker both write it), so Sync never moves it — a close/reopen
    // keeps the folder they were in, while a listfile acquired in between still
    // takes effect.
    void Sync(ProductId fallback);

    // Whether the activate callback receives the file's bytes (DeliverBytes
    // true — the panel reads the file synchronously) or just its path + provider
    // (false, the default — the consumer reads it however it wants, or not).
    void SetDeliverBytes(bool on) {
        deliverBytes_ = on;
    }
    bool DeliverBytes() const {
        return deliverBytes_;
    }

    // What the FaceFX actor preview reads an actor with: the model nodes it
    // binds, from the file's bytes and its path; nothing for a file that is
    // not one. A host that links FrostFace sets it; unset, no actor is read.
    using ActorReader =
        std::function<std::optional<std::vector<std::string>>(std::span<const std::uint8_t>, const std::string&)>;
    void SetActorReader(ActorReader reader) {
        actorReader_ = std::move(reader);
        actorOf_.clear();
    }

    // Fired on a model/effect double-click ("open this"). See ActivatedFile.
    using ActivateCb = std::function<void(const ActivatedFile&)>;
    void SetOnActivate(ActivateCb cb) {
        onActivate_ = std::move(cb);
    }
    // Fired by the activate button over a selection of several (SetMultiSelect).
    using ActivateManyCb = std::function<void(const std::vector<ActivatedFile>&)>;
    void SetOnActivateMany(ActivateManyCb cb) {
        onActivateMany_ = std::move(cb);
    }

    // Fired when a storage was opened and Provider() reads it, and again when more
    // of its builds are shown.
    void SetOnOpened(std::function<void()> cb) {
        onOpened_ = std::move(cb);
    }
    // No model is drawn into a thumbnail while @p something lives: a host
    // reading what the game's models need (its catalog) would find the first
    // of them reading it on the thread that draws.
    void HoldThumbnailsFor(std::weak_ptr<const void> something) {
        thumbnailsWaitFor_ = std::move(something);
    }

    // The CASC-backed provider the panel reads through.
    std::shared_ptr<io::IContentProvider> Provider() const;
    // One for each build of the game that is shown: that one, unless its build is
    // hidden, and those of the others.
    std::vector<std::shared_ptr<io::IContentProvider>> ShownProviders() const;
    // A new provider on the storage the panel shows, configured as the panel's
    // is now. What a file leaves the panel with: the panel re-points its own
    // at every game it opens and every tier a thumbnail comes from, and a
    // document reading through it would follow (its next rebuild reads its
    // textures out of whatever game the panel went on to).
    std::shared_ptr<io::FileContentProvider> DetachedProvider() const;

private:
    // The one open path. `kind` unset means "work out what @p root is"
    // (io::ClassifyStorage); set pins it, which is what OpenCasc and Sync's
    // reopen want. `productCode` is a game's own setting, so it comes with the
    // open that knows the game: a root picked by hand gets none.
    bool OpenInternal(const std::string& root, std::optional<io::StorageKind> kind,
                      std::string productCode = {});
    // Take what the loader has. The first contents of an open point the panel's
    // provider at the storage; a later one takes the place of what is shown, and
    // folders, selection and scroll place stay.
    void Adopt(io::StorageContents contents);
    void SettleOn(const io::StorageInfo& info);
    void OpenFailed(const std::string& why);
    // Load the open storage once more, with what shows staying until then.
    void Reload();
    void StartLoad();
    void LoadFailed(const std::string& why);

    // ---- Builds of one install (explorer_builds.cpp) ----
    //
    // Retail, a test realm and Classic can share one directory. The panel opens the
    // one Settings names; the others the user ticks are listed with it, each in a
    // folder of its own (storage_join.h) and read through a provider of its own.
    void FindBuilds(const std::string& root, std::optional<io::StorageKind> kind);
    // The code of the build Settings names.
    const std::string& OwnBuild() const;
    // The codes of the ticked builds, in the install's order.
    std::vector<std::string> TickedBuilds() const;
    // Remember @p products as the ticked ones of this game.
    void KeepTicked(const std::vector<std::string>& products);
    void RequestBuilds(); // into request_, as they are ticked
    void TickBuild(const std::string& product, bool on);
    // Providers for the builds of the list just shown. True when one is new.
    bool FollowBuilds(const io::StorageList& list);
    // What reads @p file where it is not of the build provider_ reads; else null.
    std::shared_ptr<io::FileContentProvider> OtherSourceOf(u32 file) const;
    io::FileContentProvider& SourceOf(u32 file) const;
    std::shared_ptr<io::FileContentProvider> ProviderOfBuild(const std::string& product) const;
    // Whether @p mark is in a build that is not ticked, which this ticks.
    bool TickBuildOf(const ExplorerMark& mark);
    void BuildBuildsButton(float rightEdge);

    // The staged part of RestoreState that the storage shown so far can take.
    void ApplyStagedRestore();
    void OpenCascDialog(); // native folder picker → OpenStorage
    // What the host says @p target's storage is, with the detected install filled
    // in where it named none. Resolves only — opens nothing.
    GameStorageKeys ResolveGame(const BrowseTarget& target) const;
    BrowseTarget Target() const {
        return {browser_.Product(), browser_.IsHeroes()};
    }
    // Overwatch's listfile, looked at every other second: an edit shows without
    // a reopen.
    void FollowListfile(float dt);

    // ---- The window's parts (explorer_bars.cpp, _grid.cpp, _tree.cpp, _preview.cpp) ----
    void BuildMenuBar();
    void BuildFavouritesMenu();
    void BuildOpening();   // the bar while there is nothing to show
    void BuildLoading();   // the same in the menu bar, once there is
    void BuildFilterBar(); // game combo + one checkbox per browsable type
    void BuildSearchBar(); // search box + match count + zoom
    void BuildPlaceBar();  // back, forward, up and the path
    void BuildEmptyHint(); // why an opened storage enumerated nothing
    void BuildNotice();    // what the last click came to, when that was nothing
    void BuildGrid();      // one folder of cells
    struct GridShape;
    void BuildCells(std::size_t first, std::size_t end, int cols, float pitch, const GridShape& shape);
    void BuildCell(std::size_t cell, const GridShape& shape);
    gfx::TextureHandle CoverOf(u32 folder, float cell);
    void BuildCardSwitch(u32 item, const ImVec2& at, float width);
    void BuildVariantsPopup(u32 item);
    void BuildTree();                              // outline + preview panes
    void BuildTreePane(float width, float height); // the outline half
    void BuildTreeRow(std::size_t index);
    void TreeKeys();
    // What a row is called whatever the list: a folder's path, or `*` and a file's.
    std::string PathOfRow(const OutlineRow& row) const;
    void BuildPreviewPane(); // the one-thumbnail half
    void BuildPicture(const ImVec2& p0, const ImVec2& p1);
    void BuildActorPreview(); // ...of a FaceFX actor: its bones
    void BuildContextMenu();
    void Keys(); // of the whole panel

    // ---- Going places ----
    //
    // Staged, and done at the start of the next frame: a folder change drops
    // thumbnails the frame being drawn still samples, and changes the very rows
    // it is drawn from.
    struct Place {
        io::StorageLook look = io::StorageLook::Raw;
        std::string path;
    };
    void Stage(std::function<void()> step) {
        staged_.push_back(std::move(step));
    }
    Place Here() const {
        return {browser_.Look(), browser_.CurrentPath()};
    }
    // Go to a folder of the shown look, as the user does: it can be gone back from.
    void Go(const std::string& path);
    void GoUp();
    void GoBack(bool forward);
    void Show(const Place& place);
    void TakeLook(io::StorageLook look); // SetLook's staged part
    // Open the folder of @p file in both views and scroll to it.
    void Reveal(u32 file);
    void RevealFolder(u32 folder);
    void Listed(); // the listing changed: drop its thumbnails, fade the next in

    // ---- Selection ----
    //
    // Files of the open list. A newer list gives them other numbers: Adopt finds
    // them again by their path.
    static constexpr u32 kNone = io::kNoIndex;
    // A click on a file. Plain, it is the selection. With several allowed,
    // Ctrl adds or removes it and Shift takes the run from the last one
    // clicked through it, over @p listed: every file the view lists, in order,
    // asked for only when a run is taken.
    // @p variant is the one of the view's variants it was clicked as, where it is one.
    void ClickFile(u32 file, u32 variant, const std::function<std::vector<u32>()>& listed);
    // @p file alone, whatever keys are held.
    void SelectOnly(u32 file, u32 variant = kNone);
    void SelectAll(std::vector<u32> listed);
    void ClearSelection();
    bool IsSelected(u32 file) const {
        return selected_.count(file) != 0;
    }
    // The card of @p item shows another of its variants.
    void TurnCard(u32 item, u32 variant);
    // The one of the view's variants that @p item stands for: its card's in the grid.
    u32 VariantShown(u32 item) const;
    // The preview follows @p file, or nothing.
    void ShowInPreview(u32 file, u32 variant = kNone);
    std::vector<u32> GridFiles() const;
    std::vector<u32> TreeFiles() const;
    StorageFileKind KindOfFile(u32 file) const;

    // Hand files to the host ("open this"); held until the storage is open and
    // its list the real one.
    void Activate(std::vector<u32> files);
    void HandOver(const std::vector<u32>& files);
    // What the list calls @p file, by the folder shown before any other it is in.
    // Empty when that is the file's own name.
    std::string TitleOf(u32 file) const;
    // What opens in place of @p file (StorageView::variantDressed), by the row that
    // has it where @p variant does not say; empty for the file itself.
    std::string DressedOf(u32 file, u32 variant = kNone) const;
    ActivatedFile ActivatedOf(u32 file, std::shared_ptr<io::IContentProvider> provider) const;
    // The activate button over the selection. False when nothing is selected.
    bool BuildActivateButton();

    // ---- Favourites and what was opened last ----
    ExplorerMark MarkOf(u32 file) const;
    ExplorerMark MarkOfFolder(u32 folder) const;
    // The marked files take the names the list has for them now.
    void RenameMarks();
    bool IsFavourite(const ExplorerMark& mark) const;
    void ToggleFavourite(const ExplorerMark& mark);
    void GoToMark(const ExplorerMark& mark);
    void ContextFor(u32 file, u32 folder); // open the right-click menu over one of them

    renderer::RenderService& svc_;
    io::StorageBrowser browser_;
    io::StorageLoader loader_;
    io::StorageLoadRequest request_; // of the last open
    // See SetArchiveOverride. Empty means "the host has no list", which is
    // every host that never asked.
    std::vector<std::string> archiveOverride_;
    bool background_ = false;
    bool opening_ = false;
    float openingFor_ = 0.0f; // seconds
    // The storage is open and pictures can be read; and the list is its own, not
    // last time's, so that every file in it is there.
    bool ready_ = false, checked_ = false;
    std::shared_ptr<io::FileContentProvider> provider_;
    std::vector<io::InstallBuild> builds_; // of the open root, when there is a choice
    BrowseTarget buildsOf_;                // the game they are of
    std::vector<ExplorerBuild> ticked_;    // as ExplorerState::builds
    // Of the list's builds but the first, in their order.
    struct BuildSource {
        std::string product;
        std::shared_ptr<io::FileContentProvider> provider;
    };
    std::vector<BuildSource> buildSources_;
    // Where to go once the build it is in is there.
    std::optional<ExplorerMark> goingTo_;
    std::unique_ptr<ThumbnailPool> pool_;
    // Textures do not go through the pool: they are decoded once and sampled,
    // not loaded into a scene and rendered. See texture_thumbnail_cache.h.
    std::unique_ptr<TextureThumbnailCache> textures_;
    // What the last successful open turned out to be, so a reopen driven by
    // Sync goes back to the same kind rather than re-guessing — and, more to
    // the point, does not reopen a classic MPQ install as CASC.
    io::StorageKind openedKind_ = io::StorageKind::Casc;

    std::uint64_t frameCounter_ = 0;
    std::string lastError_;
    ActivateCb onActivate_;
    ActivateManyCb onActivateMany_;
    std::function<void()> onOpened_;
    std::weak_ptr<const void> thumbnailsWaitFor_;
    // Every selected file, in the order selected; one unless SetMultiSelect.
    bool multiSelect_ = false;
    std::vector<u32> selection_;
    std::unordered_set<u32> selected_;
    u32 anchor_ = kNone; // the last file clicked
    ExplorerCards cards_;
    // The one the preview shows, what the provider reads it by, and its kind.
    u32 shown_ = kNone;
    std::string shownPath_;
    std::string shownDressed_; // as StorageView::variantDressed
    StorageFileKind shownKind_ = StorageFileKind::Mdx;
    // Ctrl+A, pressed with the panel focused: the view that lists the files
    // selects them all.
    bool selectAllRequested_ = false;
    std::string activateManyLabel_;
    std::string multiSelectHint_;
    // Files to hand over once they can be.
    std::vector<u32> waiting_;
    std::string notice_, noticeTip_;

    // Kept so a game switch can re-apply them: they belong to the provider's
    // per-product slot, not to one open.
    std::string listfilePath_;
    std::string tactKeyPath_;
    // The build the last open asked for.
    std::string productCode_;
    u64 listfileStamp_ = 0;
    float listfileWait_ = 0.0f;
    GameKeysCb gameKeys_;
    std::vector<NamedRoot> namedRoots_;
    // The root the last open was asked for — not browser_.Root(), which is what
    // the storage resolved it to (a `Data/` suffix, a normalised form). Sync
    // reopens with it, so it has to be the request, not the answer.
    std::string openedRoot_;
    // The open succeeded and enumerated nothing browsable. A distinct state
    // from "no storage open": it is what an id-keyed World of Warcraft root
    // opened without a listfile looks like, and left unsaid it reads as an
    // empty folder rather than as a missing setting.
    bool openedEmpty_ = false;
    bool hasPlaceholders_ = false;
    bool filterUiVisible_ = true;
    bool gameLocked_ = false;
    bool typesLocked_ = false;
    std::string windowTitle_; // empty for the panel's own
    std::string activateLabel_;
    bool deliverBytes_ = false;

    // Search box contents (a plain buffer: ImGui's InputText owns the editing,
    // and the browser is told about it once per frame). `focusSearch_` is set by
    // Ctrl+F and consumed by the next BuildSearchBar.
    char searchText_[128] = {};
    bool focusSearch_ = false;
    // Typing debounce: the box is handed to the browser once the user has
    // stopped typing. Each keystroke re-arms this and NewFrame counts it down.
    // 0 = the box and the browser agree.
    static constexpr float kSearchDebounce = 0.3f; // seconds
    float searchDelay_ = 0.0f;
    float iconSize_ = 128.0f;

    std::vector<std::function<void()>> staged_;
    std::vector<Place> back_, forward_;
    std::vector<BrowseTarget> raw_; // the games shown in Raw
    std::vector<ExplorerMark> favourites_, recent_;
    // What the right-click menu is of; and the card whose variants are listed.
    u32 contextFile_ = kNone, contextFolder_ = kNone, variantsOf_ = kNone;
    bool contextRequested_ = false, variantsRequested_ = false;

    // Open-transition timer: reset to 0 when the listing changes (folder
    // open/ascend, or an open) so the grid fades + slides in. Driven off
    // ImGui's frame DeltaTime in BuildGrid; past its length = settled.
    float navAnimT_ = 1.0f;

    // ---- Staged restore (see ExplorerState / RestoreState) ----
    // Applied by the contents of the first open, and dropped either way: a
    // folder from last session belongs to the storage it was recorded in, so a
    // user who opens a different game first must not land in it. A folder of
    // Smart Explore may come with later contents than the first, and is waited
    // for until all have come.
    std::optional<ExplorerState> restore_;

    // ---- Tree view ----
    ExplorerView view_ = ExplorerView::Tree;
    ExplorerOutline outline_;
    // Scroll to this row at the next draw: a reveal nobody scrolled to is a
    // reveal that did not happen.
    std::optional<OutlineRow> treeScrollTo_;
    bool treeFocusRow_ = false;         // and give it the keyboard
    std::size_t treeFocused_ = ~std::size_t{0}; // the row that has it
    // How far it is scrolled, in rows; and the path of the row at the top, set
    // when a newer list may have other rows above it, to come back to.
    float treeScroll_ = 0.0f;
    std::string treeTop_;
    std::optional<OutlineRow> treeToggle_;
    // Outline pane width in logical pixels; the splitter between the panes
    // drags it.
    float treeSplit_ = 300.0f;

    // The FaceFX actor the preview lists, read once per selection: the file it
    // is from, whether that read as an actor, and the bones a model needs.
    ActorReader actorReader_;
    std::string actorOf_;
    bool actorRead_ = false;
    std::vector<std::string> actorBones_;
};

} // namespace whiteout::flakes::tools

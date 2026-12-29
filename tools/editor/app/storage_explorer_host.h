#pragma once

// ============================================================================
// The Storage Explorer panel embedded in the viewer (Tools ▸ Storage Explorer):
// created on first show, fed each product's install keys, persisted to the
// `[StorageExplorer]` ini section once its state settles. Beside it, the
// Storage Picker: a second panel that texture, effect, model and FaceFX actor
// fields browse with, and `.m3a` files are attached from.
// ============================================================================

#include "whiteout/flakes/enums.h"
#include "whiteout/flakes/types.h"

#include <whiteout/models/wem/profile.h>

#include <functional>
#include <memory>
#include <string>
#include <vector>

namespace whiteout::flakes::io {
class IContentProvider;
} // namespace whiteout::flakes::io
namespace whiteout::flakes::renderer {
class RenderService;
}
namespace whiteout::flakes::tools {
class StorageExplorer;
struct ActivatedFile;
} // namespace whiteout::flakes::tools

namespace whiteout::flakes {

class StorageSession;

class StorageExplorerHost {
public:
    using OnActivate = std::function<void(const tools::ActivatedFile&)>;

    StorageExplorerHost(renderer::RenderService& service, StorageSession& session, OnActivate onActivate);
    ~StorageExplorerHost();

    bool IsOpen() const {
        return open_;
    }
    /// A shown panel is still loading its storage: what a scripted run waits
    /// for. The panel itself is in use meanwhile.
    bool Loading() const;
    /// A model or an effect plays in a cell on screen.
    bool CellsPlay() const;
    /// Showing re-syncs the panel with what the host knows every time, not only
    /// the first: a listfile adopted beside a model opened after the panel was
    /// built would otherwise never reach it. Sync reopens only when something
    /// moved, so the folder being browsed survives a close and reopen.
    void SetOpen(bool on);
    /// Destroy the panel (its thumbnail scenes and offscreen targets) while the
    /// device that owns them is still alive.
    void Shutdown();

    /// Before the UI frame: pump the panel's own provider, apply staged
    /// navigation, and mark its thumbnail cells not yet visible.
    void NewFrame(f32 dt);
    /// Inside the UI frame.
    void BuildWindow();
    /// After the UI frame, before the main pass composites the draw data that
    /// samples them. Juggles the active scene per cell; the caller re-publishes.
    /// False when there was nothing to render.
    bool RenderThumbnails(f32 dt);

    // ---- The Storage Picker (EDIT_MODE_MATERIALS_DESIGN.md §5.5) ----
    //
    // Its own panel, not the explorer: it is locked to the game of the profile
    // being edited — a Warcraft III model's texture has to come out of Warcraft
    // III's storage — and to the one kind of file asked for, and the explorer's
    // own game, folder and filters are left where the user put them. The file
    // picked by a double-click or the preview's button goes to @p onPick, as
    // the game names it (the mod chain dropped: `ToListingPath`), and the
    // picker closes. Closing it cancels the pick.

    /// What a pick takes: a texture, a PopcornFX effect, a model (a `PREM`'s,
    /// or a StarCraft II model particle's), or a FaceFX actor (an `FAFX`
    /// entry's), or a StarCraft II animation file.
    enum class PickKind : u8 { Texture, Effect, Model, FaceFx, Animation };

    /// Arm a pick and show the picker on @p profile's game. A second pick
    /// replaces the first.
    void BeginPick(std::function<void(const std::string& listingPath)> onPick, PickKind kind,
                   ::whiteout::models::wem::ProfileId profile);
    /// The same for a pick that takes several files at once (a run of
    /// textures): Ctrl and Shift extend the picker's selection, and its button
    /// hands @p onPick every one of them, in the order they were selected.
    void BeginPickMany(std::function<void(const std::vector<std::string>& listingPaths)> onPick, PickKind kind,
                       ::whiteout::models::wem::ProfileId profile);
    /// The same, its files whole: the archive path and the storage each lives in,
    /// for a pick that is read there and then rather than named in a field.
    void BeginPickFiles(std::function<void(const std::vector<tools::ActivatedFile>& files)> onPick, PickKind kind,
                        ::whiteout::models::wem::ProfileId profile);
    void CancelPick();
    bool Picking() const {
        return pick_ || pickMany_;
    }
    /// `--ui-shot` only: the picker's search box, so a shot has files listed to
    /// select among.
    void FilterPickerForShot(const std::string& text);

    /// Arm a MODEL pick (the Workshop's donor) and show the explorer: the next
    /// model double-clicked goes to @p onPick whole — its archive path and the
    /// storage it lives in, which a model's siblings are read through — instead
    /// of opening a document. Replaces any pick armed before it.
    void BeginModelPick(std::function<void(const tools::ActivatedFile& file)> onPick);
    bool PickingModel() const {
        return static_cast<bool>(modelPick_);
    }

private:
    /// Save the panel's ini section once its state stops changing — only while
    /// it is open AND settled: a panel mid-open describes the storage it is
    /// leaving, and saving that would hand the next session the wrong game.
    void PollState(f32 dt);
    /// Every explorer activation passes here: to an armed model pick, or to
    /// the host's own handler.
    void Route(const tools::ActivatedFile& file);
    /// A picker activation: to the armed pick when it is the kind asked for.
    void RoutePick(const tools::ActivatedFile& file);
    void RoutePickMany(const std::vector<tools::ActivatedFile>& files);
    bool Wanted(const tools::ActivatedFile& file) const;
    /// Show the picker for the pick just armed.
    void ShowPicker(PickKind kind, ::whiteout::models::wem::ProfileId profile, bool many);
    /// Where a product's storage lives, as both panels are told.
    void ApplyGameKeys(tools::StorageExplorer& panel);
    void PrepareWhatItOpens(tools::StorageExplorer& panel);
    /// A new panel, with all that both of them are told.
    std::unique_ptr<tools::StorageExplorer> MakePanel();
    /// Hand the panels their words again when the language changed.
    void FollowLanguage();
    void MakePicker();
    /// Whether the picker shows the game the armed pick is for.
    bool PickerOnGame() const;
    /// Reopen the picker on that game when an open one shows another.
    void FollowPickGame();

    renderer::RenderService& service_;
    StorageSession& session_;
    OnActivate onActivate_;
    std::function<void(const std::string&)> pick_;
    std::function<void(const std::vector<tools::ActivatedFile>&)> pickMany_;
    std::function<void(const tools::ActivatedFile&)> modelPick_;
    PickKind pickKind_ = PickKind::Texture;
    std::unique_ptr<tools::StorageExplorer> explorer_;
    bool open_ = false;
    std::unique_ptr<tools::StorageExplorer> picker_;
    bool pickerOpen_ = false;
    ProductId pickGame_ = ProductId::Wc3;
    bool pickHeroes_ = false;
    /// What the ini section last held, and how long until it is rewritten. The
    /// state moves continuously while a splitter or a zoom slider is dragged, so
    /// the write waits for it to settle.
    std::string stateKey_;
    f32 saveDelay_ = 0.0f;
    /// Of the catalog the panels have their words from.
    u32 language_ = 0;
};

} // namespace whiteout::flakes

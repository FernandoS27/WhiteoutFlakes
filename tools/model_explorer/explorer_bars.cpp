// The window around the panel's two views: the menu bar with its switches, the
// game and type row, the search row, the path, and what stands in place of the
// files when there are none.

#include "explorer_draw.h"
#include "explorer_text.h"
#include "imgui_dp.h"
#include "imgui_palette.h"
#include "imgui_window_chrome.h"
#include "number_fields.h"
#include "progress_dialog.h"
#include "storage_explorer.h"
#include "string_util.h"

#include "io/smart/smart_view.h"
#if WDX_ENABLE_OVERWATCH
#include "io/ow/ow_names.h"
#include "io/ow/ow_paths.h"
#endif

#include "whiteout/flakes/util/path_utf8.h"

#include <imgui.h>

#include <algorithm>
#include <cmath>
#include <cstdio>
#include <string>

namespace whiteout::flakes::tools {

namespace {

// The games worth offering, in the order the combo lists them. A game with no
// detected install is shown disabled rather than hidden — "StarCraft II is not
// installed" is a more useful answer than a combo that silently has two
// entries on one machine and three on another.
constexpr BrowseTarget kGames[] = {
    {ProductId::Wc3, false}, {ProductId::Wow, false}, {ProductId::Sc2, false}, {ProductId::Sc2, true},
    {ProductId::D3, false},  {ProductId::D2r, false}, {ProductId::D4, false},  {ProductId::Overwatch, false},
};

// The box of one type of file, with the endings it has.
struct TypeRow {
    io::BrowseType type;
    Say say;
    const char* endings; // null for a line without a value
};
constexpr TypeRow kTypes[] = {
    {io::BrowseType::Models, Say::TypeModels, ".mdx/.mdl"},
    {io::BrowseType::Effects, Say::TypeEffects, ".pkb/.pkfx"},
    {io::BrowseType::M2, Say::TypeModels, ".m2"},
    {io::BrowseType::Wmo, Say::TypeWorldObjects, ".wmo"},
    {io::BrowseType::M3, Say::TypeModels, ".m3"},
    {io::BrowseType::Actor, Say::TypeActors, ".acr/.app"},
    {io::BrowseType::D2rUnit, Say::TypeUnits, ".json"},
    {io::BrowseType::D2rModel, Say::TypeModels, ".model"},
    {io::BrowseType::D2rEffect, Say::TypeEffects, ".particles"},
    {io::BrowseType::OwHero, Say::TypeHeroes, nullptr},
    {io::BrowseType::OwModel, Say::TypeModels, ".model"},
    // Last, and unticked at first (io::DefaultEnabledTypes): they are what you go
    // looking for, not what you browse through.
    {io::BrowseType::Textures, Say::TypeTextures, nullptr},
};

// Two spellings of one install directory. Lexical and case-insensitive on
// purpose: what is compared here is a root a host configured against a root an
// open was asked for, which differ in separators, case and a trailing slash and
// in nothing else. Used only to check-mark the File menu, so the worst a
// case-sensitive filesystem can make of it is a mark on the wrong entry.
bool SamePath(const std::string& a, const std::string& b) {
    if (a.empty() || b.empty())
        return false;
    const auto norm = [](const std::string& in) {
        std::string out = ToLowerAscii(PathToUtf8(FsPathFromUtf8(in).lexically_normal()));
        std::replace(out.begin(), out.end(), '/', '\\');
        while (!out.empty() && out.back() == '\\')
            out.pop_back();
        return out;
    };
    return norm(a) == norm(b);
}

std::string_view NameOfPath(std::string_view path) {
    const auto cut = path.find_last_of('\\');
    return cut == std::string_view::npos ? path : path.substr(cut + 1);
}

// Whether the panel has the keyboard and no text field in it does.
bool HasKeys() {
    return !ImGui::GetIO().WantTextInput && ImGui::IsWindowFocused(ImGuiFocusedFlags_RootAndChildWindows);
}

} // namespace

void StorageExplorer::BuildWindow(bool* pOpen) {
    if (pOpen && !*pOpen)
        return;

    ImGui::SetNextWindowSize(ImVec2(ui::Dp(960.0f), ui::Dp(640.0f)), ImGuiCond_FirstUseEver);
    const std::string title =
        windowTitle_.empty() ? std::string(Tx(Say::Title)) + "###Storage Explorer" : windowTitle_;
    // A host that lets the panel close hosts it as one of its windows, with
    // their Minimize and Maximize.
    const bool shown = pOpen ? ui::BeginToolWindow(title.c_str(), pOpen, ImGuiWindowFlags_MenuBar)
                             : ImGui::Begin(title.c_str(), pOpen, ImGuiWindowFlags_MenuBar);
    if (!shown) {
        ImGui::End();
        return;
    }
    BuildMenuBar();

    if (!browser_.IsOpen()) {
        // The game row stays: another game is one way out of a storage that does
        // not open, or takes long to.
        if (filterUiVisible_) {
            BuildFilterBar();
            ImGui::Separator();
        }
        if (opening_)
            BuildOpening();
        else {
            if (!gameLocked_)
                ImGui::TextWrapped("%s", Tx(Say::OpenHint));
            if (!lastError_.empty()) {
                ImGui::Spacing();
                ImGui::PushStyleColor(ImGuiCol_Text, ui::ChromeInk(ImVec4(1, 0.4f, 0.4f, 1)));
                ImGui::TextWrapped("%s", lastError_.c_str());
                ImGui::PopStyleColor();
            }
        }
        ImGui::End();
        return;
    }

    Keys();
    if (filterUiVisible_) {
        BuildFilterBar();
        ImGui::Separator();
    }
    if (!browser_.IsOpen()) { // another game was picked in it
        ImGui::End();
        return;
    }
    // The filter bar first, so the game combo stays reachable: switching game is
    // the way out of a storage that has nothing to show.
    if (openedEmpty_) {
        if (ready_)
            BuildEmptyHint();
        ImGui::End();
        return;
    }
    if (view_ == ExplorerView::Tree)
        BuildTree();
    else
        BuildGrid();
    BuildContextMenu();
    ImGui::End();
}

void StorageExplorer::BuildMenuBar() {
    if (!ImGui::BeginMenuBar())
        return;
    if (!gameLocked_) {
        // Every entry opens another storage, which a locked panel does not.
        if (ImGui::BeginMenu(Tx(Say::File))) {
            // The host's own installs first: switching between the two
            // generations of Warcraft III, which a machine may well have both
            // of, is then one click and no path typed. Check-marked rather
            // than radio-selected, because the user can also be somewhere
            // neither entry describes — and then none of them is marked.
            for (const NamedRoot& entry : namedRoots_) {
                const bool current = SamePath(entry.root, openedRoot_);
                if (ImGui::MenuItem(entry.label.c_str(), nullptr, current) && !current)
                    OpenStorage(entry.root);
                ImGui::SetItemTooltip("%s", entry.root.c_str());
            }
            if (!namedRoots_.empty())
                ImGui::Separator();
            if (ImGui::MenuItem(Tx(Say::OpenFolder)))
                OpenCascDialog();
            ImGui::EndMenu();
        }
        BuildFavouritesMenu();
    }

    // At the right, in the one strip that is there whatever else is: which look
    // and which view you want is a decision you may well be making *because* the
    // other one showed nothing.
    const ImGuiStyle& style = ImGui::GetStyle();
    // Another build may have what the first has not.
    const bool looks = browser_.IsOpen() && (io::HasSmartView(browser_.List()->info) || browser_.HasSmart());
    const float viewWidth = ui::Dp(110.0f);
    const float lookWidth = looks ? SwitchOfTwoWidth(Tx(Say::Smart), Tx(Say::Raw)) + style.ItemSpacing.x : 0.0f;
    const float right = ImGui::GetWindowWidth() - viewWidth - lookWidth - style.WindowPadding.x - style.ItemSpacing.x;
    if (loader_.Busy() && browser_.IsOpen())
        BuildLoading();
    ImGui::SetCursorPosX((std::max)(ImGui::GetCursorPosX(), right));
    if (looks) {
        // What is asked for, not what is shown: Smart may still be on its way.
        bool smart = std::find(raw_.begin(), raw_.end(), Target()) == raw_.end();
        if (SwitchOfTwo("look", Tx(Say::Smart), Tx(Say::Raw), smart))
            SetLook(smart ? io::StorageLook::Smart : io::StorageLook::Raw);
        ImGui::SetItemTooltip("%s", Tx(Say::LookTip));
    }
    ImGui::SetNextItemWidth(viewWidth);
    const bool tree = view_ == ExplorerView::Tree;
    if (ImGui::BeginCombo("##view", Tx(tree ? Say::ViewTree : Say::ViewGrid))) {
        if (ImGui::Selectable(Tx(Say::ViewGrid), !tree))
            Stage([this] { SetView(ExplorerView::Grid); });
        if (ImGui::Selectable(Tx(Say::ViewTree), tree))
            Stage([this] { SetView(ExplorerView::Tree); });
        ImGui::EndCombo();
    }
    ImGui::SetItemTooltip("%s", Tx(Say::ViewTip));
    ImGui::EndMenuBar();
}

void StorageExplorer::BuildFavouritesMenu() {
    if (!browser_.IsOpen() || browser_.Product() == ProductId::Neutral)
        return; // a folder picked by hand has no name to keep a place in it under
    if (!ImGui::BeginMenu(Tx(Say::Favourites)))
        return;
    const auto list = [&](const std::vector<ExplorerMark>& marks) {
        int shown = 0;
        for (const ExplorerMark& mark : marks) {
            if (!(mark.target == Target()))
                continue;
            ImGui::PushID(++shown);
            std::string label(NameOfPath(mark.path));
            if (mark.kind != ExplorerMark::Kind::File)
                label += " \\";
            if (ImGui::MenuItem(label.c_str()))
                Stage([this, mark] { GoToMark(mark); });
            ImGui::SetItemTooltip("%s", mark.path.c_str());
            ImGui::PopID();
        }
        return shown;
    };
    ImGui::PushID("kept");
    if (list(favourites_) == 0)
        ImGui::TextDisabled("%s", Tx(Say::NoFavourites));
    ImGui::PopID();
    const bool any = std::any_of(recent_.begin(), recent_.end(),
                                 [&](const ExplorerMark& mark) { return mark.target == Target(); });
    if (any) {
        ImGui::SeparatorText(Tx(Say::Recent));
        ImGui::PushID("recent");
        list(recent_);
        ImGui::PopID();
        ImGui::Separator();
        if (ImGui::MenuItem(Tx(Say::ClearRecent)))
            std::erase_if(recent_, [&](const ExplorerMark& mark) { return mark.target == Target(); });
    }
    ImGui::EndMenu();
}

void StorageExplorer::BuildLoading() {
    const io::ProgressSnapshot progress = loader_.Progress();
    std::string text = Tx(ready_ ? Say::Sorting : Say::Opening);
    if (!progress.indeterminate)
        text += "  " + std::to_string(static_cast<int>(progress.fraction * 100.0f)) + " %";
    ImGui::TextDisabled("%s", text.c_str());
    if (!ready_)
        ImGui::SetItemTooltip("%s", Tx(Say::Checking));
}

void StorageExplorer::BuildOpening() {
    // A list kept from last time is there in a few frames: no bar for those.
    constexpr float kBarAfter = 0.25f; // seconds
    if (openingFor_ < kBarAfter)
        return;
    ImGui::Spacing();
    ImGui::TextUnformatted(Tx(Say::Opening));
    ImGui::Spacing();
    if (DrawProgressBody(loader_.Progress(), std::min<float>(ImGui::GetContentRegionAvail().x, ui::Dp(460.0f)))) {
        loader_.Cancel();
        opening_ = false;
        lastError_ = Tx(Say::OpenCancelled);
    }
}

// Game first, then a checkbox per type that game ships. One row, because they
// are one decision: which types exist at all is decided by the game, so a
// filter offered without it would be a filter for whatever happened to be open.
void StorageExplorer::BuildFilterBar() {
    ImGui::Spacing(); // clear of the menu bar above
    const BrowseTarget open = Target();

    if (gameLocked_) {
        ImGui::AlignTextToFramePadding();
        ImGui::TextUnformatted(Tx(Say::GameLocked, GameLabel(open)).c_str());
    } else {
        ImGui::SetNextItemWidth(ui::Dp(180.0f));
        if (ImGui::BeginCombo(Tx(Say::Game), GameLabel(open))) {
            for (const BrowseTarget& target : kGames) {
                // Asked through ResolveGame rather than GamePath, so a host override
                // and Heroes' separate root both count as installed.
                const bool installed = !ResolveGame(target).installPath.empty();
                ImGui::BeginDisabled(!installed);
                if (ImGui::Selectable(GameLabel(target), target == open))
                    OpenGame(target.game, target.heroes);
                ImGui::EndDisabled();
                if (!installed && ImGui::IsItemHovered(ImGuiHoveredFlags_AllowWhenDisabled))
                    ImGui::SetTooltip("%s", Tx(Say::NotInstalled));
            }
            ImGui::EndCombo();
        }
    }
    if (!browser_.IsOpen()) // or one that closed under this very row
        return;

    // The boxes wrap onto another line where they do not fit: with no horizontal
    // scrollbar, one past the edge is one nobody can tick.
    const ImGuiStyle& style = ImGui::GetStyle();
    const float rightEdge = ImGui::GetCursorScreenPos().x + ImGui::GetContentRegionAvail().x;
    const auto box = [&](const std::string& label, bool& on) {
        const float width = ImGui::GetFrameHeight() + style.ItemInnerSpacing.x + ImGui::CalcTextSize(label.c_str()).x;
        if (ImGui::GetItemRectMax().x + style.ItemSpacing.x + width < rightEdge)
            ImGui::SameLine();
        return ImGui::Checkbox(label.c_str(), &on);
    };
    // A picker already said which type it wants.
    if (!typesLocked_) {
        const io::BrowseType available = browser_.AvailableTypes();
        io::BrowseType enabled = browser_.EnabledTypes();
        for (const TypeRow& row : kTypes) {
            if (!Any(available & row.type))
                continue;
            bool on = Any(enabled & row.type);
            if (box(row.endings ? Tx(row.say, row.endings) : Tx(row.say), on))
                enabled = on ? (enabled | row.type) : (enabled & ~row.type);
        }
        browser_.SetEnabledTypes(enabled);
    }
    if (browser_.Look() == io::StorageLook::Smart && hasPlaceholders_) {
        bool on = browser_.ShowsPlaceholders();
        if (box(Tx(Say::Placeholders), on))
            browser_.ShowPlaceholders(on);
        ImGui::SetItemTooltip("%s", Tx(Say::PlaceholdersTip));
    }
    if (browser_.HasChanges()) {
        bool on = browser_.ShowsChangedOnly();
        if (box(Tx(Say::Changed), on))
            browser_.ShowChangedOnly(on);
        ImGui::SetItemTooltip("%s", Tx(Say::ChangedTip, browser_.List()->info.since).c_str());
    }
    BuildBuildsButton(rightEdge);
}

// Search box, match count and zoom — the controls that decide how much of the
// folder you see and how big it is. Separate from BuildFilterBar: those pick
// *what* is listed and a host may lock them, these are the view's own and always
// available.
void StorageExplorer::BuildSearchBar() {
    // Ctrl+F focuses the box, but only while this panel has focus — the host's
    // other windows keep the shortcut for themselves.
    if (ImGui::IsWindowFocused(ImGuiFocusedFlags_RootAndChildWindows) &&
        ImGui::Shortcut(ImGuiMod_Ctrl | ImGuiKey_F))
        focusSearch_ = true;
    if (focusSearch_) {
        focusSearch_ = false;
        ImGui::SetKeyboardFocusHere();
    }
    ImGui::SetNextItemWidth(ui::Dp(260.0f));
    const bool edited =
        ImGui::InputTextWithHint("##search", Tx(Say::FilterHint), searchText_, sizeof(searchText_));
    const bool wholePaths = view_ == ExplorerView::Tree || browser_.Look() == io::StorageLook::Smart;
    ImGui::SetItemTooltip("%s\n%s", Tx(Say::FilterTip), Tx(wholePaths ? Say::FilterTipTree : Say::FilterTipGrid));
    if (edited)
        searchDelay_ = kSearchDebounce;
    if (searchText_[0] != '\0') {
        ImGui::SameLine();
        if (ImGui::SmallButton(Tx(Say::Clear))) {
            searchText_[0] = '\0';
            searchDelay_ = 0.0f; // a click is not typing: nothing more is coming
        }
    }
    // Only once the typing has settled. Until then the view keeps showing the
    // filter last applied, match count included, so read that one and not the
    // box.
    if (searchDelay_ <= 0.0f)
        browser_.SetFilter(searchText_);
    if (browser_.Narrowed()) {
        ImGui::SameLine();
        if (wholePaths) {
            const std::size_t hits = browser_.TreeMatchCount();
            // Say when the filter was too broad to open every folder it left, or a
            // pruned tree of closed folders reads as a search that found four
            // things.
            const bool many = view_ == ExplorerView::Tree && !outline_.OpenedByFilter();
            const std::string text = hits == 1 && !many ? std::string(Tx(Say::Match))
                                                        : Tx(many ? Say::MatchesMany : Say::Matches, CountText(hits));
            ImGui::TextDisabled("%s", text.c_str());
        } else {
            const io::StorageRows& rows = browser_.CurrentRows();
            ImGui::TextDisabled("%s / %s", CountText(rows.folders.size() + rows.items.size()).c_str(),
                                CountText(rows.folderTotal + rows.itemTotal).c_str());
        }
    }

    // Zoom, right-aligned so it stays put as the search row grows. The grid's
    // own: the tree has one thumbnail and it fills whatever its pane is.
    if (view_ != ExplorerView::Grid)
        return;
    constexpr ui::Dp kZoomWidth{160.0f};
    ImGui::SameLine();
    const float rest = ImGui::GetContentRegionAvail().x;
    if (rest > kZoomWidth)
        ImGui::SetCursorPosX(ImGui::GetCursorPosX() + rest - kZoomWidth);
    ImGui::SetNextItemWidth(kZoomWidth);
    float size = iconSize_;
    if (ui::SliderFloat("##zoom", &size, 48.0f, 320.0f, "%.0f px", ImGuiSliderFlags_AlwaysClamp))
        SetIconSize(size);
    ImGui::SetItemTooltip("%s", Tx(Say::IconSizeTip));
}

void StorageExplorer::BuildPlaceBar() {
    if (browser_.Look() == io::StorageLook::Smart) {
        const auto arrow = [&](const char* id, ImGuiDir dir, bool can, Say tip) {
            ImGui::BeginDisabled(!can);
            const bool pressed = ImGui::ArrowButton(id, dir);
            ImGui::EndDisabled();
            if (ImGui::IsItemHovered(ImGuiHoveredFlags_ForTooltip | ImGuiHoveredFlags_AllowWhenDisabled))
                ImGui::SetTooltip("%s", Tx(tip));
            ImGui::SameLine(0.0f, ImGui::GetStyle().ItemInnerSpacing.x);
            return pressed;
        };
        if (arrow("##back", ImGuiDir_Left, !back_.empty(), Say::Back))
            Stage([this] { GoBack(false); });
        if (arrow("##forward", ImGuiDir_Right, !forward_.empty(), Say::Forward))
            Stage([this] { GoBack(true); });
        if (arrow("##up", ImGuiDir_Up, !browser_.CurrentPath().empty(), Say::Up))
            Stage([this] { GoUp(); });
        ImGui::AlignTextToFramePadding();
    }
    std::string path;
    const auto crumb = [&](const char* name, int index) {
        ImGui::PushID(index);
        if (ImGui::SmallButton(name))
            Stage([this, path] { Go(path); });
        ImGui::PopID();
    };
    crumb(Tx(Say::Root), -1);
    const std::vector<std::string>& crumbs = browser_.Breadcrumb();
    for (std::size_t i = 0; i < crumbs.size(); ++i) {
        ImGui::SameLine();
        ImGui::TextUnformatted("/");
        ImGui::SameLine();
        if (!path.empty())
            path.push_back('\\');
        path += crumbs[i];
        crumb(crumbs[i].c_str(), static_cast<int>(i));
    }
    if (browser_.Look() == io::StorageLook::Smart && browser_.CurrentFolder() != kNone) {
        ImGui::SameLine();
        ImGui::TextDisabled("%s", CountText(browser_.Below(browser_.CurrentFolder())).c_str());
    }
}

// An open that enumerated nothing is indistinguishable from an empty folder,
// and for the one product where it is routine it is not the storage's fault but
// a missing setting. Say which.
void StorageExplorer::BuildEmptyHint() {
    ImGui::Spacing();
    ImGui::TextWrapped("%s", Tx(Say::EmptyStorage, browser_.Root()).c_str());
    ImGui::Spacing();
    // Asked of the storage, not of the host's setting: an empty configured
    // path resolves to a conventionally placed CSV inside the CASC registry,
    // so "no path set" and "no listfile loaded" are different facts and only
    // the second one explains an empty tree.
    if (browser_.Product() == ProductId::Wow && !browser_.HasListfile()) {
        ImGui::TextColored(ui::ChromeInk(ImVec4(1, 0.8f, 0.4f, 1)), "%s", Tx(Say::NoListfile));
        ImGui::TextWrapped("%s", Tx(Say::NoListfileHelp));
    } else {
        ImGui::TextWrapped("%s", Tx(Say::NothingOfType));
    }
}

void StorageExplorer::BuildNotice() {
    if (notice_.empty())
        return;
    ImGui::TextColored(ui::ChromeInk(ImVec4(1, 0.8f, 0.4f, 1)), "%s", notice_.c_str());
    if (!noticeTip_.empty())
        ImGui::SetItemTooltip("%s", noticeTip_.c_str());
}

void StorageExplorer::Keys() {
    if (!HasKeys())
        return;
    // Ctrl+A selects every file listed, where several can be: asked here, in
    // the panel's own window, so it holds whichever of its panes has focus.
    if (multiSelect_ && ImGui::Shortcut(ImGuiMod_Ctrl | ImGuiKey_A))
        selectAllRequested_ = true;
    // The tree shows every folder at once: there is no place to go back to.
    if (view_ != ExplorerView::Grid)
        return;
    const bool hovered = ImGui::IsWindowHovered(ImGuiHoveredFlags_RootAndChildWindows);
    // The two side buttons of a mouse, as in a browser.
    if (ImGui::Shortcut(ImGuiMod_Alt | ImGuiKey_LeftArrow) || (hovered && ImGui::IsMouseClicked(3)))
        Stage([this] { GoBack(false); });
    if (ImGui::Shortcut(ImGuiMod_Alt | ImGuiKey_RightArrow) || (hovered && ImGui::IsMouseClicked(4)))
        Stage([this] { GoBack(true); });
    if (ImGui::Shortcut(ImGuiKey_Backspace))
        Stage([this] { GoUp(); });
}

void StorageExplorer::ContextFor(u32 file, u32 folder) {
    if (file != kNone && !IsSelected(file))
        SelectOnly(file);
    contextFile_ = file;
    contextFolder_ = folder;
    contextRequested_ = true;
}

void StorageExplorer::BuildContextMenu() {
    if (contextRequested_) {
        contextRequested_ = false;
        ImGui::OpenPopup("##context");
    }
    if (!ImGui::BeginPopup("##context"))
        return;
    const bool ofFile = contextFile_ != kNone && contextFile_ < browser_.List()->files.size();
    const bool ofFolder = !ofFile && contextFolder_ != kNone && contextFolder_ < browser_.View().folders.size();
    if (!ofFile && !ofFolder) { // of a list that is no more
        ImGui::CloseCurrentPopup();
        ImGui::EndPopup();
        return;
    }
    const u32 file = contextFile_, folder = contextFolder_;
    const std::string path = ofFile ? browser_.List()->PathOf(file) : browser_.View().PathOf(folder);
    if (ImGui::MenuItem(ofFile && !activateLabel_.empty() ? activateLabel_.c_str() : Tx(Say::Open))) {
        if (ofFile)
            Activate({file});
        else if (view_ == ExplorerView::Grid)
            Stage([this, path] { Go(path); });
        else
            treeToggle_ = OutlineRow{folder, 0, 0, OutlineRow::Kind::Folder};
    }
    if (ImGui::MenuItem(Tx(Say::CopyPath))) {
        // The build's folder is this panel's, not the game's.
        const std::string inBuild(browser_.List()->PathInBuild(path));
        ImGui::SetClipboardText((inBuild.empty() ? path : inBuild).c_str());
    }
#if WDX_ENABLE_OVERWATCH
    if (ofFile && browser_.Product() == ProductId::Overwatch) {
        // A name to start from: the one it has.
        const models::ow::Guid guid = io::OwGuidOfPath(browser_.List()->ArchivePath(file));
        if (guid != 0) {
            if (ImGui::MenuItem(Tx(Say::CopyListfileLine)))
                ImGui::SetClipboardText(io::OwListfileLine(guid, path).c_str());
            ImGui::SetItemTooltip("%s", Tx(Say::CopyListfileLineTip));
        }
    }
#endif
    if (ofFile && browser_.HasSmart()) {
        const bool smart = browser_.Look() == io::StorageLook::Smart;
        if (ImGui::MenuItem(Tx(smart ? Say::ShowInRaw : Say::ShowInSmart))) {
            SelectOnly(file);
            SetLook(smart ? io::StorageLook::Raw : io::StorageLook::Smart);
        }
    }
    if (!gameLocked_ && browser_.Product() != ProductId::Neutral) {
        ImGui::Separator();
        const ExplorerMark mark = ofFile ? MarkOf(file) : MarkOfFolder(folder);
        if (ImGui::MenuItem(Tx(IsFavourite(mark) ? Say::RemoveFavourite : Say::AddFavourite)))
            ToggleFavourite(mark);
    }
    ImGui::EndPopup();
}

} // namespace whiteout::flakes::tools

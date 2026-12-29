#include "explorer_text.h"

#include <cstddef>
#include <cstdio>
#include <iterator>
#include <string_view>
#include <vector>

namespace whiteout::flakes::tools {

namespace {

constexpr ExplorerTextRow kRows[] = {
    {Say::Title, "storage.title", "Storage Explorer"},
    {Say::Game, "storage.game", "Game"},
    {Say::GameLocked, "storage.game_locked", "Game: %s"},
    {Say::Folder, "storage.folder", "(folder)"},
    {Say::NotInstalled, "storage.not_installed", "Not installed"},
    {Say::GameNotInstalled, "storage.game_not_installed", "%s is not installed."},
    {Say::File, "storage.file", "File"},
    {Say::OpenFolder, "storage.open_folder", "Open game folder..."},
    {Say::OpenHint, "storage.open_hint",
     "Open a game's folder from the File menu to browse its models, effects and textures. That can be an "
     "installed game, a folder of MPQ archives, or any folder of loose files."},
    {Say::OpenFailed, "storage.open_failed", "Could not open %s"},
    {Say::OpenCancelled, "storage.open_cancelled", "Opening was cancelled."},
    {Say::Opening, "storage.opening", "Opening the storage..."},
    {Say::Sorting, "storage.sorting", "Sorting the models..."},
    {Say::Checking, "storage.checking", "This is the list from last time. The storage is opening."},
    {Say::ViewGrid, "storage.view.grid", "Grid View"},
    {Say::ViewTree, "storage.view.tree", "Tree View"},
    {Say::ViewTip, "storage.view.tip",
     "Grid: one folder of pictures.\\nTree: the whole storage, with one large preview."},
    {Say::Smart, "storage.look.smart", "Smart"},
    {Say::Raw, "storage.look.raw", "Raw"},
    {Say::LookTip, "storage.look.tip",
     "Smart: the files sorted by what they are.\\nRaw: the folders as the game stores them."},
    {Say::TypeModels, "storage.type.models", "Models (%s)"},
    {Say::TypeEffects, "storage.type.effects", "Effects (%s)"},
    {Say::TypeTextures, "storage.type.textures", "Textures"},
    {Say::TypeUnits, "storage.type.units", "Units (%s)"},
    {Say::TypeActors, "storage.type.actors", "Actors (%s)"},
    {Say::TypeWorldObjects, "storage.type.world_objects", "World objects (%s)"},
    {Say::TypeHeroes, "storage.type.heroes", "Heroes"},
    {Say::Placeholders, "storage.placeholders", "Show placeholders"},
    {Say::PlaceholdersTip, "storage.placeholders.tip",
     "Models that only mark a place in the game, and its test files."},
    {Say::Changed, "storage.changed", "New since the update"},
    {Say::ChangedTip, "storage.changed.tip", "Only files that are new or changed since build %s."},
    {Say::Builds, "storage.builds", "Builds"},
    {Say::BuildsSome, "storage.builds.some", "Builds (%s)"},
    {Say::BuildsTip, "storage.builds.tip",
     "The builds of this game that are installed together, such as a test realm or Classic.\\nTick one to list its "
     "files too, in a folder of its own."},
    {Say::BuildNotOpened, "storage.builds.failed", "This build did not open: %s"},
    {Say::MarkNew, "storage.mark.new", "New"},
    {Say::MarkChanged, "storage.mark.changed", "Changed"},
    {Say::FilterHint, "storage.filter.hint", "Filter ({mod.cmd}+F)"},
    {Say::FilterTip, "storage.filter.tip",
     "Part of a name, in any case.\\n*.mdx / foot?an : wildcards match the whole name\\n"
     "peasant, footman : either of them\\n-portrait : leave these out"},
    {Say::FilterTipTree, "storage.filter.tip_tree", "Matched against the whole path."},
    {Say::FilterTipGrid, "storage.filter.tip_grid", "Matched against the names in this folder."},
    {Say::Clear, "storage.filter.clear", "Clear"},
    {Say::Match, "storage.filter.match", "1 match"},
    {Say::Matches, "storage.filter.matches", "%s matches"},
    {Say::MatchesMany, "storage.filter.matches_many", "%s matches, too many to open every folder"},
    {Say::IconSizeTip, "storage.icon_size.tip", "Picture size, or {mod.cmd}+scroll over the grid"},
    {Say::Root, "storage.root", "root"},
    {Say::Back, "storage.back", "Back ({mod.alt}+Left)"},
    {Say::Forward, "storage.forward", "Forward ({mod.alt}+Right)"},
    {Say::Up, "storage.up", "Up (Backspace)"},
    {Say::EmptyStorage, "storage.empty", "There is nothing to browse in %s"},
    {Say::NoListfile, "storage.empty.no_listfile", "No listfile was found."},
    {Say::NoListfileHelp, "storage.empty.no_listfile.help",
     "World of Warcraft stores its files by number, without their names. The names come from a community "
     "listfile (a CSV file). Choose one in Settings, on the World of Warcraft page, or put a listfile.csv or "
     "community-listfile.csv into the game's folder or beside this program. Then open this panel again."},
    {Say::NothingOfType, "storage.empty.no_types", "The storage opened, but holds no file this panel can show."},
    {Say::NoMatchHere, "storage.empty.filter_folder", "Nothing here matches the filter."},
    {Say::NothingHere, "storage.empty.folder", "Nothing to show in this folder."},
    {Say::NoMatch, "storage.empty.filter", "Nothing in this storage matches the filter."},
    {Say::Nothing, "storage.empty.all", "Nothing to show in this storage."},
    {Say::SelectToPreview, "storage.preview.none", "Select a file to see it here."},
    {Say::DoubleClickOpens, "storage.preview.double_click", "Double-click opens it in the viewer."},
    {Say::DoubleClickUses, "storage.preview.double_click_use", "Double-click to use it."},
    {Say::OpenInViewer, "storage.preview.open", "Open in viewer"},
    {Say::UseTexture, "storage.preview.use_texture", "Use this texture"},
    {Say::Loading, "storage.preview.loading", "Loading..."},
    {Say::Waiting, "storage.preview.waiting", "Opens as soon as the storage is ready"},
    {Say::Gone, "storage.gone", "No longer in the game: %s"},
    {Say::GoneTip, "storage.gone.tip", "The last update took this file out. The list is up to date again."},
    {Say::Alpha, "storage.preview.alpha", "alpha"},
    {Say::NotAnActor, "storage.preview.no_actor", "This is not a FaceFX actor this program can read."},
    {Say::ActorBones, "storage.preview.actor", "FaceFX actor. A model needs bones with these %d names:"},
    {Say::Variants, "storage.variants", "%d variants"},
    {Say::Open, "storage.menu.open", "Open"},
    {Say::CopyPath, "storage.menu.copy_path", "Copy path"},
    {Say::CopyListfileLine, "storage.menu.copy_listfile", "Copy line for the listfile"},
    {Say::CopyListfileLineTip, "storage.menu.copy_listfile.tip",
     "Paste it into your listfile and change the name in it. The list here follows."},
    {Say::ShowInRaw, "storage.menu.show_raw", "Show in Raw"},
    {Say::ShowInSmart, "storage.menu.show_smart", "Show in Smart"},
    {Say::AddFavourite, "storage.menu.add_favourite", "Add to favourites"},
    {Say::RemoveFavourite, "storage.menu.remove_favourite", "Remove from favourites"},
    {Say::Favourites, "storage.favourites", "Favourites"},
    {Say::Recent, "storage.recent", "Recently opened"},
    {Say::NoFavourites, "storage.favourites.none", "Right-click a file or folder to keep it here."},
    {Say::ClearRecent, "storage.recent.clear", "Clear this list"},
};
static_assert(std::size(kRows) == static_cast<std::size_t>(Say::Count));

ExplorerTranslator g_translate = nullptr;

// The table is written as the catalogs are: `\n` for a line break, and
// {mod.cmd} and {mod.alt} for the keys that are Ctrl and Alt but on a Mac.
const std::string& English(Say say) {
    static const std::vector<std::string> lines = [] {
        std::vector<std::string> out;
        for (const ExplorerTextRow& row : kRows) {
            std::string line = row.english;
            const auto swap = [&line](std::string_view from, std::string_view to) {
                for (auto at = line.find(from); at != std::string::npos; at = line.find(from, at + to.size()))
                    line.replace(at, from.size(), to);
            };
            swap("\\n", "\n");
#if defined(__APPLE__)
            swap("{mod.cmd}", "Cmd");
            swap("{mod.alt}", "Option");
#else
            swap("{mod.cmd}", "Ctrl");
            swap("{mod.alt}", "Alt");
#endif
            out.push_back(std::move(line));
        }
        return out;
    }();
    return lines[static_cast<std::size_t>(say)];
}

template <typename T>
std::string Filled(Say say, T value) {
    const char* line = Tx(say);
    std::string out(static_cast<std::size_t>(std::snprintf(nullptr, 0, line, value)), '\0');
    std::snprintf(out.data(), out.size() + 1, line, value);
    return out;
}

} // namespace

std::span<const ExplorerTextRow> ExplorerTextRows() {
    return kRows;
}

void SetExplorerTranslator(ExplorerTranslator translate) {
    g_translate = translate;
}

const char* Tx(Say say) {
    return g_translate ? g_translate(kRows[static_cast<std::size_t>(say)].key) : English(say).c_str();
}

std::string Tx(Say say, const std::string& value) {
    return Filled(say, value.c_str());
}

std::string Tx(Say say, int value) {
    return Filled(say, value);
}

} // namespace whiteout::flakes::tools

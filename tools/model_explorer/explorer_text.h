#pragma once

// What the panel says, by name. A host with catalogs translates it by key
// (SetExplorerTranslator); without one it is English. explorer_text_test holds
// the English here to that of the viewer's catalog.
//
// A line takes one value at most: with two, a right-to-left language puts them
// in another order than snprintf does.

#include <span>
#include <string>

namespace whiteout::flakes::tools {

enum class Say {
    Title,
    Game,
    GameLocked,
    Folder,
    NotInstalled,
    GameNotInstalled,
    File,
    OpenFolder,
    OpenHint,
    OpenFailed,
    OpenCancelled,
    Opening,
    Sorting,
    Checking,
    ViewGrid,
    ViewTree,
    ViewTip,
    Smart,
    Raw,
    LookTip,
    TypeModels,
    TypeEffects,
    TypeTextures,
    TypeUnits,
    TypeActors,
    TypeWorldObjects,
    TypeHeroes,
    Placeholders,
    PlaceholdersTip,
    Changed,
    ChangedTip,
    Builds,
    BuildsSome,
    BuildsTip,
    BuildNotOpened,
    MarkNew,
    MarkChanged,
    FilterHint,
    FilterTip,
    FilterTipTree,
    FilterTipGrid,
    Clear,
    Match,
    Matches,
    MatchesMany,
    IconSizeTip,
    Root,
    Back,
    Forward,
    Up,
    EmptyStorage,
    NoListfile,
    NoListfileHelp,
    NothingOfType,
    NoMatchHere,
    NothingHere,
    NoMatch,
    Nothing,
    SelectToPreview,
    DoubleClickOpens,
    DoubleClickUses,
    OpenInViewer,
    UseTexture,
    Loading,
    Waiting,
    Gone,
    GoneTip,
    Alpha,
    NotAnActor,
    ActorBones,
    Variants,
    Open,
    CopyPath,
    CopyListfileLine,
    CopyListfileLineTip,
    ShowInRaw,
    ShowInSmart,
    AddFavourite,
    RemoveFavourite,
    Favourites,
    Recent,
    NoFavourites,
    ClearRecent,
    Count,
};

struct ExplorerTextRow {
    Say say;
    const char* key; // in a host's catalog
    const char* english;
};
// Every line, in the order of the enum.
std::span<const ExplorerTextRow> ExplorerTextRows();

// What a key reads in the user's language, valid until that changes. For the
// whole program: nullptr, as at first, is English.
using ExplorerTranslator = const char* (*)(const char* key);
void SetExplorerTranslator(ExplorerTranslator translate);

const char* Tx(Say say);
// The line with its one value in place.
std::string Tx(Say say, const std::string& value);
std::string Tx(Say say, int value);

} // namespace whiteout::flakes::tools

#pragma once

// ============================================================================
// Commit: an export published into a game archive instead of a folder — a
// Warcraft III map, campaign or MPQ for an `.mdx`, a StarCraft II map, mod or
// MPQ for an `.m3`. Every one of those is an MPQ, or the folder an editor
// saves in its place: the same files at the same paths, loose.
//
// The export runs as it always does, into a staging folder that stands for the
// archive's root: a model names its textures, effects and spawned models from
// the root, so the folder's relative paths ARE the archive paths. This half
// takes what landed there into the archive, over any file of the same name,
// and lists it in the import list the World Editor keeps (war3map.imp), so its
// Import Manager shows the files and its next save keeps them. Device-free:
// the export service runs the export.
// ============================================================================

#include "whiteout/flakes/types.h"

#include <filesystem>
#include <optional>
#include <span>
#include <string>
#include <string_view>
#include <vector>

namespace whiteout::flakes {

enum class CommitGame : u8 {
    Warcraft3,  ///< An `.mdx`.
    StarCraft2, ///< An `.m3`.
};

enum class ArchiveKind : u8 {
    Wc3Map,      ///< `.w3m` / `.w3x`
    Wc3Campaign, ///< `.w3n`
    Sc2Map,      ///< `.SC2Map`
    Sc2Mod,      ///< `.SC2Mod`
    Mpq,         ///< `.mpq`, either game's
};

/// What @p archive is to @p game, by its extension in any case; nothing for
/// one that game does not read.
std::optional<ArchiveKind> ArchiveKindOf(const std::filesystem::path& archive, CommitGame game);

/// The import list the World Editor keeps in @p kind — `war3map.imp` in a map,
/// `war3campaign.imp` in a campaign — or null where there is none.
const char* ImportListName(ArchiveKind kind);

/// The folder the World Editor imports into, trailing backslash included:
/// `war3mapImported\` or `war3campaignImported\`; empty for the rest.
const char* ImportFolder(ArchiveKind kind);

/// An import list: a version, then a flag byte and a path per imported file.
/// Bit 0 of the flag says the path is complete; without it the file is the
/// path's leaf inside the standard import folder. The other bits are the World
/// Editor's bookkeeping (8 written by this save, 16 imported this session), so
/// Reforged's 21 and 13 are one kind of entry at two moments, and 13 is also
/// the classic editor's custom path.
struct ImportList {
    u32 version = 1;
    struct Entry {
        u8 flag = 0;
        std::string path;
    };
    std::vector<Entry> entries;
};

inline constexpr u8 kImportFullPathClassic = 13;
inline constexpr u8 kImportFullPathReforged = 21;

/// Nothing when @p bytes is cut short.
std::optional<ImportList> ParseImportList(std::span<const u8> bytes);
std::vector<u8> WriteImportList(const ImportList& list);

/// Lists each of @p paths (full archive paths) that @p list does not already
/// name, as a full path or inside @p folder. A new entry takes @p flag, never
/// one copied from the list: an entry's flag also holds what the editor was
/// doing with it. How many were added.
usize AddImports(ImportList& list, std::span<const std::string> paths, std::string_view folder, u8 flag);

/// @p path as an archive names a file: backslashes, no leading one, no empty
/// segment. Empty when it climbs out (`..`), names a drive or is blank.
std::string ArchivePath(std::string_view path);

/// The folder of archive path @p path with its trailing backslash, or empty
/// at the root.
std::string ArchiveFolder(std::string_view path);

/// Where Commit puts a model named @p stem unless told otherwise: the World
/// Editor's import folder in a Warcraft III map or campaign, @p mpqFolder in a
/// Warcraft III MPQ, `Assets\Models\` in whatever StarCraft II reads.
std::string DefaultModelPath(ArchiveKind kind, CommitGame game, std::string_view stem,
                             std::string_view mpqFolder);

/// The one path among @p archivePaths whose file name is @p leaf, in any case;
/// nothing when none is, or more than one.
std::optional<std::string> ExistingModelPath(std::span<const std::string> archivePaths, std::string_view leaf);

/// Where Commit puts a model named @p stem: over the archive's own model of
/// that name when it holds exactly one, as StarCraft II's Art Tools commit
/// a model back into the folder it already has; else DefaultModelPath.
std::string CommitModelPath(const std::filesystem::path& archive, ArchiveKind kind, CommitGame game,
                            std::string_view stem, std::string_view mpqFolder);

/// One file of the staging folder and where it goes in the archive.
struct StagedFile {
    std::filesystem::path source;
    std::string archivePath;
};

/// Every file under @p stagingRoot at its path relative to it, except
/// @p modelFile, which goes to @p modelArchivePath. The model first, the rest
/// by archive path.
std::vector<StagedFile> CollectStagedFiles(const std::filesystem::path& stagingRoot,
                                           const std::filesystem::path& modelFile,
                                           const std::string& modelArchivePath);

struct CommitRequest {
    /// The MPQ, or the folder a map was saved as.
    std::filesystem::path archive;
    ArchiveKind kind = ArchiveKind::Mpq;
    std::vector<StagedFile> files;
    /// The flag a new import list entry takes.
    u8 importFlag = kImportFullPathReforged;
};

struct CommitReport {
    bool ok = false;
    std::string error;
    std::vector<std::string> added;    ///< Archive paths the archive did not hold.
    std::vector<std::string> replaced; ///< Archive paths it held, now overwritten.
    /// Import list entries added, and whether the list had to be created.
    usize imported = 0;
    bool importListCreated = false;
    /// A folder that stopped part-way, some of its files already in place. An
    /// MPQ never is.
    bool partial = false;
};

/// Write @p request's files into its archive and save it in place. Nothing is
/// written when any step fails — the archive is replaced whole, or not at all.
/// A folder gets each file beside its place first and all of them moved in
/// last, so only a move that fails can leave it part-way.
CommitReport CommitToArchive(const CommitRequest& request);

} // namespace whiteout::flakes

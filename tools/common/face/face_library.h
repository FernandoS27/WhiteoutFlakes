#pragma once

// ============================================================================
// Where a face's rig and lines come from (FACE_PLAYER_DESIGN.md §6): the games'
// files read through FrostFace, and an index of the lines a storage holds by
// the rig they were made for.
//
// Nothing here runs a thread. An index is built by a function a host runs
// where it runs long work, and kept on disk so it is built once per install.
// ============================================================================

#include "whiteout/flakes/types.h"

#include <filesystem>
#include <functional>
#include <map>
#include <memory>
#include <span>
#include <string>
#include <string_view>
#include <vector>

namespace frostface::wfd {
struct Document;
class FaceRig;
} // namespace frostface::wfd

namespace whiteout::flakes::io {
class IContentProvider;
}

namespace whiteout::flakes::face {

enum class FaceGame : u8 {
    Warcraft3,
    StarCraft2,
    /// A `.wfd` or `.wfd.json` opened beside a model.
    Wfd,
};

/// A line a model offers.
struct FaceLine {
    std::string label; ///< What a picker shows.
    std::string group;
    std::string line;
    /// The set it is in, as the storage reads it; empty for the rig's own
    /// document.
    std::string set;
    /// The voice, as the game names it (Warcraft III: a dialogue row's
    /// `Filepath`; StarCraft II: the `.ogg` of the set's name, nearest it).
    /// Empty for none.
    std::string voice;
};

/// A rig read and made ready. Shared, read-only.
struct FaceRigFile {
    FaceGame game = FaceGame::Warcraft3;
    std::string path; ///< The file read.
    std::shared_ptr<const frostface::wfd::Document> document;
    /// As the game plays it.
    std::shared_ptr<const frostface::wfd::FaceRig> rig;
    /// The same rig with the voice starting at 0: the sync the lines were
    /// authored with (decision 1). Null where that is the game's already.
    std::shared_ptr<const frostface::wfd::FaceRig> authored;
    /// The rig's own groups' lines: StarCraft II's `.fxa` and a WFD's.
    std::vector<FaceLine> ownLines;
    std::string RigName() const;
};

/// Whether @p path names a WFD document, `.wfd` or `.wfd.json`, case ignored.
/// A model names one beside it, which only this program reads.
bool IsWfdPath(std::string_view path);

/// The files the game may open for a Warcraft III model's stored actor path,
/// in the order it tries them.
std::vector<std::string> Warcraft3RigCandidates(std::string_view stored);

/// The files StarCraft II may open for a model's `FacialController`, in the
/// order tried. The catalog names it from a mod's root
/// (`localizeddata/facial/x.fxa`); the game reads it from the model's own mod,
/// the speech @p locale's assets before base. Without one, the model's name
/// there (`localizeddata/facial/<model>.fxa`).
std::vector<std::string> StarCraft2RigCandidates(std::string_view model, std::string_view controller,
                                                 std::string_view locale);

/// Read the first of @p candidates that opens through @p provider. Null when
/// none opens, with @p error left empty, or when the one that does is refused,
/// with @p error saying why.
std::shared_ptr<const FaceRigFile> ReadRig(io::IContentProvider& provider, FaceGame game,
                                           std::span<const std::string> candidates, std::string* error);

/// A WFD document from disk, with a rig of its own. Its groups are its lines.
std::shared_ptr<const FaceRigFile> ReadWfdRig(const std::filesystem::path& path, std::string* error);

/// A line set read through @p provider: a Warcraft III `.animset` (whose last
/// extension the game replaces, so `_ingame` is tried first) or a StarCraft II
/// `.fxe`. Null when it does not open or is refused.
std::shared_ptr<const frostface::wfd::Document> ReadSet(io::IContentProvider& provider, FaceGame game,
                                                        const std::string& set);

/// The lines a storage holds, by the rig they were made for.
class LineIndex {
public:
    /// The lines made for @p rigName, case ignored.
    std::vector<FaceLine> LinesFor(std::string_view rigName) const;
    /// StarCraft II: the voice of a rig's own line, by the line's name, case
    /// ignored. Empty for none.
    std::string VoiceOf(std::string_view line) const;
    /// StarCraft II: the storage path of a rig file by its name, for a
    /// `FacialController` the storage does not resolve as written.
    std::string RigFileNamed(std::string_view fileName) const;
    bool Empty() const {
        return byRig_.empty();
    }
    usize LineCount() const;

    /// What a host reports while it builds. `done` of `total`; total 0 while
    /// the listing runs.
    using Progress = std::function<void(usize done, usize total)>;
    /// Asked between reads; true stops the build, which then returns nothing.
    using Cancelled = std::function<bool()>;

    /// Warcraft III: every set the dialogue tables name, peeked for its rig.
    /// The tables must be loaded (`io::LoadEventDataFiles`).
    static LineIndex BuildWarcraft3(io::IContentProvider& provider, const Cancelled& cancelled,
                                    const Progress& progress);
    /// StarCraft II: every `.fxe` in the storage, peeked for its rig, but those
    /// of a locale other than the speech @p locale (any, when empty), and the
    /// voices of every rig's own lines. Walks the whole listing.
    static LineIndex BuildStarCraft2(io::IContentProvider& provider, std::string_view locale,
                                     const Cancelled& cancelled, const Progress& progress);

    /// Kept on disk under @p stamp, which names what the index was built from
    /// (an install and its build): a stamp that differs reads as nothing.
    bool Save(const std::filesystem::path& file, std::string_view stamp) const;
    static bool Load(const std::filesystem::path& file, std::string_view stamp, LineIndex& out);

private:
    std::map<std::string, std::vector<FaceLine>> byRig_; // lowercase rig name
    std::map<std::string, std::string> rigFiles_;        // lowercase file name -> path
    std::map<std::string, std::string> voices_;          // lowercase own line -> voice
};

} // namespace whiteout::flakes::face

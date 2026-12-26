#pragma once

// ============================================================================
// A Warcraft III actor against the model it binds (FACEFX_WRITER_DESIGN.md §8):
// the bones the game binds, how the rig fits a model whose bones were edited,
// and the actor carried over to fit it. All of it through FrostFace: the bone
// map from the model as the actor was fitted to it and as it is, the carry,
// and the file written back (FrostFace's WFD_DESIGN.md §9.3).
//
// The model's own actor keeps its face where it is on the model, so a frame
// that moved since it was fitted is carried; a shipped actor is left as it
// is, and its face turns with the bone (the user's Q3).
//
// The same carry writes a face as WFD beside a model, or as a game's files
// beside an exported one: into the other game's model too, whose bones and
// axes the map crosses with (FACE_PLAYER_DESIGN.md §12).
// ============================================================================

#include "face/bind_model.h"
#include "face/face_library.h"

#include <functional>
#include <optional>
#include <span>
#include <string>
#include <string_view>
#include <vector>

namespace whiteout::models::wem {
struct Document;
}

namespace whiteout::flakes::face {

/// What fitting does to one rig bone.
struct BoneFit {
    std::string bone;     ///< The model node it binds to now.
    bool missing = false; ///< Not in the model by name, nor renamed: dropped.
    bool renamed = false; ///< Its node is there under `renamedTo`.
    std::string renamedTo;
    bool reparented = false; ///< Its node hangs under another one now.
    std::string oldParent, newParent; ///< Empty for the root.
    /// Its bind frame, or its parent's, moved since the actor was fitted, and
    /// the actor is the model's own: carried.
    bool rebound = false;
    /// The same for an actor that is not the model's own, which is left alone:
    /// its face turns with the bone.
    bool turnsWithBone = false;
    /// False where FrostFace carries it only nearly: the bone plays
    /// differently (an uneven scale, a frame past a turn and a scale, an
    /// origin that moved, or a posed bone no longer above it).
    bool exact = true;
    /// It hung under another bone the rig moves, which it no longer does.
    bool parentLost = false;

    bool Changes() const {
        return missing || renamed || reparented || rebound;
    }
};

struct RigFit {
    std::vector<BoneFit> bones; ///< One per rig bone, in the rig's order.

    /// Nothing to change: the actor fits the model as it stands.
    bool Fits() const;
    u32 Missing() const;
    u32 Renamed() const;
    u32 Reparented() const;
    u32 Rebound() const;
    u32 TurnsWithBones() const;
    u32 Inexact() const;
};

/// What fitting @p rig, last fitted to @p before, to @p after takes. A node
/// renamed since keeps its `id`. With @p own, the actor is the model's own,
/// and a frame that moved from the one it was fitted at (`fitted`) is carried;
/// without, it is counted.
RigFit PlanFit(const FaceRigFile& rig, const BindModel& before, const BindModel& after, bool own);

/// The actor carried over to @p after, as the game's actor file, and what the
/// fit did. Nothing, with @p error saying why, when FrostFace refuses it.
struct Refitted {
    std::vector<u8> bytes;
    RigFit fit;
};
std::optional<Refitted> RefitActor(const FaceRigFile& rig, const BindModel& before, const BindModel& after, bool own,
                                   std::string* error);

/// Which game's frames @p rig's transforms are in: a WFD's by its playback.
FrameGame FramesOf(const FaceRigFile& rig);

/// What a face is written as.
enum class FaceTarget : u8 {
    Wfd,       ///< One `.wfd` document: the rig and its lines.
    Warcraft3, ///< The actor, `.facefx`, and a `.animset` per group of lines.
    StarCraft2, ///< The actor, `.fxa`, which holds its lines.
};

/// One file of a written face, named for the folder it goes in.
struct FaceFile {
    std::string name;
    std::vector<u8> bytes;
};

struct WrittenFace {
    std::vector<FaceFile> files; ///< The actor or document first.
    RigFit fit;
    /// What FrostFace could not keep, or keeps playing otherwise, in its
    /// words, one line each.
    std::vector<std::string> notes;
};

/// @p rig, made for @p madeFor, carried to @p after and written as @p target,
/// its files named after @p stem: `<stem>.wfd`, `<stem>.facefx` and
/// `<stem>_<group>.animset`, or `<stem>.fxa`. The two models are in one space
/// (`ModelSpaceOf`), with @p madeFor's unit. @p own as `PlanFit`'s; a face
/// that crosses to the other game's frames is always carried, and into
/// Warcraft III names the bones under its own too, which that game would leave
/// behind, and the `_stretch` bones an export put over them, which the body
/// would move them by. Nothing, with @p error, when FrostFace refuses it.
std::optional<WrittenFace> WriteFace(const FaceRigFile& rig, const BindModel& madeFor, const BindModel& after,
                                     bool own, FaceTarget target, std::string_view stem, std::string* error);

/// The bones @p rig's face is made of on @p model: those it names, and all
/// that hang under them or beside them there. A rig names what speaks; the
/// lids and brows next to it are the clips' to move.
std::vector<std::string> BonesOfFace(const FaceRigFile& rig, const BindModel& model);

/// Each rig bone at rest, by the node it binds to.
std::vector<BoneRest> RestsOf(const FaceRigFile& rig);

/// What a summary of a rig shows.
struct RigSummary {
    std::string name;
    std::vector<std::string> bones; ///< The nodes the game binds, in the rig's order.
    usize controls = 0;
    usize poses = 0;
    std::vector<std::string> lines; ///< The rig's own lines, by name.
    std::vector<std::string> maps;  ///< Each map's vocabulary.
};
RigSummary Summarize(const FaceRigFile& rig);

/// The model nodes the actor in @p bytes binds, read as the file @p path
/// (whose extension gives its kind). Nothing when it is not an actor
/// FrostFace reads.
std::optional<std::vector<std::string>> ActorBones(std::span<const u8> bytes, std::string_view path);

/// The same for the actor a Warcraft III model stores as @p storedPath, read
/// through @p provider as the game opens it; a WFD it names, from @p folder.
std::optional<std::vector<std::string>> Warcraft3ActorBones(io::IContentProvider& provider,
                                                            std::string_view storedPath,
                                                            const std::filesystem::path& folder = {});

/// `wem::OptimizeOptions::boundBones` answered by the model's actor, read
/// through @p provider, which must outlive the pass, or from @p folder.
std::function<std::optional<std::vector<std::string>>(const models::wem::Document&, u32)>
BoundBonesThrough(io::IContentProvider& provider, std::filesystem::path folder = {});

} // namespace whiteout::flakes::face

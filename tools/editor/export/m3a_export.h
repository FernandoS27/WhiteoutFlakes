#pragma once

// ============================================================================
// "Export to M3A": the model's clips as an animation file for an `.m3` that
// exists already — a game's, or one the user wrote — which StarCraft II binds
// to that model by animation id alone, never by bone index
// (reference_sc2_m3a_external_anims).
//
// The model is exported as an `.m3` first, in memory, so every pose stage,
// constraint and physics bake is keys by then. Its bones are then matched to
// the target's by name. A target bone whose parent, bind and rest are ours
// takes our keys as they are; any other is solved again at each frame for the
// target's own parent chain, its skin matrix (inverse bind × world) made ours.
// That is what a limb rebuilt from 3ds Max, a relinked bone or a bind edited
// in Edit Mode needs: the file plays the motion the editor shows on the
// target's skeleton.
// ============================================================================

#include "export_common.h"
#include "export_options.h"

#include <whiteout/models/m3/structures.h>

#include <memory>
#include <optional>
#include <span>
#include <string>
#include <string_view>
#include <vector>

namespace whiteout::flakes {

/// What became of the target's bones.
struct M3aBoneReport {
    u32 targetBones = 0;
    /// Keyed as ours are.
    u32 copied = 0;
    /// Solved again for the target's hierarchy, bind or rest.
    u32 rebuilt = 0;
    /// Named by no bone of ours: they hold their rest.
    u32 rest = 0;
    /// Our animated bones the target names none of: their own motion is lost,
    /// what they pass to their children is not.
    std::vector<std::string> dropped;
    /// Channels the target states no animation id for, which no file can move.
    u32 unbound = 0;
    /// Tracks of other records — materials, lights, emitters — carried under
    /// their own ids: they move the target where it names those ids.
    u32 otherTracks = 0;
};

/// One retarget: the file, or why there is none.
struct M3aRetarget {
    std::optional<::whiteout::m3::Model> file;
    M3aBoneReport bones;
    u32 sequences = 0;
    u32 keys = 0;
    std::string error;
};

/// How the retarget thins the tracks it solves.
struct M3aKeyTolerance {
    /// Of the target's height, as a fraction.
    f32 length = 1e-4f;
    /// Of a rotation's basis, per element.
    f32 turn = 5e-4f;
    f32 scale = 1e-4f;

    /// Within @p percent of the height, as the export's key reduction is.
    static M3aKeyTolerance Within(std::optional<f32> percent);
};

/// @p ours's sequences as an `.m3a` for @p target; the sequences that play on
/// their own go only with @p globalLoops.
M3aRetarget RetargetToM3a(const ::whiteout::m3::Model& ours, const ::whiteout::m3::Model& target,
                          bool globalLoops, const M3aKeyTolerance& tolerance = {});

/// A bone name as the retarget matches it: no trailing NUL, either case.
std::string M3aBoneKey(std::string_view name);

/// @p bytes read as the `.m3` an `.m3a` is made for; null, with @p error, when
/// they are not one or it has no bone.
std::shared_ptr<const ::whiteout::m3::Model> ReadM3aTarget(std::span<const u8> bytes, std::string& error);

struct M3aExportRequest {
    ExportSubject subject;
    M3aExportOptions options;
    std::shared_ptr<const ::whiteout::m3::Model> target;
    /// The target's game, when the storage it came from says; otherwise its
    /// version does.
    std::optional<::whiteout::models::wem::ProfileId> profile;
};

struct M3aExportReport : ConversionReport {
    M3aBoneReport bones;
    u32 sequences = 0;
    /// Keys the file's bone tracks hold.
    u32 trackKeys = 0;
    /// The game the target is, which the file is written for.
    ::whiteout::models::wem::ProfileId profile = ::whiteout::models::wem::ProfileId::Sc2;
};

/// @brief Export @p request's model as an `.m3a` for its target and write it.
M3aExportReport ExportModelAsM3a(const M3aExportRequest& request);

} // namespace whiteout::flakes

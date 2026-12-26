#pragma once

// ============================================================================
// A model's face as files (FACE_PLAYER_DESIGN.md §12): the face the model on
// screen has, saved as WFD beside it, and written as a game's FaceFX beside an
// exported `.mdx` or `.m3`. Each is carried by FrostFace's bone map from the
// model it was made for to the model it is written beside: across the games
// too, through their axes and units.
//
// A build without FrostFace finds no face on any model.
// ============================================================================

#include "face/bind_model.h"

#include <filesystem>
#include <memory>
#include <optional>
#include <string>
#include <string_view>
#include <vector>

namespace whiteout::flakes {

namespace face {
struct FaceRigFile;
}

class ViewerApp;
struct DocumentState;
struct ExportOutcome;

/// A face read for a write, with the model it was made for.
struct ModelFace {
    std::shared_ptr<const face::FaceRigFile> rig;
    /// The model it was made or last fitted for, in its rig's game's frames,
    /// WEM's axes and that model's unit.
    face::BindModel before;
    /// The model's own (`edit::IsOwnFaceFxActor`): where a bone moved, the face
    /// stays where it is on the model. A game's turns with the bone.
    bool own = false;
    /// The FaceFX node's file, where the face is the node's.
    std::string nodePath;
    /// What a question names it by: the rig's name and the file it is in.
    std::string label;
};

/// The folder a face beside the active model is read from and saved into:
/// where Edit Mode last saved the model, else the model's own folder on disk.
/// Empty for a model read out of storage and never saved.
std::filesystem::path FaceFolderOf(const DocumentState& state);

/// The stem a WFD saved beside the model takes, and is found by: the `.wem`
/// Edit Mode last saved the model as, else the model's own name.
std::string FaceStemOf(const DocumentState& state);

/// The active model's face: its FaceFX node's file, else what the Face group
/// plays on it. None without one.
std::optional<ModelFace> ActiveModelFace(ViewerApp& app);

/// The bones of the active model's face, by name (`face::BonesOfFace`): what
/// reducing its bones must leave in. None without a face.
std::vector<std::string> ActiveFaceBones(ViewerApp& app);

/// @p face carried to the active model as it stands, and written into
/// @p folder as `<stem>.wfd`. The outcome names the file; @p refitted says
/// whether the carry changed it.
ExportOutcome SaveFaceWfd(ViewerApp& app, const ModelFace& face, const std::filesystem::path& folder,
                          std::string_view stem, bool* refitted = nullptr);

/// @p face carried to the model just written at @p model (an `.mdx`, `.mdl`
/// or `.m3`), and written beside it as that game's files, named after it,
/// under @p subfolder (the export's texture prefix, either slash). The written
/// model must name `<subfolder><stem>.facefx` for Warcraft III to play it.
ExportOutcome WriteGameFace(const ModelFace& face, const std::filesystem::path& model,
                            std::string_view subfolder = {});

/// The FaceFX actor a model exported to @p model names, for a face written
/// beside it: `<stem>.facefx`.
std::string GameFaceActorName(const std::filesystem::path& model);

} // namespace whiteout::flakes

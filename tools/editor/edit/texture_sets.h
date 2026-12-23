#pragma once

// The verbs that make, change and drop a layer's texture set
// (texture_set_view.h).

#include "edit/edit_step.h"
#include "edit/texture_set_view.h"
#include "whiteout/flakes/types.h"

#include <whiteout/models/wem/document.h>
#include <whiteout/models/wem/profile.h>

#include <span>
#include <string>
#include <vector>

namespace whiteout::flakes::edit {

namespace wem = ::whiteout::models::wem;

class EditSession;

// ---- The journal's entries -----------------------------------------------------
//
// A set verb can touch a material's block (the still), the clip list (a loop
// of its own) and the keys, each of which the journal already has an entry
// for. So a verb returns those entries in the order it applied them, and they
// are committed as one step (`CommitTextureSet`).

struct TextureSetEdit {
    std::vector<EditStep> steps;
    bool empty() const {
        return steps.empty();
    }
};

/// The set of map @p map of layer @p layer made the loop of @p frames, in
/// order, the first starting at 0. The map's own texture becomes the first
/// frame's, which is what a still shows. A loop the set has to itself is
/// rewritten and takes the new length; one it shares is left when the length
/// changes, for a new global loop of the set's own. A keyed set's keys are
/// removed first. Empty, the document untouched, for no frames, a frame under
/// a millisecond or over a texture the document does not hold, and for the
/// loop the map already has; @p why receives a refusal's reason.
TextureSetEdit SetTextureLoop(wem::Document& document, u32 model, wem::ProfileId profile, u32 slot, u32 layer,
                              u32 map, std::span<const LoopFrame> frames, std::string* why = nullptr);

/// Frames appended to the map's loop — made one when it has none — over the
/// textures at @p paths, each found in the table or appended to it wrapping as
/// @p flags says, each shown @p ms.
TextureSetEdit AppendLoopFrames(wem::Document& document, u32 model, wem::ProfileId profile, u32 slot, u32 layer,
                                u32 map, std::span<const std::string> paths, u32 flags, u32 ms,
                                std::string* why = nullptr);

/// The map back to its one texture: its flipbook keys removed from every clip,
/// and the global loop they ran on with them when nothing else runs on it.
/// Empty when nothing keys it.
TextureSetEdit ClearTextureSet(wem::Document& document, u32 model, wem::ProfileId profile, u32 slot, u32 layer,
                               u32 map);

/// Every key of the map's set naming texture @p from names @p to, and the
/// map's own texture with them when it is @p from: nothing of the set names
/// @p from afterwards. An animation whose picture that changes detaches first,
/// as every key edit does.
TextureSetEdit ReplaceSetTexture(wem::Document& document, u32 model, wem::ProfileId profile, u32 slot, u32 layer,
                                 u32 map, u32 from, u32 to);

/// @p edit journalled as one undo step named @p label; inside a group already
/// open, as that group's. False for an empty one.
bool CommitTextureSet(EditSession& session, TextureSetEdit edit, std::string label);

} // namespace whiteout::flakes::edit

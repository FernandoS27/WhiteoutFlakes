#include "ui/workspaces/workshop/playing_clip.h"

#include "app/viewer_app.h"
#include "documents/playback_controller.h"
#include "edit/anim_clip_read.h"
#include "edit/edit_document.h"
#include "edit/edit_session.h"

#include <algorithm>
#include <vector>

namespace whiteout::flakes {

namespace {

/// A sequence is one of the model's animations, in the document's order.
std::vector<u32> Animations(ViewerApp& app) {
    const edit::EditSession* session = app.Edit().Session();
    if (!session || !app.Playback().FocusActor())
        return {};
    return edit::ListTimelineClips(session->Document(), session->ModelIndex()).animations;
}

} // namespace

u32 PlayingClip(ViewerApp& app) {
    const std::vector<u32> animations = Animations(app);
    const i32 sequence = app.Playback().ActiveSequence();
    return sequence >= 0 && static_cast<usize>(sequence) < animations.size()
               ? animations[static_cast<usize>(sequence)]
               : ::whiteout::models::wem::kInvalidIndex;
}

void PlayClip(ViewerApp& app, u32 clip) {
    const std::vector<u32> animations = Animations(app);
    const auto at = std::find(animations.begin(), animations.end(), clip);
    if (at != animations.end())
        app.Playback().SelectSequence(static_cast<i32>(at - animations.begin()));
}

} // namespace whiteout::flakes

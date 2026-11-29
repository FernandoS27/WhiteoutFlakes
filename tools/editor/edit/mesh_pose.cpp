// The Mesh workspace's pose (mesh_pose.h): what the bar chose, as the views see it.

#include "edit/mesh_pose.h"

#include "edit/anim_sample.h"
#include "edit/edit_session.h"

#include <whiteout/models/wem/document.h>

namespace whiteout::flakes {

namespace {

namespace wem = ::whiteout::models::wem;

} // namespace

bool edit::PoseShown(edit::EditSession& session, const edit::MeshPose& pose) {
    const wem::Document& document = session.Document();
    return !pose.rest && pose.clip < document.clips.size() && document.clips[pose.clip].model == session.ModelIndex();
}

bool edit::SyncViewPose(edit::ViewPose& view, edit::EditSession& session, bool shown) {
    const edit::MeshPose& want = session.State<edit::MeshPose>();
    if (!shown || !PoseShown(session, want)) {
        const bool moved = !view.Rest();
        view = {};
        return moved;
    }
    // Moved by the time and by any edit, a bone's included; never 0, which is
    // rest.
    u64 key = 0xcbf29ce484222325ull;
    for (const u64 part : {u64{want.clip}, u64{want.ms}, u64{session.Generation()}, session.Serial()})
        key = (key ^ part) * 0x100000001B3ull;
    key |= 1;
    if (key == view.key && !view.Rest())
        return false;
    view.skin = edit::PoseAt(session.Document(), session.ModelIndex(),
                             edit::PoseTime{want.clip, want.ms, static_cast<i32>(want.ms)});
    view.key = view.skin.empty() ? 0 : key;
    return true;
}

} // namespace whiteout::flakes

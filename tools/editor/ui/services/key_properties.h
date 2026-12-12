#pragma once

// ============================================================================
// Key Properties (EDIT_MODE_ANIMATIONS_DESIGN.md §6.7): one key of the
// timeline's animation at a time, with ◂ and ▸ to walk its channel. The time,
// the value, the tangents or controls a controller keeps per key, TCB's three
// numbers, Smooth, and the channel's controller.
//
// Every field is one journal entry per gesture (EDIT_MODE §11.2): the clip is
// captured when a field is taken, written live while it is held, and diffed
// when it is let go.
// ============================================================================

#include "edit/anim_entries.h"
#include "edit/anim_key_ops.h"
#include "ui/track_controls.h"
#include "whiteout/flakes/types.h"

namespace whiteout::flakes {

namespace edit {
class EditSession;
}
struct UiContext;
enum class Workspace : u8;

/// The name key of @p controller, as the menus and the combo show it.
const char* ControllerNameKey(edit::Controller controller);
/// Why @p channel cannot take @p controller (§3.1, CURVE §6.1), or null when
/// it can.
const char* ControllerRefusalKey(edit::Controller controller, const ::whiteout::models::wem::AnimChannel& channel);

class KeyProperties {
public:
    explicit KeyProperties(UiContext& ctx);

    /// Shows @p key of the timeline's animation.
    void Open(const edit::KeyRef& key);
    void Close();
    bool IsOpen() const {
        return open_;
    }

    /// A floating window, in the Animations workspace, or in another when a
    /// curve window opened it there.
    void Build();

private:
    void BuildBody(edit::EditSession& session, const edit::KeyView& view);
    void BuildValue(edit::EditSession& session, const edit::KeyView& view);
    void BuildTangents(edit::EditSession& session, const edit::KeyView& view);
    void BuildController(edit::EditSession& session);
    /// The key it shows, still in the document: the same time, or else the
    /// nearest key of the same channel. False when the channel has none left.
    bool Resolve(const edit::EditSession& session);

    /// A field taken: the clip captured before its first write.
    void BeginGesture(edit::EditSession& session);
    /// A field let go: what it wrote, as one entry.
    void EndGesture(edit::EditSession& session);

    UiContext& ctx_;
    bool open_ = false;
    edit::KeyRef key_;
    /// The session the key belongs to: another document's tab, and the window
    /// closes.
    const edit::EditSession* session_ = nullptr;
    Workspace home_{};
    bool gesture_ = false;
    edit::AnimCapture capture_;
    /// A rotation's Euler angles, held while they are edited so a drag through
    /// a pole does not flip them under the pointer.
    track_ui::EulerHold euler_;
    edit::KeyRef eulerKey_{~0u, ~0u};
    track_ui::NoneConfirm noneConfirm_;
};

} // namespace whiteout::flakes

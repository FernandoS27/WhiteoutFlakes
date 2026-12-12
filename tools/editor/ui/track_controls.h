#pragma once

// ============================================================================
// The controls every track row shares (EDIT_MODE_CURVE_EDITOR_DESIGN.md §2.2,
// §2.3, §6, §11.3): its name and its owner's, its controller combo with None's
// confirmation and the pick that leaves None, and a value field of its own
// kind. Key Properties, the right panel, a curve window's key bar and its
// tree's menu all draw these, so a track reads and behaves the same in each.
// ============================================================================

#include "edit/anim_key_ops.h"
#include "edit/anim_key_write.h"
#include "imgui_ribbon.h"
#include "whiteout/flakes/types.h"

#include <string>
#include <vector>

namespace whiteout::flakes {

namespace edit {
class EditSession;
}

namespace track_ui {

namespace wem = ::whiteout::models::wem;

/// Who owns @p target, as the panels name it: a node's name, a material slot's
/// name and its layer, a geoset's first section's name.
std::string OwnerName(const edit::EditSession& session, const wem::TrackTarget& target);

/// @p row's name, translated; a channel no row names, spelled out.
std::string TrackName(const edit::TrackRow& row);

/// The name key of @p controller, as the menus and the combos show it.
const char* ControllerNameKey(edit::Controller controller);

/// Why a track of @p target and @p type cannot take @p controller (CURVE §6.1),
/// or null when it can.
const char* ControllerRefusalKey(edit::Controller controller, const wem::TrackTarget& target,
                                 wem::geom::AttrType type);

/// How far a controller pick reaches in @p document, for its menu's or combo's
/// tooltip: every animation, or under StarCraft II the one shown
/// (`edit::ControllerPerAnimation`).
const char* ControllerReachKey(const wem::Document& document);

/// A controller item's tooltip while it is hovered: why it is refused, or else
/// @p tip and, for a smooth controller under StarCraft II, that the `.m3`
/// takes it as linear keys (SC2_CURVE_LIFT_DESIGN.md §3.4), a line each.
void ControllerItemTip(edit::Controller controller, const char* refused, wem::Game game,
                       const char* tip = nullptr);

/// Why @p row cannot be keyed in the timeline's animation now (ANIM §5.7,
/// CURVE §5.9), in words, or empty when it can: no animation, a camera's
/// rotation or scale, or a track on another clock.
std::string KeyRefusal(const edit::EditSession& session, const edit::TrackRow& row);
/// The same of @p clip, whatever the timeline shows.
std::string KeyRefusal(const edit::EditSession& session, const edit::TrackRow& row, u32 clip);

/// A square button the height of a frame with @p icon drawn in it: the ⤴ of a
/// track row, and the like. Dimmed and inert when not @p enabled.
bool IconButton(const char* id, ui::Icon icon, bool enabled = true);

/// The curve button beside an animatable field: its track in a Curve Editor
/// window, the workspace kept. Framed red when @p keyed, as an animated value
/// is in 3ds Max; @p tip is its tooltip.
bool CurveButton(const char* id, bool keyed, const char* tip);

/// A toolbar's button: a framed square wearing @p icon, lit while @p on, and
/// named by its tooltip, @p name over @p tip. Dimmed and inert when not
/// @p enabled, the tooltip still showing (the tip is where a reason goes).
bool ToolButton(const char* id, ui::Icon icon, bool on, const char* name, const char* tip = nullptr,
                bool enabled = true);

/// The room between two ToolButtons of one group: tighter than the style's
/// spacing, so a group reads as one.
f32 ToolGap();

/// None's confirmation (CURVE §6.2), pending until it is answered.
struct NoneConfirm {
    u32 channel = edit::kNoChannel;
    /// The one animation it removes the keys from (`edit::PickController`);
    /// every one when none.
    u32 clip = wem::kInvalidIndex;
    edit::NoneEffect effect;
    std::string name;
};

/// None picked on a row of @p channel showing @p clip: asked of every
/// animation, or under StarCraft II of @p clip alone.
void AskNone(NoneConfirm& confirm, const wem::Document& document, u32 model, u32 channel, u32 clip,
             std::string name);

/// @p row's controller as a combo (CURVE §6), read and picked as
/// `edit::ShownController` and `edit::PickController` say for the timeline's
/// animation: None on an animated track asks first (`BuildNoneConfirm`), a
/// pick on a track at None animates it in the timeline's animation, and any
/// other converts it. True when the document changed.
bool ControllerCombo(const char* label, edit::EditSession& session, const edit::TrackRow& row,
                     NoneConfirm& confirm);

/// The width a controller combo needs for the longest name, in the current
/// language, with its arrow.
f32 ControllerComboWidth();

/// None's confirmation, as a modal: once per window, after its combos. True
/// when it removed the keys.
bool BuildNoneConfirm(edit::EditSession& session, NoneConfirm& confirm);

/// A rotation's Euler angles, held while they are edited so a drag through a
/// pole does not flip them under the pointer.
struct EulerHold {
    Vector3f degrees{};
    bool valid = false;
};

/// A value field of @p row's kind (CURVE §2.3, §11.3): Euler X, Y and Z in
/// degrees for a rotation, entered back as a normalised quaternion; a swatch
/// with its picker and three numbers for a colour; a checkbox for a
/// visibility, with the number beside it when it is neither 0 nor 1; a whole
/// number from 0 for an integer; one to four numbers otherwise. True when
/// @p value changed.
bool ValueField(const char* label, const edit::TrackRow& row, std::vector<u8>& value, EulerHold& euler);

/// The value of a key of a layer's texture track (`edit::IsTextureTrack`), as
/// a combo of textures by name: the layer's set first — its default, the ones
/// its keys name and the ones the session offers it — then the rest of the
/// document's. True when another was picked. A pick is a whole gesture, the
/// combo having been let go before its list opened, so the caller journals it
/// there and then.
bool TextureField(const char* label, const edit::EditSession& session, const edit::TrackRow& row,
                  std::vector<u8>& value);

/// Set Default Value (CURVE §7.3), pending until it is answered: the tracks,
/// which share one kind of value, the value, and the animations it goes in.
struct DefaultValue {
    std::vector<edit::TrackRow> rows;
    std::vector<u8> value;
    EulerHold euler;
    /// Only the animations whose name contains @ref token, not every one.
    bool named = false;
    std::string token;
    bool replace = false;
};

/// Why @p row can take no default: `KeyRefusal` of the model's animations,
/// which are what it is set in. Empty when it can.
std::string DefaultRefusal(const edit::EditSession& session, const edit::TrackRow& row);

/// Asks for @p rows' default, starting on what the first shows at the playhead.
/// Where it goes is kept from the last time; Replace is not.
void OpenDefaultValue(const edit::EditSession& session, DefaultValue& state, std::vector<edit::TrackRow> rows);

/// Its modal, once per window as `BuildNoneConfirm`'s: the value, every
/// animation or those named alike, and the animations it will go in said
/// before it does. True when it wrote.
bool BuildDefaultValue(edit::EditSession& session, DefaultValue& state);

/// Delete All Keys (CURVE §5.6), pending until it is answered: the tracks, and
/// which clips their keys go from.
struct ClearKeys {
    enum class Where : u8 {
        Everywhere, ///< Every animation and global loop.
        Named,      ///< The animations whose name contains @ref token.
        Here,       ///< The timeline's clip alone.
    };
    std::vector<edit::TrackRow> rows;
    Where where = Where::Everywhere;
    std::string token;
};

/// Asks before @p rows' keys go. Where they go from is kept from the last time.
void OpenClearKeys(ClearKeys& state, std::vector<edit::TrackRow> rows);

/// Its modal, once per window as `BuildNoneConfirm`'s: where, the clips that
/// lose keys with how many each, and the warning. True when it erased.
bool BuildClearKeys(edit::EditSession& session, ClearKeys& state);

} // namespace track_ui

} // namespace whiteout::flakes

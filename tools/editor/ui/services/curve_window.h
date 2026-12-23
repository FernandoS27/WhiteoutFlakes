#pragma once

// ============================================================================
// One Curve Editor window (EDIT_MODE_CURVE_EDITOR_DESIGN.md §3–§5): a track
// window, which shows one track (or the few one form field keys), or the
// tool window, which shows the rows selected in its tree (§9). Both are this
// class; the tool window draws the tree beside its graph.
//
// The graph is tools/common/imgui_curves's, which knows nothing about WEM.
// This samples the session's tracks into its polylines — through the host
// sampler, so a curve is what the renderer plays (§4.3) — and turns what the
// pointer did into edits: selecting dots, moving and scaling keys, dragging
// handles, adding keys, and the tangent commands, each one journal entry.
// An events row is no curve: its events are marks on a lane of their own,
// selected, moved in time, added and erased beside the keys (§4.11).
// The animation and the playhead are the timeline's (§3.4).
// ============================================================================

#include "edit/anim_curve_keys.h"
#include "edit/anim_entries.h"
#include "edit/anim_events.h"
#include "edit/anim_key_write.h"
#include "imgui_curves.h"
#include "ui/track_controls.h"
#include "whiteout/flakes/types.h"

#include <array>
#include <memory>
#include <span>
#include <string>
#include <vector>

namespace whiteout::flakes {

namespace edit {
class EditSession;
enum class SelectCombine : u8;
}
struct UiContext;
enum class Workspace : u8;
class KeyProperties;
class CurveEditor;
class CurveTree;

class CurveWindow {
public:
    /// A track window on @p rows of @p session's document.
    CurveWindow(UiContext& ctx, KeyProperties& keyProperties, CurveEditor& editor, edit::EditSession& session,
                std::span<const edit::TrackRow> rows, u32 serial);
    /// The tool window of @p session's document.
    CurveWindow(UiContext& ctx, KeyProperties& keyProperties, CurveEditor& editor, edit::EditSession& session);
    ~CurveWindow();

    bool IsTool() const {
        return tool_;
    }
    const edit::EditSession* Session() const {
        return session_;
    }
    /// Whether this is the track window of @p target alone, or of @p rows.
    bool Shows(const ::whiteout::models::wem::TrackTarget& target) const;
    bool Shows(std::span<const edit::TrackRow> rows) const;
    /// Drawn in @p workspace too, beside Animations and Effects: it was
    /// opened or raised there.
    void ShowIn(Workspace workspace) {
        workspaces_ |= 1u << static_cast<u32>(workspace);
    }
    bool ShownIn(Workspace workspace) const {
        return ((workspaces_ >> static_cast<u32>(workspace)) & 1u) != 0;
    }
    /// Brought to the front on the next frame.
    void Raise() {
        raise_ = true;
    }
    CurveTree* Tree() {
        return tree_.get();
    }

    /// Draws the window; false once it is closed, or its track is gone (§3.3).
    bool Build(edit::EditSession& session);
    /// Not drawn this frame: another document, another workspace. A gesture in
    /// flight is put back, since nothing can end it.
    void Hide(edit::EditSession* session);
    /// Whether it had the keyboard's focus when last drawn (§10).
    bool HadFocus() const {
        return focused_;
    }

    // ---- The keys a focused window takes (§10) ----
    /// Del: the keys whose dots are selected, erased whole, as one entry (§5.6).
    void EraseSelected(edit::EditSession& session);
    /// The selected dots' keys, whole, and events onto the program's clipboard
    /// (edit/key_clipboard.h).
    void CopySelected(const edit::EditSession& session);
    /// Ctrl+A: every dot of the shown curves.
    void SelectAll(edit::EditSession& session);
    /// F: fit the selected keys, or every shown curve when none is.
    void Frame(edit::EditSession& session);
    /// Esc with no drag in flight: the selection cleared.
    void ClearSelection() {
        selection_.clear();
        eventSelection_.clear();
    }
    /// The toolbar's own keys: a tool picked, a tangent command run, Normalize
    /// switched. True when one was pressed.
    bool TakeKeys(edit::EditSession& session);
    /// A tree row's menu (§9.4): every key of @p target's curves selected, or
    /// the view fitted to them.
    void SelectKeysOf(edit::EditSession& session, const ::whiteout::models::wem::TrackTarget& target);
    void FrameTrack(edit::EditSession& session, const ::whiteout::models::wem::TrackTarget& target);

    /// The shots' hooks: @p count keys of @p target from its @p first,
    /// selected with their handles once its curves are shown; Normalize on or
    /// off.
    void SelectForShot(const ::whiteout::models::wem::TrackTarget& target, usize first, usize count,
                       bool frame = false);
    /// Set Default Value asked of @p row, for the animations named @p token.
    void DefaultForShot(const edit::EditSession& session, const edit::TrackRow& row, std::string token);
    /// Delete All Keys asked of @p row.
    void ClearForShot(const edit::TrackRow& row);
    /// The Add tool armed, for a click on a curve, a rest line or a lane.
    void AddForShot() {
        addMode_ = true;
    }
    void SetNormalize(bool on) {
        refitValues_ = refitValues_ || normalize_ != on;
        normalize_ = on;
    }
    /// Placed at @p offset from the view's corner on the next frame.
    void PlaceForShot(ImVec2 offset) {
        place_ = true;
        placeOffset_ = offset;
    }

private:
    void BuildEventForm(edit::EditSession& session);
    /// One track the graph shows, and its samples as last drawn.
    struct Shown {
        edit::TrackRow row;
        /// Why nothing is drawn but a line or a note.
        enum class State : u8 { Keyed, Rest, OtherClock, NoClip };
        State state = State::NoClip;
        /// For OtherClock: the clip that keys it.
        u32 clock = ::whiteout::models::wem::kInvalidIndex;
        std::string refusal;
        bool held = false;
        bool rotation = false;
        bool colour = false;
        bool visibility = false;
        /// An events row: its times, and no curve.
        bool events = false;
        std::vector<u32> eventMs;
        u32 components = 1;
        /// Per component: (ms, value) in the track's own unit.
        std::array<std::vector<ImVec2>, 4> points;
        /// Its own keys in `[0, duration]` and each one's value on the curve.
        std::vector<u32> keyMs;
        std::vector<std::array<f32, 4>> keyValue;
        std::vector<Vector3f> keyEuler;
        std::array<f32, 4> rest{};
        std::vector<tools::CurveBand> bands;
        std::string label;
        // The cache key (§4.3). The label and the refusal are spelled in the
        // language, so it is one of the things they are cached on.
        u32 generation = ~0u;
        u32 clip = ~0u;
        u32 channel = ~0u;
        f64 t0 = 0.0;
        f64 t1 = 0.0;
        f32 width = 0.0f;
        u32 language = ~0u; ///< The Localizer's generation.
    };
    /// A dot or handle handed to the graph, and which key it is.
    struct DotRef {
        u32 track = 0;
        u32 key = 0;
        u32 component = 0;
    };
    struct HandleRef {
        u32 track = 0;
        u32 key = 0;
        u32 component = 0;
        edit::HandleSide side = edit::HandleSide::Out;
    };
    enum class Tool : u8 { Move, ScaleTime, ScaleValues };
    enum class MoveMode : u8 { Free, Time, Value };
    enum class Tangents : u8 { Smooth, Flat, Linear };

    // What a toolbar button and its key both do.
    void PickMove(MoveMode mode);
    /// @p tool, or Move again when it is the tool already.
    void ToggleScale(Tool tool);
    void ToggleNormalize();
    /// Whether a selected key has handles a tangent command can set (§5.7).
    bool SelectionHasHandles(const edit::EditSession& session) const;
    void RunTangents(edit::EditSession& session, Tangents to);

    void BuildToolbar(edit::EditSession& session);
    void BuildGraph(edit::EditSession& session, ImVec2 size);
    void BuildKeyBar(edit::EditSession& session);
    /// The key bar for one event: its time, and its name.
    void BuildEventBar(edit::EditSession& session);
    /// The key bar's value for visibility keys: on or off, and the number
    /// between, set on every one of @p keys.
    void BuildVisibilityField(edit::EditSession& session, std::span<const edit::KeyRef> keys);
    /// The key bar's value for keys of one layer's texture track: the texture,
    /// picked by name from the layer's set, set on every one of @p keys.
    void BuildTextureField(edit::EditSession& session, std::span<const edit::KeyRef> keys);
    void BuildContextMenu(edit::EditSession& session);

    /// The tracks shown this frame, resolved against the document; false when
    /// every track of a track window is gone.
    bool ResolveTracks(edit::EditSession& session);
    /// @p shown's samples, labels and refusal, kept behind its cache key (§4.3).
    void Sample(const edit::EditSession& session, Shown& shown, f64 t0, f64 t1, f32 width);
    void Resample(const edit::EditSession& session, Shown& shown,
                  const ::whiteout::models::wem::AnimChannel* channel, f64 t0, f64 t1, f32 width);
    /// Whether any shown curve has a value the view's value axis holds: a new
    /// set of rows that has none is fitted again rather than left off-screen.
    bool AnyValueInView() const;
    /// Normalize's map of @p track's component @p c, or the identity.
    tools::curves::Normal NormalOf(u32 track, u32 c) const;
    ImU32 ComponentColour(const Shown& shown, u32 c) const;
    bool ComponentShown(const Shown& shown, u32 c) const;
    /// Every shown curve's range over `[t0, t1]`, for a fit.
    void FitView(const edit::EditSession& session, bool selectedOnly);

    // ---- Gestures (§5) ----
    void HandleResult(edit::EditSession& session, const tools::CurveGraphResult& result);
    void SelectDot(const DotRef& dot, edit::SelectCombine combine);
    bool DotSelected(const DotRef& dot) const;
    /// The event mark @p mark stands for, and its selection as a dot's.
    edit::EventRef EventOf(u32 mark) const;
    void SelectMark(u32 mark, edit::SelectCombine combine);
    bool MarkSelected(const edit::EventRef& event) const;
    /// An Add click on a lane: an event there, and a drag of it in time.
    void BeginAddEvent(edit::EditSession& session, const tools::CurveGraphResult& result);
    void BeginMove(edit::EditSession& session, bool copy);
    void UpdateMove(edit::EditSession& session, const tools::CurveGraphResult& result);
    void BeginHandle(edit::EditSession& session, const HandleRef& handle);
    void UpdateHandle(edit::EditSession& session, const tools::CurveGraphResult& result);
    void BeginAdd(edit::EditSession& session, const tools::CurveGraphResult& result);
    /// Release commits one entry; Esc, or a drag that changed nothing, puts
    /// the document back as it was before the press.
    void EndGesture(edit::EditSession& session, bool keep);
    /// The nodes whose transforms @p refs write, for the live mesh.
    std::vector<u32> TransformNodes(const edit::EditSession& session,
                                    std::span<const edit::CurveKeyRef> refs) const;
    /// The selection less the keys the document no longer holds or the graph
    /// no longer shows.
    void PruneSelection(const edit::EditSession& session);
    u32 Snapped(const edit::EditSession& session, f32 ms, bool invert) const;

    // A key bar field is one entry per gesture, as Key Properties' are.
    void BeginField(edit::EditSession& session);
    void EndField(edit::EditSession& session);

    UiContext& ctx_;
    KeyProperties& keyProperties_;
    CurveEditor& editor_;
    edit::EditSession* session_ = nullptr;
    bool tool_ = false;
    u32 workspaces_ = 0;
    u32 serial_ = 0;
    std::unique_ptr<CurveTree> tree_;

    /// A track window's tracks: each one's target and type, and its channel
    /// once it has one, which a renumbering follows.
    std::vector<edit::TrackRow> rows_;
    u32 numbering_ = 0;
    u32 materialNumbering_ = 0;
    u32 meshNumbering_ = 0;

    std::vector<Shown> shown_;
    /// The set of rows resolved this frame is not the one before it.
    bool rowsChanged_ = true;
    tools::CurveGraphState graph_;
    std::vector<edit::CurveKeyRef> selection_;
    std::vector<edit::EventRef> eventSelection_;
    u32 selectionClip_ = ~0u;
    /// The event form (EDIT_MODE_SC2_PROFILE_PLAN.md S6.5): the firing a
    /// double-click on its mark opened, and the fields as typed.
    edit::EventRef formEvent_;
    edit::EventFields formFields_;

    // This frame's graph input, which must outlive the call.
    std::vector<std::array<std::vector<ImVec2>, 4>> display_;
    std::vector<tools::CurveLine> lines_;
    std::vector<tools::CurveDot> dots_;
    std::vector<DotRef> dotRefs_;
    std::vector<tools::CurveHandle> handles_;
    std::vector<HandleRef> handleRefs_;
    std::vector<tools::CurveBand> bands_;
    std::vector<tools::CurveRest> rests_;
    std::vector<std::pair<u32, u32>> restRefs_;
    std::vector<std::string> restLabels_;
    std::vector<tools::CurveMark> marks_;
    /// Each mark's track and its index among that track's `eventMs`.
    std::vector<std::pair<u32, u32>> markRefs_;
    std::vector<tools::CurveLane> lanes_;
    std::vector<std::string> laneLabels_;
    /// Each lane's track.
    std::vector<u32> laneTracks_;
    /// Each line's track and component, and its label.
    using LineRef = std::pair<u32, u32>;
    std::vector<LineRef> lineRefs_;
    std::vector<std::string> lineLabels_;
    std::string note_;
    u32 noteClock_ = ::whiteout::models::wem::kInvalidIndex;

    // Toolbar state.
    Tool toolMode_ = Tool::Move;
    MoveMode moveMode_ = MoveMode::Free;
    bool addMode_ = false;
    bool normalize_ = false;
    /// Normalize was toggled: the value axis is fitted again on the next frame.
    bool refitValues_ = false;
    std::array<bool, 4> componentOn_{true, true, true, true};
    /// Normalize's maps, per track and component, frozen during a drag (§4.8).
    std::vector<std::array<tools::curves::Normal, 4>> normals_;

    // A gesture in flight.
    enum class Gesture : u8 { None, Move, Handle, Add };
    Gesture gesture_ = Gesture::None;
    edit::KeyDrag drag_;
    std::vector<edit::CurveKeyRef> dragRefs_;
    /// The events a drag moves, and where they landed on its last frame.
    std::vector<edit::EventRef> dragEvents_;
    std::vector<edit::EventRef> dragLanded_;
    std::vector<Vector3f> dragNear_;
    std::vector<f32> dragScale_;
    bool dragCopy_ = false;
    bool dragChanged_ = false;
    bool dragTransform_ = false;
    i32 dragOffset_ = 0;
    f32 dragValue_ = 0.0f;
    f32 dragFactor_ = 1.0f;
    HandleRef dragHandle_;
    f32 dragIn_ = 0.0f;
    f32 dragOut_ = 0.0f;
    f32 dragValueAt_ = 0.0f;
    f32 dragSpanIn_ = 1.0f;
    f32 dragSpanOut_ = 1.0f;
    ::whiteout::models::wem::Interpolation dragInterp_ = ::whiteout::models::wem::Interpolation::Hermite;

    // The key bar's field gesture.
    bool field_ = false;
    edit::AnimCapture fieldCapture_;
    track_ui::EulerHold euler_;
    edit::KeyRef eulerKey_{~0u, ~0u};
    track_ui::NoneConfirm noneConfirm_;
    track_ui::DefaultValue defaultValue_;
    track_ui::ClearKeys clearKeys_;

    /// A tree row's Select All Keys or Frame, waiting for its curves.
    enum class Pending : u8 { None, SelectKeys, Frame };
    Pending pending_ = Pending::None;
    ::whiteout::models::wem::TrackTarget pendingTarget_;
    bool shotPending_ = false;
    ::whiteout::models::wem::TrackTarget shotTarget_;
    usize shotFirst_ = 0;
    usize shotCount_ = 0;
    bool shotFrame_ = false;
    /// The key bar's height as last drawn, which the graph leaves room for.
    f32 keyBarHeight_ = 0.0f;
    bool raise_ = false;
    bool place_ = false;
    ImVec2 placeOffset_{};
    bool focused_ = false;
    bool open_ = true;
    bool openMenu_ = false;
};

} // namespace whiteout::flakes

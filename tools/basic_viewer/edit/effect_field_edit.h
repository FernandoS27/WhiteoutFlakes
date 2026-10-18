#pragma once

// ============================================================================
// One edit of an effect's number, by a gizmo drag or a command
// (EDIT_MODE_EFFECTS_DESIGN.md §5.1-§5.2): the form's recipe for a plain
// field, and the whole track for a keyed one. Every write maps from what
// stood at the start, never from the last write; Commit makes one journal
// entry and Cancel puts back what was there.
// ============================================================================

#include "edit/anim_channels.h"
#include "edit/effect_edits.h"
#include "edit/node_edits.h"
#include "whiteout/flakes/types.h"

#include <memory>
#include <optional>
#include <span>
#include <vector>

namespace whiteout::flakes::edit {

class EditSession;

class EffectFieldEdit {
public:
    /// From the field as it stands; @p grab is the value playing, which a
    /// keyed field's factor is taken against.
    EffectFieldEdit(EditSession& session, u32 node, const EffectField& field, f32 grab);
    ~EffectFieldEdit();
    EffectFieldEdit(EffectFieldEdit&&) noexcept;
    EffectFieldEdit& operator=(EffectFieldEdit&&) = delete;

    bool Keyed() const {
        return track_.has_value();
    }
    /// The field becomes @p value: written when plain; when keyed, the track
    /// is scaled by value ÷ grab, or offset by value − grab for an angle or a
    /// grab at 0.
    void Set(f32 value);
    /// The field, or its whole track, times @p k from the start.
    void Scale(f32 k);
    /// The field, or its whole track, plus @p delta from the start.
    void Offset(f32 delta);
    /// A second plain field of the same node, in the same entry: an area
    /// corner's other side.
    void SetAlso(const EffectField& other, f32 value);
    /// A second field that may be keyed, @p grab its value playing at the grab:
    /// an aim's yaw beside its pitch. Its track maps as this one's does, and
    /// both commit as one undo step.
    void SetSecond(const EffectField& other, f32 grab, f32 value);

    // ---- What a keyed drag's readout says (§5.2) ----
    bool Offsetting() const {
        return offsetting_;
    }
    f32 Factor() const {
        return factor_;
    }
    f32 Delta() const {
        return delta_;
    }
    const ChannelKeying& Keying() const {
        return keying_;
    }

    const EditSession& Session() const {
        return session_;
    }

    /// One entry for everything written; none when nothing changed.
    void Commit();
    void Cancel();

private:
    EditSession& session_;
    u32 node_ = 0;
    const EffectField* field_ = nullptr;
    f32 grab_ = 0.0f;
    NodeProps before_;
    std::optional<TrackCapture> track_;
    ChannelKeying keying_;
    bool offsetting_ = false;
    f32 factor_ = 1.0f;
    f32 delta_ = 0.0f;
    std::unique_ptr<EffectFieldEdit> second_;
};

/// A drag of a spline shape's points (EDIT_MODE_SC2_EFFECTS_PLAN.md X2,
/// D§3.4): each one's rest value, and a keyed one's whole track by as far,
/// mapped from the grab; one entry.
class SplinePointsDrag {
public:
    /// @p points: the ones the drag writes, its selection with what Joined
    /// and Smooth carry.
    SplinePointsDrag(EditSession& session, u32 node, std::vector<u32> points);
    ~SplinePointsDrag();
    SplinePointsDrag(SplinePointsDrag&&) noexcept;
    SplinePointsDrag& operator=(SplinePointsDrag&&) = delete;

    const std::vector<u32>& Points() const {
        return points_;
    }
    /// Where each stood at the grab, the record's units.
    const std::vector<Vector3f>& Grab() const {
        return grab_;
    }
    /// How many of them are keyed.
    u32 Keyed() const {
        return static_cast<u32>(keyedAt_.size());
    }
    const EditSession& Session() const {
        return session_;
    }
    /// `Points()[i]` to @p at[i].
    void Set(std::span<const Vector3f> at);
    void Commit();
    void Cancel();

private:
    EditSession& session_;
    u32 node_ = 0;
    std::vector<u32> points_;
    std::vector<Vector3f> grab_;
    NodeProps before_;
    /// The keyed points' places in `points_`, and their tracks as one capture.
    std::vector<usize> keyedAt_;
    std::optional<TracksCapture> tracks_;
};

} // namespace whiteout::flakes::edit

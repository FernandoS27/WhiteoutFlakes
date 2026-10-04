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

#include <optional>

namespace whiteout::flakes::edit {

class EditSession;

class EffectFieldEdit {
public:
    /// From the field as it stands; @p grab is the value playing, which a
    /// keyed field's factor is taken against.
    EffectFieldEdit(EditSession& session, u32 node, const EffectField& field, f32 grab);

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
};

} // namespace whiteout::flakes::edit

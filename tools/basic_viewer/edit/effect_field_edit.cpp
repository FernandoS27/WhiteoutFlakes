#include "edit/effect_field_edit.h"

#include "edit/edit_session.h"

#include <cmath>

namespace whiteout::flakes::edit {

EffectFieldEdit::EffectFieldEdit(EditSession& session, u32 node, const EffectField& field, f32 grab)
    : session_(session), node_(node), field_(&field), grab_(grab) {
    before_ = CaptureNodeProps(*session_.Nodes(), node_);
    offsetting_ = field.angle || std::abs(grab) < 1e-6f;
    if (field.property == kNoProperty)
        return;
    const wem::Document& document = session_.Document();
    const u32 channel = PropertyChannel(document.models[session_.ModelIndex()], node, field.property);
    if (channel == kNoChannel)
        return;
    keying_ = ClipsKeying(document, session_.ModelIndex(), channel);
    if (keying_.Keyed())
        track_ = CaptureTrack(document, session_.ModelIndex(), channel);
}

void EffectFieldEdit::Set(f32 value) {
    if (!track_) {
        f32* at = field_->ref(session_.Nodes()->nodes[node_]);
        if (*at == value)
            return;
        *at = value;
        session_.MarkWritten();
        return;
    }
    if (offsetting_)
        Offset(value - grab_);
    else
        Scale(value / grab_);
}

void EffectFieldEdit::Scale(f32 k) {
    wem::Node rest;
    rest.payload = before_.payload;
    const f32 was = *field_->ref(rest);
    factor_ = k;
    if (track_)
        ScaleChannelTrack(session_.Document(), session_.ModelIndex(), k, *track_);
    *field_->ref(session_.Nodes()->nodes[node_]) = was * k;
    session_.MarkWritten();
}

void EffectFieldEdit::Offset(f32 delta) {
    wem::Node rest;
    rest.payload = before_.payload;
    const f32 was = *field_->ref(rest);
    delta_ = delta;
    if (track_)
        OffsetChannelTrack(session_.Document(), session_.ModelIndex(), delta, *track_);
    *field_->ref(session_.Nodes()->nodes[node_]) = was + delta;
    session_.MarkWritten();
}

void EffectFieldEdit::SetAlso(const EffectField& other, f32 value) {
    f32* at = other.ref(session_.Nodes()->nodes[node_]);
    if (*at == value)
        return;
    *at = value;
    session_.MarkWritten();
}

void EffectFieldEdit::Commit() {
    NodePropsEdit props = MakePropsEdit(*session_.Nodes(), node_, before_);
    if (track_) {
        EffectValueEdit edit = FinishTrackEdit(session_.Document(), session_.ModelIndex(), *track_, std::move(props));
        if (!edit.empty())
            session_.Commit(std::move(edit));
    } else if (!props.empty())
        session_.Commit(std::move(props));
}

void EffectFieldEdit::Cancel() {
    RestoreNodeProps(*session_.Nodes(), node_, before_);
    if (track_)
        ScaleChannelTrack(session_.Document(), session_.ModelIndex(), 1.0f, *track_);
    session_.MarkWritten();
}

} // namespace whiteout::flakes::edit

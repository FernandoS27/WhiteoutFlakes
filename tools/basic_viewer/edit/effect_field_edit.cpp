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

EffectFieldEdit::~EffectFieldEdit() = default;
EffectFieldEdit::EffectFieldEdit(EffectFieldEdit&&) noexcept = default;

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

namespace {

/// The components a field's track drag touches: its own alone, when it is one
/// of its channel's (L5).
u32 MaskOf(const EffectField& field) {
    return field.component == kWholeValue ? kEveryComponent : 1u << field.component;
}

} // namespace

void EffectFieldEdit::Scale(f32 k) {
    wem::Node rest;
    rest.payload = before_.payload;
    const f32 was = *field_->ref(rest);
    factor_ = k;
    if (track_)
        ScaleChannelTrack(session_.Document(), session_.ModelIndex(), k, *track_, MaskOf(*field_));
    *field_->ref(session_.Nodes()->nodes[node_]) = was * k;
    session_.MarkWritten();
}

void EffectFieldEdit::Offset(f32 delta) {
    wem::Node rest;
    rest.payload = before_.payload;
    const f32 was = *field_->ref(rest);
    delta_ = delta;
    if (track_)
        OffsetChannelTrack(session_.Document(), session_.ModelIndex(), delta, *track_, MaskOf(*field_));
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

void EffectFieldEdit::SetSecond(const EffectField& other, f32 grab, f32 value) {
    if (!second_)
        second_ = std::make_unique<EffectFieldEdit>(session_, node_, other, grab);
    second_->Set(value);
}

void EffectFieldEdit::Commit() {
    // Both halves of a paired drag undo as one step.
    const bool group = second_ && !session_.GroupOpen();
    if (group)
        session_.BeginGroup("effect edit");
    NodePropsEdit props = MakePropsEdit(*session_.Nodes(), node_, before_);
    if (track_) {
        EffectValueEdit edit = FinishTrackEdit(session_.Document(), session_.ModelIndex(), *track_, std::move(props));
        if (!edit.empty())
            session_.Commit(std::move(edit));
    } else if (!props.empty())
        session_.Commit(std::move(props));
    if (second_)
        second_->Commit();
    if (group)
        session_.EndGroup();
}

void EffectFieldEdit::Cancel() {
    if (second_)
        second_->Cancel();
    RestoreNodeProps(*session_.Nodes(), node_, before_);
    if (track_)
        ScaleChannelTrack(session_.Document(), session_.ModelIndex(), 1.0f, *track_);
    session_.MarkWritten();
}

SplinePointsDrag::SplinePointsDrag(EditSession& session, u32 node, std::vector<u32> points)
    : session_(session), node_(node), points_(std::move(points)) {
    before_ = CaptureNodeProps(*session_.Nodes(), node_);
    const auto& p = std::get<wem::Sc2ParticleEmitterPayload>(session_.Nodes()->nodes[node_].payload);
    const wem::Document& document = session_.Document();
    const u32 model = session_.ModelIndex();
    std::vector<u32> channels;
    for (usize i = 0; i < points_.size(); ++i) {
        grab_.push_back(points_[i] < p.splinePoints.size() ? p.splinePoints[points_[i]].initValue : Vector3f{});
        const u32 channel = PropertyChannel(document.models[model], node_,
                                            static_cast<u32>(wem::Sc2ParticleProperty::SplinePoint), points_[i]);
        if (channel != kNoChannel && ClipsKeying(document, model, channel).Keyed()) {
            keyedAt_.push_back(i);
            channels.push_back(channel);
        }
    }
    if (!channels.empty())
        tracks_ = CaptureTracks(document, model, std::move(channels));
}

SplinePointsDrag::~SplinePointsDrag() = default;
SplinePointsDrag::SplinePointsDrag(SplinePointsDrag&&) noexcept = default;

void SplinePointsDrag::Set(std::span<const Vector3f> at) {
    auto& p = std::get<wem::Sc2ParticleEmitterPayload>(session_.Nodes()->nodes[node_].payload);
    for (usize i = 0; i < points_.size() && i < at.size(); ++i)
        if (points_[i] < p.splinePoints.size())
            p.splinePoints[points_[i]].initValue = at[i];
    if (tracks_) {
        std::vector<Vector3f> offsets;
        for (const usize i : keyedAt_)
            offsets.push_back(i < at.size() ? at[i] - grab_[i] : Vector3f{});
        OffsetChannelTracks(session_.Document(), session_.ModelIndex(), offsets, *tracks_);
    }
    session_.MarkWritten();
}

void SplinePointsDrag::Commit() {
    NodePropsEdit props = MakePropsEdit(*session_.Nodes(), node_, before_);
    if (tracks_) {
        EffectValueEdit edit = FinishTracksEdit(session_.Document(), session_.ModelIndex(), *tracks_, std::move(props));
        if (!edit.empty())
            session_.Commit(std::move(edit));
    } else if (!props.empty())
        session_.Commit(std::move(props));
}

void SplinePointsDrag::Cancel() {
    RestoreNodeProps(*session_.Nodes(), node_, before_);
    if (tracks_)
        OffsetChannelTracks(session_.Document(), session_.ModelIndex(),
                            std::vector<Vector3f>(keyedAt_.size(), Vector3f{}), *tracks_);
    session_.MarkWritten();
}

} // namespace whiteout::flakes::edit

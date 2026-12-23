#include "edit/node_spread.h"

#include "edit/edit_session.h"
#include "edit/event_objects.h"
#include "edit/force_values.h"
#include "edit/sc2_events.h"

#include <whiteout/models/wem/nodes/node.h>

#include <algorithm>
#include <cmath>
#include <utility>
#include <variant>

namespace whiteout::flakes::edit {

namespace {

/// What a kind's form edits, on a node or in its properties.
ValueFields FormFields(wem::NodeFlags& flags, wem::NodePayload& payload, std::vector<wem::Sc2Billboard>& billboards,
                       std::optional<wem::native::M3ShadowBox>& shadowBox) {
    ValueFields fields;
    FieldTable table(fields);
    table.field("flags", flags);
    std::visit([&](auto& body) { table.chunk("payload", body); }, payload);
    table.field("billboards", billboards);
    table.optional("shadowBox", shadowBox);
    return fields;
}

ValueFields FormFields(NodeProps& props) {
    return FormFields(props.flags, props.payload, props.billboards, props.shadowBox);
}

ValueFields FormFields(wem::Node& node) {
    return FormFields(node.flags, node.payload, node.sc2Billboards, node.sc2ShadowBox);
}

/// A payload's collider, where a Warcraft III one.
wem::CollisionShapeDesc* ColliderOf(wem::NodePayload& payload) {
    auto* collision = std::get_if<wem::CollisionPayload>(&payload);
    return collision && collision->shape.hitTest == wem::Sc2HitTest::None ? &collision->shape : nullptr;
}

bool SameForm(const wem::Node& a, const wem::Node& b) {
    if (a.kind != b.kind || !a.payloadMatchesKind() || !b.payloadMatchesKind())
        return false;
    if (const auto* one = std::get_if<wem::CollisionPayload>(&a.payload))
        return (one->shape.hitTest == wem::Sc2HitTest::None) ==
               (std::get<wem::CollisionPayload>(b.payload).shape.hitTest == wem::Sc2HitTest::None);
    // A second emission point reads two of an emitter's values and has no more.
    if (const auto* one = std::get_if<wem::Sc2ParticleEmitterPayload>(&a.payload))
        return one->isCopy() == std::get<wem::Sc2ParticleEmitterPayload>(b.payload).isCopy();
    return true;
}

/// The part of @p touched that is @p field's.
template <class T>
bool Touched(const std::vector<FieldTouch>& touched, const T& field) {
    const u8* at = reinterpret_cast<const u8*>(&field);
    return std::any_of(touched.begin(), touched.end(), [&](const FieldTouch& touch) {
        const u8* from = static_cast<const u8*>(touch.at);
        return from < at + sizeof(T) && at < from + touch.size;
    });
}

} // namespace

std::vector<u32> NodesLike(const EditSession& session, u32 node) {
    std::vector<u32> others;
    const wem::NodeTree& tree = session.Document().models[session.ModelIndex()].nodes;
    const std::span<const u32> picked = session.Selection().Nodes();
    if (node >= tree.size() || std::find(picked.begin(), picked.end(), node) == picked.end())
        return others;
    for (const u32 other : picked)
        if (other != node && other < tree.size() && !tree.nodes[other].removed &&
            SameForm(tree.nodes[node], tree.nodes[other]) &&
            session.PresenceOf(other) != wem::NodePresence::Placement)
            others.push_back(other);
    return others;
}

void NodeSpread::Open(wem::NodeTree& tree, u32 node, std::vector<u32> others) {
    node_ = node;
    others_ = std::move(others);
    if (node >= tree.size())
        others_.clear();
    touched_.clear();
    Read(tree);
}

void NodeSpread::Read(wem::NodeTree& tree) {
    shown_.clear();
    theirs_.clear();
    if (!Several())
        return;
    was_ = CaptureNodeProps(tree, node_);
    shown_ = FormFields(tree.nodes[node_]);
    theirs_.reserve(others_.size());
    for (const u32 other : others_)
        theirs_.push_back(other < tree.size() ? FormFields(tree.nodes[other]) : ValueFields{});
}

bool NodeSpread::Mixed(const void* at, usize size) const {
    return std::any_of(theirs_.begin(), theirs_.end(),
                       [&](const ValueFields& other) { return FieldDiffers(shown_, other, at, size); });
}

u32 NodeSpread::MixedBits(const void* at, usize size) const {
    u32 bits = 0;
    for (const ValueFields& other : theirs_)
        bits |= BitsThatDiffer(shown_, other, at, size);
    return bits;
}

u32 NodeSpread::MixedOffset(const wem::NodeTree& tree, const Vector3f* point) const {
    if (!Several())
        return 0;
    const Vector3f shown = *point - tree.worldBind(node_).translation;
    u32 parts = 0;
    for (usize i = 0; i < others_.size(); ++i)
        if (const auto* theirs = static_cast<const Vector3f*>(SameFieldOf(shown_, theirs_[i], point))) {
            const Vector3f offset = *theirs - tree.worldBind(others_[i]).translation;
            // What the form shows of it: a sum of two places carries their rounding.
            for (u32 c = 0; c < 3; ++c)
                if (std::fabs(offset.data[c] - shown.data[c]) > 5e-4f)
                    parts |= 1u << c;
        }
    return parts;
}

void NodeSpread::Touch(const void* at, usize size, u32 bits) {
    if (Several())
        touched_.push_back({at, size, bits});
}

std::vector<NodePropsEdit> NodeSpread::Write(wem::NodeTree& tree) {
    std::vector<NodePropsEdit> edits;
    if (!Several() || node_ >= tree.size())
        return edits;
    wem::Node& now = tree.nodes[node_];
    NodeProps was = was_;

    // The verbs first, on what the shown node was as on the others: nothing of
    // what they do is then left to be copied.
    wem::CollisionShapeDesc* const collider = ColliderOf(now.payload);
    wem::CollisionShapeDesc* const colliderWas = collider ? ColliderOf(was.payload) : nullptr;
    const bool reshaped = colliderWas && (colliderWas->kind != collider->kind || Touched(touched_, collider->kind));
    if (reshaped)
        SetCollisionKind(tree, node_, *colliderWas, collider->kind);
    auto* const field = std::get_if<wem::ForceFieldPayload>(&now.payload);
    auto* const fieldWas = std::get_if<wem::ForceFieldPayload>(&was.payload);
    const bool refit = field && fieldWas && (field->volume != fieldWas->volume || Touched(touched_, field->volume));
    if (refit)
        SetForceVolume(*fieldWas, field->volume);
    auto* const event = std::get_if<wem::EventPayload>(&now.payload);
    auto* const eventWas = std::get_if<wem::EventPayload>(&was.payload);
    const bool replayed = event && eventWas &&
                          (event->category != eventWas->category || event->code != eventWas->code ||
                           Touched(touched_, event->category) || Touched(touched_, event->code));
    const bool refired =
        event && eventWas && (event->sc2Event != eventWas->sc2Event || Touched(touched_, event->sc2Event));
    if (event && eventWas) {
        eventWas->category = event->category;
        eventWas->code = event->code;
        eventWas->sc2Event = event->sc2Event;
        if (refired)
            eventWas->sc2Option = event->sc2Option;
    }

    const ValueFields before = FormFields(was), after = FormFields(now);
    const Vector3f origin = tree.worldBind(node_).translation;
    for (const u32 other : others_) {
        if (other >= tree.size())
            continue;
        NodeProps next = replayed  ? WithEvent(tree, other, event->category, event->code)
                         : refired ? WithSc2Event(tree, other, event->sc2Event, event->sc2Option)
                                   : CaptureNodeProps(tree, other);
        if (reshaped)
            if (wem::CollisionShapeDesc* shape = ColliderOf(next.payload))
                SetCollisionKind(tree, other, *shape, collider->kind);
        if (refit)
            if (auto* theirs = std::get_if<wem::ForceFieldPayload>(&next.payload))
                SetForceVolume(*theirs, field->volume);
        wem::CollisionShapeDesc* const shape = colliderWas ? ColliderOf(next.payload) : nullptr;
        const Vector3f centre = shape ? shape->sphere.center : Vector3f{};
        SpreadChange(before, after, [&] { return FormFields(next); }, touched_);
        // A sphere's centre is a point of the model, shown and set as how far
        // it stands from its node.
        if (shape) {
            const Vector3f theirs = tree.worldBind(other).translation;
            for (u32 c = 0; c < 3; ++c) {
                const f32& set = collider->sphere.center.data[c];
                const bool moved = set != colliderWas->sphere.center.data[c] || Touched(touched_, set);
                shape->sphere.center.data[c] = moved ? theirs.data[c] + (set - origin.data[c]) : centre.data[c];
            }
        }
        if (NodePropsEdit edit = SetNodePropsInPlace(tree, other, std::move(next)); !edit.empty())
            edits.push_back(std::move(edit));
    }
    touched_.clear();
    Read(tree);
    return edits;
}

} // namespace whiteout::flakes::edit

#include "edit/symmetry_tool.h"

#include <algorithm>
#include <cmath>

namespace whiteout::flakes::edit {

namespace {

namespace geom = ::whiteout::models::wem::geom;

/// The planes choice's axes, in its order.
const std::vector<u32> kAxes[] = {{0}, {1}, {2}, {0, 1}, {1, 2}, {0, 2}, {0, 1, 2}};

Vector3f Cardinal(u32 axis) {
    return {axis == 0 ? 1.0f : 0.0f, axis == 1 ? 1.0f : 0.0f, axis == 2 ? 1.0f : 0.0f};
}

/// The model axis the place's third axis starts along.
u32 LeadAxis(const ElementTools& tools) {
    return tools.symmetryRadial ? std::min<u32>(tools.symmetryAround, 2) : SymmetryAxes(tools).front();
}

/// The place's @p slot axis worked out from the other two.
void Complete(SelectionFrame& place, u32 slot) {
    place.axis[slot] = cross(place.axis[(slot + 1) % 3], place.axis[(slot + 2) % 3]).normalized();
}

} // namespace

std::vector<u32> SymmetryAxes(const ElementTools& tools) {
    return kAxes[std::min<usize>(tools.symmetryPlanes, std::size(kAxes) - 1)];
}

u32 SymmetrySlot(const ElementTools& tools, u32 axis) {
    return (axis + 5 - LeadAxis(tools)) % 3;
}

SelectionFrame SymmetryStart(const ElementTools& tools, const Vector3f& origin) {
    SelectionFrame place;
    place.any = true;
    place.origin = origin;
    for (u32 axis = 0; axis < 3; ++axis)
        place.axis[SymmetrySlot(tools, axis)] = Cardinal(axis);
    return place;
}

SymmetrySetting SymmetryAt(const ElementTools& tools, const SelectionFrame& place, bool live) {
    SymmetrySetting setting;
    if (tools.symmetryRadial) {
        setting.form.turns = geom::SymmetryTurns{.origin = place.origin,
                                                 .axis = place.axis[2],
                                                 .start = place.axis[0],
                                                 .count = std::clamp<u32>(tools.symmetryCount, 2, 64),
                                                 .mirrored = live || tools.symmetryWedges};
    } else {
        setting.axes = SymmetryAxes(tools);
        for (const u32 axis : setting.axes)
            setting.form.planes.push_back({place.origin, place.axis[SymmetrySlot(tools, axis)] *
                                                             (tools.symmetryFrom[axis] ? 1.0f : -1.0f)});
    }
    setting.form.uvs = static_cast<geom::CopyUvs>(std::min<u32>(tools.symmetryUvs, 3));
    setting.bones = tools.symmetryBones;
    setting.weld = std::max(tools.symmetryWeld, 0.0f) / 100.0f;
    return setting;
}

SelectionFrame ReadSymmetry(ElementTools& tools, const SymmetrySetting& setting, const geom::SymmetryForm& form) {
    tools.symmetryUvs = static_cast<u32>(form.uvs);
    tools.symmetryBones = setting.bones;
    tools.symmetryWeld = setting.weld * 100.0f;
    tools.symmetryRadial = form.turns.has_value();
    if (form.turns) {
        const Vector3f& line = form.turns->axis;
        const f32 along[3] = {std::abs(line.x), std::abs(line.y), std::abs(line.z)};
        tools.symmetryAround = static_cast<u32>(std::max_element(along, along + 3) - along);
        tools.symmetryCount = form.turns->count;
        tools.symmetryWedges = form.turns->mirrored;
        SelectionFrame place = SymmetryStart(tools, form.turns->origin);
        place.axis[2] = line.normalized();
        place.axis[1] = cross(place.axis[2], form.turns->start).normalized();
        Complete(place, 0);
        return place;
    }
    for (u32 i = 0; i < std::size(kAxes); ++i)
        if (kAxes[i] == setting.axes)
            tools.symmetryPlanes = i;
    SelectionFrame place = SymmetryStart(tools, form.planes.empty() ? Vector3f{0, 0, 0} : form.planes.front().origin);
    const std::vector<u32> axes = SymmetryAxes(tools);
    bool read[3] = {false, false, false};
    for (usize i = 0; i < axes.size() && i < form.planes.size(); ++i) {
        const u32 slot = SymmetrySlot(tools, axes[i]);
        const Vector3f normal = form.planes[i].normal.normalized();
        const bool from = normal.dot(place.axis[slot]) >= 0.0f;
        tools.symmetryFrom[axes[i]] = from;
        place.axis[slot] = normal * (from ? 1.0f : -1.0f);
        read[slot] = true;
    }
    // The axes no plane says are squared to the ones that do.
    for (u32 slot = 0; slot < 3; ++slot)
        if (!read[slot])
            Complete(place, slot);
    return place;
}

void KeepWhere(ElementTools& tools, SelectionFrame& place, const Vector3f& at, f32 slack) {
    const Vector3f from = at - place.origin;
    if (!tools.symmetryRadial) {
        for (const u32 axis : SymmetryAxes(tools))
            if (const f32 d = from.dot(place.axis[SymmetrySlot(tools, axis)]); std::abs(d) > slack)
                tools.symmetryFrom[axis] = d > 0.0f;
        return;
    }
    const f32 x = from.dot(place.axis[0]);
    const f32 y = from.dot(place.axis[1]);
    if (std::hypot(x, y) <= slack)
        return;
    // Turned by whole parts, so that the seams stay where they were.
    const f32 part = 3.14159265f / static_cast<f32>(std::clamp<u32>(tools.symmetryCount, 2, 64));
    const f32 turn = std::floor(std::atan2(y, x) / part) * part;
    const Vector3f start = place.axis[0];
    place.axis[0] = start * std::cos(turn) + place.axis[1] * std::sin(turn);
    place.axis[1] = place.axis[1] * std::cos(turn) - start * std::sin(turn);
}

} // namespace whiteout::flakes::edit

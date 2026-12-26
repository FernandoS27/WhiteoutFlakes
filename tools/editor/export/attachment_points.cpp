// SPDX-License-Identifier: BSD-3-Clause
// Copyright (c) 2026 Fernando Sahmkow

#include "attachment_points.h"

#include "source_game.h"
#include "wc3_attachment_names.h"
#include "wc3_to_sc2_export.h"

#include "io/wem/adapter_wem_export.h"
#include "io/wem/wem_export.h"
#if WDX_ENABLE_D4
#include "io/d4/d4_names.h"
#endif

#include <whiteout/models/wem/diagnostics.h>
#include <whiteout/models/wem/document.h>

#include <algorithm>
#include <cmath>
#include <limits>
#include <string>

namespace whiteout::flakes {

namespace {

namespace wem = ::whiteout::models::wem;

/// Over the head by this much of the model's height.
constexpr f32 kOverheadGap = 0.08f;
/// The chest, up the model's height: a person's.
constexpr f32 kChestHeight = 0.72f;

/// @p node's hardpoint in Warcraft III's words; empty for one the user named,
/// or whose name is not known.
std::string WordsOf(const wem::Node& node) {
#if WDX_ENABLE_D4
    if (node.native.find(io::kD4HardpointKey) != nullptr)
        return io::D4HardpointWords(node.name);
#endif
    if (node.native.find(io::kOwHardpointKey) != nullptr && !node.name.ends_with(" Ref"))
        return node.name + " Ref";
    return {};
}

bool HasPoint(const wem::Model& model, std::string_view name) {
    return std::any_of(model.nodes.nodes.begin(), model.nodes.nodes.end(), [&](const wem::Node& node) {
        return node.kind == wem::NodeKind::Attachment && !node.removed && node.name == name;
    });
}

Vector3f RestOf(const wem::Node& node) {
    const Matrix44f world = Matrix44f::inverse(node.poseMatrices[0]);
    return {world.data[3][0], world.data[3][1], world.data[3][2]};
}

/// A point at @p at in @p model's space on the bone that rests nearest to it,
/// or on the root.
void Place(wem::Model& model, const char* name, const Vector3f& at, bool nearest) {
    u32 on = 0;
    f32 best = std::numeric_limits<f32>::max();
    for (u32 n = 0; nearest && n < model.nodes.size(); ++n) {
        const wem::Node& node = model.nodes.nodes[n];
        if (node.kind != wem::NodeKind::Bone || node.removed || node.poseMatrices.empty())
            continue;
        const Vector3f p = RestOf(node);
        if (const f32 away = std::hypot(p.x - at.x, p.y - at.y, p.z - at.z); away < best) {
            best = away;
            on = n;
        }
    }
    Matrix44f place = Matrix44f::identity();
    place.data[3][0] = at.x;
    place.data[3][1] = at.y;
    place.data[3][2] = at.z;
    io::adapter_export::AddPoint(model, name, on, place * model.nodes.nodes[on].poseMatrices[0]);
}

} // namespace

void RestatePointsForWc3(wem::Document& document, wem::Diagnostics& diagnostics) {
    if (SourceGameOf(document) == SourceGame::Other || document.models.empty())
        return;
    wem::Model& model = document.models.front();
    u32 named = 0;
    for (wem::Node& node : model.nodes.nodes)
        if (node.kind == wem::NodeKind::Attachment && !node.removed)
            if (std::string words = WordsOf(node); !words.empty()) {
                node.name = std::move(words);
                ++named;
            }
    if (named != 0)
        diagnostics.info(wem::DiagCode::LossyKindConversion,
                         std::to_string(named) + " hardpoint(s) named in Warcraft III's words");
    // Placed on the bind the adapters' exports make.
    const wem::Extent& box = model.bounds;
    const f32 height = box.maximum.z - box.minimum.z;
    if (model.nodes.rig != wem::RigConvention::ExplicitBind || model.nodes.size() == 0 ||
        model.nodes.nodes[0].poseMatrices.empty() || !(height > 0.0f))
        return;
    std::string added;
    const auto add = [&](const char* name, const Vector3f& at, bool nearest) {
        if (HasPoint(model, name))
            return;
        Place(model, name, at, nearest);
        added += (added.empty() ? " " : ", ") + std::string(name);
    };
    const f32 x = (box.minimum.x + box.maximum.x) * 0.5f, y = (box.minimum.y + box.maximum.y) * 0.5f;
    add("Origin Ref", {0.0f, 0.0f, 0.0f}, false);
    add("Overhead Ref", {x, y, box.maximum.z + height * kOverheadGap}, false);
    add("Chest Ref", {x, y, box.minimum.z + height * kChestHeight}, true);
    if (!added.empty())
        diagnostics.info(wem::DiagCode::LossyKindConversion, "placed by the model's bounds:" + added);
}

void RestatePointsForSc2(wem::Document& document, bool standardRefs, Wc3ToSc2Result& result,
                         wem::Diagnostics& diagnostics) {
    if (SourceGameOf(document) == SourceGame::Other || document.models.empty())
        return;
    RestatePointsForWc3(document, diagnostics);
    wem::Model& model = document.models.front();
    for (wem::Node& node : model.nodes.nodes)
        if (node.kind == wem::NodeKind::Attachment && !node.removed && node.name.ends_with(" Ref"))
            node.name = Wc3AttachmentNameToSc2(node.name).name;
    if (!standardRefs)
        return;
    // Arms held out at bind widen the box one way, and are no part of what a
    // shot is aimed at.
    Vector3f lo = model.bounds.minimum, hi = model.bounds.maximum;
    const f32 x = (lo.x + hi.x) * 0.5f, y = (lo.y + hi.y) * 0.5f;
    const f32 half = std::min(hi.x - lo.x, hi.y - lo.y) * 0.5f;
    lo.x = x - half;
    hi.x = x + half;
    lo.y = y - half;
    hi.y = y + half;
    AddStandardRefs(model, Wc3TargetVolumeAround(lo, hi), hi.z * (1.0f + kOverheadGap), result, diagnostics);
}

} // namespace whiteout::flakes

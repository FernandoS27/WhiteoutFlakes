// SPDX-License-Identifier: BSD-3-Clause
// Copyright (c) 2026 Fernando Sahmkow

// Pose and Parts (PRINT_EXPORT_DESIGN.md §5, §6): each staged document posed
// at its clip time, each section given its verdict, the printed triangles laid
// into one surface with their corner values.

#include "print_draft.h"

#include <whiteout/models/wem/anim/track_read.h>
#include <whiteout/models/wem/posed_mesh.h>

#include <algorithm>
#include <cmath>
#include <cstdio>
#include <map>

namespace whiteout::flakes::print {

namespace {

/// Light, not pigment: what these blends add or multiply has no body (§6).
bool IsLightBlend(wem::BlendMode blend) {
    switch (blend) {
    case wem::BlendMode::Additive:
    case wem::BlendMode::AdditiveAlpha:
    case wem::BlendMode::Modulate:
    case wem::BlendMode::Modulate2x:
        return true;
    default:
        return false;
    }
}

/// Warcraft III's alpha test reference, for a key whose material states none.
constexpr f32 kDefaultKey = 0.75f;
/// Where a blended picture's coverage is cut (§6).
constexpr f32 kBlendCut = 0.5f;

/// Whether and where the part's picture cuts it (§6, §8).
void CutOf(const wem::FlatSurface& flat, PrintPart& part) {
    switch (flat.blend) {
    case wem::BlendMode::AlphaKey:
    case wem::BlendMode::Transparent:
        part.cutAt = flat.alphaTestThreshold > 0.0f ? flat.alphaTestThreshold : kDefaultKey;
        break;
    case wem::BlendMode::AlphaBlend:
    case wem::BlendMode::PremultipliedAlpha:
    case wem::BlendMode::BlendAdd:
        part.cutAt = kBlendCut;
        part.softCut = true;
        break;
    default:
        break;
    }
}

const PrintPartPick* FindPick(const PrintExportOptions& options, u32 actor, u32 model, u32 mesh, u32 section) {
    for (const PrintPartPick& pick : options.parts)
        if (pick.actor == actor && pick.model == model && pick.mesh == mesh && pick.section == section)
            return &pick;
    return nullptr;
}

std::string PartName(const wem::Document& document, u32 model, u32 mesh, u32 section) {
    const wem::Model& owner = document.models[model];
    const wem::Mesh& source = owner.meshes[mesh];
    std::string name = source.name.empty() ? "mesh " + std::to_string(mesh) : source.name;
    if (section < source.sections.size() && !source.sections[section].name.empty() &&
        source.sections[section].name != source.name) {
        const std::string& own = source.sections[section].name;
        name += " / " + own;
        // A `.m2` names a submesh by its geoset group, which several share.
        if (std::count_if(source.sections.begin(), source.sections.end(),
                          [&](const wem::MeshSection& other) { return other.name == own; }) > 1)
            name += " (" + std::to_string(section) + ")";
    } else if (source.sections.size() > 1) {
        name += " / " + std::to_string(section);
    }
    if (model != 0)
        name = (owner.name.empty() ? "model " + std::to_string(model) : owner.name) + ": " + name;
    return name;
}

/// @p pose in @p document: its clip by name on @p model, the silenced loops
/// by name. None when the document has no such clip.
std::optional<wem::PoseAt> ResolvePose(const wem::Document& document, const ExportPose& pose, u32 model = 0) {
    const auto found = std::find_if(document.clips.begin(), document.clips.end(), [&](const wem::Clip& clip) {
        return clip.model == model && clip.name == pose.clip;
    });
    if (found == document.clips.end())
        return std::nullopt;
    wem::PoseAt at{static_cast<u32>(found - document.clips.begin()), pose.seconds, pose.worldSeconds};
    for (u32 c = 0; c < document.clips.size(); ++c)
        if (document.clips[c].model == model && wem::IsGlobalLoop(document.clips[c]) &&
            std::find(pose.silencedGlobals.begin(), pose.silencedGlobals.end(), document.clips[c].name) !=
                pose.silencedGlobals.end())
            at.silencedGlobals.push_back(c);
    return at;
}

Vector3f Moved(const Matrix44f& m, const Vector3f& p) {
    return {p.x * m.data[0][0] + p.y * m.data[1][0] + p.z * m.data[2][0] + m.data[3][0],
            p.x * m.data[0][1] + p.y * m.data[1][1] + p.z * m.data[2][1] + m.data[3][1],
            p.x * m.data[0][2] + p.y * m.data[1][2] + p.z * m.data[2][2] + m.data[3][2]};
}

Vector3f Turned(const Matrix44f& m, const Vector3f& n) {
    const Vector3f t{n.x * m.data[0][0] + n.y * m.data[1][0] + n.z * m.data[2][0],
                     n.x * m.data[0][1] + n.y * m.data[1][1] + n.z * m.data[2][1],
                     n.x * m.data[0][2] + n.y * m.data[1][2] + n.z * m.data[2][2]};
    const f32 length = std::sqrt(t.x * t.x + t.y * t.y + t.z * t.z);
    return length > 0.0f ? Vector3f{t.x / length, t.y / length, t.z / length} : t;
}

/// One staged document posed, its sections listed as parts of @p actor and
/// its printed triangles laid into the draft's surface through @p frame. A
/// child model of the document plays what @p childPoses names for it.
void WalkActor(PrintDraft& draft, u32 actor, const StagedInterchange& staged, const std::optional<wem::PoseAt>& pose,
               const Matrix44f* frame, const std::string& prefix,
               const std::map<u32, wem::PoseAt>& childPoses = {}) {
    const PrintExportOptions& options = draft.request.options;
    const wem::Document& document = *staged.document;

    const auto partOf = [&](u32 model, u32 mesh, u32 section) -> u32 {
        for (u32 i = 0; i < draft.parts.size(); ++i) {
            const PrintPart& part = draft.parts[i];
            if (part.actor == actor && part.model == model && part.mesh == mesh && part.section == section)
                return i;
        }
        return gp::kNoPart;
    };

    wem::PosedMeshOptions walk;
    walk.pose = pose;
    walk.bakeChildModels = true;
    walk.normals = true;
    walk.childPose = [&](u32 model) -> std::optional<wem::PoseAt> {
        const auto found = childPoses.find(model);
        return found != childPoses.end() ? std::optional<wem::PoseAt>(found->second) : std::nullopt;
    };
    walk.keepSection = [&](const wem::PosedSection& section) {
        // Hidden and invisible sections are not listed; what the default look
        // keys away is listed and tickable.
        if (section.skip == wem::PosedSkip::Hidden || section.skip == wem::PosedSkip::Invisible)
            return false;
        if (partOf(section.model, section.mesh, section.section) == gp::kNoPart) {
            PrintPart part;
            part.actor = actor;
            part.model = section.model;
            part.mesh = section.mesh;
            part.section = section.section;
            part.materialSlot = section.materialSlot;
            part.name = prefix + PartName(document, section.model, section.mesh, section.section);
            part.verdict = section.skip == wem::PosedSkip::RestHidden ? PrintPartVerdict::Faint
                                                                       : PrintPartVerdict::Prints;
            const auto& hidden = draft.request.viewHidden;
            const auto& hiddenNative = draft.request.viewHiddenNative;
            const wem::Mesh& mesh = document.models[part.model].meshes[part.mesh];
            const auto named = [&](const PrintNativePart& key) {
                return part.model == 0 && key.section == part.section && part.section < mesh.sections.size() &&
                       mesh.sections[part.section].native.value(key.key, -1) == key.value;
            };
            if (actor == 0 && part.verdict == PrintPartVerdict::Prints &&
                (std::any_of(hidden.begin(), hidden.end(),
                             [&](const PrintPartKey& key) {
                                 return key.model == part.model && key.mesh == part.mesh &&
                                        key.section == part.section;
                             }) ||
                 std::any_of(hiddenNative.begin(), hiddenNative.end(), named)))
                part.verdict = PrintPartVerdict::ViewHidden;
            draft.parts.push_back(std::move(part));
        }
        return true;
    };

    gp::Surface& surface = draft.surface;
    wem::ForEachPosedMesh(document, staged.profile, walk, draft.report.diagnostics, [&](const wem::PosedMesh& posed) {
        namespace names = wem::geom::names;
        const wem::Mesh& mesh = *posed.source;
        const auto uv0 = mesh.attributes.get<Vector2f>(names::uv(0), wem::geom::Domain::Halfedge);
        const auto uv1 = mesh.attributes.get<Vector2f>(names::uv(1), wem::geom::Domain::Halfedge);
        const auto colour = mesh.attributes.get<std::array<u8, 4>>(names::color(0), wem::geom::Domain::Halfedge);
        const u32 base = static_cast<u32>(surface.points.size());
        if (frame)
            for (const Vector3f& p : posed.positions)
                surface.points.push_back(Moved(*frame, p));
        else
            surface.points.insert(surface.points.end(), posed.positions.begin(), posed.positions.end());
        const usize count = posed.triangles.size() / 3;
        for (usize t = 0; t < count; ++t) {
            const u32 index = partOf(posed.model, posed.mesh, posed.section[t]);
            if (index == gp::kNoPart)
                continue;
            PrintPart& part = draft.parts[index];
            // The blend's verdict, now that the flattened surface is at hand.
            if (part.triangles == 0 && part.materialSlot < posed.surfaces->size()) {
                if (const auto& flat = (*posed.surfaces)[part.materialSlot]) {
                    if (part.verdict == PrintPartVerdict::Prints && IsLightBlend(flat->blend))
                        part.verdict = PrintPartVerdict::Light;
                    CutOf(*flat, part);
                }
            }
            part.prints = part.verdict == PrintPartVerdict::Prints;
            if (const PrintPartPick* pick = FindPick(options, actor, part.model, part.mesh, part.section)) {
                if (pick->prints != part.prints)
                    part.verdict = pick->prints ? PrintPartVerdict::Picked : PrintPartVerdict::PickedOff;
                part.prints = pick->prints;
                part.rule = pick->rule;
            }
            ++part.triangles; // listed whether it prints or not
            if (!part.prints)
                continue;
            surface.triangles.push_back({base + posed.triangles[t * 3], base + posed.triangles[t * 3 + 1],
                                         base + posed.triangles[t * 3 + 2]});
            surface.part.push_back(index);
            surface.made.push_back(gp::Made::Source);
            for (u32 k = 0; k < 3; ++k) {
                const u32 h = posed.corners[t * 3 + k];
                surface.uv[0].push_back(h < uv0.size() ? uv0[h] : Vector2f{0.0f, 0.0f});
                surface.uv[1].push_back(h < uv1.size() ? uv1[h] : Vector2f{0.0f, 0.0f});
                surface.colour.push_back(h < colour.size() ? colour[h] : std::array<u8, 4>{255, 255, 255, 255});
                const Vector3f normal =
                    t * 3 + k < posed.normals.size() ? posed.normals[t * 3 + k] : Vector3f{0.0f, 0.0f, 0.0f};
                surface.normal.push_back(frame ? Turned(*frame, normal) : normal);
            }
        }
    });
}

} // namespace

bool PoseForPrint(PrintDraft& draft) {
    const PrintExportOptions& options = draft.request.options;
    PrintExportReport& report = draft.report;

    report.pose = "bind";
    if (options.pose) {
        draft.pose = ResolvePose(*draft.staged.document, *options.pose);
        if (draft.pose) {
            char at[96];
            if (options.pose->worldSeconds >= 0.0f)
                std::snprintf(at, sizeof(at), " @ %.2f s, loops @ %.2f s", options.pose->seconds,
                              options.pose->worldSeconds);
            else
                std::snprintf(at, sizeof(at), " @ %.2f s", options.pose->seconds);
            report.pose = options.pose->clip + at;
        } else {
            report.diagnostics.warn(wem::DiagCode::ClipTargetMissing,
                                    "no clip named '" + options.pose->clip + "' to pose at; printed at the bind pose");
        }
    }

    // A model the document carries plays the clip its hung copy plays on screen.
    std::map<u32, wem::PoseAt> childPoses;
    for (u32 k = 0; k < draft.children.size(); ++k) {
        const PrintChildDraft& child = draft.children[k];
        const PrintChild& asked = draft.request.children[k];
        if (child.carried != wem::kInvalidIndex && asked.pose && !childPoses.contains(child.carried))
            if (const auto at = ResolvePose(*draft.staged.document, *asked.pose, child.carried))
                childPoses.emplace(child.carried, *at);
    }
    WalkActor(draft, 0, draft.staged, draft.pose, nullptr, {}, childPoses);
    for (u32 k = 0; k < draft.children.size(); ++k) {
        PrintChildDraft& child = draft.children[k];
        if (child.staged >= draft.childStaged.size())
            continue; // carried by the document, or did not convert
        const StagedInterchange& staged = draft.childStaged[child.staged].staged;
        const PrintChild& asked = draft.request.children[k];
        if (asked.pose)
            child.pose = ResolvePose(*staged.document, *asked.pose);
        const std::string& name = asked.subject.modelName;
        WalkActor(draft, k + 1, staged, child.pose, &child.frame, name.empty() ? "" : name + ": ");
    }
    draft.surface.dropUnusedPoints();

    for (const PrintPart& part : draft.parts) {
        PrintPartSummary summary;
        summary.actor = part.actor;
        summary.model = part.model;
        summary.mesh = part.mesh;
        summary.section = part.section;
        summary.name = part.name;
        summary.verdict = part.verdict;
        summary.prints = part.prints;
        summary.triangles = part.triangles;
        report.parts.push_back(std::move(summary));
    }
    // A geoset named the file's way that no section of the staged document carries.
    u32 unmapped = draft.request.viewHiddenUnmapped;
    for (const PrintNativePart& key : draft.request.viewHiddenNative)
        if (std::none_of(draft.parts.begin(), draft.parts.end(), [&](const PrintPart& part) {
                if (part.actor != 0 || part.model != 0 || part.section != key.section)
                    return false;
                const wem::Mesh& mesh = draft.staged.document->models[0].meshes[part.mesh];
                return part.section < mesh.sections.size() &&
                       mesh.sections[part.section].native.value(key.key, -1) == key.value;
            }))
            ++unmapped;
    if (unmapped > 0)
        report.diagnostics.info(wem::DiagCode::Unspecified,
                                std::to_string(unmapped) +
                                    " geoset(s) hidden in the viewport are printed: this format's geosets are not "
                                    "matched to parts yet; untick them on the Parts tab");
    if (draft.surface.triangles.empty()) {
        report.error = "nothing on screen prints: every part is hidden, light or left out";
        return false;
    }
    return true;
}

} // namespace whiteout::flakes::print

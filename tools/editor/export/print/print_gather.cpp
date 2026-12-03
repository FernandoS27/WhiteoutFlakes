// SPDX-License-Identifier: BSD-3-Clause
// Copyright (c) 2026 Fernando Sahmkow

// Gather (PRINT_EXPORT_DESIGN.md §5): the model as one staged document, the
// way the interchange exports stage it, in centimetres; and each model hung
// on it, staged alike and placed where the screen draws it.

#include "print_draft.h"

#include "../d3_surface_bake.h"

#include <map>
#include <utility>
#include <variant>

namespace whiteout::flakes::print {

namespace {

InterchangeStaging StagingFor(const PrintDraft& draft, u32 teamColor) {
    const PrintExportOptions& options = draft.request.options;
    InterchangeStaging staging;
    // The StarCraft II surface bake gives a specular surface its base colour.
    staging.textures = options.colour != PrintDelivery::None;
    staging.units = wem::LengthUnit::Centimetre;
    staging.bakePhysics = options.bakePhysics;
    staging.bakeRuns = options.bakeRuns;
    staging.teamColor = teamColor;
    // A character prints the hairstyle it wears, not all twenty-six (§5).
    staging.drawnSectionsOnly = true;
    staging.profile = draft.request.profile;
    return staging;
}

/// Diablo III's actor glow is lit albedo, `albedo * glow` (§7): the bake the
/// `.m3` and `.mdx` exports run, which the other interchange exports do not.
void BakeGlow(StagedInterchange& staged, io::IContentProvider* provider, const InterchangeStaging& staging,
              wem::Diagnostics& diagnostics) {
    wem::Document& document = *staged.document;
    if (staging.textures && provider != nullptr && document.carries(wem::ProfileId::Diablo3))
        BakeD3Glow(document, provider, staged.baked.baked, diagnostics);
}

Matrix44f Scaling(f32 s) {
    return Matrix44f::scaling({s, s, s});
}

} // namespace

bool GatherForPrint(PrintDraft& draft) {
    const InterchangeStaging staging = StagingFor(draft, draft.request.teamColor);
    draft.staged = StageInterchangeExport(draft.request.subject, staging, draft.report);
    if (!draft.staged.document)
        return false;
    draft.report.profile = draft.staged.profile;
    BakeGlow(draft.staged, draft.request.subject.provider, staging, draft.report.diagnostics);
    const f32 focusScale = draft.report.scale;

    draft.report.conversionDiagnostics = draft.report.diagnostics.size();

    // The models the focus document carries itself, by what its attachments name.
    std::map<std::pair<u32, u32>, u32> carried;
    for (const wem::Model& model : draft.staged.document->models)
        for (const wem::Node& node : model.nodes.nodes)
            if (const auto* attachment = std::get_if<wem::AttachmentPayload>(&node.payload))
                if (!node.removed && attachment->model != wem::kInvalidIndex && !attachment->asset.empty())
                    carried.emplace(std::make_pair(attachment->asset.group, attachment->asset.id), attachment->model);

    // Each source once per team colour, with the factor its units were staged at.
    std::map<std::pair<const void*, u32>, std::pair<u32, f32>> staged;
    for (const PrintChild& child : draft.request.children) {
        PrintChildDraft hung;
        hung.staged = wem::kInvalidIndex; // left out: walked past
        if (!child.asset.empty())
            if (const auto it = carried.find({child.asset.group, child.asset.id}); it != carried.end()) {
                hung.carried = it->second;
                draft.children.push_back(std::move(hung));
                continue;
            }
        if (!child.hung) {
            draft.report.diagnostics.info(wem::DiagCode::Unspecified,
                                          "'" + child.subject.modelName +
                                              "' is left out: a hung model prints with the pose on screen alone");
            draft.children.push_back(std::move(hung));
            continue;
        }
        const std::pair<const void*, u32> key{child.subject.source, child.teamColor};
        auto found = staged.find(key);
        if (found == staged.end()) {
            const InterchangeStaging childStaging = StagingFor(draft, child.teamColor);
            ConversionReport report;
            PrintChildStaged one;
            one.staged = StageInterchangeExport(child.subject, childStaging, report);
            u32 index = wem::kInvalidIndex;
            if (one.staged.document) {
                BakeGlow(one.staged, child.subject.provider, childStaging, draft.report.diagnostics);
                one.provider = child.subject.provider;
                one.teamColor = child.teamColor;
                index = static_cast<u32>(draft.childStaged.size());
                draft.childStaged.push_back(std::move(one));
            } else {
                draft.report.diagnostics.warn(wem::DiagCode::Unspecified, "'" + child.subject.modelName +
                                                                              "' is left out: it did not convert (" +
                                                                              report.error + ")");
            }
            found = staged.emplace(key, std::make_pair(index, report.scale)).first;
        }
        if (found->second.first != wem::kInvalidIndex) {
            hung.staged = found->second.first;
            // Each staged document is its game's units times its own factor.
            hung.frame = Scaling(1.0f / found->second.second) * child.frame * Scaling(focusScale);
        }
        draft.children.push_back(std::move(hung));
    }
    for (const std::string& why : draft.request.childrenLeftOut)
        draft.report.diagnostics.info(wem::DiagCode::Unspecified, why);
    return true;
}

} // namespace whiteout::flakes::print

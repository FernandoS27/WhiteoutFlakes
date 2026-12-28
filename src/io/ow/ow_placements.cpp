#include "io/ow/ow_placements.h"

#include "io/ow/ow_files.h"
#include "io/ow/ow_paths.h"

#include <whiteout/models/ow/parser.h>

namespace whiteout::flakes::io {

bool OwPlacesModels(ow::Guid guid) {
    switch (ow::assetType(guid)) {
    case ow::AssetType::Effect:
    case ow::AssetType::EffectPart:
    case ow::AssetType::ClipEffect:
        return true;
    case ow::AssetType::MapPlacements: {
        const ow::PlacementKind kind = ow::placementKind(guid);
        return kind == ow::PlacementKind::ModelGroups || kind == ow::PlacementKind::Entities ||
               kind == ow::PlacementKind::Models;
    }
    default:
        return false;
    }
}

OwPlacedLooks OwReadPlacements(IContentProvider& provider, std::span<const ow::Guid> files,
                               ProgressMonitor* progress) {
    OwPlacedLooks out;
    ow::Parser parser;
    OwReadFiles(
        provider, files,
        [&](usize i, std::vector<u8>&& bytes) {
            const bool onMap = ow::assetType(files[i]) == ow::AssetType::MapPlacements;
            const auto placed = onMap ? parser.parsePlacements(bytes, ow::placementKind(files[i]))
                                      : parser.parseEffectModels(bytes);
            if (!placed)
                return;
            for (const ow::Placement& p : *placed) {
                OwPlacedCount& count = out[{p.object, p.look}];
                (onMap ? count.onMaps : count.byEffects) += p.count;
            }
        },
        progress, 64); // a list of a large map has megabytes
    return out;
}

} // namespace whiteout::flakes::io

// SPDX-License-Identifier: BSD-3-Clause
// Copyright (c) 2026 Fernando Sahmkow

#include "source_game.h"

#include "io/ow/ow_wem_maps.h"
#include "io/wem/wem_export.h"
#if WDX_ENABLE_D4
#include "io/d4/d4_paths.h"
#endif

#include <whiteout/models/wem/document.h>

namespace whiteout::flakes {

namespace wem = ::whiteout::models::wem;

SourceGame SourceGameOf(const wem::Document& document) {
    if (document.defaultProfile != wem::ProfileId::Generic)
        return SourceGame::Other;
    if (io::OwHasMarks(document))
        return SourceGame::Overwatch;
    for (const wem::Model& model : document.models)
        for (const wem::Node& node : model.nodes.nodes) {
            if (node.native.find(io::kD4HardpointKey) != nullptr)
                return SourceGame::DiabloIV;
            if (node.native.find(io::kOwHardpointKey) != nullptr)
                return SourceGame::Overwatch;
        }
#if WDX_ENABLE_D4
    for (const wem::TextureRef& ref : document.textures)
        if (io::D4IsCascPath(ref.path))
            return SourceGame::DiabloIV;
#endif
    return SourceGame::Other;
}

} // namespace whiteout::flakes

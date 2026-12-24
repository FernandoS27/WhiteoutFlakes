#pragma once

// ============================================================================
// The native save dialog every export asks through, opened where the shown
// model is and with its name.
// ============================================================================

#include "app/viewer_app.h"
#include "documents/document_manager.h"
#include "documents/model_formats.h"
#include "whiteout/flakes/util/path_utf8.h"

#include <nfd.hpp>

#include <filesystem>
#include <span>
#include <string>
#include <string_view>

namespace whiteout::flakes::ui {

/// Empty when cancelled. The name comes with the first of @p filters.
inline std::filesystem::path PickSaveTarget(ViewerApp& app, std::span<const nfdu8filteritem_t> filters) {
    const DocumentManager& documents = app.Documents();
    const i32 active = documents.ActiveIndex();
    const std::string_view extensions = filters.front().spec;
    const SaveSuggestion start =
        SuggestSave(app.Documents().ActiveState().modelPath, active >= 0 ? documents.Title(active) : std::string(),
                    extensions.substr(0, extensions.find(',')));
    const std::string folder = io::PathToUtf8(start.folder);
    NFD::UniquePathU8 picked;
    if (NFD::SaveDialog(picked, filters.data(), static_cast<nfdfiltersize_t>(filters.size()),
                        folder.empty() ? nullptr : folder.c_str(), start.name.c_str()) != NFD_OKAY)
        return {};
    return io::FsPathFromUtf8(picked.get());
}

} // namespace whiteout::flakes::ui

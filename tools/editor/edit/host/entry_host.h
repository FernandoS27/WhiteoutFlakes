#pragma once

// Entering Edit Mode (edit_document.cpp): what the conversion of a model to a
// WEM document reads and makes, and the one out on a worker.

#include "edit/edit_scope.h"
#include "edit/sc2_entry.h"
#include "io/wem/wem_export.h"
#include "renderer/render_service.h"
#include "settings_ini.h"
#include "whiteout/flakes/types.h"

#include <whiteout/models/wem/diagnostics.h>
#include <whiteout/models/wem/document.h>
#include <whiteout/models/wem/profile.h>
#include <whiteout/utils/task_chain.h>

#include <memory>
#include <optional>
#include <string>

namespace whiteout::flakes {

/// All a conversion reads. The model is the one on screen, which drawing only
/// reads too; what does change it (an animation file attached) drops the entry
/// first, `EditService::DropEntry`.
struct EntryInput {
    std::shared_ptr<renderer::model::IAnimationSource> source;
    io::WemExportOptions options;
    Sc2EntryChoices sc2;
    bool hd = false;
};

/// The document to edit, or why there is none.
struct EntryMade {
    std::optional<::whiteout::models::wem::Document> document;
    ::whiteout::models::wem::ProfileId profile = ::whiteout::models::wem::ProfileId::Count;
    edit::EditRefusal refusal = edit::EditRefusal::None;
    std::string error;
    ::whiteout::models::wem::Diagnostics diagnostics;
    std::optional<::whiteout::models::wem::OptimizeReport> optimized;
    std::optional<edit::Sc2EntryReport> prepared;
};

/// One at a time: a second entry takes the first's place.
struct EntryHost {
    struct Run {
        renderer::SceneId scene = 0;
        std::shared_ptr<const EntryInput> input;
        std::shared_ptr<EntryMade> made; ///< The worker's until @ref run is done.
        ::whiteout::utils::TaskChain run;
    };
    std::optional<Run> out;

    ~EntryHost() {
        if (out)
            out->run.wait();
    }
};

} // namespace whiteout::flakes

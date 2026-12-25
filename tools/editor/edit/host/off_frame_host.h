#pragma once

// What of a rebuild runs off the frame (off_frame_host.cpp): the bake of the
// pose stages, on the app's task thread, and the conversion, on a worker.

#include "io/wem/wem_import.h"
#include "io/worker_pool.h"
#include "whiteout/flakes/types.h"

#include <whiteout/models/wem/diagnostics.h>
#include <whiteout/models/wem/document.h>
#include <whiteout/models/wem/profile.h>
#include <whiteout/utils/simple_thread_pool.h>
#include <whiteout/utils/task_chain.h>

#include <atomic>
#include <memory>
#include <optional>

namespace whiteout::flakes {

struct OffFrameHost {
    /// A full rebuild converted off the frame (EDIT_MODE_LIVE_GEOMETRY_DESIGN.md
    /// §4.7): the session, edit generation and request it was staged at, its
    /// staged copy, and the conversion out on its worker. One at a time; a
    /// rebuild made at once in the meantime voids it.
    struct Build {
        u64 session = 0;
        u32 generation = 0;
        u32 request = 0;
        bool forced = false;
        bool voided = false;
        f32 stagedMs = 0.0f;
        std::shared_ptr<io::WemDocument> staged;
        std::shared_ptr<io::WemSourceResult> built; ///< The worker's until @ref run is done.
        ::whiteout::utils::TaskChain run;
    };
    std::optional<Build> build;
    /// The process's own, a scripted run too: what is on screen meanwhile is
    /// what such a run looks at.
    std::shared_ptr<::whiteout::utils::SimpleThreadPool> pool = io::SharedWorkerPool();

    /// A conversion reads through the scene's provider: it ends first.
    ~OffFrameHost() {
        if (build)
            build->run.wait();
    }
    /// Off-frame builds dropped in a row because the document moved on under
    /// them: past two, the rebuild is made at once.
    u32 dropped = 0;

    /// What a baked copy was made from: the document as it stood, and the views
    /// staged into the copy.
    struct From {
        u64 session = 0;
        u32 generation = 0;
        ::whiteout::models::wem::ProfileId profile = ::whiteout::models::wem::ProfileId::Count;
        u32 level = 0;
        u32 preview = 0;
        bool clay = false;
        bool game = false;
        bool operator==(const From&) const = default;
    };
    /// A bake on the task thread, which writes @ref document and @ref said and
    /// reads @ref unwanted; the rest is the host thread's.
    struct Bake {
        From from;
        std::shared_ptr<::whiteout::models::wem::Document> document;
        ::whiteout::models::wem::Diagnostics said;
        std::atomic<bool> unwanted{false};
        bool done = false;
        bool ok = false;
    };
    /// The one out, null where none is.
    std::shared_ptr<Bake> baking;
    /// The last one made: until the document changes, going back to a view that
    /// plays the stages bakes nothing.
    std::shared_ptr<const Bake> kept;
    /// Whether the actor on screen played while its bake ran, so the new one
    /// plays on from there.
    bool waited = false;
};

} // namespace whiteout::flakes

#pragma once

// ============================================================================
// Diablo III effects in a Reforged export, the host's half
// (D3_CORN_EXPORT_DESIGN.md §2–§4): the sites the staged document holds —
// message-1000 attach points, bone emitters, clip events — resolved through a
// `D3SnoCache` over the export's provider, every system's material baked, the
// effects built with cornsyrup.exe and placed as `CORN` nodes on their
// hardpoints, a clip's effect fired by its node's KPPE lane.
// ============================================================================

#include "corn_effect_build.h"

#include "whiteout/flakes/types.h"

#include <whiteout/models/wem/diagnostics.h>
#include <whiteout/models/wem/document.h>

#include <functional>
#include <string>
#include <string_view>
#include <vector>

namespace whiteout::flakes {

namespace io {
class IContentProvider;
}
namespace renderer::model {
class IModelSource;
}

/// An actor an effect group spawns: exported beside the model as its own
/// `.mdx` under @ref file, which the attachment playing it names
/// (D3_CORN_EXPORT_DESIGN.md §13).
struct D3ChildActor {
    i32 sno = -1;
    std::string name;
    std::string file;
    /// Every use is a mode-0 actor system, whose actor turns its X to the
    /// camera each frame (`d3.child_facing`).
    bool facesCamera = true;
};

/// The `crossParticles` hook's Diablo III half: every effect site of @p staged
/// whose systems can be written becomes a `CORN` node naming a `.pkb` built
/// here. @p rescale is the export's: staged units per Diablo III unit. @p look
/// is the appearance look the export draws, which look-linked effect groups
/// (select mode 10) choose by. The actors its groups spawn become attachments
/// naming their own `.mdx`, listed in @p children for the host to write; with
/// none, they are left out.
void CrossD3EffectsToCorn(::whiteout::models::wem::Document& staged, const CornBuildContext& context,
                          io::IContentProvider& provider, f32 rescale, std::string_view look,
                          std::vector<D3ChildActor>* children, ::whiteout::models::wem::Diagnostics& diagnostics);

/// Each of @p children read through @p provider and handed to @p exportOne,
/// which writes it; an actor lives for its call.
void ForEachD3ChildActor(io::IContentProvider& provider, const std::vector<D3ChildActor>& children,
                         const std::function<void(const D3ChildActor&, renderer::model::IModelSource&)>& exportOne,
                         ::whiteout::models::wem::Diagnostics& diagnostics);

} // namespace whiteout::flakes

#pragma once

// What soft_edits.cpp and soft_drip_edits.cpp both use. Private to the two.

#include "edit/soft_edits.h"
#include "whiteout/flakes/types.h"

#include <whiteout/models/wem/document.h>
#include <whiteout/models/wem/model.h>
#include <whiteout/models/wem/physics/soft.h>
#include <whiteout/models/wem/profile.h>

#include <string>
#include <utility>
#include <vector>

namespace whiteout::flakes::edit::soft_detail {

wem::SoftBody* BodyOf(wem::Model& model, u32 id);

/// The bones @p body uses as they are, each with its *Swings*: what a remake
/// keeps of the lumps it is about to make again.
std::vector<std::pair<u32, bool>> SwingsOf(const wem::SoftBody& body);

/// *Swings* on @p body's new lumps: its default, then what @p kept says for a
/// bone that was one before. A copy and a surface lump always swing, but for
/// a strand's: its Drip poses it, and a Jiggle leaves it alone.
///
/// A bone that carries an attachment, an emitter or any node that is no bone
/// is off by default too (§5.4): what hangs from it stays where the animation
/// has it, unless the bone is marked.
void ApplySwings(const wem::Model& owner, wem::SoftBody& body, const std::vector<std::pair<u32, bool>>& kept);

/// @p base, or @p base numbered: a second effect of a name is.
std::string FreeEffectName(const wem::SoftBody& body, const std::string& base);

/// The clips baked with @p body put back to their source: its lumps are about
/// to be numbered again (§11.4). How many.
u32 UnbakeFor(wem::Document& document, u32 model, u32 body);

/// A Drip on @p body, with its strands: `AddSoftDrip` without its images.
/// Returns its id, or 0 where the body has one.
u32 AddDripTo(wem::Document& document, u32 model, wem::ProfileId profile, u32 body, const wem::SoftEffect* from,
              SoftDripReport& done);

} // namespace whiteout::flakes::edit::soft_detail

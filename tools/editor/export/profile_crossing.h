#pragma once

// What a set added from the other game's is made of (`edit::ProfileHooks::crossing`):
// that game's export's materials and effects, which EditService::Enter hooks up.

#include <whiteout/models/wem/diagnostics.h>
#include <whiteout/models/wem/document.h>
#include <whiteout/models/wem/profile.h>

#include <filesystem>

namespace whiteout::flakes::io {
class IContentProvider;
struct ReplaceableScene;
}
namespace whiteout::flakes::edit {
struct CrossingChoices; // edit/profile_edits.h
}

namespace whiteout::flakes {

/// @p document's @p profile set, derived from @p from's, made as that game's export makes
/// it, its baked maps and effects written beside @p beside and its textures read through
/// @p provider, a Warcraft III model's replaceable ones as @p replaceables shows them. False, and why in @p report, when it cannot be made.
bool CrossMaterialSet(::whiteout::models::wem::Document& document, ::whiteout::models::wem::ProfileId profile,
                      ::whiteout::models::wem::ProfileId from, const edit::CrossingChoices& choices,
                      io::IContentProvider* provider, const io::ReplaceableScene& replaceables,
                      const std::filesystem::path& beside,
                      ::whiteout::models::wem::Diagnostics& report);

} // namespace whiteout::flakes

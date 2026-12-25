#pragma once

// ============================================================================
// Where a document's reference planes find their pictures. In memory every path
// is whole; in a `.wem` one marked `relative` is written from the file's own
// folder. `ParseWemFile` and `WriteWemDocument` are the two that cross over, so
// a file saved in another folder names the same pictures from there.
// ============================================================================

#include <whiteout/models/wem/reference_planes.h>

#include <filesystem>
#include <string>

namespace whiteout::flakes::io {

/// @p plane's picture as a `.wem` in @p folder writes it: from that folder,
/// with `/` between its parts, or whole where it is not to be relative or no
/// path leads there from @p folder (another drive).
std::string SavedReferenceImage(const ::whiteout::models::wem::ReferencePlane& plane,
                                const std::filesystem::path& folder);

/// Every plane's picture as @ref SavedReferenceImage writes it.
void RelateReferenceImages(::whiteout::models::wem::ReferenceSetup& setup, const std::filesystem::path& folder);

/// The way back: a path from @p folder made whole, and its plane marked
/// `relative` whatever it said. One already whole, on this system or another,
/// stays as it is written.
void ResolveReferenceImages(::whiteout::models::wem::ReferenceSetup& setup, const std::filesystem::path& folder);

/// What a damaged or hand-made file could hold that no plane can: enums past
/// their end, sizes that are not positive numbers.
void SanitizeReferences(::whiteout::models::wem::ReferenceSetup& setup);

} // namespace whiteout::flakes::io

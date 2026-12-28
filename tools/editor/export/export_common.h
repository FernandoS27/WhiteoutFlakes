#pragma once

// ============================================================================
// What every model conversion shares: the model it writes and where, the part
// of its report every caller reads, the texture counters, and the hop through
// WEM each foreign-format export starts with.
// ============================================================================

#include "export_options.h"
#include "io/wc3/replaceable_resolver.h"
#include "whiteout/flakes/model_source.h"
#include "whiteout/flakes/types.h"

#include <whiteout/models/wem/anim/key_reduce.h>
#include <whiteout/models/wem/diagnostics.h>
#include <whiteout/models/wem/document.h>

#include <filesystem>
#include <functional>
#include <map>
#include <memory>
#include <optional>
#include <span>
#include <string>
#include <vector>

namespace whiteout::textures {
struct Texture;
}

namespace whiteout::flakes {

namespace io {
class IContentProvider;
struct ExportProgress;
struct WemExportOptions;
}

/// The model a conversion writes, and where.
struct ExportSubject {
    /// The model on screen. Must be one `io::CanExportModelToWem` accepts.
    renderer::model::IModelSource* source = nullptr;
    /// Where every texture reference resolves. Null exports the model alone.
    io::IContentProvider* provider = nullptr;

    std::filesystem::path outPath;
    /// Names the model inside the file, and the fallback stem for a texture
    /// the source addressed by id and never named.
    std::string modelName;
    /// The document the viewer holds for it — the edit buffer, or the one a
    /// `.wem` / `.gltf` tab was opened from — which a conversion starts from
    /// instead of converting @ref source back: that one was built for the view,
    /// as one profile, and keeps nothing MDX has no field for. Last, so the
    /// positional initialisers that predate it still mean what they say.
    const ::whiteout::models::wem::Document* document = nullptr;
    /// A `.m3` read out of a storage converts as that install's game, not as
    /// its version says (EDIT_MODE_SC2_PROFILE_PLAN.md P8).
    std::optional<::whiteout::models::wem::ProfileId> m3Profile;
    /// Where the export says how far it got, and asks whether to stop. Null
    /// says nothing.
    const io::ExportProgress* progress = nullptr;
    /// What owns @ref source, when the host has it shared: an export runs off
    /// the host thread, and an edit rebuild or an agent's call may replace the
    /// actor meanwhile. The export then writes the model as it was.
    std::shared_ptr<const void> sourceOwner;
    /// For an export run off the host thread (ExportDialogs): runs @p work,
    /// the conversion's read of @ref source and @ref document, on the host
    /// thread and returns once it has, false when it did not. The host goes on
    /// filling a model in as it plays it (a `.m2`'s `.anim` files, Diablo
    /// III's clips). Empty runs it in place.
    std::function<bool(const std::function<void()>& work)> onHost;
    /// How the host shows a Warcraft III model's replaceable textures, for a
    /// format that has files alone. `ReplaceablesOf` asks for the source's.
    io::ReplaceableScene replaceables;
};

/// How @p subject's replaceable textures are asked about: as the host shows
/// them, and with the source's own path where that is another model's than the
/// host's -- one the first carries, which the choices made for it are not for.
io::ReplaceableScene ReplaceablesOf(const ExportSubject& subject);

/// What an export did with the textures of the model it wrote.
struct TextureExportCounters {
    int exported = 0;
    int skipped = 0;   ///< Copies already present at the target (a bake is rewritten, unless the same export wrote it alike).
    int failed = 0;    ///< Unresolvable, undecodable or unwritable.
    int unused = 0;    ///< Nothing the written model reads names them; not written.
    int inWar3Mod = 0; ///< Named at War3 (Mod)'s own copy instead of written.
    int inGame = 0;    ///< The target game's own: not written, and named as they were.

    TextureExportCounters& operator+=(const TextureExportCounters& other);
};

/// The part of a report every conversion fills, in the shape a log line and a
/// dialog both want.
struct ConversionReport {
    bool ok = false;
    std::string error;

    /// The converter the model came through — "mdx", "m2", "m3", "d3".
    std::string formatId;
    /// The factor the geometry was restated at: 100 from World of Warcraft or
    /// StarCraft II into Warcraft III, 1/100 the other way, 1 within a game.
    f32 scale = 1.0f;

    /// Conversion + derive + rescale diagnostics. Never empty after a
    /// cross-format write: there is always something it could not carry.
    ::whiteout::models::wem::Diagnostics diagnostics;
    /// What the export's key reduction did (`io::DescribeKeyReduction`);
    /// empty when none was asked for.
    std::string keys;
};

/// The library's options for an export's reduction within @p percent of the
/// model's height, or none.
std::optional<::whiteout::models::wem::KeyReduceOptions> ExportKeyReduction(std::optional<f32> percent);

/// Create @p path's folder, run @p write with the path in UTF-8, and check the
/// file landed. A writer's failed open is not an exception — an `ofstream`
/// that could not open writes nothing and says nothing — so the check is the
/// only thing that notices. Empty on success, otherwise why not.
std::string WriteModelFile(const std::filesystem::path& path,
                           const std::function<void(const std::string& utf8Path)>& write);

/// @p subject's model as a WEM document: a copy of the held one, or its source
/// converted, its clips as @p clips leave them (`PickExportClips`). Appends
/// what the export cost to @p report and, on failure, fails it and returns
/// nothing.
std::optional<::whiteout::models::wem::Document> ConvertThroughWem(
    const ExportSubject& subject, const io::WemExportOptions& options, ConversionReport& report,
    std::span<const ClipPick> clips = {},
    std::vector<std::shared_ptr<const ::whiteout::models::wem::BakeRun>>* runs = nullptr,
    std::map<u32, ::whiteout::textures::Texture>* media = nullptr);

/// @p document's clips as the export dialog's Animations tab leaves them,
/// before anything bakes them: each left out removed, with the rows and test
/// poses that name it as `edit::RemoveClip` remaps them, and each renamed
/// carrying its name (`io::kExportClipName`). A global loop always stays.
/// @p runs follow their clips; one of a clip left out goes.
void PickExportClips(::whiteout::models::wem::Document& document, std::span<const ClipPick> clips,
                     std::vector<std::shared_ptr<const ::whiteout::models::wem::BakeRun>>* runs,
                     ::whiteout::models::wem::Diagnostics& diagnostics);

} // namespace whiteout::flakes

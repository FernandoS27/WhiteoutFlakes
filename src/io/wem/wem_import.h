#pragma once

// ============================================================================
// Opening a `.wem` — parse, pick a profile, and build the NATIVE model the
// renderer's own adapter draws.
//
// The one architectural rule this file exists to obey (WEM_DESIGN.md N1):
// WEM is not a renderer IR. Nothing here implements IModelSource over a
// wem::Document, and nothing in a per-frame path ever sees one. A document is
// converted to `mdx::Model` / `m2::Model` / `m3::Model` in memory and handed to
// MdxModelAdapter / M2ModelAdapter / M3ModelAdapter — the same constructors the
// 3ds Max plugin drives the renderer through — so the entire per-profile render
// stack is reached without one line of it being rewritten against a WEM type.
//
// The profile is an INPUT, not something sniffed out of the file. A document
// can carry several material sets over one geometry (§6.3), so "open this file"
// has as many answers as it has profiles; io/wem/wem_profiles.h is what a host
// draws the choice from. A caller with no opinion passes ProfileId::Count and
// gets DefaultWemProfile's answer.
//
// See WEM_INTEGRATION_DESIGN.md §1 and §3.
// ============================================================================

#include "io/wem/wem_profiles.h"
#include "whiteout/flakes/content_ref.h"
#include "whiteout/flakes/model_source.h"
#include "whiteout/flakes/types.h"

#include <whiteout/models/wem/anim/key_reduce.h>
#include <whiteout/models/wem/diagnostics.h>
#include <whiteout/models/wem/document.h>

#include <filesystem>
#include <functional>
#include <memory>
#include <optional>
#include <span>
#include <string>

namespace whiteout::models::wem {
struct BakeExportWatch;
struct BakeHooks;
struct BakeRun;
struct M3ExportMap; // converters.h
} // namespace whiteout::models::wem

namespace whiteout::flakes::io {

class IContentProvider;
class D3SnoCache;

/// @brief True when @p data is a WEM file this build can read.
///
/// Magic + version only, which is what `wem::IsWemFile` promises. Cheap enough
/// to sit in the loader's format cascade beside LooksLikeM2 / LooksLikeM3.
bool LooksLikeWem(std::span<const ::whiteout::u8> data);

/// Where an interchange file's unit of length came from (FBX_OBJ_DESIGN §16).
enum class UnitSource : u8 {
    None,     ///< A `.wem`: its numbers are its game's own units.
    Declared, ///< The file says (FBX's `UnitScaleFactor`).
    Format,   ///< The format fixes it (glTF: metres).
    Assumed,  ///< Nothing says; the reader's default (OBJ).
};

/// The length one unit of a file was read as, in centimetres: an interchange
/// file opens in centimetres, one `Generic` unit (FBX_OBJ_DESIGN §3).
struct FileUnits {
    UnitSource source = UnitSource::None;
    /// What the file declares, its format fixes, or the reader assumed.
    f64 stated = 1.0;
    /// What the numbers were read as: `stated` unless someone chose otherwise.
    f64 readAs = 1.0;
};

/// @brief A parsed `.wem`, kept so a host can ask what it offers before
///        committing to a profile.
///
/// The document is held by value because `DeriveProfile` mutates one and a
/// caller that opens the same file as two profiles must not have the first
/// derive leak into the second. @ref BuildWemSource copies before it derives.
struct WemDocument {
    wem::Document document;
    /// What the parse said. A preserved chunk this build did not understand is
    /// neither a success nor a failure (parser.h), so the report is kept rather
    /// than reduced to a bool.
    wem::Diagnostics diagnostics;
    /// How the file was named, for messages. Never parsed for meaning.
    std::string name;
    /// The file itself, where a host knows it: what finds a Warcraft III
    /// doodad's replaceable textures (MdxModelAdapter::SetModelPath).
    std::string path;
    FileUnits units;
};

/// @brief Parse @p data. Null when it is not a WEM file or the parse failed;
///        @p name is used only in diagnostics. @p why, when given, is what was
///        wrong, in one English line.
std::shared_ptr<WemDocument> ParseWemDocument(std::span<const ::whiteout::u8> data,
                                              std::string name, std::string* why = nullptr);

/// @brief The same, reading the file itself. Convenience for hosts that have a
///        path rather than bytes. Its reference pictures come back whole,
///        where the bytes alone name some from a folder they do not know.
std::shared_ptr<WemDocument> ParseWemFile(const std::filesystem::path& path,
                                          std::string* why = nullptr);

// ============================================================================
// glTF (GLTF_DESIGN §2) — imports land on the same WemDocument the popup, the
// staging and SpawnWemDocument already speak.
// ============================================================================

/// @brief True when @p data opens with the GLB container magic.
///
/// A `.gltf` is bare JSON with no magic at all — the one format in the sniff
/// cascade that needs an extension fallback; @ref LooksLikeGltfPath is that.
bool LooksLikeGlb(std::span<const ::whiteout::u8> data);

/// @brief `.gltf` or `.glb`, case-insensitively.
bool LooksLikeGltfPath(const std::filesystem::path& path);

/// @brief Parse glTF/GLB bytes into a `Generic`-profile document.
///
/// Null when the parse or the conversion failed (stderr says why). The result
/// opens through the existing `.wem` machinery — the profile popup lists every
/// derive, `DefaultWemProfile` answers Reforged, and `BuildWemSource` draws it
/// through the HD MDX adapter with zero new renderer code.
std::shared_ptr<WemDocument> ParseGltfDocument(std::span<const ::whiteout::u8> data,
                                               std::string name);

/// @brief The same, reading the file itself.
std::shared_ptr<WemDocument> ParseGltfFile(const std::filesystem::path& path);

// ============================================================================
// Staging
// ============================================================================

/// What an export is doing, for a host's progress bar.
enum class ExportStage : u8 {
    Converting,      ///< The model on screen made a WEM document.
    BakingTextures,  ///< Maps made out of the source's own: folds, effect cards, surfaces.
    BakingPhysics,   ///< The clips' physics, clip by clip.
    ReducingKeys,    ///< Keys reduced, clip by clip.
    Preparing,       ///< The document staged for the format: derived, crossed, rescaled.
    UnitingParts,    ///< A 3D print's parts made one solid.
    WritingTextures, ///< The texture files, one by one.
    Writing,         ///< The model's own file.
};

/// Where an export says how far it got, and asks whether to stop. Any member
/// may be empty; a stage that cannot count itself says 0.
struct ExportProgress {
    std::function<void(ExportStage stage, u32 total)> stage;
    std::function<void(u32 done)> step;
    std::function<bool()> cancelled;

    void Begin(ExportStage at, u32 total = 0) const {
        if (stage)
            stage(at, total);
    }
    void Step(u32 done) const {
        if (step)
            step(done);
    }
    bool Cancelled() const {
        return cancelled && cancelled();
    }
};

/// @p progress, or one that says nothing.
inline const ExportProgress& ProgressOr(const ExportProgress* progress) {
    static const ExportProgress none;
    return progress != nullptr ? *progress : none;
}

/// @p watch saying an export's bake through @p progress, its clips and then
/// its reduction each a stage, and asking it whether to stop.
void WatchExportBake(const ExportProgress& progress, wem::BakeExportWatch& watch);

struct WemStagingOptions {
    /// @brief Multiply every length in the staged document by this.
    ///
    /// 1.0 — the default, and what an in-memory open wants — leaves the geometry
    /// in the units it was authored in and lets the host stamp `worldScale`
    /// instead. A file WRITTEN for another game has no host to stamp: a World of
    /// Warcraft creature saved as `.mdx` at its own scale is two units tall on a
    /// grid whose characters are two hundred, so an export asks for
    /// `wem::RescaleFactorBetween`'s ratio.
    f32 rescale = 1.0f;

    /// @brief Carry one set into a game that draws every mesh it is given
    ///        (`KeepOneSet`).
    ///
    /// A World of Warcraft model keeps every skin profile and a Diablo III
    /// appearance both its geoset arrays; either written for Warcraft III as
    /// they are draws every one of them stacked on the same silhouette, a white
    /// sheet over the model. On by default, for every view and export; off for
    /// Edit Mode's spawn, whose picture has to be the buffer.
    bool oneSet = true;

    /// The skin profile `oneSet` carries. 0 is the one our `.m2` view draws.
    u32 skinProfile = 0;

    /// Keys reduced within a tolerance on the staged copy, last
    /// (EDIT_MODE_KEY_OPTIMIZE_DESIGN.md §5.2): what the export's own bakes
    /// added included, and the source untouched. Unset, every key is written.
    std::optional<wem::KeyReduceOptions> reduceKeys;

    /// The keys a StarCraft II clip's curve bake adds, thinned at 0.1% of the
    /// height when @ref reduceKeys is unset (SC2_CURVE_LIFT_DESIGN.md §3.5):
    /// set on the two paths that write a file. Every other caller gets the
    /// frame-grid cut alone.
    bool thinBakedCurves = false;

    /// For a target with no physics: the clips the physics acts in and not
    /// baked (`UnbakedPhysicsClips`) are baked on the staged copy, first
    /// (EDIT_MODE_PHYSICS_BAKE_DESIGN.md §8.6), through @ref bakeHooks,
    /// writing a run of @ref bakeRuns whose inputs still hold rather than
    /// running it again. Off, they go out as their animation alone.
    bool bakePhysics = false;
    const wem::BakeHooks* bakeHooks = nullptr;
    /// Hooks of their own for each thread: set, the clips are run side by
    /// side (`wem::BakeForExport`), and @ref bakeHooks is not needed.
    std::function<wem::BakeHooks()> bakeHooksFor;
    std::vector<std::shared_ptr<const wem::BakeRun>> bakeRuns;
    /// For a target with switches (D6): a baked clip goes out as its keys, its
    /// bodies off there. Off, it goes out from its bake's source, with the
    /// game's own physics.
    bool bakedKeys = false;
    /// A soft body's lumps made bones and a baked clip's lump tracks their
    /// keys, after the bakes and before the staging
    /// (EDIT_MODE_SOFTBODY_DESIGN.md §12): what every written file gets. Off
    /// for Game preview, which draws a soft body by the host's deform.
    bool expandSoft = true;
    /// What the bake and the reduction say as they go; a stop asked fails the
    /// staging after the bake. Null says nothing.
    const ExportProgress* progress = nullptr;
};

/// @brief What staging had to do to make @p source convertible as a profile.
struct WemStagingResult {
    /// Null on failure; otherwise either @p source itself — nothing had to
    /// change — or the caller's scratch document, which now holds the edits.
    const wem::Document* document = nullptr;
    /// Whether the profile's material set had to be derived (§6.6), which is
    /// always lossy and always says so in @ref diagnostics.
    bool derived = false;
    /// The factor actually applied, so a caller can report it.
    f32 rescaled = 1.0f;
    /// What @ref WemStagingOptions::reduceKeys did to the first model, when asked.
    std::optional<wem::KeyReduceReport> keys;
    wem::Diagnostics diagnostics;
    std::string error;

    bool ok() const {
        return document != nullptr;
    }
};

/// @brief Whether @p mesh crosses into @p target when one set does
///        (EDIT_MODE_MODELLING_DESIGN.md §8.1): the one predicate `KeepOneSet`
///        and the bakes that run before it ask.
///
/// False for a mesh of a World of Warcraft skin profile other than
/// @p skinProfile, unless @p target is World of Warcraft, and for a Diablo III
/// appearance's second geoset array, unless @p target is Diablo III. A mesh
/// without either key always crosses.
bool CrossesTo(const wem::Mesh& mesh, wem::ProfileId target, u32 skinProfile);

/// @brief Removes, through `wem::RemoveMeshes`, every mesh `CrossesTo` refuses,
///        and notes `SkinProfileNotCarried`.
///
/// A model that holds no mesh of @p skinProfile keeps its lowest profile
/// instead, and says so. @return how many meshes it removed.
u32 KeepOneSet(wem::Document& document, wem::ProfileId target, u32 skinProfile,
               wem::Diagnostics& out);

/// @brief Derive, restate and (optionally) rescale @p source so a converter can
///        write it as @p profile.
///
/// The three edits a conversion needs and a converter is not allowed to make on
/// its own: `DeriveProfile` where the document does not carry the profile's
/// material set, `RetargetSkeleton` where the rig convention differs — a
/// converter only WARNS about that (§10.5) — and `RescaleDocument` where the
/// caller asked for it.
///
/// @p scratch is where the edited copy lands and must outlive the result; the
/// copy is made only when something actually has to change, so opening a file as
/// a profile it already carries pays for nothing.
WemStagingResult StageWemDocument(const wem::Document& source, wem::ProfileId profile,
                                  wem::Document& scratch, const WemStagingOptions& options = {});

/// @brief What one open produced.
struct WemSourceResult {
    /// Null on failure; @ref error then says why in one line.
    std::shared_ptr<renderer::model::IModelSource> source;
    /// The profile actually used — resolved from `ProfileId::Count`, and never
    /// silently different from a profile the caller named.
    wem::ProfileId profile = wem::ProfileId::Count;
    /// Which scene product the result wants. The caller sets it BEFORE the
    /// spawn: the product selects the storage every texture reference resolves
    /// against, and a WoW model in a Warcraft III scene loses every texture.
    ProductId product = ProductId::Neutral;
    /// Warcraft III's HD generation, so the host applies RenderMode::HD.
    bool hd = false;
    /// Whether the profile's set had to be derived (§6.6) — always lossy, and
    /// the diagnostics say by how much.
    bool derived = false;
    /// Which install this document's assets live in, from the profile it was
    /// AUTHORED in rather than the one it was opened as.
    ///
    /// Equal to @ref product until a document is opened as a profile it does
    /// not carry, and then it is the interesting one: a Diablo III appearance
    /// opened as Warcraft III draws under Warcraft III's render profile and
    /// still names Diablo III textures by SNO. Resolving those against a
    /// Warcraft III install finds none of them.
    ProductId assetProduct = ProductId::Neutral;
    /// Game units → renderer units for the geometry this built, from the
    /// profile it was AUTHORED in rather than the one it was opened as.
    ///
    /// The two are the same number until a document is opened as a profile it
    /// does not carry. WEM does not normalise scale — geometry stays in the
    /// units it was authored in (`Document::unitScale`) — and a converter only
    /// restates the material set, so a Diablo III appearance opened as
    /// Warcraft III is still a 8.5-unit Barbarian. Stamping it with Warcraft
    /// III's 1.0 draws it at a seventeenth of the size, which reads as a smudge
    /// on the grid rather than as a scale bug.
    f32 worldScale = 1.0f;
    /// Where the `.m3` arm's `toM3` put the document's nodes, clips and
    /// sections; the adapter holds the same map. Null for every other arm.
    std::shared_ptr<const wem::M3ExportMap> m3Map;
    /// Conversion + derive diagnostics, in that order. Not empty on success:
    /// every `toX` reports the clips it did not write (see §2 of the design).
    wem::Diagnostics diagnostics;
    std::string error;

    bool ok() const {
        return source != nullptr;
    }
};

/// @brief Whether @p document has a pose stage that is on: one a build bakes
///        (`WemMdxOptions::bakeStages`).
bool PlaysPoseStages(const wem::Document& document);

/// @brief Build the native model source for @p profile out of @p document.
///
/// @param profile `ProfileId::Count` means "decide" — @ref DefaultWemProfile.
///        A profile the document does not carry is DERIVED from
///        @ref WemDeriveSource's answer first, which is lossy and says so.
/// @param basePath the directory relative texture paths resolve against, which
///        for a Warcraft III model is the folder the `.wem` sits in.
/// @param provider the scene's content provider, forwarded to the MDX adapter
///        so an archive-resident texture still resolves. May be null.
/// @param d3Cache where a Diablo III document's converted appearance and its
///        animations are registered. `D3ModelAdapter` reaches every asset
///        through this cache and through nothing else, so opening a Diablo III
///        `.wem` needs one; without it that profile is refused rather than
///        opened as a statue.
/// @param mdx what the Warcraft III arm writes beyond the profile, which every
///        other format ignores, and whether the pose stages bake, which none does.
/// @param oneSet `WemStagingOptions::oneSet`: false for Edit Mode's spawn,
///        which draws every mesh of the buffer.
WemSourceResult BuildWemSource(const WemDocument& document, wem::ProfileId profile,
                               const std::filesystem::path& basePath = {},
                               IContentProvider* provider = nullptr, D3SnoCache* d3Cache = nullptr,
                               const WemMdxOptions& mdx = {}, bool oneSet = true);

/// @brief One line per diagnostic severity, for a log or a dialog.
///
/// Empty when @p diagnostics is. Written here rather than at each call site so
/// the loader, the viewer and the tests describe a conversion the same way.
std::string DescribeWemDiagnostics(const wem::Diagnostics& diagnostics, usize maxLines = 8);

} // namespace whiteout::flakes::io

#pragma once

// ============================================================================
// Writing a `.wem` from whatever the renderer has on screen.
//
// The export direction is the one WhiteoutLib's converters were already pointed
// at — `fromMdx` / `fromM2` / `fromM3` / `fromAppearance` all take the PARSED
// native model, and every adapter keeps its own (`SourceModel()`,
// `SourceAppearance()`) precisely so a host can re-serialise without re-reading
// the file. So this is a dispatch on the adapter's concrete type and nothing
// else; there is no format-neutral path through ModelData, because that would
// throw away exactly the native blocks (§7.3) the file exists to carry.
//
// A source this does not recognise — a live Max-plugin adapter, a host's own
// IModelSource — is refused by name rather than written as an empty document.
//
// See WEM_INTEGRATION_DESIGN.md §5.
// ============================================================================

#include "io/wem/wem_import.h"
#include "whiteout/flakes/model_source.h"
#include "whiteout/flakes/types.h"

#include <whiteout/models/cross/wc3_sc2_emitters.h>
#include <whiteout/models/m3/structures.h>
#include <whiteout/models/mdx/structures.h>
#include <whiteout/models/wem/anim/stages.h>
#include <whiteout/models/wem/converters.h>
#include <whiteout/models/wem/diagnostics.h>
#include <whiteout/models/wem/document.h>
#include <whiteout/models/wem/optimize.h>
#include <whiteout/textures/texture.h>

#include <array>
#include <filesystem>
#include <functional>
#include <map>
#include <optional>
#include <string>
#include <vector>

namespace whiteout::flakes::io {

class IContentProvider;

namespace wem = ::whiteout::models::wem;

struct WemExportOptions {
    /// `Document::name`. Empty keeps whatever the converter derived from the
    /// model itself, which for MDX is its `modelName`.
    std::string documentName;

    /// Hand over what the source composed at run time as pixels
    /// (`WemExportResult::media`), the slots named after them. Off, those
    /// slots stay blank, as a `.wem` that names files must leave them.
    bool composedMedia = false;

    /// Of those, only the ones whose colour is chosen at run time: a dyed or
    /// tinted surface's, and a World of Warcraft character's skin with what is
    /// painted on it. What only packs the game's own maps for a reader that
    /// cannot read them stays theirs.
    bool recolouredMediaOnly = false;

    /// Diablo IV and Overwatch only, whose bodies and cloth no document holds:
    /// their simulation goes into the clips. Off, they follow the bones that
    /// hold them.
    bool bakePhysics = false;

    /// The same two only, whose clips are sampled one by one: those the caller
    /// will drop, by document clip. They come without keys.
    std::vector<u32> leftOutClips;

    /// Diablo III only: which look's materials are written. Empty means the
    /// look the actor is currently wearing, which is what the user is looking
    /// at and therefore what "export this" means.
    std::string materialLook;

    /// Diablo III only: follow `snoAnimSet` and every `.ani` it names. The
    /// clips are the expensive half of a D3 import (one `.ans` plus an `.ani`
    /// per tag), and a caller writing a thumbnail-grid's worth of files may not
    /// want them.
    bool importAnimation = true;

    /// StarCraft II / Heroes only: rewrite a Heroes-of-the-Storm model as the
    /// StarCraft II model it would have been before converting it.
    ///
    /// MD34 is one container that two engines read differently, and Heroes went
    /// one way with it: `MADD`, the data-driven material, plus the `MODL` v30
    /// that carries it. Measured over 18,409 shipped Heroes `.m3`, **686 (3.7%)
    /// are Heroes-only** and every one of them is v30 — 685 for MADD and one
    /// for a `REF_` above v2. `m3::toStarCraft2` reverses every MADD record
    /// into a `StandardMaterial`, repoints the material map and lowers the
    /// version; it manages **542 of the 686**, and names the material it cannot
    /// reverse on the other 144.
    ///
    /// Off by default, and deliberately: a `.wem` of a Heroes model should stay
    /// a Heroes document, because the native block is the whole reason the
    /// format exists and the MADD blob is what it would be carrying. An export
    /// to a *third* format has no such stake — Warcraft III cannot express a
    /// shader graph either — so `ExportModelAsMdx` asks for it and the plain
    /// `.wem` save does not.
    ///
    /// It also hands over the materials as StarCraft II's loader leaves them
    /// (`io::M3ApplyLoaderFixups`), which is what the third format has to match.
    ///
    /// The document still declares the profile the *source* was: a Heroes model
    /// retargeted for the crossing is still Heroes content, and its textures
    /// belong under `Heroes\` rather than in StarCraft II's folder.
    bool retargetHeroesToStarCraft2 = false;

    /// StarCraft II / Heroes only: the game whose storage the model came from
    /// (EDIT_MODE_SC2_PROFILE_PLAN.md P8). Unset, the `MODL` version decides,
    /// which reads a Heroes model below v30 as StarCraft II's.
    std::optional<wem::ProfileId> m3Profile;

    /// StarCraft II / Heroes only: lay the model out as an editor works on it
    /// (`wem::M3ImportOptions`, both on): a record and the bone that only
    /// holds it are one node, and a mesh per material and visibility gate.
    /// Set where the document is the result, as `optimize` is; the export
    /// writes the file's own shape back either way.
    bool m3ForEditing = false;

    /// Optimize the document once it is converted (`wem::OptimizeDocument`,
    /// EDIT_MODE_OPTIMIZE_DESIGN.md). Set by the two conversions whose document
    /// is the result -- entering Edit Mode, File ▸ Export ▸ WEM -- and by
    /// nothing that goes through WEM on its way to another format. Reading
    /// the FaceFX actor a model names is the host's (`boundBones`, which the
    /// viewer answers through FrostFace); unset, such a model keeps every node.
    std::optional<wem::OptimizeOptions> optimize;

    /// Warcraft III only: the art tier the model is read from, which names its
    /// HD set (`NameWc3ArtTier`): Definitive's is `Wc3Definitive`. Unset, the
    /// set is Reforged's, as the file alone reads.
    std::optional<Wc3ArtTier> artTier;
};

/// One line for an export's key reduction: the keys before and after and the
/// largest move, in the written model's units.
std::string DescribeKeyReduction(const wem::KeyReduceReport& report);

/// What an optimize did, as one log line: "12 meshes merged into 5, ...",
/// and what a FaceFX actor made it keep. Empty when there is nothing to say.
std::string DescribeOptimizeReport(const wem::OptimizeReport& report);

struct WemExportResult {
    /// Absent on failure; @ref error then says why.
    std::optional<wem::Document> document;
    /// The converter that ran — "mdx", "m2", "m3", "d3", "d2r", "d4", "ow".
    std::string formatId;
    /// Conversion diagnostics. Non-empty is normal: a lossy conversion that
    /// succeeded and one that failed are different states and both have
    /// something to say (converter_base.h).
    wem::Diagnostics diagnostics;
    std::string error;
    /// What @ref WemExportOptions::optimize did, when it was asked.
    std::optional<wem::OptimizeReport> optimized;
    /// Pixels the source built at run time for a document texture no file
    /// holds (a World of Warcraft character's composed body), RGBA8, by
    /// document texture. A format that carries pictures writes them.
    std::map<u32, ::whiteout::textures::Texture> media;

    bool ok() const {
        return document.has_value();
    }
};

/// @brief Convert @p source — an adapter this build recognises — to a document.
///
/// @param provider needed only for Diablo III, whose materials live on assets
///        the appearance merely names; without one the geometry, the nodes and
///        the slot join are identical and the render state is missing. Diablo
///        IV reads its maps through it for `composedMedia`.
WemExportResult ExportModelToWem(renderer::model::IModelSource& source,
                                 IContentProvider* provider = nullptr,
                                 const WemExportOptions& options = {});

// ============================================================================
// Warcraft III
// ============================================================================

/// What one generated level of detail came out as (EDIT_MODE_MODELLING_DESIGN.md
/// §8.3).
struct LodReport {
    u32 triangles = 0;
    /// meshoptimizer's `result_error`, relative to the mesh's extent.
    f32 error = 0.0f;
    /// Empty when the target was met; otherwise why it stopped short, as
    /// "stopped at 812: topology".
    std::string stoppedBecause;
};

/// @p lod0 simplified to about @p targetTriangles into @p out: the one step of
/// the ladder that needs meshoptimizer, injected so this library stays
/// dependency-free (`tools/editor/export/lod_simplify.h` makes it). False
/// when it cannot be, with the reason in @p report.
using LodSimplifier = std::function<bool(const wem::Mesh& lod0, u32 targetTriangles,
                                         bool lockBorders, wem::Mesh& out, LodReport& report)>;

/// The native entries of a Diablo IV and an Overwatch hardpoint's node: its
/// hash, and its GUID's own number.
inline constexpr const char* kD4HardpointKey = "d4Hardpoint";
inline constexpr const char* kOwHardpointKey = "owHardpoint";

/// The clips `ExportModelToWem` makes of a live Diablo IV or Overwatch @p source,
/// named, without their keys: what an export's clip list shows. Nothing for
/// another game's.
std::vector<::whiteout::models::wem::Clip> LiveClipHeads(const renderer::model::IModelSource& source);

/// The native text that carries an export's own name for a clip (the export
/// dialog's Animations tab) past the renames the export makes on the way out:
/// set before the export, taken by `ApplyExportClipNames` last.
inline constexpr const char* kExportClipName = "exportName";

/// Every clip carrying @ref kExportClipName takes it as its name, and the
/// entry goes. Returns how many.
u32 ApplyExportClipNames(wem::Document& document);

/// Whether a clip of @p document carries @ref kExportClipName.
bool CarriesExportClipNames(const wem::Document& document);

/// The transform channels of every node the editor relinked under another
/// parent (`wem::kNodeRelinked`) given ids no channel of its model uses, the
/// clips' tracks and the track sets following: their keys are the node's under
/// its new parent, and a shared `.m3a` keyed by the old ids must not drive it
/// (EDIT_MODE_SC2_RIG_REBUILD_PLAN.md Q7). Returns how many channels moved.
u32 RenumberRelinkedChannels(wem::Document& document);

/// Removes every node @p drop answers true for, its children going to its
/// parent, with the clip rows that name it. Returns how many went.
u32 DropNodes(wem::Document& document, const std::function<bool(const wem::Node&)>& drop,
              wem::Diagnostics& diagnostics);

/// Removes the World of Warcraft particle emitters that show nothing
/// (`NodeFlags::Hidden`): their geoset is off in this look, and no other
/// format's emitter has such a switch, or a bake found nothing in them.
void DropHiddenEmitters(wem::Document& document, wem::Diagnostics& diagnostics);

/// Removes the World of Warcraft particle emitters that bend the scene
/// (`ParticleFlag::Refraction`): only a PopcornFX effect does that, and PRE2
/// would draw their height map as a picture.
void DropDistortionEmitters(wem::Document& document, wem::Diagnostics& diagnostics);

struct MdxExportOptions {
    /// Which Warcraft III generation is written. The two are one file format at
    /// two versions and one document at two material sets, so this picks both.
    wem::ProfileId profile = wem::ProfileId::Wc3Reforged;

    /// @brief Restate the geometry in Warcraft III's units.
    ///
    /// On by default, and the difference between a model and a smudge. WEM does
    /// not normalise scale — geometry stays in the units it was authored in —
    /// and a World of Warcraft creature is two units tall where a Warcraft III
    /// footman is a hundred. An in-memory open compensates by stamping the
    /// actor's `worldScale`; a file written to disk has no host to stamp, so the
    /// ratio has to be baked in. The factor is
    /// `wem::RescaleFactorBetween(authored, profile)`.
    bool rescale = true;

    /// @brief The World of Warcraft skin profile written (`KeepOneSet`).
    ///
    /// A skin profile is not a level of detail: it can be a material or
    /// texture variation of the model. Warcraft III draws every geoset in the
    /// file, so a classic export of a cow with all three came out with them
    /// stacked on top of each other as a white sheet; one is written.
    u32 skinProfile = 0;

    /// The mean RGBA of a document texture, for the World of Warcraft particle
    /// crossing (`cross::M2EmitterOptions::textureMean`). Unset, a
    /// multi-texture particle keeps its first texture alone.
    std::function<std::optional<Vector4f>(const wem::TextureRef& texture)> textureMean;

    /// The World of Warcraft emitters' crossing before PRE2, run on the staged
    /// document when the version is 1800 (M2_CORN_EMITTER_DESIGN.md §2), and
    /// on a Diablo III or StarCraft II one's (D3_CORN_EXPORT_DESIGN.md §2,
    /// SC2_CORN_EXPORT_DESIGN.md §2). The `M2ParticleEmitter` nodes it leaves
    /// cross to PRE2 as before. Unset, all of them do.
    std::function<void(wem::Document& staged, wem::Diagnostics& diagnostics)> crossParticles;
    /// @brief The levels-of-detail setting this export uses in place of the
    ///        model's own `Model::lodExport`.
    ///
    /// The Export dialog's fields outside Edit Mode, where they apply to that
    /// export only, and the CLI's `--export-mdx-lods` / `--save-mdx-lods`.
    /// Unset, the model's own.
    std::optional<wem::LodExport> lodExport;

    /// @brief What makes each generated mesh. Empty writes no ladder, which is
    ///        valid: a model with LOD 0 alone draws it at every setting.
    ///
    /// Both viewer callers set it (`MakeLodSimplifier`); a consumer without the
    /// viewer (the web package, the Python bindings) has none.
    LodSimplifier simplifyLod;

    /// The host's physics for the pose stages' bake (`PrepareWemExport`); a
    /// ragdoll or cloth stage without it is reported and left out.
    const wem::StageHooks* stageHooks = nullptr;

    /// Keys reduced within a tolerance in the written copy
    /// (`WemStagingOptions::reduceKeys`). Unset, every key is written.
    std::optional<wem::KeyReduceOptions> reduceKeys;

    /// How many bones a cloth becomes, Warcraft III running none
    /// (`wem::ExpandClothToBones`).
    wem::ClothDetail clothDetail = wem::ClothDetail::Medium;
    /// The written copy's bones reduced at this tier, 0 Low to 3 Ultra
    /// (`wem::skinning::BoneReduceTier`), as the Workshop's Reduce Bones
    /// does. Unset, every bone is written.
    std::optional<u32> reduceBones;
    /// The bones of the model's face, by name, which its FaceFX moves and the
    /// clips need not: @ref reduceBones leaves them in, and the `_stretch`
    /// helper over one is written as a bone, which a face can hold.
    std::vector<std::string> faceBones;

    /// @brief The passes a slot is drawn in, first to last, as the slots that
    ///        hold them: what a StarCraft II composite is
    ///        (`PlanSc2CompositePasses`).
    ///
    /// A section on such a slot is written once per pass, a geoset each over
    /// the same vertices, since a Reforged material holds one surface.
    std::map<u32, std::vector<u32>> slotPasses;

    /// The clips' physics baked at export (`WemStagingOptions::bakePhysics`).
    bool bakePhysics = false;
    const wem::BakeHooks* bakeHooks = nullptr;
    /// Hooks of their own for each thread: set, the clips are run side by
    /// side (`wem::BakeForExport`).
    std::function<wem::BakeHooks()> bakeHooksFor;
    std::vector<std::shared_ptr<const wem::BakeRun>> bakeRuns;
    /// What the staging says as it goes (`WemStagingOptions::progress`).
    const ExportProgress* progress = nullptr;
};

/// The ladder one export wrote, or why it wrote none.
struct MdxLodResult {
    /// Generated geosets at each of LOD 1-3: as many as LOD 0 has, or 0.
    u32 perLevel = 0;
    /// Per LOD 0 mesh written (in mesh order), what each level came out as.
    std::vector<std::array<LodReport, 3>> meshes;
    /// One line for the export's result, after its own "levels of detail":
    /// what was written, or "none: " and why. Empty when the model asked for
    /// no ladder and lost none.
    std::string line;
};

struct MdxExportResult {
    /// Absent on failure; @ref error then says why in one line.
    std::optional<::whiteout::mdx::Model> model;
    /// The factor @ref MdxExportOptions::rescale applied, for the log line.
    f32 scale = 1.0f;
    /// Whether the Warcraft III material set had to be derived (§6.6), which is
    /// always lossy — every `.m2`, `.m3` and `.app` export is.
    bool derived = false;
    /// The levels of detail (EDIT_MODE_MODELLING_DESIGN.md §8.3).
    MdxLodResult lods;
    /// What @ref MdxExportOptions::reduceKeys did, when asked.
    std::optional<wem::KeyReduceReport> keys;
    wem::Diagnostics diagnostics;
    std::string error;

    bool ok() const {
        return model.has_value();
    }
};

/// @brief The ladder, appended to @p document's first model (the one `toMdx`
///        writes) as EDIT_MODE_MODELLING_DESIGN.md §8.3 orders it.
///
/// After every LOD 0 mesh, level by level, one generated mesh per LOD 0 mesh:
/// its sections as they are, its Section channels cloned onto it with fresh
/// ids and their sub-tracks in every clip, no bone gate, `lodLevel = n`, and
/// LOD 0's name without `:` plus `_LOD<n>`, within 80 characters. A mesh under
/// 8 triangles, or whose target rounds to its own count, is copied unchanged;
/// an every-level mesh is neither. All or nothing: when any mesh cannot be
/// made, the model is left as it was and the line says why. Nothing at
/// @p version 800, which has no levels. Public for `lod_ladder_test`.
MdxLodResult GenerateLodLadder(wem::Document& document, const wem::LodExport& setting,
                               const LodSimplifier& simplify, u32 version);

/// @brief Convert @p document to the Warcraft III model @ref MdxExportOptions
///        names, deriving, restating and rescaling on the way.
///
/// The write-to-disk twin of `BuildWemSource`'s MDX arm: the same staging, and
/// then the model itself rather than an adapter over it. Kept apart from that
/// one because the two differ in exactly the way a file differs from a view —
/// a file has no host to stamp a `worldScale` on, so it is rescaled, and its
/// textures have to be named rather than keyed by id.
/// @brief The one way a document goes to a file (WEM_ANIMATION_RUNTIME_DESIGN.md
///        §6.1): baked in its own space, staged for @p profile, and its
///        crossings resampled in the target's.
///
/// `BakeStages` runs on a copy before the staging, `wem::ResampleForTarget` on
/// the staged copy after it, against what the editor showed under the main
/// profile's storage. Each copies only when it has something to do, so an
/// untouched document stages exactly as `StageWemDocument` stages it. Every
/// export route calls this. An open (`BuildWemSource`) bakes the stages alone,
/// and the editor's rebuild asks it not to where the editor poses the model.
WemStagingResult PrepareWemExport(const wem::Document& document, wem::ProfileId profile,
                                  wem::Document& scratch, const WemStagingOptions& options = {},
                                  const wem::StageHooks* hooks = nullptr);

MdxExportResult ConvertWemToMdx(const wem::Document& document,
                                const MdxExportOptions& options = {});

/// What a Diablo III or Diablo IV clip does.
enum class DiabloClipIntent : u8 { None, Stand, Walk, Run, Attack, StandHit, Death, Birth, Spell, Dead };

/// @brief Each clip's intent.
///
/// Diablo IV's by the power it plays under, which is its name
/// (`D4ClipIntentOf`). Diablo III's by @p document's root anim sets, by the tag
/// its actor's core map plays it on: a clip a tag of `g_ActorAnimTagNames` names (`NEUTRAL` 0x11000, `WALK`
/// 0x11070, ...) has that tag's intent, as do the permutations imported beside
/// it; a non-looping clip whose name has the word `spawn` is a Birth. Every
/// other clip has none, whatever its name says: Hope's `bound_idle_01` is a
/// scripted tag's, not her stand.
std::vector<DiabloClipIntent> DiabloClipIntents(const wem::Document& document);

/// @brief Diablo III and Diablo IV clips named as Warcraft III plays them.
///
/// Warcraft III picks a sequence by the leading words of its name (`Stand`,
/// `Walk`, `Attack`). A clip with a `DiabloClipIntent` is named for it, the second
/// and later of one name spelt `Stand - 1`, as the `.m2` crossing spells them;
/// every other clip keeps its own. Nothing for another game.
void CrossDiabloSequenceNames(wem::Document& document, wem::Diagnostics& out);

/// Whether @p document's clips are Diablo's, by its game or, Diablo IV's being
/// Generic, by the names of their powers.
bool HasDiabloClips(const wem::Document& document);

// ============================================================================
// StarCraft II
// ============================================================================

struct M3ExportOptions {
    /// Which `.m3` generation is written. StarCraft II and Heroes of the Storm
    /// are one container at two version ranges, so this picks both: `Sc2`
    /// writes v29 (the game's own ceiling), `Heroes` writes v30.
    wem::ProfileId profile = wem::ProfileId::Sc2;

    /// Restate the geometry in StarCraft II's units — same reasoning as
    /// @ref MdxExportOptions::rescale: a file has no host to stamp a
    /// `worldScale` on, so the ratio is baked in.
    bool rescale = true;

    /// The World of Warcraft skin profile written, as
    /// @ref MdxExportOptions::skinProfile.
    u32 skinProfile = 0;

    /// The Warcraft III pass fold's inputs (WC3_SD_MATERIAL_TO_SC2_DESIGN.md
    /// §5): a composite section for every approximate fold, and what the
    /// driver learned about each texture's alpha (`m3_core::TextureAlphaClass`
    /// per `Document::textures` entry; empty when it decoded none).
    bool exactPasses = false;
    std::vector<u8> textureAlphaClasses;

    /// Warcraft III's node carriers (`wem::M3ExportSettings::effectNodeBones`):
    /// emitter bones, light and camera carriers, visibility leaves.
    bool effectNodeBones = false;

    /// Restate the document's Warcraft III emitter systems as StarCraft II's
    /// once it is staged (`cross::CrossWc3Emitters`), so `toM3` writes their
    /// records. Its `lengthScale` is the staging's own rescale.
    std::optional<::whiteout::models::cross::Wc3EmitterOptions> warcraftEmitters;

    /// Warcraft III's PopcornFX nodes as fitted StarCraft II records
    /// (WC3_CORN_TO_SC2_PLAN.md P0.7): called on the staged document, where
    /// every length is StarCraft II's, before @ref warcraftEmitters crosses the
    /// rest; what it returns is placed by `cross::PlaceSc2Records`. A `CORN`
    /// node it leaves out stays one, and the crossing reports it dropped. It
    /// may change the staged clips: what an effect does once plays once.
    std::function<std::vector<::whiteout::models::cross::Sc2CornCrossing>(wem::Document& staged,
                                                                          wem::Diagnostics& out)>
        crossCorn;

    /// Hand back the document `toM3` was given -- derived, restated and
    /// rescaled -- beside the model, for a crossing that joins records to it
    /// through @ref M3ExportResult::map. A copy, so only when asked.
    bool keepStagedDocument = false;

    /// The host's physics for the pose stages' bake (`PrepareWemExport`).
    const wem::StageHooks* stageHooks = nullptr;

    /// Keys reduced within a tolerance in the written copy, as
    /// @ref MdxExportOptions::reduceKeys.
    std::optional<wem::KeyReduceOptions> reduceKeys;
    /// @ref MdxExportOptions::reduceBones.
    std::optional<u32> reduceBones;
    /// The bones of the model's face, by name, which @ref reduceBones leaves in.
    std::vector<std::string> faceBones;

    /// Baked clips as their keys (`WemStagingOptions::bakedKeys`); off, from
    /// their source with live physics.
    bool bakedKeys = false;
    /// The soft bodies' clips baked at export (`WemStagingOptions::bakePhysics`):
    /// the game runs its own bodies and cloth, but no soft body.
    bool bakePhysics = false;
    std::function<wem::BakeHooks()> bakeHooksFor;
    std::vector<std::shared_ptr<const wem::BakeRun>> bakeRuns;
    /// What the staging says as it goes (`WemStagingOptions::progress`).
    const ExportProgress* progress = nullptr;
};

struct M3ExportResult {
    /// Absent on failure; @ref error then says why in one line.
    std::optional<::whiteout::m3::Model> model;
    /// The factor @ref M3ExportOptions::rescale applied, for the log line.
    f32 scale = 1.0f;
    /// Whether the StarCraft II material set had to be derived (§6.6).
    bool derived = false;
    /// Where the staged document's nodes and clips landed in @ref model.
    wem::M3ExportMap map;
    /// The staged document, when @ref M3ExportOptions::keepStagedDocument asked.
    std::optional<wem::Document> staged;
    /// What @ref M3ExportOptions::warcraftEmitters crossed; its diagnostics
    /// are also in @ref diagnostics.
    std::optional<::whiteout::models::cross::Wc3EmitterReport> emitters;
    /// What @ref M3ExportOptions::reduceKeys did, when asked.
    std::optional<wem::KeyReduceReport> keys;
    wem::Diagnostics diagnostics;
    std::string error;

    bool ok() const {
        return model.has_value();
    }
};

/// @brief Convert @p document to the StarCraft II model @ref M3ExportOptions
///        names — `ConvertWemToMdx`'s twin, pointed the other way.
M3ExportResult ConvertWemToM3(const wem::Document& document, const M3ExportOptions& options = {});

/// @brief Write @p document to @p path. Returns false and fills @p error on
///        failure; the writer's own diagnostics land in @p diagnostics. A
///        reference picture kept relative is named from @p path's folder.
bool WriteWemDocument(const wem::Document& document, const std::filesystem::path& path,
                      wem::Diagnostics* diagnostics = nullptr, std::string* error = nullptr);

/// @brief Whether @p source is a model this build can export at all.
///
/// What a host greys the menu item out on. Cheap — four dynamic_casts — and it
/// asks the same question @ref ExportModelToWem answers, so the menu and the
/// action cannot disagree.
bool CanExportModelToWem(const renderer::model::IModelSource& source);

} // namespace whiteout::flakes::io

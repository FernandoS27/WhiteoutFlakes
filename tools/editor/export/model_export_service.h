#pragma once

// ============================================================================
// The conversion front door: what the active document can be written as, and
// the writes themselves.
//
// Save As writes a model back in its own format (MDX/MDL, `.m3`, an effect's
// bytes, and for a WEM model — the edit buffer, a `.wem` tab — `.wem`);
// everything else CONVERTS through WEM. Which of those a
// document offers is asked of the focus actor's SOURCE, once, rather than of
// the file extension: a `.wem` opened as Warcraft III is an MDX model in
// memory, and a document with no model is nothing.
//
// Where the MODEL comes from is a second question with a different answer: a
// document the viewer holds — the edit buffer, a `.wem` or `.gltf` tab — is
// converted again for the write rather than serialised off the screen, because
// the model on screen is built at a version no file is written at. See
// mdx_save.h.
// ============================================================================

#include "export/archive_commit.h"
#include "export/corn_fit/losses.h"
#include "export/export_common.h"
#include "export/export_options.h"
#include "whiteout/flakes/types.h"

#include <whiteout/models/wem/document.h>

#include <condition_variable>
#include <filesystem>
#include <functional>
#include <memory>
#include <mutex>
#include <optional>
#include <span>
#include <string>
#include <string_view>
#include <vector>

namespace whiteout::m3 {
struct Model;
}

namespace whiteout::flakes::renderer {
class RenderService;
namespace model {
struct Actor;
}
}

namespace whiteout::flakes {

class DocumentManager;
class EditService;
class PlaybackController;
struct PrintExportRequest;
struct PrintExportReport;

struct ModelCapabilities {
    /// Save As MDX/MDL: a parsed Warcraft III model, or an effect copied
    /// verbatim. Never a WEM model: a `.mdx` states one profile of it.
    bool saveAsMdx = false;
    /// The parsed model Save As writes is a classic one (version 800), whose
    /// textures are `.blp` or `.tga` and nothing else.
    bool saveAsMdxClassic = false;
    /// Save As for a parsed `.m3`.
    bool saveM3 = false;
    /// Save As for a WEM model — the Edit Mode buffer, or a `.wem` / `.gltf`
    /// tab's document — written whole as `.wem`, the only format that holds
    /// every profile and the names MDX has no field for. The Warcraft III file
    /// it is usually wanted back as is Export ▸ MDX, which asks which generation.
    bool saveWem = false;
    /// Any source WEM reads; the Export submenu's gate.
    bool exportWem = false;
    /// Through WEM, for a source that is not already the target's game — that
    /// one has Save As, without deriving a material set it already carries —
    /// and for every WEM model, whose Warcraft III file this is.
    bool exportMdx = false;
    /// Export MDX may write Classic (v800): a WEM model, or a World of Warcraft
    /// one — the one other source whose classic derive has been measured.
    bool exportMdxClassic = false;
    /// The current profile is World of Warcraft's, so Export MDX offers its
    /// rows (skin profile, effect-card bake, PopcornFX particles).
    bool exportMdxWow = false;
    /// Export MDX offers the effect-card bake: World of Warcraft's effect
    /// planes and Diablo III's wing and flame chains are the sources whose
    /// multiplied textures no MDX layer stack draws.
    bool exportMdxCards = false;
    /// The current profile is Diablo III's, so Export MDX offers its effects
    /// as PopcornFX (D3_CORN_EXPORT_DESIGN.md §8).
    bool exportMdxD3 = false;
    /// The current profile is StarCraft II's or Heroes', so Export MDX offers
    /// its particle systems as PopcornFX (SC2_CORN_EXPORT_DESIGN.md §9).
    bool exportMdxSc2 = false;
    /// A Diablo IV or Overwatch model on screen: its clips are sampled as it
    /// plays, its physics in them always (`ModelExportService::Start`).
    bool exportSampled = false;
    /// The model's metallic-roughness maps are made into the other games' own
    /// (`EncodePbrSurfaces`), so the dialogs ask how large.
    bool exportMadeMaps = false;
    /// Its game has reflections of its own for Export ▸ M3 to write.
    bool exportGameReflections = false;
    bool exportM3 = false;
    /// Export ▸ M3A: the clips as an animation file for an `.m3` that exists,
    /// solved for its skeleton (`m3a_export.h`).
    bool exportM3a = false;
    /// Commit (archive_commit.h): the `.mdx` Export ▸ MDX or Save As would
    /// write, published into a Warcraft III map, campaign or MPQ instead.
    bool commitMdx = false;
    /// The `.m3` Export ▸ M3 or Save As would write, into a StarCraft II map,
    /// mod or MPQ.
    bool commitM3 = false;
    /// Any carried profile (GLTF_DESIGN §2): exactly exportWem.
    bool exportGltf = false;
    /// The DCC formats, on the same terms (FBX_OBJ_DESIGN §2).
    bool exportObj = false;
    bool exportFbx = false;
    /// File ▸ Export ▸ 3D Print: any model WEM reads (PRINT_EXPORT_DESIGN.md).
    bool exportPrint = false;
    /// EDIT_MODE_DESIGN.md §1.1: the document can be opened as an editable
    /// `wem::Document`. Answered here rather than in the UI so the Edit button
    /// and the action cannot disagree, the same arrangement `exportWem` already
    /// has with the Export menu. @ref editRefusalKey says which of the three
    /// conditions failed, and is empty when none did.
    bool editable = false;
    const char* editRefusalKey = "";

    /// The Save As command's gate, for the menu item and the ribbon button.
    bool saveAs() const {
        return saveAsMdx || saveM3 || saveWem;
    }
};

/// How one write went, for the log and for a dialog that stays open on failure.
struct ExportOutcome {
    bool ok = false;
    /// Why it failed, or why nothing was attempted.
    std::string error;
    /// Nothing was attempted (no model on screen): logged as a note, not a failure.
    bool refused = false;
    /// Logged first, one line each: a refusal, or what a save had to give up.
    std::vector<std::string> notes;
    /// What a lossy conversion cost, already described; printed on success too,
    /// because that is when it is worth reading.
    usize diagnosticCount = 0;
    std::string diagnostics;
    /// What was written, one line each, on success.
    std::vector<std::string> summary;
};

/// The one place a write's outcome is printed: notes, diagnostics, then the
/// failure or the summary. @p operation is "Export M3", "Save M3", ...
void LogOutcome(std::string_view operation, const ExportOutcome& outcome);

/// What an export run off the host thread is handed there (ExportDialogs):
/// where it says how far it got, and how it reads the model on screen
/// (`ExportSubject::progress`, `ExportSubject::onHost`).
struct ExportHooks {
    const io::ExportProgress* progress = nullptr;
    std::function<bool(const std::function<void()>& work)> onHost;
};

/// An export with all it reads of the viewer taken: its write runs on the
/// thread that calls it, with @p hooks.
using ExportRun = std::function<ExportOutcome(const ExportHooks& hooks)>;

/// Work an export's task hands the host thread, run there at the next Pump.
class HostCalls {
public:
    /// Returns once @p work has run on the host thread: true. False when
    /// @p stop said so first, and @p work never runs.
    bool Call(const std::function<void()>& work, const std::function<bool()>& stop);
    /// Host thread, once a frame.
    void Pump();

private:
    struct Pending;
    std::mutex mu_;
    std::condition_variable ran_;
    std::vector<std::shared_ptr<Pending>> queue_;
};

/// The clips an export dialog's Animations tab lists for the model on screen.
struct ExportClipList {
    /// The export's clips, by index, with no tracks (`ClipsOf`).
    ::whiteout::models::wem::Document clips;
    /// Per clip: the physics bake acts in it (`wem::UnbakedPhysicsClips`).
    std::vector<bool> physics;
    /// Per clip: an export to another game starts with it (`StartingClips`);
    /// empty for every one.
    std::vector<bool> starts;
};

/// What an export to another game starts from with nothing asked.
struct ExportStart {
    std::vector<ClipPick> clips;
    std::optional<f32> reduceKeysPercent;
};

class ModelExportService {
public:
    /// @p edit holds the conversion's optimize setting, which Export to WEM
    /// shares with entering Edit Mode.
    ModelExportService(renderer::RenderService& service, DocumentManager& documents,
                       PlaybackController& playback, const EditService& edit);

    /// What names the bones of the face on screen (`ActiveFaceBones`): asked by
    /// every export that reduces the bones or writes a face.
    void SetFaceBones(std::function<std::vector<std::string>()> faceBones) {
        faceBones_ = std::move(faceBones);
    }

    ModelCapabilities Capabilities() const;

    /// The WEM document the active tab holds: the edit buffer, else the one a
    /// `.wem` / `.gltf` tab was opened from. Null for a parsed native model.
    const ::whiteout::models::wem::Document* HeldDocument() const;

    /// Triangles per World of Warcraft skin profile of the model on screen:
    /// the held document's `m2SkinProfile` keys, else a Preview's parsed `.m2`.
    /// Empty for a model without them. One of them crosses into Warcraft III
    /// (`io::KeepOneSet`), and the Export dialog names it.
    std::vector<u32> SkinProfileTriangles() const;

    /// The clips an export to a game without physics can bake its physics into
    /// (`wem::UnbakedPhysicsClips`): the held document's, else a Preview's
    /// parsed `.m2`, whose `.phys` runs in every clip, or a Preview's `.m3` or
    /// Diablo III actor converted as its export converts it. 0 for anything
    /// else.
    u32 PhysicsClips() const;
    /// The clips an export to a game with physics of its own still bakes, a
    /// soft body moving in them (`wem::UnbakedSoftClips`): the held
    /// document's. A Preview has no soft body.
    u32 SoftClips() const;

    /// The cloths an export to a game without cloth writes as bones, whose
    /// *Cloth detail* the dialogs offer: the held document's baked in full
    /// detail, else a Preview's `.m3` or Diablo III actor's. 0 for anything
    /// else.
    u32 ClothsAsBones() const;

    /// The clips of a World of Warcraft model on screen, as its export lists
    /// them: the held document's, else a Preview's parsed `.m2` sequences in
    /// the order its import makes them clips. Nothing for any other model.
    std::optional<ExportClipList> ExportClips() const;
    /// The clips and key reduction the model on screen goes to Warcraft III or
    /// StarCraft II with: everything as it is, but for one whose clips are
    /// sampled (`ModelCapabilities::exportSampled`), a key a frame a bone.
    ExportStart Start() const;
    /// Every clip of a held document, for an export whose point is which clips
    /// go (`.m3a`); else what `ExportClips` lists.
    std::optional<ExportClipList> AnimationClips() const;
    /// The `.m3` the model on screen is, which an `.m3a` export animates
    /// unless told otherwise: a Preview's own, else the file the held document
    /// came from, off disk or the scene's storage. Null for any other model;
    /// @p label names it, @p profile its game when its storage says.
    std::shared_ptr<const ::whiteout::m3::Model> SourceM3(
        std::string& label, std::optional<::whiteout::models::wem::ProfileId>& profile) const;
    /// @p bytes as an `.m3` an `.m3a` can animate; null, with @p error, if not.
    static std::shared_ptr<const ::whiteout::m3::Model> ReadM3Target(std::span<const u8> bytes, std::string& error);
    /// The names of the model on screen's nodes, which an `.m3a` export
    /// matches the target's bones by: a held document's, a Preview `.m3`'s
    /// bones; empty for any other.
    std::vector<std::string> NodeNames() const;
    /// @p target's bones, as the `.m3a` export names them, that none of
    /// @p names matches; @p matched counts the rest.
    static std::vector<std::string> UnmatchedBones(const ::whiteout::m3::Model& target,
                                                   const std::vector<std::string>& names, u32& matched);

    /// The levels-of-detail setting an MDX export of the model on screen
    /// starts from: the held document's, else what the import will record from
    /// a Preview's parsed `.mdx` (its own ratios and that it had a ladder, by
    /// `DropLevelsOfDetail`'s rule), else the defaults.
    ::whiteout::models::wem::LodExport SourceLodExport() const;

    /// A held document as it stands; otherwise the model on screen, converted.
    /// A non-empty @p faceActor is the FaceFX actor a FaceFX node of the file
    /// names (`NameFaceFxActor`): a face saved beside it.
    ExportOutcome ExportWem(const std::filesystem::path& outPath, std::string_view faceActor = {});
    ExportOutcome ExportMdx(const std::filesystem::path& outPath, const MdxExportOptions& options);
    ExportOutcome ExportM3(const std::filesystem::path& outPath, const M3ExportOptions& options);
    /// `ExportM3` run up to its write, nothing written: the rules of the game's
    /// editor the file would break (EDIT_MODE_SC2_PROFILE_PLAN.md S3.6). Empty
    /// when every one holds; nullopt, with @p error, when the export failed.
    /// With @p losses, the PopcornFX ledger by loss (P5).
    std::optional<std::vector<std::string>> CheckM3(
        const M3ExportOptions& options, std::string& error,
        std::vector<corn_fit::CornLoss>* losses = nullptr);
    ExportOutcome ExportGltf(const std::filesystem::path& outPath, const GltfExportOptions& options);
    ExportOutcome ExportObj(const std::filesystem::path& outPath, const ObjExportOptions& options);
    ExportOutcome ExportFbx(const std::filesystem::path& outPath, const FbxExportOptions& options);
    /// The model on screen as one closed solid for a 3D printer: the `.3mf`
    /// or `.stl` @p outPath names, and the files `options.files` ticks beside it.
    ExportOutcome ExportPrint(const std::filesystem::path& outPath, const PrintExportOptions& options);

    /// The exports above, made on the host thread for a write run on another
    /// (ExportDialogs' progress modal): `ExportMdx` is `PrepareMdx(...)({})`.
    ExportRun PrepareMdx(const std::filesystem::path& outPath, const MdxExportOptions& options);
    ExportRun PrepareM3(const std::filesystem::path& outPath, const M3ExportOptions& options);
    /// @p target the `.m3` the file animates; @p profile its game, when the
    /// storage it came from says.
    ExportRun PrepareM3a(const std::filesystem::path& outPath, const M3aExportOptions& options,
                         std::shared_ptr<const ::whiteout::m3::Model> target,
                         std::optional<::whiteout::models::wem::ProfileId> profile);
    ExportRun PrepareGltf(const std::filesystem::path& outPath, const GltfExportOptions& options);
    ExportRun PrepareObj(const std::filesystem::path& outPath, const ObjExportOptions& options);
    ExportRun PrepareFbx(const std::filesystem::path& outPath, const FbxExportOptions& options);
    ExportRun PreparePrint(const std::filesystem::path& outPath, const PrintExportOptions& options);
    /// The 3D Print dialog's Parts and Check tabs: the print with nothing
    /// written, Gather and Pose alone for @p partsOnly, its report into @p out
    /// once the run returns.
    ExportRun PreparePrintDry(const PrintExportOptions& options, std::shared_ptr<PrintExportReport> out,
                              bool partsOnly);
    /// The commits that convert, made the same way.
    ExportRun PrepareCommitMdx(const std::filesystem::path& archive, const std::string& modelPath,
                               const MdxExportOptions& options);
    ExportRun PrepareCommitM3(const std::filesystem::path& archive, const std::string& modelPath,
                              const M3ExportOptions& options);
    /// Where a prepared export's task hands the host thread its conversion.
    const std::shared_ptr<HostCalls>& Host() const {
        return host_;
    }

    /// The clip and time on screen, for an export that bakes a pose: Edit
    /// Mode's playhead, or the playing sequence. Nothing when nothing plays.
    std::optional<ExportPose> CurrentPose() const;
    /// Whether the character on screen carries models at its hands, hips or
    /// back. The clips place those points, so its bind pose leaves them on the
    /// ground, and a format with no skeleton wants the pose on screen.
    bool CarriesModels() const;
    /// The pose of an export that has no skeleton and was asked for none: the
    /// screen's for such a character, else the bind pose.
    std::optional<ExportPose> UnaskedPose() const {
        return CarriesModels() ? CurrentPose() : std::nullopt;
    }
    ExportOutcome SaveM3(const std::filesystem::path& outPath, const M3SaveOptions& options);
    /// Save As MDX/MDL (see mdx_save.h); @p hiveDialect picks Hiveworkshop MDL.
    /// @p outPath is UTF-8. Logs its own outcome.
    /// @p skinProfile is the World of Warcraft skin profile a held document
    /// writes (`io::KeepOneSet`); a parsed `.mdx` has one set and ignores it.
    bool SaveAsMdx(const std::string& outPath, bool hiveDialect, bool exportTextures,
                   const std::string& textureFormat, u32 skinProfile = 0,
                   std::optional<bool> generateLods = std::nullopt,
                   std::optional<f32> reduceKeysPercent = std::nullopt);
    /// Save As for an effect: its bytes, verbatim. Logs its own outcome.
    bool SaveEffect(const std::string& outPath);

    /// Commit (archive_commit.h): the model written into a staging folder,
    /// then into @p archive with the model at @p modelPath (an archive path).
    /// With @p convert it is written as Export ▸ MDX writes it; without, a
    /// parsed `.mdx` is written back as Save As writes it, with the textures
    /// and PopcornFX effects it names when @p files.
    ExportOutcome CommitMdx(const std::filesystem::path& archive, const std::string& modelPath,
                            const std::optional<MdxExportOptions>& convert, bool files);
    /// The same for an `.m3`: Export ▸ M3 with @p convert, else Save M3 with @p save.
    ExportOutcome CommitM3(const std::filesystem::path& archive, const std::string& modelPath,
                           const std::optional<M3ExportOptions>& convert, const M3SaveOptions& save);

private:
    /// @p source written to @p outPath, resolving through the active scene and
    /// named for the active document.
    ExportSubject SubjectFor(renderer::model::IModelSource& source,
                             const std::filesystem::path& outPath) const;
    /// The print request for the model on screen, as drawn; false without one.
    bool PrintRequestFor(const std::filesystem::path& outPath, const PrintExportOptions& options,
                         PrintExportRequest& out) const;
    /// The models hung on @p actor, each with its subject, pose and frame.
    void GatherPrintChildren(const renderer::model::Actor& actor, const PrintExportOptions& options,
                             PrintExportRequest& request) const;

    renderer::RenderService& service_;
    DocumentManager& documents_;
    PlaybackController& playback_;
    const EditService& edit_;
    std::function<std::vector<std::string>()> faceBones_;
    std::shared_ptr<HostCalls> host_ = std::make_shared<HostCalls>();
};

} // namespace whiteout::flakes

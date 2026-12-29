#pragma once

// ============================================================================
// The dialogs that write the active document: Edit Mode's Save, Save As (`.wem`,
// MDX/MDL, `.m3`, an effect's bytes), the conversions under File ▸ Export
// (WEM, MDX, M3, glTF) and File ▸ Commit, which publishes an `.mdx` or `.m3`
// into a map, a mod or an MPQ (archive_commit.h).
// Each picks a target in the native dialog, then — all but WEM — confirms its
// options in a modal. A World of Warcraft model's export has a second tab that
// picks and names its animations, and the converting writes run behind the
// progress modal.
// ============================================================================

#include "export/archive_commit.h"
#include "export/corn_fit/losses.h"
#include "export/export_clips.h"
#include "export/export_options.h"
#include "ui/options_modal.h"
#include "whiteout/flakes/types.h"

#include <functional>
#include <memory>
#include <optional>
#include <string>
#include <string_view>
#include <vector>

namespace whiteout::m3 {
struct Model;
}

namespace whiteout::flakes {

struct UiContext;
struct ExportOutcome;
struct ExportHooks;
struct ModelFace;
using ExportRun = std::function<ExportOutcome(const ExportHooks& hooks)>;

class PrintDialog;

class ExportDialogs {
public:
    explicit ExportDialogs(UiContext& ctx);
    ~ExportDialogs();

    /// Edit Mode's Save: the buffer to its `.wem` (@ref edit::EditSession::
    /// SavePath), through Save As's picker when it has none yet. False when
    /// nothing was written — the picker was cancelled, the write failed, or
    /// the face question is open — which the prompt on closing reads as "do
    /// not close". A model with a face asks the first time whether to save it
    /// beside the `.wem` as WFD; without @p ask (the prompt on closing) it is
    /// saved as last answered.
    bool Save(bool ask = true);
    /// Routes on the source: a WEM model saves as `.wem`, a `.m3` as `.m3`, an
    /// effect is copied verbatim, and everything else that reaches here writes
    /// MDX or MDL.
    void SaveAs();
    /// One native dialog and no options: which converter runs is what the
    /// model IS, not anything the user could pick (WEM_INTEGRATION_DESIGN.md §5).
    void ExportWem();
    void ExportMdx();
    void ExportM3();
    /// File ▸ Export ▸ M3A: the clips as an animation file for an `.m3` that
    /// exists — the model on screen's own, or one picked from disk or a
    /// StarCraft II or Heroes storage — solved for its skeleton.
    void ExportM3a();
    void ExportGltf();
    void ExportObj();
    void ExportFbx();
    /// File ▸ Export ▸ 3D Print (print_dialog.h).
    void ExportPrint();
    /// File ▸ Commit: an existing archive picked in the native dialog, then
    /// the model's path inside it and the export's own options.
    void CommitMdx();
    /// The same into a map the World Editor saved as a folder, which the file
    /// dialog cannot pick.
    void CommitMdxFolder();
    void CommitM3();

    /// The modals; each draws nothing until its dialog opened it.
    void Build();

    /// The `--ui-shot` harness: open @p dialog's modal on a fixed target
    /// without the native picker. False for a name this does not own.
    bool OpenForShot(std::string_view dialog);
    /// The 3D print dialog's Parts or Check run is out.
    bool PrintWorking() const;

private:
    void SaveM3();
    /// The held document to @p target as `.wem`; the edit buffer is then saved
    /// there (Save and Save As, not Export ▸ WEM). A non-empty @p faceActor is
    /// what its FaceFX node names (`ModelExportService::ExportWem`).
    bool WriteWem(const std::filesystem::path& target, std::string_view faceActor = {});
    /// A `.wem` written to @p target, the buffer saved there (@p buffer) or a
    /// copy exported: where the model has a face, after asking (@p ask) or as
    /// last answered whether to save it beside as WFD (FACE_PLAYER_DESIGN.md
    /// §12). False while the question is open.
    bool WriteWemAsking(const std::filesystem::path& target, bool buffer, bool ask);
    /// The `.wem` written, @p face saved beside it first and named by it.
    bool WriteWemFace(const std::filesystem::path& target, bool buffer, const ModelFace* face);
    /// The model's face for the dialog opening on @p target: `face_`, and the
    /// face row's file, `<stem><extension>`, empty where it has none.
    void PrepareFace(std::string& file, const std::filesystem::path& target, const char* extension);
    /// The question a `.wem` write asks of a model with a face.
    struct WemFaceChoices {
        bool saveFace = true;
        std::string label; // the face, as the question names it
        std::string file;  // the WFD it is saved as
        bool buffer = false;
    };
    // The Animations tab, for an export of a World of Warcraft model: which
    // clips go, and under which names. Kept across openings while the model
    // is the same one.
    struct ClipChoices {
        struct Row {
            u32 clip = 0;     // the export's clip index, into `clips`
            std::string name; // the user's; empty writes the export's own
            ClipKind kind = ClipKind::Other;
            bool physics = false; // the physics bake acts in it
            bool keep = true;
        };
        std::vector<Row> rows;
        ::whiteout::models::wem::Document clips; // ExportClipList::clips
        ClipNaming naming = ClipNaming::Mdx;
        std::vector<std::string> named;    // per clip: the export's own name, given the picks
        std::vector<std::string> unpicked; // per clip: its name were every clip kept
        std::string filter;
        std::string source; // which model's clips the rows are
        bool stale = true;  // the names to work out again
        bool showTab = false; // `--ui-shot`: the tab opens selected
    };
    /// The Export MDX modal's per-opening state: the target's text or binary
    /// form, and which generations the active model can be written as.
    struct MdxChoices;
    void PrepareMdxChoices(MdxChoices& o, bool mdl);

    // Save As MDX/MDL: the MDL dialect (text only) and the texture export.
    struct SaveAsChoices {
        bool mdl = false;      // the target is .mdl: offer the dialect
        i32 dialect = 0;       // 0 = Warcraft III, 1 = Hiveworkshop
        bool textures = false; // write the used textures next to the model
        i32 textureFormat = 0; // index into kSaveAsTextureFormats (0 = keep)
        bool classic = false;  // a version 800 model: only the formats it reads are offered
        bool reduceKeys = false;     // keys reduced in the written copy only
        f32 reducePercent = 0.1f;    // within this share of the height, in percent
    };
    // Export to MDX. A WEM model (`held`) offers both generations — Classic is
    // v800, Reforged v1800 — since a set it carries is written as it is. So
    // does a World of Warcraft model, whose classic derive has been measured
    // (BLP1 textures, one UV set, the Skin Quantizer's bone groups), and a
    // Diablo IV or Overwatch one, whose maps are made for either. For a model
    // converted from any other game Classic is drawn disabled: that derive is a
    // different material vocabulary (§7.2.1) nothing has measured yet. The row
    // is drawn rather than hidden because the file IS generation-specific, and
    // a user should see which one they are getting.
    struct MdxChoices {
        i32 profile = 1; // 0 = classic, 1 = Reforged
        bool textures = true;
        std::string texturePrefix; // Settings' `[Export] MdxTexturePrefix=`, e.g. war3mapImported\ .
        /// Of the maps made for the game (`ModelCapabilities::exportMadeMaps`),
        /// into `kTextureSizes`; the row shows while `madeMaps`.
        i32 textureSize = 2;
        bool madeMaps = false;
        /// `ModelCapabilities::exportSampled`.
        bool sampled = false;
        i32 effectCards = 2;  // EffectCardBake: 0 off, 1 still, 2 flipbook, 3 smooth
        i32 flipbookRate = 1; // FlipbookRate: 0 low, 1 medium, 2 high
        i32 bakeQuality = 1;  // BakeQuality: 0 low, 1 high
        bool held = false;    // the active tab holds a WEM document
        bool classic = false; // Classic is offered (ModelCapabilities::exportMdxClassic)
        bool wow = false;     // the World of Warcraft rows are offered (ModelCapabilities::exportMdxWow)
        bool cards = false;   // the effect-card rows are offered (ModelCapabilities::exportMdxCards)
        bool d3 = false;      // the Diablo III effects row is offered (ModelCapabilities::exportMdxD3)
        bool sc2 = false;     // the StarCraft II particles row is offered (ModelCapabilities::exportMdxSc2)
        bool mdl = false;     // the target is .mdl: offer the dialect
        i32 dialect = 0;     // 0 = Warcraft III, 1 = Hiveworkshop
        // PopcornFX and one file for a World of Warcraft or StarCraft II model
        // (`PrepareMdxChoices`), each game's kept apart.
        i32 particles = 0;    // MdxParticles: 0 PRE2, 1 PopcornFX (Reforged)
        bool keepEffectSources = false;
        bool oneEffectFile = false;
        // A World of Warcraft model's skin profiles, which can be material
        // variations rather than levels of detail: one is written, and the
        // combo shows from two (ModelExportService::SkinProfileTriangles).
        i32 skinProfile = 0;
        std::vector<u32> profileTriangles;
        // The generated levels of detail (EDIT_MODE_MODELLING_DESIGN.md §8.2):
        // the model's own setting where it has one, else what Settings kept.
        // In Edit Mode the dialog writes them back through the journal (C12);
        // elsewhere they are this export's.
        bool lodGenerate = false;
        f32 lodRatios[3] = {0.85f, 0.70f, 0.55f};
        bool lodLockBorders = false;
        bool lodSourceHad = false;
        bool lodEditing = false;
        /// The model has its own (`edit::HasOwnLodExport`), `lodModel`: Settings
        /// then keeps only what the user changed of it.
        bool lodOwn = false;
        ::whiteout::models::wem::LodExport lodModel;
        /// The clips the physics acts in, not baked, and whether the export bakes them.
        u32 bakeable = 0;
        bool bakePhysics = true;
        /// Cloths that become bones (`ModelExportService::ClothsAsBones`), and
        /// the tier they become, into `wem::ClothDetail`.
        u32 cloths = 0;
        i32 clothDetail = 1;
        bool reduceKeys = false;
        f32 reducePercent = 0.1f;
        i32 reduceBones = 0; // 0 off, else the tier + 1 (Low to Ultra)
        /// The face written beside the model as FaceFX, where it has one:
        /// the actor's file, empty for none (`PrepareFace`).
        std::string faceFile;
        bool writeFace = false;
        /// The model has no FaceFX node, so the face would be another game's
        /// converted: on for StarCraft II's, else off unless asked for, and
        /// each kept apart.
        bool addsFace = false;
        ClipChoices animations;
    };
    // Export to M3: both rows live — the two games share the container and the
    // version field is the difference (v29 imports as StarCraft II, v30 as Heroes).
    struct M3Choices {
        i32 profile = 0; // 0 = StarCraft II, 1 = Heroes of the Storm
        i32 textureSize = 2; // as MdxChoices
        bool madeMaps = false;
        bool sampled = false;
        /// The source game's own reflections, and whether it has any
        /// (`ModelCapabilities::exportGameReflections`).
        bool reflections = true;
        bool gameReflections = false;
        /// The *Check* row's last answer, for the profile it was asked of.
        std::optional<std::vector<std::string>> checks;
        /// With it, the PopcornFX effects' ledger by loss (P5).
        std::vector<corn_fit::CornLoss> cornLosses;
        i32 checkedProfile = -1;
        std::string checkError;
        bool textures = true;
        bool exactPasses = false;
        bool sharpenTeamKey = false;
        bool war3ModTextures = false;
        /// Warcraft III's PopcornFX effects fitted to particles; off, dropped.
        bool convertCornEffects = true;
        /// What becomes of Warcraft III's attached and spawned models: a
        /// `ChildModels`.
        i32 childModels = 2;
        /// What becomes of Warcraft III's spawn and splat events: an `EventObjects`.
        i32 eventObjects = 1;
        /// As MdxChoices, for a sampled model's note.
        u32 bakeable = 0;
        /// The baked clips, and whether they go out as their keys (D6).
        u32 baked = 0;
        bool bakedKeys = false;
        /// The clips a soft body moves in, and whether the export bakes them.
        u32 softClips = 0;
        bool bakeSoft = false;
        bool reduceKeys = false;
        f32 reducePercent = 0.1f;
        i32 reduceBones = 0; // 0 off, else the tier + 1 (Low to Ultra)
        /// As `MdxChoices::faceFile`: the `.fxa`.
        std::string faceFile;
        bool writeFace = true;
        ClipChoices animations;
    };
    // Export to M3A: which `.m3` the file animates and which clips go. Its
    // game, ids and skeleton are the target's, so nothing else is asked.
    struct M3aChoices {
        std::shared_ptr<const ::whiteout::m3::Model> target;
        std::string targetLabel;
        /// Its game, when the storage it came out of says.
        std::optional<::whiteout::models::wem::ProfileId> targetProfile;
        /// Picked rather than the model on screen's own: kept across openings.
        bool picked = false;
        std::string targetError; // why the last pick is none, or the export will not run
        u32 matched = 0;         // its bones a node of ours names
        std::vector<std::string> unmatched;
        bool globalLoops = false;
        bool reduceKeys = false;
        f32 reducePercent = 0.1f;
        ClipChoices animations;
    };
    struct GltfChoices {
        bool textures = true;
        u32 bakeable = 0;
        bool bakePhysics = false;
        /// Cloths that become bones (`ModelExportService::ClothsAsBones`), and
        /// the tier they become, into `wem::ClothDetail`.
        u32 cloths = 0;
        i32 clothDetail = 1;
        ClipChoices animations;
    };
    // Export to OBJ (FBX_OBJ_DESIGN): no skeleton to write, so the pose rows
    // decide which shape the mesh is frozen in.
    struct ObjChoices {
        bool textures = true;
        i32 axes = 0; // 0 = Y up, 1 = Z up (3ds Max), 2 = native
        i32 units = 2; // into wem::kLengthUnits: metres
        bool triangulate = false;
        bool pbrExtension = true;
        i32 pose = 0; // 0 = bind, 1 = the frame on screen
        std::optional<ExportPose> current;
        u32 bakeable = 0;
        bool bakePhysics = false;
    };
    // Export to FBX (FBX_OBJ_DESIGN): the skeleton, skin and clips cross with
    // the mesh, so the rows say where the takes and the images land.
    struct FbxChoices {
        bool textures = true;
        bool embedMedia = false;
        i32 axes = 0;      // as ObjChoices
        i32 units = 1;     // into wem::kLengthUnits: centimetres
        i32 clips = 0;     // 0 = every clip a take of one file, 1 = a file per clip
        i32 frameRate = 1; // 0 = 24, 1 = 30, 2 = 60 frames per second
        bool triangulate = false;
        u32 bakeable = 0;
        bool bakePhysics = false;
        /// Cloths that become bones (`ModelExportService::ClothsAsBones`), and
        /// the tier they become, into `wem::ClothDetail`.
        u32 cloths = 0;
        i32 clothDetail = 1;
        ClipChoices animations;
    };
    /// The physics rows' counts and saved choices, as each dialog opens.
    void PreparePhysicsChoices();
    /// Hands @p row each row of @p o Settings keeps (`[Export]`): what the
    /// user picks rather than what the model decides. Read back as a modal
    /// opens, written as it runs.
    template <class Choices, class Row>
    static void KeptRows(Choices& o, Row&& row);
    /// The Animations tab's rows for the model on screen, named by @p naming;
    /// none for a model the tab is not for. The picks stay while the model does.
    /// @p every: every clip of a held document, for the `.m3a` export, whose
    /// point the list is.
    /// The first time, those an export to another game starts with
    /// (`StartingClips`); every one under its own name.
    void PrepareClipChoices(ClipChoices& c, ClipNaming naming, bool every = false);
    /// @p rows as the modal's Options tab beside an Animations tab, or alone
    /// when @p c lists nothing.
    void ClipTabs(ClipChoices& c, const std::function<void()>& rows);
    void ClipRows(ClipChoices& c);
    /// What the tab left out and renamed, as the export takes it.
    static std::vector<ClipPick> ClipPicksOf(const ClipChoices& c);
    /// The physics row's count: the picked clips it acts in, else @p bakeable.
    static u32 BakeableOf(u32 bakeable, const ClipChoices& c);
    /// @p run behind the progress modal, titled with @p titleKey and @p target's
    /// name; its outcome logged as @p operation, then handed to @p after.
    void RunExport(std::string operation, const char* titleKey, const std::filesystem::path& target, ExportRun run,
                   std::function<void(const ExportOutcome& outcome, bool cancelled)> after = {});
    // Save M3: every option changes the file's own shape — the merge folds in
    // `.m3a` files the `.m3` never named, the conversion lowers a Heroes model
    // to what StarCraft II loads, the copy adds files beside it. All off, so the
    // plain save writes the model as it stands.
    struct M3SaveChoices {
        bool mergeAnimations = false;
        bool convertToSc2 = false;
        bool textures = false;
    };
    // Commit: the archive, the model's place in it, and the options of the
    // write it runs — Export MDX / M3 for a model that converts, Save As for a
    // parsed `.mdx` or `.m3` that is written back as it stands.
    struct CommitChoices {
        CommitGame game = CommitGame::Warcraft3;
        ArchiveKind kind = ArchiveKind::Mpq;
        bool folder = false;   // a map saved as a folder, not an MPQ
        bool convert = true;
        std::string modelPath; // inside the archive, e.g. war3mapImported\Footman.mdx
        MdxChoices mdx;
        bool files = true;     // Save As: the textures and effects it names
        M3Choices m3;
        M3SaveChoices m3Save{false, false, true}; // the textures go in too
        std::string error;     // why the last commit wrote nothing; the modal stays open
    };

    // The rows each modal draws, and the options they amount to: shared by the
    // export modals and the commit modal that runs the same writes. Turning
    // choices into options also saves what Settings remembers of them.
    // @p folderHints: the lines about files already in the target folder,
    // which a commit's staging folder never holds — the archive replaces them.
    void MdxRows(MdxChoices& o, bool folderHints = true);
    MdxExportOptions MdxOptionsOf(const MdxChoices& o, bool rememberPrefix);
    void M3Rows(M3Choices& o, bool folderHints = true);
    void M3Warcraft3Rows(M3Choices& o);
    M3ExportOptions M3OptionsOf(const M3Choices& o);
    /// Preselects the game the document is: the session's, or the install a
    /// `.m3` came out of.
    void PrepareM3Choices(M3Choices& o);
    void CheckRow(M3Choices& o);
    void PrepareM3aChoices(M3aChoices& o);
    /// @p target, its bones matched against the model on screen's nodes.
    void SetM3aTarget(M3aChoices& o, std::shared_ptr<const ::whiteout::m3::Model> target, std::string label,
                      std::optional<::whiteout::models::wem::ProfileId> profile, std::string error);
    void PickM3aTargetFile(M3aChoices& o);
    void PickM3aTargetFromStorage();
    void M3aRows(M3aChoices& o);
    M3aExportOptions M3aOptionsOf(const M3aChoices& o);
    static void CornLedgerRows(const std::vector<corn_fit::CornLoss>& losses);
    usize AttachedAnimationFiles() const;
    void M3SaveRows(M3SaveChoices& o, const std::string& error, bool folderHints = true);
    M3SaveOptions M3SaveOptionsOf(const M3SaveChoices& o);
    /// The commit modal for @p archive, prepared for @p game.
    void OpenCommit(std::filesystem::path archive, CommitGame game);
    void CommitRows(CommitChoices& o);
    void BuildCommit();

    UiContext& ctx_;
    ui::OptionsModal<SaveAsChoices> saveAs_;
    ui::OptionsModal<MdxChoices> mdx_;
    ui::OptionsModal<M3Choices> m3_;
    ui::OptionsModal<M3aChoices> m3a_;
    ui::OptionsModal<GltfChoices> gltf_;
    ui::OptionsModal<ObjChoices> obj_;
    ui::OptionsModal<FbxChoices> fbx_;
    ui::OptionsModal<M3SaveChoices> m3Save_;
    ui::OptionsModal<CommitChoices> commit_;
    ui::OptionsModal<WemFaceChoices> wemFace_;
    /// The face the open dialog writes; null for none.
    std::shared_ptr<const ModelFace> face_;
    /// The edit session whose Save last answered the face question.
    u64 faceAskedSession_ = 0;
    std::unique_ptr<PrintDialog> print_;
    /// Why the last Save M3 wrote nothing, so the modal can stay open and say
    /// so: a Heroes material the standard form cannot represent blocks the
    /// conversion, and that is the cue to leave the box unticked.
    std::string m3SaveError_;
};

} // namespace whiteout::flakes

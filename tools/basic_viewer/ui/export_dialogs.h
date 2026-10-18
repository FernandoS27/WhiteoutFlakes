#pragma once

// ============================================================================
// The dialogs that write the active document: Edit Mode's Save, Save As (`.wem`,
// MDX/MDL, `.m3`, an effect's bytes), the conversions under File ▸ Export
// (WEM, MDX, M3, glTF) and File ▸ Commit, which publishes an `.mdx` or `.m3`
// into a map, a mod or an MPQ (archive_commit.h).
// Each picks a target in the native dialog, then — all but WEM — confirms its
// options in a modal.
// ============================================================================

#include "export/archive_commit.h"
#include "export/export_options.h"
#include "ui/options_modal.h"
#include "whiteout/flakes/types.h"

#include <optional>
#include <string>
#include <vector>

namespace whiteout::flakes {

struct UiContext;

class ExportDialogs {
public:
    explicit ExportDialogs(UiContext& ctx);

    /// Edit Mode's Save: the buffer to its `.wem` (@ref edit::EditSession::
    /// SavePath), through Save As's picker when it has none yet. False when
    /// nothing was written — the picker was cancelled or the write failed —
    /// which the prompt on closing reads as "do not close".
    bool Save();
    /// Routes on the source: a WEM model saves as `.wem`, a `.m3` as `.m3`, an
    /// effect is copied verbatim, and everything else that reaches here writes
    /// MDX or MDL.
    void SaveAs();
    /// One native dialog and no options: which converter runs is what the
    /// model IS, not anything the user could pick (WEM_INTEGRATION_DESIGN.md §5).
    void ExportWem();
    void ExportMdx();
    void ExportM3();
    void ExportGltf();
    void ExportObj();
    void ExportFbx();
    /// File ▸ Commit: an existing archive picked in the native dialog, then
    /// the model's path inside it and the export's own options.
    void CommitMdx();
    void CommitM3();

    /// The modals; each draws nothing until its dialog opened it.
    void Build();

    /// The `--ui-shot` harness: open @p dialog's modal on a fixed target
    /// without the native picker. False for a name this does not own.
    bool OpenForShot(std::string_view dialog);

private:
    void SaveM3();
    /// The held document to @p target as `.wem`; the edit buffer is then saved
    /// there (Save and Save As, not Export ▸ WEM).
    bool WriteWem(const std::filesystem::path& target);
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
        bool reduceKeys = false;     // keys reduced in the written copy only
        f32 reducePercent = 0.1f;    // within this share of the height, in percent
    };
    // Export to MDX. A WEM model (`held`) offers both generations — Classic is
    // v800, Reforged v1800 — since a set it carries is written as it is. So
    // does a World of Warcraft model, whose classic derive has been measured
    // (BLP1 textures, one UV set, the Skin Quantizer's bone groups). For a model
    // converted from any other game Classic is drawn disabled: that derive is a
    // different material vocabulary (§7.2.1) nothing has measured yet. The row
    // is drawn rather than hidden because the file IS generation-specific, and
    // a user should see which one they are getting.
    struct MdxChoices {
        i32 profile = 1; // 0 = classic, 1 = Reforged
        bool textures = true;
        std::string texturePrefix; // Settings' `[Export] MdxTexturePrefix=`, e.g. war3mapImported\ .
        i32 effectCards = 2;  // EffectCardBake: 0 off, 1 still, 2 flipbook
        i32 flipbookRate = 1; // FlipbookRate: 0 low, 1 medium, 2 high
        i32 bakeQuality = 1;  // BakeQuality: 0 low, 1 high
        bool held = false;    // the active tab holds a WEM document
        bool classic = false; // Classic is offered (ModelCapabilities::exportMdxClassic)
        bool wow = false;     // the World of Warcraft rows are offered (ModelCapabilities::exportMdxWow)
        bool mdl = false;     // the target is .mdl: offer the dialect
        i32 dialect = 0;     // 0 = Warcraft III, 1 = Hiveworkshop
        i32 particles = 0;    // MdxParticles: 0 PRE2, 1 PopcornFX (Reforged, with cornsyrup)
        bool keepEffectSources = false;
        std::string cornSyrup;      // Settings' `[Tools] CornSyrup=`, as the export reads it
        std::string cornSyrupFound; // what that finds, looked up once per opening; empty: none
        // A World of Warcraft model's skin profiles, which can be material
        // variations rather than levels of detail: one is written, and the
        // combo shows from two (ModelExportService::SkinProfileTriangles).
        i32 skinProfile = 0;
        std::vector<u32> profileTriangles;
        // The generated levels of detail (EDIT_MODE_MODELLING_DESIGN.md §8.2),
        // from the model's own setting. In Edit Mode the dialog writes them
        // back through the journal (C12); elsewhere they are this export's.
        bool lodGenerate = false;
        f32 lodRatios[3] = {1.00f, 0.88f, 0.71f};
        bool lodLockBorders = false;
        bool lodSourceHad = false;
        bool lodEditing = false;
        /// The clips the physics acts in, not baked, and whether the export bakes them.
        u32 bakeable = 0;
        bool bakePhysics = false;
        bool reduceKeys = false;
        f32 reducePercent = 0.1f;
    };
    // Export to M3: both rows live — the two games share the container and the
    // version field is the difference (v29 imports as StarCraft II, v30 as Heroes).
    struct M3Choices {
        i32 profile = 0; // 0 = StarCraft II, 1 = Heroes of the Storm
        /// The *Check* row's last answer, for the profile it was asked of.
        std::optional<std::vector<std::string>> checks;
        i32 checkedProfile = -1;
        std::string checkError;
        bool textures = true;
        bool exactPasses = false;
        bool sharpenTeamKey = false;
        bool war3ModTextures = false;
        /// The baked clips, and whether they go out as their keys (D6).
        u32 baked = 0;
        bool bakedKeys = false;
        bool reduceKeys = false;
        f32 reducePercent = 0.1f;
    };
    struct GltfChoices {
        bool textures = true;
        u32 bakeable = 0;
        bool bakePhysics = false;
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
    };
    /// The physics rows' counts and saved choices, as each dialog opens.
    void PreparePhysicsChoices();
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
    M3ExportOptions M3OptionsOf(const M3Choices& o);
    /// Preselects the game the document is: the session's, or the install a
    /// `.m3` came out of.
    void PrepareM3Choices(M3Choices& o);
    void CheckRow(M3Choices& o);
    usize AttachedAnimationFiles() const;
    void M3SaveRows(M3SaveChoices& o, const std::string& error, bool folderHints = true);
    M3SaveOptions M3SaveOptionsOf(const M3SaveChoices& o);
    /// The commit modal for @p archive, prepared for @p game.
    void OpenCommit(std::filesystem::path archive, CommitGame game);
    void BuildCommit();

    UiContext& ctx_;
    ui::OptionsModal<SaveAsChoices> saveAs_;
    ui::OptionsModal<MdxChoices> mdx_;
    ui::OptionsModal<M3Choices> m3_;
    ui::OptionsModal<GltfChoices> gltf_;
    ui::OptionsModal<ObjChoices> obj_;
    ui::OptionsModal<FbxChoices> fbx_;
    ui::OptionsModal<M3SaveChoices> m3Save_;
    ui::OptionsModal<CommitChoices> commit_;
    /// Why the last Save M3 wrote nothing, so the modal can stay open and say
    /// so: a Heroes material the standard form cannot represent blocks the
    /// conversion, and that is the cue to leave the box unticked.
    std::string m3SaveError_;
};

} // namespace whiteout::flakes

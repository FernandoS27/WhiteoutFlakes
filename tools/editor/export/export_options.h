#pragma once

// ============================================================================
// What each model conversion is asked to do, filled the same way by its dialog
// and by its command-line flags. Device-free, so the command-line parser's G0
// test can hold them. Each has a `reflect()`, which `doc_save options` patches
// through (MCP_NEXT_PLAN.md 3.5); the bake runs are the editor's, not options,
// and the clips are the dialog's Animations tab's.
// ============================================================================

#include <whiteout/models/wem/interchange.h>
#include <whiteout/models/wem/model.h>
#include <whiteout/models/wem/profile.h>

#include <memory>
#include <optional>
#include <string>
#include <vector>

namespace whiteout::models::wem {
struct BakeRun;
}

namespace whiteout::flakes {

/// What an MDX export does with an effect card whose two-texture product no
/// layer can draw (a WoW strip scrolling under a static window).
enum class EffectCardBake : unsigned char {
    Off,      ///< Export the stages as passes, as before.
    Still,    ///< Bake the product once into an atlas of the cards' own.
    Flipbook, ///< Bake one frame per step of the scroll and flip through them.
    /// As few and as small frames as still play like the original, each faded
    /// into the next by a second pass over the cards.
    Smooth,
};

/// Whether @p bake makes frames; everything but an effect card flips through
/// them the one way.
inline bool BakesFlipbooks(EffectCardBake bake) {
    return bake == EffectCardBake::Flipbook || bake == EffectCardBake::Smooth;
}

/// How fast a baked flipbook steps: 6, 12 or 24 frames a second. The texel
/// budget follows, so each frame keeps its resolution.
enum class FlipbookRate : unsigned char {
    Low,
    Medium,
    High,
};

/// How many texels a baked effect card gets: `Low` is the `High` bake shrunk
/// to half its width and height.
enum class BakeQuality : unsigned char {
    Low,
    High,
};

/// What a Reforged MDX export writes a World of Warcraft particle emitter as
/// (M2_CORN_EMITTER_DESIGN.md). Classic is always `Pre2`.
enum class MdxParticles : unsigned char {
    Pre2,      ///< Warcraft III's own particle emitter, as before.
    PopcornFx, ///< A PopcornFX effect built with CornSyrup (a CORN node).
};

/// What a StarCraft II export does with the models a Warcraft III attachment
/// point carries (a building's birth and death). Its model-spawning emitters'
/// models are written and drawn as model particles under every choice but
/// `Off`: a particle is all they are.
enum class ChildModels : unsigned char {
    Off,       ///< Neither written nor drawn.
    Particles, ///< Each written once under `Assets/Models/`, drawn by a model particle on its point.
    Inline,    ///< Copied into the model on its point, playing where the point shows.
    Separate,  ///< Each written once under `Assets/Models/`, for an actor to place; the model draws none.
};

/// What a StarCraft II export does with a Warcraft III model's event objects
/// that show something: each `SPN` spawn model is written into the model where
/// the event fires, and each `SPL`, `FPT` and `UBR` ground splat too, as the
/// choice says. Sounds stay named events.
enum class EventObjects : unsigned char {
    Off,        ///< Left as named events, which StarCraft II plays nothing for.
    Particles,  ///< A splat is a flat particle born where it fires.
    Projectors, ///< A splat is a projector (`PROJ`) casting on the ground under it.
};

/// One clip as the export dialog's Animations tab leaves it, by its index in
/// the document the export converts: for a `.m2`, its sequence's.
struct ClipPick {
    u32 clip = 0;
    bool keep = true;
    /// The name it is written under, over the export's own; empty keeps that.
    std::string name;
};

/// The key reduction a sampled model's export starts with, in percent
/// (`ModelExportService::Start`): a key a frame a bone, most of them on the line
/// between their neighbours.
inline constexpr f32 kSampledKeyReduction = 0.1f;

/// Through WEM into Warcraft III (`--export-mdx`).
struct MdxExportOptions {
    ::whiteout::models::wem::ProfileId profile = ::whiteout::models::wem::ProfileId::Wc3Reforged;
    /// Convert the textures to the container the profile reads and write them beside it.
    bool textures = true;
    /// A folder put in front of the path of every texture the export writes
    /// (UTF-8, either slash), e.g. `war3mapImported\` to match the World
    /// Editor's import folder. The files land under it beside the model too.
    /// The game's own textures are not written, and keep their names.
    std::string texturePrefix;
    /// The longest side of a map made from a metallic-roughness material's own
    /// (`EncodePbrSurfaces`): Diablo IV's and Overwatch's are up to 4096.
    u32 maxTextureSize = 2048;
    EffectCardBake effectCards = EffectCardBake::Flipbook;
    FlipbookRate flipbookRate = FlipbookRate::Medium;
    BakeQuality bakeQuality = BakeQuality::High;
    /// An `.mdl` target in Hiveworkshop's dialect rather than the game's own;
    /// the path's extension picks text or binary.
    bool hiveMdl = false;
    /// PRE2 until the CORN path has been checked in the game.
    MdxParticles particles = MdxParticles::Pre2;
    /// Keep the generated effect sources (`<model>_fx/src/`), which rebuild
    /// with cornsyrup.exe alone.
    bool keepEffectSources = false;
    /// A model's PopcornFX effects in one `<model>_fx/<model>.pkb`, each
    /// emitter naming its own by number, rather than a file an effect. Off
    /// until it has been checked in the game.
    bool oneEffectFile = false;
    /// The World of Warcraft skin profile written: Warcraft III draws every
    /// geoset it is given, so one profile crosses (`io::KeepOneSet`).
    u32 skinProfile = 0;
    /// The levels of detail this export generates in place of the model's own
    /// setting (EDIT_MODE_MODELLING_DESIGN.md §8.2): the dialog's fields
    /// outside Edit Mode. Unset, the model's own.
    std::optional<::whiteout::models::wem::LodExport> lods;
    /// `--export-mdx-lods on|off`: generation turned on or off over the
    /// model's own ratios. Unset, the model's own; `lods` wins over it.
    std::optional<bool> generateLods;
    /// Keys reduced in the written copy only, nothing the model draws moving
    /// further than this share of its height, in percent
    /// (EDIT_MODE_KEY_OPTIMIZE_DESIGN.md §5.2). Unset, every key is written.
    std::optional<f32> reduceKeysPercent;
    /// The written copy's bones reduced at this tier, 0 Low to 3 Ultra, as the
    /// Workshop's Reduce Bones does (BONE_REDUCTION_RESEARCH.md §7.3). Unset,
    /// every bone is written.
    std::optional<u32> reduceBones;
    /// The physics of every clip it acts in baked into the written copy
    /// (EDIT_MODE_PHYSICS_BAKE_DESIGN.md §8.6, `wem::UnbakedPhysicsClips`), from
    /// the editor's recordings where they still hold.
    bool bakePhysics = false;
    std::vector<std::shared_ptr<const ::whiteout::models::wem::BakeRun>> bakeRuns;
    /// How many bones a cloth becomes for a game that runs none
    /// (`wem::ExpandClothToBones`): a tier's, Medium unless asked.
    ::whiteout::models::wem::ClothDetail clothDetail = ::whiteout::models::wem::ClothDetail::Medium;
    /// The clips left out and renamed; one not listed goes as the export names it.
    std::vector<ClipPick> clips;
    /// How deep in the actors a Diablo III model's effects spawn this export is
    /// (D3_CORN_EXPORT_DESIGN.md §13): each is exported beside the model, and
    /// one two deep spawns no more. Not a setting.
    u32 childActorDepth = 0;
    /// Such an actor is only ever drawn turned to face the camera, so its
    /// silhouette fade can be baked (`BakeD3FacingRim`). Not a setting.
    bool childFacesCamera = false;
    /// The FaceFX actor the written model names over its own: the face written
    /// beside it (FACE_PLAYER_DESIGN.md §12). Empty keeps the model's. Not a
    /// setting.
    std::string faceActor;
    /// The bones of the model's face (`ActiveFaceBones`), which the export
    /// service fills in where the export needs them. Not a setting.
    std::vector<std::string> faceBones;

    template <class V>
    void reflect(V& v) {
        v.field("profile", profile);
        v.field("textures", textures);
        v.field("texturePrefix", texturePrefix);
        v.field("maxTextureSize", maxTextureSize);
        v.field("effectCards", effectCards);
        v.field("flipbookRate", flipbookRate);
        v.field("bakeQuality", bakeQuality);
        v.field("hiveMdl", hiveMdl);
        v.field("particles", particles);
        v.field("keepEffectSources", keepEffectSources);
        v.field("oneEffectFile", oneEffectFile);
        v.field("skinProfile", skinProfile);
        v.optional("lods", lods);
        v.optional("generateLods", generateLods);
        v.optional("reduceKeysPercent", reduceKeysPercent);
        v.optional("reduceBones", reduceBones);
        v.field("bakePhysics", bakePhysics);
        v.field("clothDetail", clothDetail);
    }
};

/// Through WEM into StarCraft II (`--export-m3`). Those from `exactPasses` to
/// `standardRefs` matter mostly for a Warcraft III source
/// (WC3_SD_MATERIAL_TO_SC2_DESIGN.md §5).
struct M3ExportOptions {
    ::whiteout::models::wem::ProfileId profile = ::whiteout::models::wem::ProfileId::Sc2;
    bool textures = true;
    /// As `MdxExportOptions::maxTextureSize`.
    u32 maxTextureSize = 2048;
    /// A Diablo IV or Overwatch model's materials reflect their own game's cube,
    /// written beside the model.
    bool reflections = true;
    /// A composite section for every approximate pass fold.
    bool exactPasses = false;
    /// Bake keyed alpha binary over a team plate.
    bool sharpenTeamKey = false;
    /// Name War3 (Mod)'s copy of a texture where it ships the same picture.
    bool war3ModTextures = false;
    /// Particle and ribbon emitters.
    bool effects = true;
    /// Warcraft III's PopcornFX effects (`CORN`) as `PAR_` records fitted to
    /// each effect (WC3_CORN_TO_SC2_PLAN.md); off, they are dropped.
    bool convertCornEffects = false;
    /// Warcraft III's child models -- what its attachment points carry (a
    /// building's birth and death) and its model-spawning emitters spawn --
    /// and their own children, as `ChildModels` says.
    ChildModels childModels = ChildModels::Particles;
    /// Warcraft III's spawn and splat event objects, as `EventObjects` says.
    EventObjects eventObjects = EventObjects::Particles;
    /// Ref_Origin / Ref_Overhead / Ref_Center / Ref_Target / Vol_Target.
    bool standardRefs = true;
    /// Keys reduced in the written copy only, nothing the model draws moving
    /// further than this share of its height, in percent
    /// (EDIT_MODE_KEY_OPTIMIZE_DESIGN.md §5.2). Unset, every key is written.
    std::optional<f32> reduceKeysPercent;
    /// As `MdxExportOptions::reduceBones`.
    std::optional<u32> reduceBones;
    /// As `MdxExportOptions::faceBones`.
    std::vector<std::string> faceBones;
    /// Baked clips as their keys, their bodies off there (D6); off, from their
    /// source with the game's physics.
    bool bakedKeys = false;
    /// The clips a soft body moves in baked into the written copy, as
    /// `MdxExportOptions::bakePhysics`: the game runs no soft body.
    bool bakePhysics = false;
    std::vector<std::shared_ptr<const ::whiteout::models::wem::BakeRun>> bakeRuns;
    /// As `MdxExportOptions::clips`.
    std::vector<ClipPick> clips;

    template <class V>
    void reflect(V& v) {
        v.field("profile", profile);
        v.field("textures", textures);
        v.field("maxTextureSize", maxTextureSize);
        v.field("reflections", reflections);
        v.field("exactPasses", exactPasses);
        v.field("sharpenTeamKey", sharpenTeamKey);
        v.field("war3ModTextures", war3ModTextures);
        v.field("effects", effects);
        v.field("convertCornEffects", convertCornEffects);
        v.field("childModels", childModels);
        v.field("eventObjects", eventObjects);
        v.field("standardRefs", standardRefs);
        v.optional("reduceKeysPercent", reduceKeysPercent);
        v.optional("reduceBones", reduceBones);
        v.field("bakedKeys", bakedKeys);
        v.field("bakePhysics", bakePhysics);
    }
};

/// An animation file for an `.m3` that exists already (`--export-m3a`): the
/// clips this model plays, re-solved for that model's skeleton and keyed under
/// its animation ids. Which `.m3` is the request's, not an option.
struct M3aExportOptions {
    /// The clips that play on their own (`AlwaysGlobal`) go too: the target
    /// plays its own already, so they are left out unless asked.
    bool globalLoops = false;
    /// As `M3ExportOptions::reduceKeysPercent`; the re-solved bones are thinned
    /// within it too.
    std::optional<f32> reduceKeysPercent;
    /// As `MdxExportOptions::clips`.
    std::vector<ClipPick> clips;

    template <class V>
    void reflect(V& v) {
        v.field("globalLoops", globalLoops);
        v.optional("reduceKeysPercent", reduceKeysPercent);
    }
};

/// Out to glTF 2.0 (`--export-gltf`).
struct GltfExportOptions {
    /// One `.glb`; otherwise `.gltf` + `.bin` + images. The path's extension decides.
    bool binary = true;
    /// Embed (or write beside it) the textures, re-encoded as PNG.
    bool textures = true;
    /// As `MdxExportOptions::bakePhysics`.
    bool bakePhysics = false;
    /// As `MdxExportOptions::clothDetail`.
    ::whiteout::models::wem::ClothDetail clothDetail = ::whiteout::models::wem::ClothDetail::Medium;
    std::vector<std::shared_ptr<const ::whiteout::models::wem::BakeRun>> bakeRuns;
    /// As `MdxExportOptions::clips`.
    std::vector<ClipPick> clips;

    template <class V>
    void reflect(V& v) {
        v.field("binary", binary);
        v.field("textures", textures);
        v.field("bakePhysics", bakePhysics);
        v.field("clothDetail", clothDetail);
    }
};

/// A clip time to pose a skeleton-less export at, by the clip's name: what the
/// viewer plays and what the staged document holds agree on names, not indices.
struct ExportPose {
    std::string clip;
    f32 seconds = 0.0f;
    /// The world clock the model's global loops read; negative leaves them at
    /// rest. Only the print export reads it so far.
    f32 worldSeconds = -1.0f;
    /// The global loops the viewer's user switched off, by clip name.
    std::vector<std::string> silencedGlobals;

    template <class V>
    void reflect(V& v) {
        v.field("clip", clip);
        v.field("seconds", seconds);
        v.field("worldSeconds", worldSeconds);
        v.field("silencedGlobals", silencedGlobals);
    }
};

/// Out to Wavefront OBJ + MTL (`--export-obj`, FBX_OBJ_DESIGN).
struct ObjExportOptions {
    /// Write the textures beside the files, re-encoded as PNG.
    bool textures = true;
    ::whiteout::models::wem::AxisPreset axes = ::whiteout::models::wem::AxisPreset::YUp;
    /// OBJ declares no unit, so a reader takes the numbers in its own: metres
    /// for Blender, which is also what an OBJ is read as here.
    ::whiteout::models::wem::LengthUnit units = ::whiteout::models::wem::LengthUnit::Metre;
    /// Cut polygons into the triangles the model draws.
    bool triangulate = false;
    /// `Pr`/`Pm` and their maps for a metal/rough surface.
    bool pbrExtension = true;
    /// The geometry posed at a clip time instead of at bind.
    std::optional<ExportPose> pose;
    /// As `MdxExportOptions::bakePhysics` — matters only for a posed export.
    bool bakePhysics = false;
    std::vector<std::shared_ptr<const ::whiteout::models::wem::BakeRun>> bakeRuns;

    template <class V>
    void reflect(V& v) {
        v.field("textures", textures);
        v.field("axes", axes);
        v.field("units", units);
        v.field("triangulate", triangulate);
        v.field("pbrExtension", pbrExtension);
        v.optional("pose", pose);
        v.field("bakePhysics", bakePhysics);
    }
};

/// Who the print is for: fills the minimum wall and ticks the files
/// (PRINT_EXPORT_DESIGN §10). Both stay the user's to change.
enum class PrintFor : u8 { Any, Filament, Resin, Powder, Colour, Count };
/// How the surface is made a solid (§9).
enum class PrintSolid : u8 { Shells, Remesh, Count };
/// How colour reaches the file (§11).
enum class PrintDelivery : u8 { Texture, VertexColours, Filaments, Bodies, None, Count };
enum class PrintBase : u8 { None, Round, Square, Count };
/// An open part's rule (§9 step 6), as the Parts tab sets it.
enum class PrintOpenRule : u8 { Auto, Fill, Thicken, Count };

inline const char* ToString(PrintFor value) {
    constexpr const char* kNames[] = {"any", "filament", "resin", "powder", "colour"};
    return value < PrintFor::Count ? kNames[static_cast<u8>(value)] : "?";
}
inline const char* ToString(PrintSolid value) {
    constexpr const char* kNames[] = {"shells", "remesh"};
    return value < PrintSolid::Count ? kNames[static_cast<u8>(value)] : "?";
}
inline const char* ToString(PrintDelivery value) {
    constexpr const char* kNames[] = {"texture", "vertex", "filaments", "bodies", "none"};
    return value < PrintDelivery::Count ? kNames[static_cast<u8>(value)] : "?";
}
inline const char* ToString(PrintBase value) {
    constexpr const char* kNames[] = {"none", "round", "square"};
    return value < PrintBase::Count ? kNames[static_cast<u8>(value)] : "?";
}
inline const char* ToString(PrintOpenRule value) {
    constexpr const char* kNames[] = {"auto", "fill", "thicken"};
    return value < PrintOpenRule::Count ? kNames[static_cast<u8>(value)] : "?";
}

/// The files one print export writes, sharing the saved file's name (§13).
struct PrintFiles {
    bool threeMf = true;
    bool stl = true;
    bool glb = false;
    bool obj = false; ///< `.obj`, `.mtl` and `.png` in one ZIP.
    bool ply = false;

    template <class V>
    void reflect(V& v) {
        v.field("threeMf", threeMf);
        v.field("stl", stl);
        v.field("glb", glb);
        v.field("obj", obj);
        v.field("ply", ply);
    }
};

/// One section's pick in the Parts tab: whether it prints, and how an open
/// part closes. Keyed by where it is, not by name.
struct PrintPartPick {
    u32 model = 0;
    u32 mesh = 0;
    u32 section = 0;
    bool prints = true;
    PrintOpenRule rule = PrintOpenRule::Auto;
    /// 0 for the model on screen; from 1, the models hung on it, in the
    /// report's order.
    u32 actor = 0;

    template <class V>
    void reflect(V& v) {
        v.field("model", model);
        v.field("mesh", mesh);
        v.field("section", section);
        v.field("prints", prints);
        v.field("rule", rule);
        v.field("actor", actor);
    }
};

/// Out to a 3D printer (`--export-3mf`, `--export-stl`, PRINT_EXPORT_DESIGN).
struct PrintExportOptions {
    PrintFor preset = PrintFor::Any;
    /// The pose: a clip time, else the bind pose.
    std::optional<ExportPose> pose;
    /// The printed parts' height, in millimetres; the scale follows.
    f32 heightMm = 100.0f;
    PrintSolid solid = PrintSolid::Shells;
    bool unite = true;
    f32 wallMm = 1.0f;
    PrintBase base = PrintBase::None;
    PrintDelivery colour = PrintDelivery::Texture;
    /// Texture delivery: the atlas's side, in texels.
    u32 atlasSize = 2048;
    /// The Emissive channel added, so eyes and runes print lit.
    bool glowAsColour = true;
    /// A map object printed as it is lit: its vertex colour, the interior's
    /// baked light, multiplies like a tint.
    bool printLitBuildings = false;
    /// Roughness and metalness as 3MF display properties.
    bool displayMaps = true;
    /// Filaments delivery: how many, and the user's own colours when given (`#RRGGBB`).
    u32 filaments = 4;
    std::vector<std::string> filamentColours;
    /// The team colour's faces take a filament of their own.
    bool teamFilament = false;
    /// PrusaSlicer's and Bambu Studio's `paint_color` beside the base materials.
    bool slicerPaint = false;
    /// Vertex-colour delivery: no edge longer than this where the colour varies.
    f32 colourDetailMm = 0.4f;
    /// Remesh: the cell, in millimetres; 0 is the longest side / 512.
    f32 detailMm = 0.0f;
    /// Remesh: the level moved outward by this much.
    f32 thickenMm = 0.0f;
    /// Cut-outs follow the coverage exactly instead of smoothed to the wall.
    bool exactOutline = false;
    PrintFiles files;
    /// The sections the user ticked off or on against the default rule, and
    /// their open-part rule.
    std::vector<PrintPartPick> parts;
    /// As `MdxExportOptions::bakePhysics` -- matters only for a posed export.
    bool bakePhysics = false;
    std::vector<std::shared_ptr<const ::whiteout::models::wem::BakeRun>> bakeRuns;

    template <class V>
    void reflect(V& v) {
        v.field("preset", preset);
        v.optional("pose", pose);
        v.field("heightMm", heightMm);
        v.field("solid", solid);
        v.field("unite", unite);
        v.field("wallMm", wallMm);
        v.field("base", base);
        v.field("colour", colour);
        v.field("atlasSize", atlasSize);
        v.field("glowAsColour", glowAsColour);
        v.field("printLitBuildings", printLitBuildings);
        v.field("displayMaps", displayMaps);
        v.field("filaments", filaments);
        v.field("filamentColours", filamentColours);
        v.field("teamFilament", teamFilament);
        v.field("slicerPaint", slicerPaint);
        v.field("colourDetailMm", colourDetailMm);
        v.field("detailMm", detailMm);
        v.field("thickenMm", thickenMm);
        v.field("exactOutline", exactOutline);
        v.field("files", files);
        v.field("parts", parts);
        v.field("bakePhysics", bakePhysics);
    }
};

/// What a *For* preset sets: the wall and the files (§10's table).
inline void ApplyPrintPreset(PrintExportOptions& options, PrintFor preset) {
    options.preset = preset;
    options.files = PrintFiles{};
    switch (preset) {
    case PrintFor::Any:
    case PrintFor::Count:
        options.wallMm = 1.0f;
        break;
    case PrintFor::Filament:
        options.wallMm = 1.2f;
        options.files.glb = options.colour != PrintDelivery::None;
        break;
    case PrintFor::Resin:
        options.wallMm = 0.6f;
        break;
    case PrintFor::Powder:
        options.wallMm = 1.0f;
        break;
    case PrintFor::Colour:
        options.wallMm = 2.0f;
        options.files.stl = false;
        options.files.obj = true;
        break;
    }
}

/// Out to Autodesk FBX (`--export-fbx`, FBX_OBJ_DESIGN). Every clip is a take
/// of one file unless `splitClips` asks for a file each.
struct FbxExportOptions {
    /// Write the textures, re-encoded as PNG: beside the file, or inside it.
    bool textures = true;
    /// The PNGs go into the file (`Video.Content`) instead of beside it.
    bool embedMedia = false;
    ::whiteout::models::wem::AxisPreset axes = ::whiteout::models::wem::AxisPreset::YUp;
    /// The unit the file declares and its numbers are in. Readers that honour
    /// the declaration land at one size whichever it is.
    ::whiteout::models::wem::LengthUnit units = ::whiteout::models::wem::LengthUnit::Centimetre;
    /// One `<stem>_<clip>.fbx` per clip.
    bool splitClips = false;
    /// The animation bake's samples per second.
    f32 frameRate = 30.0f;
    /// Cut polygons into the triangles the model draws.
    bool triangulate = false;
    /// 7400 reads everywhere; 7500 has 64-bit offsets.
    u32 version = 7400;
    /// As `MdxExportOptions::bakePhysics`.
    bool bakePhysics = false;
    /// As `MdxExportOptions::clothDetail`.
    ::whiteout::models::wem::ClothDetail clothDetail = ::whiteout::models::wem::ClothDetail::Medium;
    std::vector<std::shared_ptr<const ::whiteout::models::wem::BakeRun>> bakeRuns;
    /// As `MdxExportOptions::clips`.
    std::vector<ClipPick> clips;

    template <class V>
    void reflect(V& v) {
        v.field("textures", textures);
        v.field("embedMedia", embedMedia);
        v.field("axes", axes);
        v.field("units", units);
        v.field("splitClips", splitClips);
        v.field("frameRate", frameRate);
        v.field("triangulate", triangulate);
        v.field("version", version);
        v.field("bakePhysics", bakePhysics);
        v.field("clothDetail", clothDetail);
    }
};

/// A `.m3` written back in its own format (`--save-m3`). Everything off, like
/// the dialog, so the plain save writes the model as it stands.
struct M3SaveOptions {
    /// Fold the attached `.m3a` files into the model's own animation chunks.
    bool mergeAnimations = false;
    /// Retarget a Heroes model so StarCraft II loads it (MODL v29, MADD reversed).
    bool convertToSc2 = false;
    /// Copy the textures the layers reference beside it.
    bool textures = false;

    template <class V>
    void reflect(V& v) {
        v.field("mergeAnimations", mergeAnimations);
        v.field("convertToSc2", convertToSc2);
        v.field("textures", textures);
    }
};

} // namespace whiteout::flakes

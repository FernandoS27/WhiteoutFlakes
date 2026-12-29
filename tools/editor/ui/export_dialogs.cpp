#include "ui/export_dialogs.h"

#include "app/storage_explorer_host.h"
#include "app/viewer_app.h"
#include "documents/document_manager.h"
#include "documents/model_formats.h"
#include "edit/edit_document.h"
#include "edit/edit_scope.h"
#include "edit/edit_session.h"
#include "edit/facefx_edit.h"
#include "edit/mesh_edits.h"
#include "export/export_texture_set.h"
#include "export/lod_simplify.h"
#include "export/mdx_export.h"
#include "export/mdx_save.h"
#include "export/model_export_service.h"
#include "features/face_files.h"
#include "features/game_features.h"
#include "io/load_task.h"
#include "io/wem/wem_import.h"
#include "localization.h"
#include "number_fields.h"
#include "settings_ini.h"
#include "string_util.h"
#include "ui/length_units.h"
#include "ui/print_dialog.h"
#include "ui/save_target.h"
#include "ui/text_layout.h"
#include "ui/ui_context.h"
#include "ui/ui_metrics.h"
#include "ui/widgets.h"
#include "whiteout/flakes/util/path_utf8.h"

#include <imgui.h>
#include <imgui_stdlib.h>
#include <nfd.hpp>
#include "storage_explorer.h"

#include <algorithm>
#include <array>
#include <cfloat>
#include <cstdio>
#include <cmath>
#include <fstream>
#include <iterator>
#include <type_traits>
#include <vector>
#include <whiteout/models/m3/structures.h>
#include <whiteout/models/wem/converters.h>
#include <whiteout/models/wem/physics/bake.h>

namespace whiteout::flakes {

namespace wem = ::whiteout::models::wem;

namespace {

// A fixed name for `--ui-shot`: the dialogs show only the target's file name.
constexpr const char* kShotTarget = "ui-shot/out";

std::string LowerExtension(const std::filesystem::path& path) {
    return tools::ToLowerAscii(io::PathToUtf8(path.extension()));
}

/// The key reduction every model export offers, off by default: the written
/// copy's keys only (EDIT_MODE_KEY_OPTIMIZE_DESIGN.md §5.2).
void ReduceKeysRow(bool& on, f32& percent) {
    ImGui::Separator();
    ImGui::Checkbox(i18n::tr("dialog.export.reduce_keys"), &on);
    if (ImGui::IsItemHovered(ImGuiHoveredFlags_AllowWhenDisabled))
        ImGui::SetTooltip("%s", i18n::tr("dialog.export.reduce_keys.tip"));
    ImGui::SameLine();
    ImGui::BeginDisabled(!on);
    ImGui::SetNextItemWidth(ImGui::GetFontSize() * 7.0f);
    ui::SliderFloat("##reduceKeys", &percent, 0.01f, 2.0f, "%.3f%%",
                    ImGuiSliderFlags_Logarithmic | ImGuiSliderFlags_AlwaysClamp);
    ImGui::EndDisabled();
}

/// The sizes *Largest texture* offers, in pixels a side.
constexpr u32 kTextureSizes[] = {512, 1024, 2048, 4096};

/// *Largest texture*: of the maps an export makes from a metallic-roughness
/// model's (`EncodePbrSurfaces`).
void TextureSizeRow(i32& size) {
    const auto label = [](u32 pixels) { return std::to_string(pixels) + " \xC3\x97 " + std::to_string(pixels); };
    size = std::clamp(size, 0, static_cast<i32>(std::size(kTextureSizes)) - 1);
    ImGui::SetNextItemWidth(ui::kTextureFormatComboWidth);
    if (ImGui::BeginCombo(i18n::tr("dialog.export.texture_size"), label(kTextureSizes[size]).c_str())) {
        for (i32 s = 0; s < static_cast<i32>(std::size(kTextureSizes)); ++s)
            if (ImGui::Selectable(label(kTextureSizes[s]).c_str(), s == size))
                size = s;
        ImGui::EndCombo();
    }
    if (ImGui::IsItemHovered(ImGuiHoveredFlags_AllowWhenDisabled))
        ImGui::SetTooltip("%s", i18n::tr("dialog.export.texture_size.tip"));
}

u32 TextureSizeOf(i32 size) {
    return kTextureSizes[std::clamp(size, 0, static_cast<i32>(std::size(kTextureSizes)) - 1)];
}

/// In place of the physics rows for a model whose clips are sampled: Warcraft
/// III runs no physics, and StarCraft II none of theirs.
void SampledPhysicsNote(u32 bakeable) {
    if (bakeable == 0)
        return;
    ImGui::Separator();
    ImGui::TextDisabled("%s", i18n::tr("dialog.export.physics_baked"));
}

/// The tier the row picked, remembered for the next export; the default
/// where the model has no cloth to show it for.
wem::ClothDetail ClothDetailOf(u32 cloths, i32 detail) {
    if (cloths == 0)
        return wem::ClothDetail::Medium;
    detail = std::clamp(detail, 0, static_cast<i32>(wem::ClothDetail::Full));
    SaveExportClothDetail(detail);
    return static_cast<wem::ClothDetail>(detail);
}

/// *Reduce bones* (BONE_REDUCTION_RESEARCH.md §7.3): the written copy's bones
/// as the Workshop's Reduce Bones takes them, off unless asked.
void ReduceBonesRow(i32& tier) {
    const char* tiers[] = {i18n::tr("dialog.export.reduce_bones.off"), i18n::tr("bonereduce.quality.low"),
                           i18n::tr("bonereduce.quality.medium"), i18n::tr("bonereduce.quality.high"),
                           i18n::tr("bonereduce.quality.ultra")};
    ImGui::SetNextItemWidth(ImGui::GetFontSize() * 9.0f);
    ImGui::Combo(i18n::tr("dialog.export.reduce_bones"), &tier, tiers, IM_ARRAYSIZE(tiers));
    if (ImGui::IsItemHovered())
        ImGui::SetTooltip("%s", i18n::tr("dialog.export.reduce_bones.tip"));
}

/// The tier the row picked, remembered for the next export.
std::optional<u32> ReduceBonesTier(i32 tier) {
    tier = std::clamp(tier, 0, 4);
    SaveExportReduceBones(tier);
    return tier > 0 ? std::optional<u32>(static_cast<u32>(tier - 1)) : std::nullopt;
}

std::optional<f32> ReduceKeysPercent(bool on, f32 percent) {
    return on ? std::optional<f32>(percent) : std::nullopt;
}

/// *Bake physics in N clips* (EDIT_MODE_PHYSICS_BAKE_DESIGN.md §8.6): shown
/// while the physics acts in some.
void BakePhysicsRow(u32 bakeable, bool& on) {
    if (bakeable == 0)
        return;
    ImGui::Separator();
    char label[128];
    std::snprintf(label, sizeof(label), i18n::tr("dialog.export.bake_physics"), static_cast<unsigned>(bakeable));
    ImGui::Checkbox((std::string(label) + "###bakephysics").c_str(), &on);
    if (ImGui::IsItemHovered())
        ImGui::SetTooltip("%s", i18n::tr("dialog.export.bake_physics.tip"));
}

/// *Cloth detail* (BONE_REDUCTION_RESEARCH.md §7.4): shown while the model
/// carries a cloth the file gets as bones.
void ClothDetailRow(u32 cloths, i32& detail) {
    if (cloths == 0)
        return;
    const char* tiers[] = {i18n::tr("dialog.export.cloth_detail.low"), i18n::tr("dialog.export.cloth_detail.medium"),
                           i18n::tr("dialog.export.cloth_detail.high"), i18n::tr("dialog.export.cloth_detail.ultra"),
                           i18n::tr("dialog.export.cloth_detail.full")};
    ImGui::SetNextItemWidth(ImGui::GetFontSize() * 9.0f);
    ImGui::Combo(i18n::tr("dialog.export.cloth_detail"), &detail, tiers, IM_ARRAYSIZE(tiers));
    if (ImGui::IsItemHovered())
        ImGui::SetTooltip("%s", i18n::tr("dialog.export.cloth_detail.tip"));
}

/// The unit the numbers are written in (FBX_OBJ_DESIGN §16), @p units indexing
/// `wem::kLengthUnits`; @p tip says what a reader makes of it.
void UnitsRow(i32& units, const char* tip) {
    const char* names[wem::kLengthUnits.size()];
    for (usize i = 0; i < wem::kLengthUnits.size(); ++i)
        names[i] = i18n::tr(ui::LengthUnitKey(wem::kLengthUnits[i]));
    ImGui::SetNextItemWidth(ImGui::GetFontSize() * 9.0f);
    ImGui::Combo(i18n::tr("dialog.units"), &units, names, static_cast<int>(wem::kLengthUnits.size()));
    if (ImGui::IsItemHovered())
        ImGui::SetTooltip("%s", i18n::tr(tip));
}

/// *Write the face as …* (FACE_PLAYER_DESIGN.md §12): shown while the model
/// has a face, @p file; @p refusal says why this export cannot carry it.
void FaceRow(const std::string& file, bool& on, const char* refusal, const char* tip) {
    if (file.empty())
        return;
    ImGui::Separator();
    char label[256];
    std::snprintf(label, sizeof(label), i18n::tr("dialog.export.face"), file.c_str());
    bool shown = on && refusal == nullptr;
    ImGui::BeginDisabled(refusal != nullptr);
    if (ImGui::Checkbox((std::string(label) + "###writeface").c_str(), &shown))
        on = shown;
    ImGui::EndDisabled();
    if (ImGui::IsItemHovered(ImGuiHoveredFlags_AllowWhenDisabled))
        ImGui::SetTooltip("%s", i18n::tr(refusal ? refusal : tip));
}

/// What an export does once it wrote the model: @p face written beside it,
/// fitted to what the file holds. Nothing without a face.
std::function<void(const ExportOutcome&, bool)> FaceAfter(std::shared_ptr<const ModelFace> face,
                                                         std::filesystem::path model, std::string subfolder) {
    if (!face)
        return {};
    return [face = std::move(face), model = std::move(model), subfolder = std::move(subfolder)](
               const ExportOutcome& outcome, bool cancelled) {
        if (!cancelled && outcome.ok)
            LogOutcome("Export face", WriteGameFace(*face, model, subfolder));
    };
}

wem::LengthUnit UnitAt(i32 units) {
    return units >= 0 && units < static_cast<i32>(wem::kLengthUnits.size()) ? wem::kLengthUnits[static_cast<usize>(units)]
                                                                             : wem::LengthUnit::Centimetre;
}

constexpr usize kExportStages = static_cast<usize>(io::ExportStage::Writing) + 1;

const char* StageKey(io::ExportStage stage) {
    switch (stage) {
    case io::ExportStage::Converting:
        return "dialog.export.stage.converting";
    case io::ExportStage::BakingTextures:
        return "dialog.export.stage.bake_textures";
    case io::ExportStage::BakingPhysics:
        return "dialog.export.stage.bake_physics";
    case io::ExportStage::ReducingKeys:
        return "dialog.export.stage.reduce_keys";
    case io::ExportStage::Preparing:
        return "dialog.export.stage.preparing";
    case io::ExportStage::UnitingParts:
        return "dialog.export.stage.unite_parts";
    case io::ExportStage::WritingTextures:
        return "dialog.export.stage.textures";
    case io::ExportStage::Writing:
        return "dialog.export.stage.writing";
    }
    return "dialog.export.stage.preparing";
}

const char* KindKey(ClipKind kind) {
    switch (kind) {
    case ClipKind::Basic:
        return "dialog.export.clips.kind.basic";
    case ClipKind::Cinematic:
        return "dialog.export.clips.kind.cinematic";
    case ClipKind::Other:
        return "dialog.export.clips.kind.other";
    }
    return "dialog.export.clips.kind.other";
}

/// Whether @p text holds @p needle, either case (ASCII; the names are).
bool HoldsFolded(const std::string& text, const std::string& needle) {
    return needle.empty() || tools::ToLowerAscii(text).find(needle) != std::string::npos;
}

/// Which model @p clips are: its path and every clip's name, so a renamed or
/// added clip starts the picks over.
std::string ClipSource(const std::filesystem::path& model, const wem::Document& clips) {
    std::string source = io::PathToUtf8(model);
    for (const wem::Clip& clip : clips.clips)
        source += '\n' + clip.name;
    return source;
}

/// The rows @p each hands out (`ExportDialogs::KeptRows`) set to what Settings
/// kept of them, each within its [@p low, @p high]; unset, as they are.
template <class Each>
void RecallRows(Each&& each) {
    std::vector<ExportRow> rows;
    each([&](const char* key, auto& field, f64, f64) { rows.push_back({key, static_cast<f64>(field)}); });
    LoadExportRows(rows);
    usize i = 0;
    each([&](const char*, auto& field, f64 low, f64 high) {
        using Field = std::remove_reference_t<decltype(field)>;
        const f64 value = std::clamp(rows[i++].value, low, high);
        if constexpr (std::is_same_v<Field, bool>)
            field = value != 0;
        else if constexpr (std::is_integral_v<Field>)
            field = static_cast<Field>(std::lround(value));
        else
            field = static_cast<Field>(value);
    });
}

/// The rows @p each hands out, written to Settings.
template <class Each>
void RememberRows(Each&& each) {
    std::vector<ExportRow> rows;
    each([&](const char* key, const auto& field, f64, f64) { rows.push_back({key, static_cast<f64>(field)}); });
    SaveExportRows(rows);
}

} // namespace

ExportDialogs::ExportDialogs(UiContext& ctx)
    : ctx_(ctx), print_(std::make_unique<PrintDialog>(
                     ctx, [this](std::string operation, const std::filesystem::path& target, ExportRun run) {
                         RunExport(std::move(operation), "dialog.export.progress", target, std::move(run));
                     })) {}

ExportDialogs::~ExportDialogs() = default;

template <class Choices, class Row>
void ExportDialogs::KeptRows(Choices& o, Row&& row) {
    using C = std::remove_const_t<Choices>;
    // A row the three Warcraft III writers share keeps one key; a sampled
    // model's, which starts on, another.
    const auto reduceKeys = [&](auto& c) {
        bool sampled = false;
        if constexpr (requires { c.sampled; })
            sampled = c.sampled;
        row(sampled ? "SampledReduceKeys" : "ReduceKeys", c.reduceKeys, 0, 1);
        row(sampled ? "SampledReduceKeysPercent" : "ReduceKeysPercent", c.reducePercent, 0.01, 2.0);
    };
    const f64 largest = static_cast<f64>(std::size(kTextureSizes) - 1);
    if constexpr (std::is_same_v<C, SaveAsChoices>) {
        row("MdlDialect", o.dialect, 0, 1);
        row("SaveAsTextures", o.textures, 0, 1);
        row("SaveAsTextureFormat", o.textureFormat, 0, static_cast<f64>(std::size(kSaveAsTextureFormats) - 1));
        reduceKeys(o);
    } else if constexpr (std::is_same_v<C, WemFaceChoices>) {
        row("WemFace", o.saveFace, 0, 1);
    } else if constexpr (std::is_same_v<C, MdxChoices>) {
        row("MdlDialect", o.dialect, 0, 1);
        row("MdxTextures", o.textures, 0, 1);
        row("MdxTextureSize", o.textureSize, 0, largest);
        row("MdxEffectCards", o.effectCards, 0, 3);
        row("MdxFlipbookRate", o.flipbookRate, 0, 2);
        row("MdxBakeQuality", o.bakeQuality, 0, 1);
        // A game's own keys: the games start from different defaults, and an
        // export of one, or of a model without the rows, says nothing of another.
        if (o.wow || o.d3 || o.sc2) {
            row(o.wow ? "WowMdxParticles" : o.d3 ? "D3MdxParticles" : "Sc2MdxParticles", o.particles, 0, 1);
            row(o.wow ? "WowMdxOneEffectFile" : o.d3 ? "D3MdxOneEffectFile" : "Sc2MdxOneEffectFile", o.oneEffectFile,
                0, 1);
            row("MdxKeepEffectSources", o.keepEffectSources, 0, 1);
        }
        // No face says nothing of the row either.
        if (!o.faceFile.empty())
            row(!o.addsFace ? "MdxFace" : o.sc2 ? "Sc2MdxAddFace" : "MdxAddFace", o.writeFace, 0, 1);
        row("MdxBakePhysics", o.bakePhysics, 0, 1);
        const auto lods = [&](const char* key, auto& field, auto model, f64 low) {
            if (!o.lodOwn || field != model)
                row(key, field, low, 1);
        };
        lods("MdxLods", o.lodGenerate, o.lodModel.generate, 0);
        lods("MdxLod1Ratio", o.lodRatios[0], o.lodModel.ratios[0], 0.01);
        lods("MdxLod2Ratio", o.lodRatios[1], o.lodModel.ratios[1], 0.01);
        lods("MdxLod3Ratio", o.lodRatios[2], o.lodModel.ratios[2], 0.01);
        lods("MdxLodLockBorders", o.lodLockBorders, o.lodModel.lockBorders, 0);
        reduceKeys(o);
    } else if constexpr (std::is_same_v<C, M3Choices>) {
        row("M3Textures", o.textures, 0, 1);
        row("M3TextureSize", o.textureSize, 0, largest);
        row("M3GameReflections", o.reflections, 0, 1);
        row("M3ExactPasses", o.exactPasses, 0, 1);
        row("M3SharpenTeamKey", o.sharpenTeamKey, 0, 1);
        row("M3War3ModTextures", o.war3ModTextures, 0, 1);
        row("M3PopcornFx", o.convertCornEffects, 0, 1);
        row("M3ChildModels", o.childModels, 0, 3);
        row("M3EventObjects", o.eventObjects, 0, 2);
        row("M3Face", o.writeFace, 0, 1);
        reduceKeys(o);
    } else if constexpr (std::is_same_v<C, M3aChoices>) {
        row("M3aGlobalLoops", o.globalLoops, 0, 1);
        reduceKeys(o);
    } else if constexpr (std::is_same_v<C, GltfChoices>) {
        row("GltfTextures", o.textures, 0, 1);
    } else if constexpr (std::is_same_v<C, ObjChoices>) {
        row("ObjTextures", o.textures, 0, 1);
        row("ObjAxes", o.axes, 0, 2);
        row("ObjUnits", o.units, 0, static_cast<f64>(wem::kLengthUnits.size() - 1));
        row("ObjTriangulate", o.triangulate, 0, 1);
        row("ObjPbrExtension", o.pbrExtension, 0, 1);
    } else if constexpr (std::is_same_v<C, FbxChoices>) {
        row("FbxTextures", o.textures, 0, 1);
        row("FbxEmbedMedia", o.embedMedia, 0, 1);
        row("FbxAxes", o.axes, 0, 2);
        row("FbxUnits", o.units, 0, static_cast<f64>(wem::kLengthUnits.size() - 1));
        row("FbxClips", o.clips, 0, 1);
        row("FbxFrameRate", o.frameRate, 0, 2);
        row("FbxTriangulate", o.triangulate, 0, 1);
    } else {
        static_assert(sizeof(C) == 0, "a modal with no kept rows");
    }
}

// ---- Save As ------------------------------------------------------------------
//
// The output format is locked to the source's: a PopcornFX effect can only be
// re-saved as the same effect, a StarCraft II model goes back out as `.m3`, a
// parsed Warcraft III model writes as MDX or MDL, and a WEM model — the edit
// buffer, or a `.wem` tab — as `.wem`. Asked of the source rather than the
// extension, for the menu gate's reason.
//
// A WEM model offers `.wem` alone because it is the one format that holds all
// of it: every profile, and the names MDX has no field for. A `.mdx` states
// one profile and one generation of it, which is an export (Export ▸ MDX),
// and one that asks which.
//
// Every write of the buffer, here and under Export, recomputes the extents
// first (`EditService::PrepareExport`), once there is a file to write: a file
// never carries a box from before the edits it holds.

void ExportDialogs::SaveAs() {
    ViewerApp& app = ctx_.app;
    // The picture must not be behind the edit buffer when a file is written
    // from either of them (EDIT_MODE_DESIGN.md §10).
    app.Edit().SyncIfStale();
    const ModelCapabilities caps = app.Exports().Capabilities();
    if (caps.saveWem) {
        const nfdu8filteritem_t filter[] = {{"WEM model", "wem"}};
        const std::filesystem::path target = ui::PickSaveTarget(ctx_.app, filter);
        if (!target.empty())
            WriteWemAsking(target, true, true);
        return;
    }
    if (caps.saveM3) {
        SaveM3();
        return;
    }

    const std::filesystem::path& source = app.Documents().ActiveState().modelPath;
    if (IsModelKind(source, ModelKind::Effect)) {
        // Copied byte for byte, so the output keeps the source's extension.
        const std::string extension = LowerExtension(source).substr(1);
        const nfdu8filteritem_t filter[] = {{"PopcornFX effect", extension.c_str()}};
        const std::filesystem::path target = ui::PickSaveTarget(ctx_.app, filter);
        if (!target.empty())
            app.Exports().SaveEffect(io::PathToUtf8(target));
        return;
    }

    // Two filter entries rather than "mdx,mdl", so NFD appends the extension of
    // whichever the user picks — which is then how binary vs text is decided.
    const nfdu8filteritem_t filter[] = {{"MDX model (binary)", "mdx"}, {"MDL model (text)", "mdl"}};
    const std::filesystem::path target = ui::PickSaveTarget(ctx_.app, filter);
    if (target.empty())
        return;
    saveAs_.Values().mdl = LowerExtension(target) == ".mdl";
    saveAs_.Values().classic = caps.saveAsMdxClassic;
    RecallRows([&](auto&& row) { KeptRows(saveAs_.Values(), row); });
    saveAs_.Open(target);
}

// Save is Edit Mode's alone: a Preview document has nothing written since it
// was opened. It writes where the buffer came from or last went, and asks the
// first time there is no such `.wem` — an `.mdx` holds one generation of one
// profile, so writing the buffer back over it would be the lossy export.
bool ExportDialogs::Save(bool ask) {
    const edit::EditSession* session = ctx_.app.Edit().Session();
    if (!session)
        return false;
    std::filesystem::path target = session->SavePath();
    if (target.empty()) {
        const nfdu8filteritem_t filter[] = {{"WEM model", "wem"}};
        target = ui::PickSaveTarget(ctx_.app, filter);
        if (target.empty())
            return false;
    }
    // The face is asked about once a model: Save then does as answered.
    return WriteWemAsking(target, true, ask && faceAskedSession_ != session->Serial());
}

bool ExportDialogs::WriteWemAsking(const std::filesystem::path& target, bool buffer, bool ask) {
    std::optional<ModelFace> face = ActiveModelFace(ctx_.app);
    if (!face)
        return WriteWemFace(target, buffer, nullptr);
    WemFaceChoices& o = wemFace_.Values();
    RecallRows([&](auto&& row) { KeptRows(o, row); });
    if (!ask)
        return WriteWemFace(target, buffer, o.saveFace ? &*face : nullptr);
    o.label = face->label;
    o.file = io::PathToUtf8(target.stem()) + ".wfd";
    o.buffer = buffer;
    face_ = std::make_shared<const ModelFace>(std::move(*face));
    wemFace_.Open(target);
    return false;
}

bool ExportDialogs::WriteWemFace(const std::filesystem::path& target, bool buffer, const ModelFace* face) {
    ViewerApp& app = ctx_.app;
    std::string actor;
    if (face) {
        const std::string stem = io::PathToUtf8(target.stem());
        bool refitted = false;
        const ExportOutcome saved = SaveFaceWfd(app, *face, target.parent_path(), stem, &refitted);
        LogOutcome("Save face", saved);
        if (saved.ok)
            actor = stem + ".wfd";
        // The buffer names it, one undo step, and so the file written from it.
        edit::EditSession* session = app.Edit().Session();
        if (saved.ok && buffer && session) {
            if (refitted || tools::ToLowerAscii(face->nodePath) != tools::ToLowerAscii(actor))
                edit::PointFaceFxAt(*session, actor, i18n::tr("dialog.wem_face.step"));
            actor.clear();
        }
    }
    if (buffer)
        return WriteWem(target, actor);
    app.Edit().PrepareExport();
    const ExportOutcome outcome = app.Exports().ExportWem(target, actor);
    LogOutcome("Export WEM", outcome);
    return outcome.ok;
}

// Save and Save As, but not Export ▸ WEM: an export is a copy, and the next
// Save still goes where it went before.
bool ExportDialogs::WriteWem(const std::filesystem::path& target, std::string_view faceActor) {
    ViewerApp& app = ctx_.app;
    app.Edit().PrepareExport();
    const ExportOutcome outcome = app.Exports().ExportWem(target, faceActor);
    LogOutcome("Save WEM", outcome);
    if (outcome.ok)
        app.Edit().MarkSaved(target);
    else
        app.Edit().ReportSaveFailed(outcome.error);
    return outcome.ok;
}

// Not a branch of Save As MDX: that writes Warcraft III, and this shares neither
// its writer nor one of its options. What it shares is the menu item, because
// from the user's side both are "write this model back in its own format". See
// m3_save.h.
void ExportDialogs::SaveM3() {
    const nfdu8filteritem_t filter[] = {{"StarCraft II model", "m3"}};
    const std::filesystem::path target = ui::PickSaveTarget(ctx_.app, filter);
    if (target.empty())
        return;
    m3Save_.Open(target);
    m3SaveError_.clear();
}

// ---- Export -------------------------------------------------------------------

void ExportDialogs::ExportWem() {
    const nfdu8filteritem_t filter[] = {{"WEM model", "wem"}};
    const std::filesystem::path target = ui::PickSaveTarget(ctx_.app, filter);
    if (target.empty())
        return;
    WriteWemAsking(target, false, true);
}

// Save As writes a Warcraft III model back in its own format. This writes a
// FOREIGN one as Warcraft III, which is the direction WEM exists for, and a WEM
// model as one of its generations — both with choices Save As does not have:
// the generation decides the file version, the material vocabulary and the
// texture container. See mdx_export.h.
void ExportDialogs::ExportMdx() {
    // Two rows, so NFD appends the extension that decides binary or text.
    const nfdu8filteritem_t filter[] = {{"MDX model (binary)", "mdx"}, {"MDL model (text)", "mdl"}};
    std::filesystem::path target = ui::PickSaveTarget(ctx_.app, filter);
    if (target.empty())
        return;
    ctx_.app.Edit().PrepareExport();
    // Before the choices: whose face it is decides whether its row starts on.
    PrepareFace(mdx_.Values().faceFile, target, ".facefx");
    PrepareMdxChoices(mdx_.Values(), LowerExtension(target) == ".mdl");
    PreparePhysicsChoices();
    PrepareClipChoices(mdx_.Values().animations, ClipNaming::Mdx);
    mdx_.Open(std::move(target));
}

void ExportDialogs::PrepareFace(std::string& file, const std::filesystem::path& target, const char* extension) {
    std::optional<ModelFace> face = ActiveModelFace(ctx_.app);
    face_ = face ? std::make_shared<const ModelFace>(std::move(*face)) : nullptr;
    file = face_ ? io::PathToUtf8(target.stem()) + extension : std::string();
}

void ExportDialogs::PreparePhysicsChoices() {
    const wem::Document* held = ctx_.app.Exports().HeldDocument();
    const ExportPhysicsDefaults defaults = LoadExportPhysics();
    const u32 bakeable = ctx_.app.Exports().PhysicsClips();
    u32 baked = 0;
    if (held)
        for (const wem::Clip& clip : held->clips)
            baked += clip.physics && clip.physics->baked ? 1u : 0u;
    mdx_.Values().bakeable = m3_.Values().bakeable = bakeable;
    gltf_.Values().bakeable = bakeable;
    gltf_.Values().bakePhysics = defaults.bakePhysics;
    obj_.Values().bakeable = bakeable;
    obj_.Values().bakePhysics = defaults.bakePhysics;
    fbx_.Values().bakeable = bakeable;
    fbx_.Values().bakePhysics = defaults.bakePhysics;
    m3_.Values().baked = baked;
    m3_.Values().bakedKeys = defaults.m3BakedKeys;
    m3_.Values().softClips = ctx_.app.Exports().SoftClips();
    m3_.Values().bakeSoft = defaults.bakePhysics;
    mdx_.Values().reduceBones = LoadExportReduceBones();
    m3_.Values().reduceBones = mdx_.Values().reduceBones;
    const u32 cloths = ctx_.app.Exports().ClothsAsBones();
    const i32 detail = LoadExportClothDetail();
    mdx_.Values().cloths = cloths;
    mdx_.Values().clothDetail = detail;
    gltf_.Values().cloths = cloths;
    gltf_.Values().clothDetail = detail;
    fbx_.Values().cloths = cloths;
    fbx_.Values().clothDetail = detail;
}

// ---- The Animations tab --------------------------------------------------------
//
// A World of Warcraft model can hold hundreds of animations, most of them
// cinematic. The tab lists every clip the export would write, by the name the
// model gives it and the one the export writes it under, which the user may
// replace; the names come from the passes the export runs, given the clips
// still picked, since a variant's number depends on the others kept.

void ExportDialogs::PrepareClipChoices(ClipChoices& c, ClipNaming naming, bool every) {
    std::optional<ExportClipList> list =
        every ? ctx_.app.Exports().AnimationClips() : ctx_.app.Exports().ExportClips();
    if (!list) {
        c = ClipChoices{};
        return;
    }
    const std::string source = ClipSource(ctx_.app.Documents().ActiveState().modelPath, list->clips);
    c.naming = naming;
    c.stale = true;
    c.showTab = false;
    if (source == c.source) {
        c.clips = std::move(list->clips);
        return;
    }
    c.source = source;
    c.filter.clear();
    c.rows.clear();
    const std::vector<ClipKind> kinds = ClipKindsOf(list->clips);
    for (u32 clip = 0; clip < list->clips.clips.size(); ++clip) {
        const wem::Clip& each = list->clips.clips[clip];
        if (!ListsClip(each))
            continue;
        ClipChoices::Row row;
        row.clip = clip;
        row.kind = kinds[clip];
        row.keep = naming == ClipNaming::Own || clip >= list->starts.size() || list->starts[clip];
        row.physics = clip < list->physics.size() && list->physics[clip];
        c.rows.push_back(std::move(row));
    }
    c.clips = std::move(list->clips);
}

std::vector<ClipPick> ExportDialogs::ClipPicksOf(const ClipChoices& c) {
    std::vector<ClipPick> out;
    for (const ClipChoices::Row& row : c.rows)
        if (!row.keep || !row.name.empty())
            out.push_back(ClipPick{row.clip, row.keep, row.name});
    return out;
}

u32 ExportDialogs::BakeableOf(u32 bakeable, const ClipChoices& c) {
    if (c.rows.empty())
        return bakeable;
    return static_cast<u32>(
        std::count_if(c.rows.begin(), c.rows.end(), [](const ClipChoices::Row& row) { return row.keep && row.physics; }));
}

void ExportDialogs::ClipTabs(ClipChoices& c, const std::function<void()>& rows) {
    if (c.rows.empty()) {
        rows();
        return;
    }
    if (!ImGui::BeginTabBar("##exporttabs"))
        return;
    if (ImGui::BeginTabItem(i18n::tr("dialog.export.tab.options"))) {
        rows();
        ImGui::EndTabItem();
    }
    const usize kept =
        std::count_if(c.rows.begin(), c.rows.end(), [](const ClipChoices::Row& row) { return row.keep; });
    char label[128];
    i18n::Format(label, sizeof(label), "dialog.export.tab.clips", static_cast<unsigned>(kept),
                 static_cast<unsigned>(c.rows.size()));
    const ImGuiTabItemFlags flags = c.showTab ? ImGuiTabItemFlags_SetSelected : ImGuiTabItemFlags_None;
    c.showTab = false;
    if (ImGui::BeginTabItem((std::string(label) + "###clips").c_str(), nullptr, flags)) {
        ClipRows(c);
        ImGui::EndTabItem();
    }
    ImGui::EndTabBar();
}

void ExportDialogs::ClipRows(ClipChoices& c) {
    if (c.stale) {
        std::vector<bool> keep(c.clips.clips.size(), true);
        for (const ClipChoices::Row& row : c.rows)
            keep[row.clip] = row.keep;
        c.named = ExportedClipNames(c.clips, keep, c.naming);
        c.unpicked = ExportedClipNames(c.clips, {}, c.naming);
        c.stale = false;
    }
    const auto pickAll = [&](const auto& keep) {
        for (ClipChoices::Row& row : c.rows)
            row.keep = keep(row);
        c.stale = true;
    };
    if (ImGui::Button(i18n::tr("dialog.export.clips.all")))
        pickAll([](const ClipChoices::Row&) { return true; });
    ImGui::SameLine();
    if (ImGui::Button(i18n::tr("dialog.export.clips.none")))
        pickAll([](const ClipChoices::Row&) { return false; });
    ImGui::SameLine();
    if (ImGui::Button(i18n::tr("dialog.export.clips.basic")))
        pickAll([](const ClipChoices::Row& row) { return row.kind == ClipKind::Basic; });
    if (ImGui::IsItemHovered())
        ImGui::SetTooltip("%s", i18n::tr("dialog.export.clips.basic.tip"));
    ImGui::SameLine();
    if (ImGui::Button(i18n::tr("dialog.export.clips.no_cinematics")))
        pickAll([](const ClipChoices::Row& row) { return row.kind != ClipKind::Cinematic; });
    if (ImGui::IsItemHovered())
        ImGui::SetTooltip("%s", i18n::tr("dialog.export.clips.no_cinematics.tip"));

    // The rows the search leaves, by either name or the kind.
    const std::string needle = tools::ToLowerAscii(c.filter);
    const auto exportedName = [&](const ClipChoices::Row& row) -> const std::string& {
        return !row.name.empty() ? row.name : row.keep ? c.named[row.clip] : c.unpicked[row.clip];
    };
    std::vector<usize> shown;
    for (usize r = 0; r < c.rows.size(); ++r) {
        const ClipChoices::Row& row = c.rows[r];
        if (HoldsFolded(c.clips.clips[row.clip].name, needle) || HoldsFolded(exportedName(row), needle) ||
            HoldsFolded(i18n::tr(KindKey(row.kind)), needle))
            shown.push_back(r);
    }
    ImGui::SetNextItemWidth(ImGui::GetFontSize() * 16.0f);
    ImGui::InputTextWithHint("##clipsearch", i18n::tr("dialog.export.search"), &c.filter);
    ImGui::SameLine();
    if (ImGui::Button(i18n::tr("dialog.export.clips.check_shown"))) {
        for (const usize r : shown)
            c.rows[r].keep = true;
        c.stale = true;
    }
    ImGui::SameLine();
    if (ImGui::Button(i18n::tr("dialog.export.clips.uncheck_shown"))) {
        for (const usize r : shown)
            c.rows[r].keep = false;
        c.stale = true;
    }
    if (!needle.empty()) {
        char line[64];
        std::snprintf(line, sizeof(line), i18n::tr("dialog.export.clips.shown"), static_cast<unsigned>(shown.size()));
        ImGui::SameLine();
        ImGui::TextDisabled("%s", line);
    }

    const ImGuiTableFlags flags = ImGuiTableFlags_ScrollY | ImGuiTableFlags_RowBg | ImGuiTableFlags_BordersInnerV |
                                  ImGuiTableFlags_BordersOuter | ImGuiTableFlags_SizingStretchProp;
    const ImVec2 size(ImGui::GetFontSize() * 42.0f, ImGui::GetTextLineHeightWithSpacing() * 20.0f);
    if (!ImGui::BeginTable("##clips", 5, flags, size))
        return;
    ImGui::TableSetupScrollFreeze(0, 1);
    ImGui::TableSetupColumn("##keep", ImGuiTableColumnFlags_WidthFixed, ImGui::GetFrameHeight());
    ImGui::TableSetupColumn(i18n::tr("dialog.export.clips.name"), ImGuiTableColumnFlags_WidthStretch, 1.0f);
    ImGui::TableSetupColumn(i18n::tr("dialog.export.clips.exported"), ImGuiTableColumnFlags_WidthStretch, 1.3f);
    ImGui::TableSetupColumn(i18n::tr("dialog.export.clips.kind"), ImGuiTableColumnFlags_WidthFixed,
                            ImGui::GetFontSize() * 5.0f);
    ImGui::TableSetupColumn(i18n::tr("dialog.export.clips.length"), ImGuiTableColumnFlags_WidthFixed,
                            ImGui::GetFontSize() * 3.5f);
    ImGui::TableNextRow(ImGuiTableRowFlags_Headers);
    for (i32 column = 0; column < 5; ++column) {
        ImGui::TableSetColumnIndex(column);
        ImGui::TableHeader(ImGui::TableGetColumnName(column));
        if (column == 2 && ImGui::IsItemHovered())
            ImGui::SetTooltip("%s", i18n::tr("dialog.export.clips.exported.tip"));
        if (column == 3 && ImGui::IsItemHovered())
            ImGui::SetTooltip("%s", i18n::tr("dialog.export.clips.kind.tip"));
    }
    ImGuiListClipper clipper;
    clipper.Begin(static_cast<int>(shown.size()));
    while (clipper.Step()) {
        for (int i = clipper.DisplayStart; i < clipper.DisplayEnd; ++i) {
            ClipChoices::Row& row = c.rows[shown[static_cast<usize>(i)]];
            const wem::Clip& clip = c.clips.clips[row.clip];
            ImGui::PushID(static_cast<int>(row.clip));
            ImGui::TableNextRow();
            ImGui::TableNextColumn();
            if (ImGui::Checkbox("##keep", &row.keep))
                c.stale = true;
            ImGui::TableNextColumn();
            ImGui::TextUnformatted(clip.name.c_str());
            ImGui::TableNextColumn();
            ImGui::SetNextItemWidth(-FLT_MIN);
            ImGui::BeginDisabled(!row.keep);
            ImGui::InputTextWithHint("##name", (row.keep ? c.named[row.clip] : c.unpicked[row.clip]).c_str(),
                                     &row.name);
            ImGui::EndDisabled();
            ImGui::TableNextColumn();
            ImGui::TextUnformatted(i18n::tr(KindKey(row.kind)));
            ImGui::TableNextColumn();
            ImGui::Text("%.2f", static_cast<double>(clip.duration));
            ImGui::PopID();
        }
    }
    ImGui::EndTable();
}

// ---- Running a write -----------------------------------------------------------
//
// A conversion that bakes physics or writes a hundred textures takes long
// enough to look like a hang, so it runs on the task thread behind the progress
// modal, each stage named and counted. The conversion's read of the model on
// screen alone comes back to this thread (ExportHooks::onHost).

void ExportDialogs::RunExport(std::string operation, const char* titleKey, const std::filesystem::path& target,
                              ExportRun run, std::function<void(const ExportOutcome& outcome, bool cancelled)> after) {
    struct Job {
        ExportOutcome outcome;
    };
    auto job = std::make_shared<Job>();
    // Read here: the task thread reads no catalog.
    std::array<std::string, kExportStages> stages;
    for (usize s = 0; s < kExportStages; ++s)
        stages[s] = i18n::tr(StageKey(static_cast<io::ExportStage>(s)));
    char title[512];
    std::snprintf(title, sizeof(title), i18n::tr(titleKey), io::PathToUtf8(target.filename()).c_str());
    std::shared_ptr<HostCalls> host = ctx_.app.Exports().Host();
    ctx_.app.Tasks().Run(
        title,
        [job, run = std::move(run), stages, host](io::ProgressMonitor& monitor) {
            // One call at a time, from whichever thread the stage runs on.
            u32 total = 0;
            io::ExportProgress progress;
            progress.stage = [&](io::ExportStage stage, u32 count) {
                total = count;
                monitor.Begin(stages[static_cast<usize>(stage)], count);
            };
            progress.step = [&](u32 done) {
                if (total != 0)
                    monitor.SetProgress(static_cast<f64>(done), static_cast<f64>(total));
            };
            progress.cancelled = [&] { return monitor.Cancelled(); };
            ExportHooks hooks;
            hooks.progress = &progress;
            hooks.onHost = [&](const std::function<void()>& work) {
                return host->Call(work, [&] { return monitor.Cancelled(); });
            };
            job->outcome = run(hooks);
            return io::TaskResult::Ok();
        },
        [job, operation = std::move(operation), after = std::move(after)](const io::TaskOutcome& done) {
            // A stop asked once the file was written leaves it written.
            const bool cancelled = done.cancelled && !job->outcome.ok;
            if (cancelled)
                std::fprintf(stderr, "[viewer] %s: cancelled\n", operation.c_str());
            else
                LogOutcome(operation, job->outcome);
            if (after)
                after(job->outcome, cancelled);
        });
}

// A WEM model is offered both generations, preselected on the one on screen; a
// model converted from another game still goes to Reforged alone (MdxChoices).
void ExportDialogs::PrepareMdxChoices(MdxChoices& o, bool mdl) {
    o.mdl = mdl;
    o.held = ctx_.app.Exports().HeldDocument() != nullptr;
    const ModelCapabilities caps = ctx_.app.Exports().Capabilities();
    o.classic = caps.exportMdxClassic;
    o.wow = caps.exportMdxWow;
    o.cards = caps.exportMdxCards;
    o.d3 = caps.exportMdxD3;
    o.sc2 = caps.exportMdxSc2;
    o.madeMaps = caps.exportMadeMaps;
    o.sampled = o.reduceKeys = caps.exportSampled;
    const DocumentState& state = ctx_.app.Documents().ActiveState();
    const wem::ProfileId shown =
        state.edit ? state.edit->DrawnProfile() : edit::DrawnProfile(state.interchangeProfile);
    o.profile = o.held && shown == wem::ProfileId::Wc3Classic ? 0 : 1;
    o.texturePrefix = LoadMdxTexturePrefix();
    o.addsFace = face_ != nullptr && face_->nodePath.empty();
    o.writeFace = !o.addsFace || o.sc2;
    o.particles = o.wow || o.sc2 ? 1 : 0;
    o.oneEffectFile = o.wow || o.sc2;
    o.bakePhysics = true;
    // What the export starts from: the model's own setting, or from a Preview
    // what its import will record; without one, the last export's.
    o.lodModel = ctx_.app.Exports().SourceLodExport();
    o.lodOwn = edit::HasOwnLodExport(o.lodModel);
    const wem::LodExport lods = o.lodOwn ? o.lodModel : wem::LodExport{};
    o.lodGenerate = lods.generate;
    for (i32 level = 0; level < 3; ++level)
        o.lodRatios[level] = lods.ratios[static_cast<usize>(level)];
    o.lodLockBorders = lods.lockBorders;
    o.lodSourceHad = lods.sourceHadLevels;
    o.lodEditing = state.edit != nullptr;
    RecallRows([&](auto&& row) { KeptRows(o, row); });
    o.profileTriangles = ctx_.app.Exports().SkinProfileTriangles();
    o.skinProfile = 0;
}

// The MDX export one game over. See m3_export.h.
void ExportDialogs::ExportM3() {
    const nfdu8filteritem_t filter[] = {{"StarCraft II model", "m3"}};
    std::filesystem::path target = ui::PickSaveTarget(ctx_.app, filter);
    if (target.empty())
        return;
    ctx_.app.Edit().PrepareExport();
    PreparePhysicsChoices();
    PrepareM3Choices(m3_.Values());
    PrepareClipChoices(m3_.Values().animations, ClipNaming::M3);
    PrepareFace(m3_.Values().faceFile, target, ".fxa");
    m3_.Open(std::move(target));
}

void ExportDialogs::PrepareM3Choices(M3Choices& o) {
    const DocumentState& state = ctx_.app.Documents().ActiveState();
    const wem::ProfileId shown = state.edit                                  ? state.edit->DrawnProfile()
                                 : state.sourceGame != wem::ProfileId::Count ? state.sourceGame
                                                                             : state.interchangeProfile;
    o.profile = shown == wem::ProfileId::Heroes ? 1 : 0;
    const ModelCapabilities caps = ctx_.app.Exports().Capabilities();
    o.madeMaps = caps.exportMadeMaps;
    o.gameReflections = caps.exportGameReflections;
    o.sampled = o.reduceKeys = caps.exportSampled;
    RecallRows([&](auto&& row) { KeptRows(o, row); });
    o.checks.reset();
    o.checkedProfile = -1;
    o.checkError.clear();
}

// An animation file for an `.m3` that exists: the clips solved for its
// skeleton and keyed under its ids. See m3a_export.h.
void ExportDialogs::ExportM3a() {
    const nfdu8filteritem_t filter[] = {{"StarCraft II animations", "m3a"}};
    std::filesystem::path target = ui::PickSaveTarget(ctx_.app, filter);
    if (target.empty())
        return;
    ctx_.app.Edit().PrepareExport();
    PrepareM3aChoices(m3a_.Values());
    m3a_.Open(std::move(target));
}

void ExportDialogs::PrepareM3aChoices(M3aChoices& o) {
    RecallRows([&](auto&& row) { KeptRows(o, row); });
    PrepareClipChoices(o.animations, ClipNaming::M3, true);
    // A picked target stays, for the next clips made for it; otherwise the
    // model on screen's own `.m3`, which an edit of a game's model animates.
    if (o.picked && o.target) {
        SetM3aTarget(o, o.target, o.targetLabel, o.targetProfile, {});
        return;
    }
    std::string label;
    std::optional<wem::ProfileId> profile;
    std::shared_ptr<const ::whiteout::m3::Model> own = ctx_.app.Exports().SourceM3(label, profile);
    SetM3aTarget(o, std::move(own), std::move(label), profile, {});
    o.picked = false;
}

void ExportDialogs::SetM3aTarget(M3aChoices& o, std::shared_ptr<const ::whiteout::m3::Model> target,
                                 std::string label, std::optional<wem::ProfileId> profile, std::string error) {
    o.targetError = std::move(error);
    o.unmatched.clear();
    o.matched = 0;
    if (!target) {
        // A failed pick keeps the target there was.
        if (o.targetError.empty()) {
            o.target.reset();
            o.targetLabel.clear();
        }
        return;
    }
    o.target = std::move(target);
    o.targetLabel = std::move(label);
    o.targetProfile = profile;
    const std::vector<std::string> names = ctx_.app.Exports().NodeNames();
    if (!names.empty())
        o.unmatched = ModelExportService::UnmatchedBones(*o.target, names, o.matched);
}

void ExportDialogs::PickM3aTargetFile(M3aChoices& o) {
    const nfdu8filteritem_t filter[] = {{"StarCraft II model", "m3"}};
    NFD::UniquePathU8 picked;
    if (NFD::OpenDialog(picked, filter, 1) != NFD_OKAY)
        return;
    const std::filesystem::path path = io::FsPathFromUtf8(picked.get());
    std::ifstream in(path, std::ios::binary);
    const std::vector<u8> bytes{std::istreambuf_iterator<char>(in), std::istreambuf_iterator<char>()};
    std::string error;
    std::shared_ptr<const ::whiteout::m3::Model> target = ModelExportService::ReadM3Target(bytes, error);
    const bool read = target != nullptr;
    SetM3aTarget(o, std::move(target), io::PathToUtf8(path.filename()), std::nullopt, std::move(error));
    o.picked = o.picked || read;
}

void ExportDialogs::PickM3aTargetFromStorage() {
    // The explorer is a window of its own: the modal steps aside for the pick
    // and comes back with it.
    ImGui::CloseCurrentPopup();
    ctx_.app.Explorer().BeginModelPick([this](const tools::ActivatedFile& file) {
        M3aChoices& o = m3a_.Values();
        std::string error;
        std::shared_ptr<const ::whiteout::m3::Model> target;
        if (file.kind != tools::StorageFileKind::M3) {
            error = i18n::tr("dialog.m3a.not_m3");
        } else if (file.hasBytes) {
            target = ModelExportService::ReadM3Target(file.bytes, error);
        } else if (std::optional<std::vector<u8>> bytes =
                       file.provider ? file.provider->ReadFile(file.path) : std::nullopt) {
            target = ModelExportService::ReadM3Target(*bytes, error);
        } else {
            error = file.path;
        }
        const bool read = target != nullptr;
        const std::size_t slash = file.path.find_last_of("\\/");
        SetM3aTarget(o, std::move(target), slash == std::string::npos ? file.path : file.path.substr(slash + 1),
                     file.heroes ? wem::ProfileId::Heroes : wem::ProfileId::Sc2, std::move(error));
        o.picked = o.picked || read;
        if (m3a_.Pending())
            m3a_.Open(m3a_.Target());
    });
}

void ExportDialogs::M3aRows(M3aChoices& o) {
    ImGui::TextUnformatted(i18n::tr("dialog.m3a.target"));
    char line[512];
    if (o.target) {
        const wem::ProfileId game = o.targetProfile.value_or(
            wem::M3Converter::ProfileForVersion(static_cast<u32>(std::max(o.target->getVersion(), 0))));
        i18n::Format(line, sizeof(line), "dialog.m3a.target_line", o.targetLabel.c_str(),
                     wem::Profile(game).displayName, static_cast<unsigned>(o.target->bones.size()));
        ImGui::BulletText("%s", line);
    } else {
        ImGui::Bullet();
        ImGui::TextDisabled("%s", i18n::tr("dialog.m3a.no_target"));
    }
    if (ImGui::Button(i18n::tr("dialog.m3a.from_file")))
        PickM3aTargetFile(o);
    ImGui::SameLine();
    if (ImGui::Button(i18n::tr("dialog.m3a.from_storage")))
        PickM3aTargetFromStorage();

    if (o.target && o.matched + o.unmatched.size() != 0) {
        i18n::Format(line, sizeof(line), "dialog.m3a.matched", static_cast<unsigned>(o.matched),
                     static_cast<unsigned>(o.target->bones.size()));
        ImGui::TextUnformatted(line);
        if (!o.unmatched.empty() && ImGui::TreeNode("##unmatched", "%s", i18n::tr("dialog.m3a.unmatched"))) {
            for (const std::string& name : o.unmatched)
                ImGui::BulletText("%s", name.c_str());
            ImGui::TreePop();
        }
    }
    ImGui::TextDisabled("%s", i18n::tr("dialog.m3a.retarget_hint"));

    ImGui::Separator();
    ImGui::Checkbox(i18n::tr("dialog.m3a.global_loops"), &o.globalLoops);
    if (ImGui::IsItemHovered())
        ImGui::SetTooltip("%s", i18n::tr("dialog.m3a.global_loops.tip"));
    ReduceKeysRow(o.reduceKeys, o.reducePercent);

    if (!o.targetError.empty()) {
        ImGui::Separator();
        ui::ErrorText(i18n::tr("dialog.m3a.target_failed"), o.targetError.c_str());
    }
}

M3aExportOptions ExportDialogs::M3aOptionsOf(const M3aChoices& o) {
    M3aExportOptions options;
    options.globalLoops = o.globalLoops;
    options.reduceKeysPercent = ReduceKeysPercent(o.reduceKeys, o.reducePercent);
    options.clips = ClipPicksOf(o.animations);
    RememberRows([&](auto&& row) { KeptRows(o, row); });
    return options;
}

// Out of the Blizzard family: any model WEM reads, lowered to metallic-roughness
// for Blender and everything else. See gltf_export.h and GLTF_DESIGN.md.
void ExportDialogs::ExportGltf() {
    const nfdu8filteritem_t filter[] = {{"glTF binary", "glb"}, {"glTF text", "gltf"}};
    std::filesystem::path target = ui::PickSaveTarget(ctx_.app, filter);
    if (target.empty())
        return;
    ctx_.app.Edit().PrepareExport();
    PreparePhysicsChoices();
    RecallRows([&](auto&& row) { KeptRows(gltf_.Values(), row); });
    PrepareClipChoices(gltf_.Values().animations, ClipNaming::Own);
    gltf_.Open(std::move(target));
}

// A static mesh for any 3D tool. See obj_export.h and FBX_OBJ_DESIGN.md.
void ExportDialogs::ExportObj() {
    const nfdu8filteritem_t filter[] = {{"Wavefront OBJ", "obj"}};
    std::filesystem::path target = ui::PickSaveTarget(ctx_.app, filter);
    if (target.empty())
        return;
    ctx_.app.Edit().PrepareExport();
    PreparePhysicsChoices();
    RecallRows([&](auto&& row) { KeptRows(obj_.Values(), row); });
    obj_.Values().current = ctx_.app.Exports().CurrentPose();
    if (!obj_.Values().current)
        obj_.Values().pose = 0;
    else if (ctx_.app.Exports().CarriesModels())
        obj_.Values().pose = 1;
    obj_.Open(std::move(target));
}

// The model with its skeleton, skin and clips, for 3ds Max, Maya, Blender and
// the engines. See fbx_export.h and FBX_OBJ_DESIGN.md.
void ExportDialogs::ExportFbx() {
    const nfdu8filteritem_t filter[] = {{"Autodesk FBX", "fbx"}};
    std::filesystem::path target = ui::PickSaveTarget(ctx_.app, filter);
    if (target.empty())
        return;
    ctx_.app.Edit().PrepareExport();
    PreparePhysicsChoices();
    RecallRows([&](auto&& row) { KeptRows(fbx_.Values(), row); });
    PrepareClipChoices(fbx_.Values().animations, ClipNaming::Own);
    fbx_.Open(std::move(target));
}

void ExportDialogs::ExportPrint() {
    print_->Export();
}

bool ExportDialogs::PrintWorking() const {
    return print_->Working();
}

bool ExportDialogs::OpenForShot(std::string_view dialog) {
    const std::filesystem::path target = io::FsPathFromUtf8(kShotTarget);
    const auto withExtension = [&](const char* ext) {
        std::filesystem::path p = target;
        p += ext;
        return p;
    };
    PreparePhysicsChoices();
    // `-clips`: the same modal on its Animations tab.
    const bool clips = dialog.ends_with("-clips");
    if (clips)
        dialog.remove_suffix(std::string_view("-clips").size());
    if (dialog == "dialog-mdx" || dialog == "dialog-mdl") {
        const std::filesystem::path shot = withExtension(dialog == "dialog-mdl" ? ".mdl" : ".mdx");
        PrepareMdxChoices(mdx_.Values(), dialog == "dialog-mdl");
        PrepareClipChoices(mdx_.Values().animations, ClipNaming::Mdx);
        mdx_.Values().animations.showTab = clips;
        mdx_.Open(shot);
    }
    else if (dialog == "dialog-m3") {
        PrepareM3Choices(m3_.Values());
        PrepareClipChoices(m3_.Values().animations, ClipNaming::M3);
        m3_.Values().animations.showTab = clips;
        m3_.Open(withExtension(".m3"));
    }
    else if (dialog == "dialog-m3a") {
        PrepareM3aChoices(m3a_.Values());
        m3a_.Values().animations.showTab = clips;
        m3a_.Open(withExtension(".m3a"));
    }
    else if (dialog == "dialog-gltf") {
        PrepareClipChoices(gltf_.Values().animations, ClipNaming::Own);
        gltf_.Values().animations.showTab = clips;
        gltf_.Open(withExtension(".glb"));
    }
    else if (dialog == "dialog-obj") {
        obj_.Values().current = ctx_.app.Exports().CurrentPose();
        obj_.Open(withExtension(".obj"));
    }
    else if (dialog == "dialog-fbx") {
        PrepareClipChoices(fbx_.Values().animations, ClipNaming::Own);
        fbx_.Values().animations.showTab = clips;
        fbx_.Open(withExtension(".fbx"));
    }
    else if (dialog == "dialog-print")
        print_->OpenForShot(withExtension(".3mf"), 0);
    else if (dialog == "dialog-print-colour")
        print_->OpenForShot(withExtension(".3mf"), 1);
    else if (dialog == "dialog-print-parts")
        print_->OpenForShot(withExtension(".3mf"), 2);
    else if (dialog == "dialog-print-check")
        print_->OpenForShot(withExtension(".3mf"), 3);
    else if (dialog == "dialog-saveas" || dialog == "dialog-saveas-mdl") {
        saveAs_.Values().mdl = dialog == "dialog-saveas-mdl";
        saveAs_.Values().classic = ctx_.app.Exports().Capabilities().saveAsMdxClassic;
        saveAs_.Open(withExtension(saveAs_.Values().mdl ? ".mdl" : ".mdx"));
    } else if (dialog == "dialog-m3save")
        m3Save_.Open(withExtension(".m3"));
    else if (dialog == "dialog-commit-mdx")
        OpenCommit(withExtension(".w3x"), CommitGame::Warcraft3);
    else if (dialog == "dialog-commit-m3")
        OpenCommit(withExtension(".SC2Map"), CommitGame::StarCraft2);
    else
        return false;
    return true;
}

// ---- The shared rows ------------------------------------------------------------

void ExportDialogs::MdxRows(MdxChoices& o, bool folderHints) {
    const wem::Document* held = ctx_.app.Exports().HeldDocument();
    ImGui::TextUnformatted(i18n::tr("dialog.mdx.prompt"));
    // Drawn, and where it is not offered drawn disabled: see MdxChoices.
    ImGui::BeginDisabled(!o.classic);
    ImGui::RadioButton(i18n::tr("dialog.mdx.classic"), &o.profile, 0);
    ImGui::EndDisabled();
    ImGui::SameLine();
    ImGui::RadioButton(i18n::tr("dialog.mdx.reforged"), &o.profile, 1);
    if (o.held && held) {
        // What the row costs, said on the row: a set the model carries
        // is written as it is, and one it does not is derived.
        // The HD row is carried under either of its names: Definitive is
        // written as the Reforged file it is.
        const bool carried =
            o.profile == 0 ? held->carries(wem::ProfileId::Wc3Classic) : edit::CarriesWc3Hd(*held);
        ImGui::TextDisabled("%s", i18n::tr(carried ? "dialog.mdx.carried" : "dialog.mdx.derived"));
    } else if (!o.classic) {
        ImGui::TextDisabled("%s", i18n::tr("dialog.mdx.classic_soon"));
    } else if (o.profile == 0) {
        ImGui::TextDisabled("%s", i18n::tr("dialog.mdx.classic_hint"));
    }
    if (o.mdl) {
        ImGui::Separator();
        ImGui::TextUnformatted(i18n::tr("dialog.saveas.prompt"));
        ImGui::RadioButton(i18n::tr("dialog.saveas.wc3"), &o.dialect, 0);
        ImGui::SameLine();
        ImGui::RadioButton(i18n::tr("dialog.saveas.hive"), &o.dialect, 1);
        ImGui::TextDisabled("%s", i18n::tr("dialog.saveas.wc3_desc"));
        ImGui::TextDisabled("%s", i18n::tr("dialog.saveas.hive_desc"));
    }
    if (o.wow && o.profileTriangles.size() >= 2) {
        ImGui::Separator();
        const i32 count = static_cast<i32>(o.profileTriangles.size());
        o.skinProfile = std::clamp(o.skinProfile, 0, count - 1);
        const auto itemLabel = [&](i32 p) {
            char label[128];
            i18n::Format(label, sizeof(label), "dialog.mdx.skin_profile.item", p,
                         static_cast<i32>(o.profileTriangles[static_cast<std::size_t>(p)]));
            return std::string(label);
        };
        ImGui::SetNextItemWidth(ui::kTextureFormatComboWidth);
        if (ImGui::BeginCombo(i18n::tr("dialog.mdx.skin_profile"),
                              itemLabel(o.skinProfile).c_str())) {
            for (i32 p = 0; p < count; ++p) {
                const bool selected = p == o.skinProfile;
                if (ImGui::Selectable(itemLabel(p).c_str(), selected))
                    o.skinProfile = p;
                if (selected)
                    ImGui::SetItemDefaultFocus();
            }
            ImGui::EndCombo();
        }
        ImGui::TextDisabled("%s", i18n::tr("dialog.mdx.skin_profile.tip"));
    }

    // The generated levels of detail (EDIT_MODE_MODELLING_DESIGN.md
    // §8.2): the same fields as the Mesh level's LODs section.
    ImGui::Separator();
    const bool classicTarget = o.profile == 0 && o.classic;
    const bool simplifier = LodSimplifierAvailable();
    ImGui::BeginDisabled(classicTarget || !simplifier);
    ImGui::Checkbox(i18n::tr("edit.mesh.lods.generate"), &o.lodGenerate);
    if (ImGui::IsItemHovered(ImGuiHoveredFlags_AllowWhenDisabled))
        ImGui::SetTooltip("%s", i18n::tr("edit.mesh.lods.generate.tip"));
    ImGui::BeginDisabled(!o.lodGenerate);
    for (i32 level = 1; level <= 3; ++level) {
        char label[96];
        std::snprintf(label, sizeof(label), i18n::tr("edit.mesh.lods.ratio"), level);
        f32 percent = o.lodRatios[level - 1] * 100.0f;
        ImGui::PushID(level);
        ImGui::SetNextItemWidth(ui::kTextureFormatComboWidth);
        if (ui::SliderFloat(label, &percent, 1.0f, 100.0f, "%.0f%%",
                            ImGuiSliderFlags_AlwaysClamp))
            o.lodRatios[level - 1] = percent / 100.0f;
        ImGui::PopID();
    }
    ImGui::Checkbox(i18n::tr("edit.mesh.lods.lock_border"), &o.lodLockBorders);
    if (ImGui::IsItemHovered(ImGuiHoveredFlags_AllowWhenDisabled))
        ImGui::SetTooltip("%s", i18n::tr("edit.mesh.lods.lock_border.tip"));
    ImGui::EndDisabled();
    ImGui::EndDisabled();
    if (!simplifier)
        ImGui::TextDisabled("%s", i18n::tr("edit.mesh.lods.nomeshopt"));
    else if (classicTarget)
        ImGui::TextDisabled("%s", i18n::tr("edit.mesh.lods.classic"));
    else if (o.lodSourceHad && !o.lodGenerate)
        ImGui::TextDisabled("%s", i18n::tr("edit.mesh.lods.source_had"));
    if (!o.lodEditing)
        ImGui::TextDisabled("%s", i18n::tr("edit.mesh.lods.export_only"));

    ImGui::Separator();
    ImGui::Checkbox(i18n::tr("dialog.mdx.export_textures"), &o.textures);
    ImGui::BeginDisabled(!o.textures);
    // Not a choice: Reforged reads `.dds` and classic reads BLP1 (and a
    // `.tga`, which stays one), so saying which one gets written is all there
    // is to say.
    const std::string convert =
        i18n::Formatted("app.label_value", i18n::tr("dialog.mdx.convert_to"),
                        Wc3TextureExtension(o.profile == 0 ? wem::ProfileId::Wc3Classic
                                                           : wem::ProfileId::Wc3Reforged));
    ImGui::TextDisabled("%s", convert.c_str());
    if (o.madeMaps)
        TextureSizeRow(o.textureSize);
    if (folderHints)
        ImGui::TextDisabled("%s", i18n::tr("dialog.mdx.export_hint"));
    ImGui::SetNextItemWidth(ui::kTextureFormatComboWidth);
    ImGui::InputTextWithHint(i18n::tr("dialog.mdx.texture_prefix"), "war3mapImported\\",
                             &o.texturePrefix);
    ImGui::TextDisabled("%s", i18n::tr("dialog.mdx.texture_prefix_hint"));
    if (o.cards) {
        // A bake is textures; with none written there is nothing to bake into.
        const char* cards[] = {i18n::tr("dialog.mdx.effect_cards_off"),
                               i18n::tr("dialog.mdx.effect_cards_still"),
                               i18n::tr("dialog.mdx.effect_cards_flipbook"),
                               i18n::tr("dialog.mdx.effect_cards_smooth")};
        ImGui::Combo(i18n::tr("dialog.mdx.effect_cards"), &o.effectCards, cards,
                     IM_ARRAYSIZE(cards));
        ImGui::TextDisabled("%s", i18n::tr("dialog.mdx.effect_cards_hint"));
        if (o.effectCards == 3)
            ImGui::TextDisabled("%s", i18n::tr("dialog.mdx.effect_cards_smooth_hint"));
        // The frame rate is a flipbook's alone; the resolution is any bake's.
        ImGui::BeginDisabled(o.effectCards < 2);
        const char* rates[] = {i18n::tr("dialog.mdx.flipbook_fps_low"),
                               i18n::tr("dialog.mdx.flipbook_fps_medium"),
                               i18n::tr("dialog.mdx.flipbook_fps_high")};
        ImGui::Combo(i18n::tr("dialog.mdx.flipbook_fps"), &o.flipbookRate, rates,
                     IM_ARRAYSIZE(rates));
        ImGui::EndDisabled();
        ImGui::BeginDisabled(o.effectCards == 0);
        const char* qualities[] = {i18n::tr("dialog.mdx.bake_quality_low"),
                                   i18n::tr("dialog.mdx.bake_quality_high")};
        ImGui::Combo(i18n::tr("dialog.mdx.bake_quality"), &o.bakeQuality, qualities,
                     IM_ARRAYSIZE(qualities));
        ImGui::EndDisabled();
    }
    ImGui::EndDisabled();
    ReduceKeysRow(o.reduceKeys, o.reducePercent);
    ReduceBonesRow(o.reduceBones);
    if (o.sampled)
        SampledPhysicsNote(o.bakeable);
    else
        BakePhysicsRow(BakeableOf(o.bakeable, o.animations), o.bakePhysics);
    ClothDetailRow(o.cloths, o.clothDetail);
    // A classic file has no `FAFX` to name it by.
    FaceRow(o.faceFile, o.writeFace, o.profile == 0 && o.classic ? "dialog.export.face.classic" : nullptr,
            "dialog.export.face.tip_mdx");

    // The particle rows are World of Warcraft's emitters, and Diablo III's
    // effects and StarCraft II's particle systems, which have no PRE2 of their own.
    if (!o.wow && !o.d3 && !o.sc2)
        return;
    // PopcornFX is Reforged's (a CORN node); Classic's row shows the other
    // kind and says why.
    ImGui::Separator();
    const bool popcornOffered = o.profile == 1;
    i32 particles = popcornOffered ? o.particles : 0;
    ImGui::BeginDisabled(!popcornOffered);
    const char* kinds[] = {i18n::tr(o.wow ? "dialog.mdx.particles_pre2" : "dialog.mdx.particles_none"),
                           i18n::tr("dialog.mdx.particles_popcorn")};
    const char* label = o.wow ? "dialog.mdx.particles" : o.d3 ? "dialog.mdx.particles_d3" : "dialog.mdx.particles_sc2";
    if (ImGui::Combo(i18n::tr(label), &particles, kinds, IM_ARRAYSIZE(kinds)))
        o.particles = particles;
    ImGui::BeginDisabled(particles == 0);
    ImGui::Checkbox(i18n::tr("dialog.mdx.one_fx_file"), &o.oneEffectFile);
    ImGui::SetItemTooltip("%s", i18n::tr("dialog.mdx.one_fx_file.tip"));
    ImGui::Checkbox(i18n::tr("dialog.mdx.keep_fx_sources"), &o.keepEffectSources);
    ImGui::EndDisabled();
    ImGui::EndDisabled();
    const char* hint = o.wow  ? "dialog.mdx.particles_hint"
                       : o.d3 ? "dialog.mdx.particles_d3_hint"
                              : "dialog.mdx.particles_sc2_hint";
    if (o.profile == 0)
        hint = o.wow  ? "dialog.mdx.particles_classic"
               : o.d3 ? "dialog.mdx.particles_d3_classic"
                      : "dialog.mdx.particles_sc2_classic";
    ImGui::TextDisabled("%s", i18n::tr(hint));
}

MdxExportOptions ExportDialogs::MdxOptionsOf(const MdxChoices& o, bool rememberPrefix) {
    MdxExportOptions options;
    options.profile = o.profile == 0 && o.classic ? wem::ProfileId::Wc3Classic
                                                  : wem::ProfileId::Wc3Reforged;
    options.textures = o.textures;
    options.texturePrefix = o.textures ? o.texturePrefix : std::string{};
    if (rememberPrefix)
        SaveMdxTexturePrefix(o.texturePrefix);
    RememberRows([&](auto&& row) { KeptRows(o, row); });
    // The rows not drawn are not applied either.
    options.effectCards = o.cards ? static_cast<EffectCardBake>(o.effectCards) : EffectCardBake::Off;
    options.flipbookRate = static_cast<FlipbookRate>(o.flipbookRate);
    options.bakeQuality = static_cast<BakeQuality>(o.bakeQuality);
    options.hiveMdl = o.mdl && o.dialect == 1;
    const bool popcorn = (o.wow || o.d3 || o.sc2) && wem::IsWc3Hd(options.profile) && o.particles == 1;
    options.particles = popcorn ? MdxParticles::PopcornFx : MdxParticles::Pre2;
    options.keepEffectSources = popcorn && o.keepEffectSources;
    options.oneEffectFile = popcorn && o.oneEffectFile;
    options.skinProfile = o.wow ? static_cast<u32>(std::max(o.skinProfile, 0)) : 0u;
    wem::LodExport lods;
    lods.generate = o.lodGenerate;
    for (i32 level = 0; level < 3; ++level)
        lods.ratios[static_cast<usize>(level)] = o.lodRatios[level];
    lods.lockBorders = o.lodLockBorders;
    lods.sourceHadLevels = o.lodSourceHad;
    options.lods = lods;
    options.reduceKeysPercent = ReduceKeysPercent(o.reduceKeys, o.reducePercent);
    options.reduceBones = ReduceBonesTier(o.reduceBones);
    options.maxTextureSize = TextureSizeOf(o.textureSize);
    if (o.bakeable > 0 && !o.sampled) {
        options.bakePhysics = o.bakePhysics;
        if (o.bakePhysics)
            options.bakeRuns = {ctx_.app.Edit().SharedSimulateRecording()};
    }
    options.clothDetail = ClothDetailOf(o.cloths, o.clothDetail);
    options.clips = ClipPicksOf(o.animations);
    // In Edit Mode the dialog's fields are the model's setting (C12),
    // journalled as one entry like the LODs section's. Sizes Settings brought
    // are none of the model's while it generates nothing.
    if (o.lodEditing && (o.lodOwn || o.lodGenerate))
        if (edit::EditSession* session = ctx_.app.Edit().Session())
            session->Commit(edit::SetLodExport(session->Document(), session->ModelIndex(), lods));
    return options;
}

// The Warcraft III knobs; inert for every other source. War3 (Mod) is
// StarCraft II's, and it only saves writing textures.
void ExportDialogs::M3Warcraft3Rows(M3Choices& o) {
    ImGui::Separator();
    ImGui::Checkbox(i18n::tr("dialog.m3.exact_passes"), &o.exactPasses);
    ImGui::Checkbox(i18n::tr("dialog.m3.sharpen_team_key"), &o.sharpenTeamKey);
    ImGui::Checkbox(i18n::tr("dialog.m3.corn_effects"), &o.convertCornEffects);
    // In `ChildModels` order.
    const char* childKinds[] = {i18n::tr("dialog.m3.child_models_off"), i18n::tr("dialog.m3.child_models_particles"),
                                i18n::tr("dialog.m3.child_models_inline"),
                                i18n::tr("dialog.m3.child_models_separate")};
    const char* childHints[] = {"dialog.m3.child_models_off_hint", "dialog.m3.child_models_particles_hint",
                                "dialog.m3.child_models_inline_hint", "dialog.m3.child_models_separate_hint"};
    ImGui::SetNextItemWidth(ui::kTextureFormatComboWidth);
    ImGui::Combo(i18n::tr("dialog.m3.child_models"), &o.childModels, childKinds, IM_ARRAYSIZE(childKinds));
    o.childModels = std::clamp(o.childModels, 0, static_cast<i32>(IM_ARRAYSIZE(childKinds)) - 1);
    ImGui::TextDisabled("%s", i18n::tr(childHints[o.childModels]));
    // In `EventObjects` order.
    const char* eventKinds[] = {i18n::tr("dialog.m3.event_objects_off"), i18n::tr("dialog.m3.event_objects_particles"),
                                i18n::tr("dialog.m3.event_objects_projectors")};
    const char* eventHints[] = {"dialog.m3.event_objects_off_hint", "dialog.m3.event_objects_particles_hint",
                                "dialog.m3.event_objects_projectors_hint"};
    ImGui::SetNextItemWidth(ui::kTextureFormatComboWidth);
    ImGui::Combo(i18n::tr("dialog.m3.event_objects"), &o.eventObjects, eventKinds, IM_ARRAYSIZE(eventKinds));
    o.eventObjects = std::clamp(o.eventObjects, 0, static_cast<i32>(IM_ARRAYSIZE(eventKinds)) - 1);
    ImGui::TextDisabled("%s", i18n::tr(eventHints[o.eventObjects]));
    ImGui::BeginDisabled(!o.textures || o.profile != 0);
    ImGui::Checkbox(i18n::tr("dialog.m3.war3_mod_textures"), &o.war3ModTextures);
    ImGui::TextDisabled("%s", i18n::tr("dialog.m3.war3_mod_hint"));
    ImGui::EndDisabled();
}

void ExportDialogs::M3Rows(M3Choices& o, bool folderHints) {
    ImGui::TextUnformatted(i18n::tr("dialog.m3.prompt"));
    ImGui::RadioButton(i18n::tr("dialog.m3.sc2"), &o.profile, 0);
    ImGui::SameLine();
    ImGui::RadioButton(i18n::tr("dialog.m3.heroes"), &o.profile, 1);

    // The MDX popup's checkbox string; its own hint, because a `.m3`
    // names textures by mod path and they go in a folder of their own.
    // No format row: both profiles read `.dds`.
    ImGui::Separator();
    ImGui::Checkbox(i18n::tr("dialog.mdx.export_textures"), &o.textures);
    ImGui::BeginDisabled(!o.textures);
    ImGui::TextDisabled("%s: dds", i18n::tr("dialog.mdx.convert_to"));
    if (o.madeMaps)
        TextureSizeRow(o.textureSize);
    if (o.gameReflections) {
        ImGui::Checkbox(i18n::tr("dialog.m3.game_reflections"), &o.reflections);
        if (ImGui::IsItemHovered(ImGuiHoveredFlags_AllowWhenDisabled))
            ImGui::SetTooltip("%s", i18n::tr("dialog.m3.game_reflections.tip"));
    }
    if (folderHints)
        ImGui::TextDisabled("%s", i18n::tr("dialog.m3.export_hint"));
    ImGui::EndDisabled();

    if (!o.sampled)
        M3Warcraft3Rows(o);
    ReduceKeysRow(o.reduceKeys, o.reducePercent);
    ReduceBonesRow(o.reduceBones);
    if (o.sampled)
        SampledPhysicsNote(o.bakeable);
    FaceRow(o.faceFile, o.writeFace, nullptr, "dialog.export.face.tip_m3");
    CheckRow(o);
    // D6: a baked clip plays its source's physics, or its keys.
    if (o.baked > 0) {
        ImGui::Separator();
        char label[96];
        std::snprintf(label, sizeof(label), i18n::tr("dialog.m3.baked_clips"), static_cast<unsigned>(o.baked));
        ImGui::TextUnformatted(label);
        i32 keys = o.bakedKeys ? 1 : 0;
        ImGui::RadioButton(i18n::tr("dialog.m3.baked.live"), &keys, 0);
        ImGui::SameLine();
        ImGui::RadioButton(i18n::tr("dialog.m3.baked.keys"), &keys, 1);
        o.bakedKeys = keys == 1;
        ImGui::TextDisabled("%s", i18n::tr(o.bakedKeys ? "dialog.m3.baked.keys.tip" : "dialog.m3.baked.live.tip"));
    }
    // The game runs no soft body: its clips go out baked, or without it.
    if (o.softClips > 0) {
        ImGui::Separator();
        char label[128];
        std::snprintf(label, sizeof(label), i18n::tr("dialog.m3.bake_soft"), static_cast<unsigned>(o.softClips));
        ImGui::Checkbox((std::string(label) + "###bakesoft").c_str(), &o.bakeSoft);
        if (ImGui::IsItemHovered())
            ImGui::SetTooltip("%s", i18n::tr("dialog.m3.bake_soft.tip"));
    }
}

// The *Check* row (EDIT_MODE_SC2_PROFILE_PLAN.md S3.6): the export run up to
// its write, and the rules of the game's editor the file would break, each
// with what fixes it. The export and Commit check again as they write.
void ExportDialogs::CheckRow(M3Choices& o) {
    ImGui::Separator();
    if (ImGui::Button(i18n::tr("dialog.m3.check"))) {
        o.checkError.clear();
        o.cornLosses.clear();
        o.checks = ctx_.app.Exports().CheckM3(M3OptionsOf(o), o.checkError, &o.cornLosses);
        o.checkedProfile = o.profile;
    }
    if (ImGui::IsItemHovered())
        ImGui::SetTooltip("%s", i18n::tr("dialog.m3.check.tip"));
    // An answer for the other game is not this one's.
    if (o.checkedProfile != o.profile)
        return;
    if (!o.checkError.empty()) {
        ui::ErrorText(i18n::tr("dialog.m3.check.failed"), o.checkError.c_str());
        return;
    }
    if (!o.checks)
        return;
    if (o.checks->empty()) {
        ImGui::TextDisabled("%s", i18n::tr("dialog.m3.check.clean"));
    } else {
        char line[128];
        std::snprintf(line, sizeof(line), i18n::tr("dialog.m3.check.broken"),
                      static_cast<int>(o.checks->size()));
        ImGui::TextUnformatted(line);
        for (const std::string& broken : *o.checks)
            ImGui::BulletText("%s", broken.c_str());
    }
    CornLedgerRows(o.cornLosses);
}

// The PopcornFX ledger the check found, by loss (P5): each topic, each loss in
// it with the layers it costs, and those layers, all closed until opened.
void ExportDialogs::CornLedgerRows(const std::vector<corn_fit::CornLoss>& losses) {
    if (losses.empty())
        return;
    std::size_t layers = 0;
    for (const corn_fit::CornLoss& loss : losses)
        layers += loss.layers.size();
    char line[160];
    i18n::Format(line, sizeof(line), "dialog.m3.corn_ledger", static_cast<int>(losses.size()),
                 static_cast<int>(layers));
    ImGui::TextUnformatted(line);
    if (ImGui::IsItemHovered())
        ImGui::SetTooltip("%s", i18n::tr("dialog.m3.corn_ledger.tip"));
    // A ledger line runs long: wrapped, at about forty characters' width.
    const f32 wrap = ImGui::GetFontSize() * 40.0f;
    for (std::size_t i = 0; i < losses.size();) {
        std::size_t end = i, count = 0;
        while (end < losses.size() && losses[end].topic == losses[i].topic)
            count += losses[end++].layers.size();
        ImGui::PushID(static_cast<int>(i));
        if (ImGui::TreeNode("##topic", "%s (%d)", losses[i].topic.c_str(),
                            static_cast<int>(count))) {
            for (std::size_t k = i; k < end; ++k) {
                const corn_fit::CornLoss& loss = losses[k];
                ImGui::PushID(static_cast<int>(k));
                const bool open =
                    ImGui::TreeNode("##loss", "%s%s (%d)",
                                    loss.stops ? i18n::tr("dialog.m3.corn_ledger.stops") : "",
                                    loss.loss.c_str(), static_cast<int>(loss.layers.size()));
                if (open) {
                    const f32 wrapX = ImGui::GetCursorPosX() + wrap;
                    for (const std::string& said : loss.layers) {
                        ImGui::Bullet();
                        ImGui::SameLine();
                        ui::WrappedText(said.c_str(), wrapX);
                    }
                    ImGui::TreePop();
                }
                ImGui::PopID();
            }
            ImGui::TreePop();
        }
        ImGui::PopID();
        i = end;
    }
}

M3ExportOptions ExportDialogs::M3OptionsOf(const M3Choices& o) {
    M3ExportOptions options;
    options.profile = o.profile == 0 ? wem::ProfileId::Sc2 : wem::ProfileId::Heroes;
    options.textures = o.textures;
    options.exactPasses = o.exactPasses;
    options.sharpenTeamKey = o.sharpenTeamKey;
    options.convertCornEffects = o.convertCornEffects;
    options.childModels = static_cast<ChildModels>(o.childModels);
    options.eventObjects = static_cast<EventObjects>(o.eventObjects);
    RememberRows([&](auto&& row) { KeptRows(o, row); });
    options.war3ModTextures = o.war3ModTextures && o.profile == 0;
    options.maxTextureSize = TextureSizeOf(o.textureSize);
    options.reflections = o.reflections;
    options.reduceKeysPercent = ReduceKeysPercent(o.reduceKeys, o.reducePercent);
    options.reduceBones = ReduceBonesTier(o.reduceBones);
    if (o.baked > 0) {
        options.bakedKeys = o.bakedKeys;
        SaveExportPhysics({LoadExportPhysics().bakePhysics, o.bakedKeys});
    }
    if (o.softClips > 0) {
        options.bakePhysics = o.bakeSoft;
        if (o.bakeSoft)
            options.bakeRuns = {ctx_.app.Edit().SharedSimulateRecording()};
        SaveExportPhysics({o.bakeSoft, LoadExportPhysics().m3BakedKeys});
    }
    options.clips = ClipPicksOf(o.animations);
    return options;
}

// The merge has nothing to fold in until a file is attached, and the
// Advanced strip is where that happens — so the row says how many wait.
usize ExportDialogs::AttachedAnimationFiles() const {
    const Sc2AnimationFiles* sc2 = ctx_.app.Features().Sc2();
    return sc2 ? sc2->AttachedFiles().size() : usize{0};
}

void ExportDialogs::M3SaveRows(M3SaveChoices& o, const std::string& error, bool folderHints) {
    const usize attached = AttachedAnimationFiles();
    ImGui::TextUnformatted(i18n::tr("dialog.m3save.prompt"));
    ImGui::Separator();
    ImGui::BeginDisabled(attached == 0);
    ImGui::Checkbox(i18n::tr("dialog.m3save.merge_anims"), &o.mergeAnimations);
    ImGui::EndDisabled();
    if (attached == 0)
        ImGui::TextDisabled("%s", i18n::tr("dialog.m3save.merge_none"));
    else
        ImGui::TextDisabled(i18n::tr("dialog.m3save.merge_count"), static_cast<int>(attached));

    ImGui::Checkbox(i18n::tr("dialog.m3save.convert_sc2"), &o.convertToSc2);
    ImGui::TextDisabled("%s", i18n::tr("dialog.m3save.convert_hint"));

    // The Save As strings: they say nothing MDX-specific. No format row —
    // the bytes are copied as the storage serves them, `.dds` already.
    ImGui::Checkbox(i18n::tr("dialog.saveas.export_textures"), &o.textures);
    ImGui::BeginDisabled(!o.textures);
    if (folderHints)
        ImGui::TextDisabled("%s", i18n::tr("dialog.saveas.export_hint"));
    ImGui::EndDisabled();

    if (!error.empty()) {
        ImGui::Separator();
        ui::ErrorText(i18n::tr("dialog.m3save.failed"), error.c_str());
    }
}

M3SaveOptions ExportDialogs::M3SaveOptionsOf(const M3SaveChoices& o) {
    M3SaveOptions options;
    options.mergeAnimations = o.mergeAnimations && AttachedAnimationFiles() > 0;
    options.convertToSc2 = o.convertToSc2;
    options.textures = o.textures;
    return options;
}

// ---- Commit ---------------------------------------------------------------------
//
// An export aimed at an archive the user already has: a Warcraft III map,
// campaign or MPQ takes an `.mdx`, a StarCraft II map, mod or MPQ an `.m3`.
// Picked with the open dialog, because it has to exist — a map is made in its
// editor — and rewritten in place (archive_commit.h). The write is the one the
// model already offers: Export ▸ MDX / M3 for a model that converts, Save As
// for a parsed `.mdx` or `.m3`, with the same options.

namespace {

std::filesystem::path PickArchive(const nfdu8filteritem_t& filter) {
    NFD::UniquePathU8 path;
    if (NFD::OpenDialog(path, &filter, 1) != NFD_OKAY)
        return {};
    return io::FsPathFromUtf8(path.get());
}

const char* ArchiveKindKey(ArchiveKind kind) {
    switch (kind) {
    case ArchiveKind::Wc3Map:
        return "dialog.commit.kind.wc3_map";
    case ArchiveKind::Wc3Campaign:
        return "dialog.commit.kind.wc3_campaign";
    case ArchiveKind::Sc2Map:
        return "dialog.commit.kind.sc2_map";
    case ArchiveKind::Sc2Mod:
        return "dialog.commit.kind.sc2_mod";
    default:
        return "dialog.commit.kind.mpq";
    }
}

} // namespace

void ExportDialogs::CommitMdx() {
    const nfdu8filteritem_t filter = {"Warcraft III map, campaign or MPQ", "w3x,w3m,w3n,mpq"};
    std::filesystem::path archive = PickArchive(filter);
    if (!archive.empty())
        OpenCommit(std::move(archive), CommitGame::Warcraft3);
}

void ExportDialogs::CommitMdxFolder() {
    NFD::UniquePathU8 path;
    if (NFD::PickFolder(path) == NFD_OKAY)
        OpenCommit(io::FsPathFromUtf8(path.get()), CommitGame::Warcraft3);
}

void ExportDialogs::CommitM3() {
    const nfdu8filteritem_t filter = {"StarCraft II map, mod or MPQ", "SC2Map,SC2Mod,mpq"};
    std::filesystem::path archive = PickArchive(filter);
    if (!archive.empty())
        OpenCommit(std::move(archive), CommitGame::StarCraft2);
}

void ExportDialogs::OpenCommit(std::filesystem::path archive, CommitGame game) {
    ViewerApp& app = ctx_.app;
    app.Edit().PrepareExport();
    const ModelCapabilities caps = app.Exports().Capabilities();
    CommitChoices& o = commit_.Values();
    o.game = game;
    o.kind = ArchiveKindOf(archive, game).value_or(ArchiveKind::Mpq);
    std::error_code ec;
    o.folder = std::filesystem::is_directory(archive, ec);
    o.error.clear();
    const std::string stem = io::PathToUtf8(app.Documents().ActiveState().modelPath.stem());
    if (game == CommitGame::Warcraft3) {
        o.convert = caps.exportMdx;
        PrepareMdxChoices(o.mdx, false);
        // An MPQ's model goes where Settings sends an export's textures, and
        // the textures follow the model into whichever folder it takes.
        o.modelPath = CommitModelPath(archive, o.kind, game, stem, o.mdx.texturePrefix);
        o.mdx.texturePrefix = ArchiveFolder(o.modelPath);
    } else {
        o.convert = caps.exportM3;
        o.modelPath = CommitModelPath(archive, o.kind, game, stem, {});
        PrepareM3Choices(o.m3);
    }
    PreparePhysicsChoices();
    if (game == CommitGame::Warcraft3)
        PrepareClipChoices(o.mdx.animations, ClipNaming::Mdx);
    else
        PrepareClipChoices(o.m3.animations, ClipNaming::M3);
    o.mdx.bakeable = mdx_.Values().bakeable;
    o.mdx.cloths = mdx_.Values().cloths;
    o.mdx.clothDetail = mdx_.Values().clothDetail;
    o.m3.bakeable = m3_.Values().bakeable;
    o.m3.baked = m3_.Values().baked;
    o.m3.bakedKeys = m3_.Values().bakedKeys;
    o.mdx.reduceBones = mdx_.Values().reduceBones;
    o.m3.reduceBones = m3_.Values().reduceBones;
    commit_.Open(std::move(archive));
}

void ExportDialogs::CommitRows(CommitChoices& o) {
    ImGui::TextUnformatted(i18n::tr("dialog.commit.archive"));
    ImGui::SameLine();
    ImGui::TextUnformatted(io::PathToUtf8(commit_.Target().filename()).c_str());
    ImGui::TextDisabled("%s", i18n::tr(ArchiveKindKey(o.kind)));
    if (o.folder)
        ImGui::TextDisabled("%s", i18n::tr("dialog.commit.folder"));
    ImGui::SetNextItemWidth(ImGui::GetFontSize() * 22.0f);
    ImGui::InputText(i18n::tr("dialog.commit.model_path"), &o.modelPath);
    if (ImGui::IsItemHovered())
        ImGui::SetTooltip("%s", i18n::tr("dialog.commit.model_path.tip"));
    ImGui::TextDisabled("%s", i18n::tr("dialog.commit.replace"));
    if (const char* list = ImportListName(o.kind)) {
        char line[256];
        std::snprintf(line, sizeof(line), i18n::tr("dialog.commit.import_list"), list);
        ImGui::TextDisabled("%s", line);
    }
    ImGui::Separator();
    if (o.game == CommitGame::Warcraft3 && o.convert)
        MdxRows(o.mdx, false);
    else if (o.game == CommitGame::Warcraft3)
        ImGui::Checkbox(i18n::tr("dialog.commit.files"), &o.files);
    else if (o.convert)
        M3Rows(o.m3, false);
    else
        M3SaveRows(o.m3Save, {}, false);
    if (!o.error.empty()) {
        ImGui::Separator();
        ui::ErrorText(i18n::tr("dialog.commit.failed"), o.error.c_str());
    }
}

void ExportDialogs::BuildCommit() {
    ModelExportService& exports = ctx_.app.Exports();
    commit_.Draw(
        "dialog.commit.title", "dialog.commit.confirm",
        [&](CommitChoices& o) {
            ClipChoices none;
            ClipChoices& clips = !o.convert ? none : o.game == CommitGame::Warcraft3 ? o.mdx.animations : o.m3.animations;
            ClipTabs(clips, [&] { CommitRows(o); });
        },
        [&](const std::filesystem::path& archive, const CommitChoices& o) {
            // Stays open on failure, saying why: a path to fix, an archive
            // another program holds open.
            CommitChoices& state = commit_.Values();
            const bool wc3 = o.game == CommitGame::Warcraft3;
            const char* extension = wc3 ? ".mdx" : ".m3";
            const std::string path = ArchivePath(o.modelPath);
            if (path.empty() || LowerExtension(io::FsPathFromUtf8(path)) != extension) {
                char line[256];
                std::snprintf(line, sizeof(line), i18n::tr("dialog.commit.bad_path"), extension);
                state.error = line;
                return false;
            }
            if (o.convert) {
                // Behind the progress modal; one that fails opens this again,
                // saying why.
                ExportRun run = wc3 ? exports.PrepareCommitMdx(archive, path, MdxOptionsOf(o.mdx, false))
                                    : exports.PrepareCommitM3(archive, path, M3OptionsOf(o.m3));
                state.error.clear();
                RunExport(wc3 ? "Commit MDX" : "Commit M3", "dialog.commit.progress", archive, std::move(run),
                          [this, archive](const ExportOutcome& outcome, bool cancelled) {
                              if (outcome.ok || cancelled)
                                  return;
                              commit_.Values().error = outcome.error;
                              commit_.Open(archive);
                          });
                return true;
            }
            const ExportOutcome outcome =
                wc3 ? exports.CommitMdx(archive, path, std::nullopt, o.files)
                    : exports.CommitM3(archive, path, std::nullopt, M3SaveOptionsOf(o.m3Save));
            LogOutcome(wc3 ? "Commit MDX" : "Commit M3", outcome);
            state.error = outcome.ok ? std::string{} : outcome.error;
            return outcome.ok;
        });
}

// ---- The modals ---------------------------------------------------------------

void ExportDialogs::Build() {
    ModelExportService& exports = ctx_.app.Exports();
    print_->Build();

    saveAs_.Draw(
        "dialog.saveas.title", "app.save",
        [](SaveAsChoices& o) {
            if (o.mdl) {
                ImGui::TextUnformatted(i18n::tr("dialog.saveas.prompt"));
                ImGui::RadioButton(i18n::tr("dialog.saveas.wc3"), &o.dialect, 0);
                ImGui::SameLine();
                ImGui::RadioButton(i18n::tr("dialog.saveas.hive"), &o.dialect, 1);
                ImGui::TextDisabled("%s", i18n::tr("dialog.saveas.wc3_desc"));
                ImGui::TextDisabled("%s", i18n::tr("dialog.saveas.hive_desc"));
                ImGui::Separator();
            }
            ImGui::Checkbox(i18n::tr("dialog.saveas.export_textures"), &o.textures);
            ImGui::BeginDisabled(!o.textures);
            ImGui::TextDisabled("%s", i18n::tr("dialog.saveas.export_hint"));
            const i32 formatCount = static_cast<i32>(std::size(kSaveAsTextureFormats));
            o.textureFormat = std::clamp(o.textureFormat, 0, formatCount - 1);
            const auto formatLabel = [](i32 i) {
                return kSaveAsTextureFormats[i].ext[0] ? kSaveAsTextureFormats[i].label
                                                       : i18n::tr("dialog.saveas.keep_original");
            };
            // A classic model is written with the formats it reads, a `.blp` in
            // place of any other (`SpellClassicPaths`). The format picked for
            // a Reforged one is kept for the next of those.
            const auto offered = [&](i32 i) {
                const char* ext = kSaveAsTextureFormats[i].ext;
                return !o.classic || ext[0] == '\0' || IsClassicTextureExtension(ext);
            };
            i32 shown = o.textureFormat;
            for (i32 i = 0; !offered(shown) && i < formatCount; ++i)
                if (std::string_view(kSaveAsTextureFormats[i].ext) == ".blp")
                    shown = i;
            ImGui::SetNextItemWidth(ui::kTextureFormatComboWidth);
            if (ImGui::BeginCombo(i18n::tr("dialog.saveas.convert_to"), formatLabel(shown))) {
                for (i32 i = 0; i < formatCount; ++i) {
                    if (!offered(i))
                        continue;
                    const bool selected = i == shown;
                    if (ImGui::Selectable(formatLabel(i), selected))
                        o.textureFormat = i;
                    if (selected)
                        ImGui::SetItemDefaultFocus();
                }
                ImGui::EndCombo();
            }
            ImGui::EndDisabled();
            ReduceKeysRow(o.reduceKeys, o.reducePercent);
        },
        [&](const std::filesystem::path& target, const SaveAsChoices& o) {
            RememberRows([&](auto&& row) { KeptRows(o, row); });
            exports.SaveAsMdx(io::PathToUtf8(target), o.dialect == 1, o.textures,
                              kSaveAsTextureFormats[o.textureFormat].ext, 0, std::nullopt,
                              ReduceKeysPercent(o.reduceKeys, o.reducePercent));
            return true;
        });

    mdx_.Draw("dialog.mdx.title", "dialog.mdx.export", [&](MdxChoices& o) { ClipTabs(o.animations, [&] { MdxRows(o); }); },
              [&](const std::filesystem::path& target, const MdxChoices& o) {
                  MdxExportOptions options = MdxOptionsOf(o, true);
                  // Written beside it once the model is, and named by it.
                  std::shared_ptr<const ModelFace> face =
                      !o.faceFile.empty() && o.writeFace && wem::IsWc3Hd(options.profile) ? face_ : nullptr;
                  if (face)
                      options.faceActor = options.texturePrefix + GameFaceActorName(target);
                  RunExport("Export MDX", "dialog.export.progress", target, exports.PrepareMdx(target, options),
                            FaceAfter(face, target, options.texturePrefix));
                  return true;
              });

    m3_.Draw("dialog.m3.title", "dialog.mdx.export", [&](M3Choices& o) { ClipTabs(o.animations, [&] { M3Rows(o); }); },
             [&](const std::filesystem::path& target, const M3Choices& o) {
                 std::shared_ptr<const ModelFace> face = !o.faceFile.empty() && o.writeFace ? face_ : nullptr;
                 RunExport("Export M3", "dialog.export.progress", target, exports.PrepareM3(target, M3OptionsOf(o)),
                           FaceAfter(face, target, {}));
                 return true;
             });

    wemFace_.Draw(
        "dialog.wem_face.title", "app.save",
        [](WemFaceChoices& o) {
            char line[512];
            std::snprintf(line, sizeof(line), i18n::tr("dialog.wem_face.prompt"), o.label.c_str());
            ui::WrappedText(line, ImGui::GetCursorPosX() + ImGui::GetFontSize() * 28.0f);
            std::snprintf(line, sizeof(line), i18n::tr("dialog.wem_face.save"), o.file.c_str());
            ImGui::Checkbox((std::string(line) + "###wemface").c_str(), &o.saveFace);
            if (ImGui::IsItemHovered())
                ImGui::SetTooltip("%s", i18n::tr("dialog.wem_face.tip"));
        },
        [&](const std::filesystem::path& target, const WemFaceChoices& o) {
            RememberRows([&](auto&& row) { KeptRows(o, row); });
            if (const edit::EditSession* session = ctx_.app.Edit().Session(); session && o.buffer)
                faceAskedSession_ = session->Serial();
            WriteWemFace(target, o.buffer, o.saveFace ? face_.get() : nullptr);
            face_.reset();
            return true;
        });

    m3a_.Draw("dialog.m3a.title", "dialog.mdx.export",
              [&](M3aChoices& o) { ClipTabs(o.animations, [&] { M3aRows(o); }); },
              [&](const std::filesystem::path& target, const M3aChoices& o) {
                  if (!o.target) {
                      m3a_.Values().targetError = i18n::tr("dialog.m3a.no_target");
                      return false;
                  }
                  RunExport("Export M3A", "dialog.export.progress", target,
                            exports.PrepareM3a(target, M3aOptionsOf(o), o.target, o.targetProfile));
                  return true;
              });

    // The container is the filename's own choice — `.glb` embeds everything,
    // `.gltf` writes JSON + `.bin` + images — so the dialog states it.
    const bool binary = LowerExtension(gltf_.Target()) != ".gltf";
    gltf_.Draw(
        "dialog.gltf.title", "dialog.mdx.export",
        [&](GltfChoices& o) { ClipTabs(o.animations, [&] {
            ImGui::TextUnformatted(i18n::tr("dialog.gltf.prompt"));
            ImGui::TextDisabled("%s", i18n::tr(binary ? "dialog.gltf.glb" : "dialog.gltf.gltf"));
            ImGui::TextDisabled("%s", i18n::tr("dialog.gltf.units"));
            ImGui::Separator();
            ImGui::Checkbox(i18n::tr("dialog.mdx.export_textures"), &o.textures);
            ImGui::BeginDisabled(!o.textures);
            ImGui::TextDisabled("%s: png", i18n::tr("dialog.mdx.convert_to"));
            ImGui::TextDisabled("%s", i18n::tr("dialog.mdx.export_hint"));
            ImGui::EndDisabled();
            BakePhysicsRow(BakeableOf(o.bakeable, o.animations), o.bakePhysics);
            ClothDetailRow(o.cloths, o.clothDetail);
        }); },
        [&](const std::filesystem::path& target, const GltfChoices& o) {
            RememberRows([&](auto&& row) { KeptRows(o, row); });
            GltfExportOptions options;
            options.binary = binary;
            options.textures = o.textures;
            if (o.bakeable > 0) {
                options.bakePhysics = o.bakePhysics;
                if (o.bakePhysics)
                    options.bakeRuns = {ctx_.app.Edit().SharedSimulateRecording()};
                SaveExportPhysics({o.bakePhysics, LoadExportPhysics().m3BakedKeys});
            }
            options.clothDetail = ClothDetailOf(o.cloths, o.clothDetail);
            options.clips = ClipPicksOf(o.animations);
            RunExport("Export glTF", "dialog.export.progress", target, exports.PrepareGltf(target, options));
            return true;
        });

    obj_.Draw(
        "dialog.obj.title", "dialog.mdx.export",
        [&](ObjChoices& o) {
            ImGui::TextUnformatted(i18n::tr("dialog.obj.prompt"));
            ImGui::TextDisabled("%s", i18n::tr("dialog.obj.files"));
            ImGui::Separator();
            ImGui::TextUnformatted(i18n::tr("dialog.obj.axes"));
            ImGui::RadioButton(i18n::tr("dialog.obj.axes_yup"), &o.axes, 0);
            ImGui::RadioButton(i18n::tr("dialog.obj.axes_zup"), &o.axes, 1);
            ImGui::RadioButton(i18n::tr("dialog.obj.axes_native"), &o.axes, 2);
            UnitsRow(o.units, "dialog.obj.units.tip");
            ImGui::Separator();
            ImGui::TextUnformatted(i18n::tr("dialog.obj.pose"));
            ImGui::RadioButton(i18n::tr("dialog.obj.pose_bind"), &o.pose, 0);
            ImGui::BeginDisabled(!o.current);
            ImGui::RadioButton(i18n::tr("dialog.obj.pose_current"), &o.pose, 1);
            ImGui::EndDisabled();
            if (o.current)
                ImGui::TextDisabled("%s @ %.2f s", o.current->clip.c_str(), o.current->seconds);
            ImGui::Separator();
            ImGui::Checkbox(i18n::tr("dialog.obj.triangulate"), &o.triangulate);
            if (ImGui::IsItemHovered())
                ImGui::SetTooltip("%s", i18n::tr("dialog.obj.triangulate.tip"));
            ImGui::Checkbox(i18n::tr("dialog.obj.pbr"), &o.pbrExtension);
            if (ImGui::IsItemHovered())
                ImGui::SetTooltip("%s", i18n::tr("dialog.obj.pbr.tip"));
            ImGui::Checkbox(i18n::tr("dialog.mdx.export_textures"), &o.textures);
            ImGui::BeginDisabled(!o.textures);
            ImGui::TextDisabled("%s: png", i18n::tr("dialog.mdx.convert_to"));
            ImGui::EndDisabled();
            BakePhysicsRow(o.bakeable, o.bakePhysics);
        },
        [&](const std::filesystem::path& target, const ObjChoices& o) {
            RememberRows([&](auto&& row) { KeptRows(o, row); });
            ObjExportOptions options;
            options.textures = o.textures;
            options.axes = o.axes == 1   ? wem::AxisPreset::ZUpMax
                           : o.axes == 2 ? wem::AxisPreset::Native
                                         : wem::AxisPreset::YUp;
            options.units = UnitAt(o.units);
            options.triangulate = o.triangulate;
            options.pbrExtension = o.pbrExtension;
            if (o.pose == 1 && o.current)
                options.pose = *o.current;
            if (o.bakeable > 0) {
                options.bakePhysics = o.bakePhysics;
                if (o.bakePhysics)
                    options.bakeRuns = {ctx_.app.Edit().SharedSimulateRecording()};
                SaveExportPhysics({o.bakePhysics, LoadExportPhysics().m3BakedKeys});
            }
            RunExport("Export OBJ", "dialog.export.progress", target, exports.PrepareObj(target, options));
            return true;
        });

    fbx_.Draw(
        "dialog.fbx.title", "dialog.mdx.export",
        [&](FbxChoices& o) { ClipTabs(o.animations, [&] {
            ImGui::TextUnformatted(i18n::tr("dialog.fbx.prompt"));
            ImGui::TextDisabled("%s", i18n::tr("dialog.fbx.files"));
            ImGui::Separator();
            ImGui::TextUnformatted(i18n::tr("dialog.obj.axes"));
            ImGui::RadioButton(i18n::tr("dialog.obj.axes_yup"), &o.axes, 0);
            ImGui::RadioButton(i18n::tr("dialog.obj.axes_zup"), &o.axes, 1);
            ImGui::RadioButton(i18n::tr("dialog.obj.axes_native"), &o.axes, 2);
            UnitsRow(o.units, "dialog.fbx.units.tip");
            ImGui::Separator();
            ImGui::TextUnformatted(i18n::tr("dialog.fbx.clips"));
            ImGui::RadioButton(i18n::tr("dialog.fbx.clips_takes"), &o.clips, 0);
            ImGui::RadioButton(i18n::tr("dialog.fbx.clips_split"), &o.clips, 1);
            const char* rates[] = {"24", "30", "60"};
            ImGui::SetNextItemWidth(ImGui::GetFontSize() * 5.0f);
            ImGui::Combo(i18n::tr("dialog.fbx.frame_rate"), &o.frameRate, rates, 3);
            ImGui::Separator();
            ImGui::Checkbox(i18n::tr("dialog.obj.triangulate"), &o.triangulate);
            if (ImGui::IsItemHovered())
                ImGui::SetTooltip("%s", i18n::tr("dialog.obj.triangulate.tip"));
            ImGui::Checkbox(i18n::tr("dialog.mdx.export_textures"), &o.textures);
            ImGui::BeginDisabled(!o.textures);
            ImGui::TextDisabled("%s: png", i18n::tr("dialog.mdx.convert_to"));
            ImGui::Checkbox(i18n::tr("dialog.fbx.embed"), &o.embedMedia);
            if (ImGui::IsItemHovered())
                ImGui::SetTooltip("%s", i18n::tr("dialog.fbx.embed.tip"));
            ImGui::EndDisabled();
            BakePhysicsRow(BakeableOf(o.bakeable, o.animations), o.bakePhysics);
            ClothDetailRow(o.cloths, o.clothDetail);
        }); },
        [&](const std::filesystem::path& target, const FbxChoices& o) {
            RememberRows([&](auto&& row) { KeptRows(o, row); });
            FbxExportOptions options;
            options.textures = o.textures;
            options.embedMedia = o.embedMedia;
            options.axes = o.axes == 1   ? wem::AxisPreset::ZUpMax
                           : o.axes == 2 ? wem::AxisPreset::Native
                                         : wem::AxisPreset::YUp;
            options.units = UnitAt(o.units);
            options.splitClips = o.clips == 1;
            options.frameRate = o.frameRate == 0 ? 24.0f : o.frameRate == 2 ? 60.0f : 30.0f;
            options.triangulate = o.triangulate;
            if (o.bakeable > 0) {
                options.bakePhysics = o.bakePhysics;
                if (o.bakePhysics)
                    options.bakeRuns = {ctx_.app.Edit().SharedSimulateRecording()};
                SaveExportPhysics({o.bakePhysics, LoadExportPhysics().m3BakedKeys});
            }
            options.clothDetail = ClothDetailOf(o.cloths, o.clothDetail);
            options.clips = ClipPicksOf(o.animations);
            RunExport("Export FBX", "dialog.export.progress", target, exports.PrepareFbx(target, options));
            return true;
        });

    m3Save_.Draw("dialog.m3save.title", "app.save", [&](M3SaveChoices& o) { M3SaveRows(o, m3SaveError_); },
                 [&](const std::filesystem::path& target, const M3SaveChoices& o) {
                     // Stays open on failure: the one failure this has is the
                     // conversion refusing a material, and the fix for it is a
                     // box in this modal.
                     const ExportOutcome outcome = exports.SaveM3(target, M3SaveOptionsOf(o));
                     LogOutcome("Save M3", outcome);
                     m3SaveError_ = outcome.error;
                     return outcome.ok;
                 });

    BuildCommit();
}

} // namespace whiteout::flakes

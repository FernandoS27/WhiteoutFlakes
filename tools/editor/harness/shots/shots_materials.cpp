// The Materials workspace's shot scenarios: a friend of its module and its panel.

#include "edit/texture_sets.h"
#include "harness/shots/shot_host.h"
#include "harness/shots/shot_table.h"

#include "app/storage_explorer_host.h"
#include "app/viewer_app.h"
#include "edit/anim_edits.h"
#include "edit/edit_document.h"
#include "edit/edit_session.h"
#include "edit/material_edits.h"
#include "edit/material_preview.h"
#include "settings_ini.h"
#include "ui/workspaces/materials/material_panel.h"
#include "ui/workspaces/materials/materials_workspace.h"

#include <algorithm>
#include <cstdlib>
#include <optional>

namespace whiteout::flakes {

namespace wem = ::whiteout::models::wem;

namespace shots {

/// What MaterialsWorkspace and its panel name a friend.
struct MaterialsShots {
    static bool Open(const ShotHost& host, std::string_view panel);
};

} // namespace shots

// The Materials workspace: the model keeps playing (§2.2), so the harness's
// own pause is all that holds the frame still.
bool shots::MaterialsShots::Open(const ShotHost& host, std::string_view panel) {
    ViewerApp& app = host.app;
    MaterialsWorkspace& workspace = static_cast<MaterialsWorkspace&>(host.Module(Workspace::Materials));
    MaterialPanel& materialPanel = workspace.panel_;
    // New on a StarCraft model's Materials: the menu of the Art Tools' kinds.
    if (panel == "edit-materials-new") {
        if (!app.Edit().Enter())
            return false;
        app.Edit().SetWorkspace(Workspace::Materials);
        materialPanel.shotTab_ = 0;
        workspace.shotPopup_ = "##materialnew";
        return true;
    }
    if (panel == "edit-materials-library") {
        // The Library through the session, then Apply: a new material on the
        // first geoset, a copy of it, and the model rebuilt from the buffer —
        // what the by-hand check does, where the harness can see it.
        if (!app.Edit().Enter())
            return false;
        app.Edit().SetWorkspace(Workspace::Materials);
        materialPanel.shotTab_ = 0;
        edit::EditSession* session = app.Edit().Session();
        if (!session || session->Document().textures.empty())
            return false;
        wem::Document& document = session->Document();
        const u32 model = session->ModelIndex();
        if (!session->Commit(edit::AddMaterial(document, model, 0)))
            return false;
        const u32 fresh = session->MaterialPicks().slot;
        session->Commit(edit::CopyMaterial(document, model, fresh));
        session->Commit(edit::SetSectionMaterials(document, model, {{0, 0}}, fresh));
        session->MaterialPicks().slot = fresh;
        return app.Edit().Apply();
    }
    // `-hd` is the same panel, named for the HD model its baseline is taken on:
    // the six-slot Reforged form (§7.4). `-options` sets the Preview group away
    // from every default, so the shot shows each option reaching the sample.
    // `-layer` scrolls to the layer form, and `-layer-crystal` and
    // `-layer-sd-on-hd` first set its shader, so each shader's fields show.
    const bool layerShot = panel == "edit-materials-layer" ||
                           panel == "edit-materials-layer-crystal" ||
                           panel == "edit-materials-layer-sd-on-hd";
    // `-texset-loop` and `-texset-keyed` open the layer form on a texture set
    // of that kind (§7.6): the first layer the model ships one on, else one made
    // on the first geoset's material over the document's first textures.
    // `-texset-slot` is the set of an HD layer's slot past its colour map: the
    // first the model ships, else a loop made on the first HD layer's normal.
    const bool slotShot = panel == "edit-materials-texset-slot";
    const bool setShot =
        panel == "edit-materials-texset-loop" || panel == "edit-materials-texset-keyed" || slotShot;
    // `-textures-many` is New over a run of files picked at once (§5.1): three
    // new ones out of order and one the model already has.
    const bool manyShot = panel == "edit-materials-textures-many";
    if (panel == "edit-materials" || panel == "edit-materials-hd" ||
        panel == "edit-materials-delete" || panel == "edit-materials-textures" || manyShot ||
        panel == "edit-materials-options" || panel == "edit-materials-storage-pick" || layerShot || setShot) {
        if (!app.Edit().Enter())
            return false;
        app.Edit().SetWorkspace(Workspace::Materials);
        const bool textures =
            panel == "edit-materials-textures" || panel == "edit-materials-storage-pick" || manyShot;
        materialPanel.shotTab_ = textures ? 1 : 0;
        if (textures) {
            edit::EditSession* session = app.Edit().Session();
            if (!session || session->Document().textures.empty())
                return false;
            session->MaterialPicks().texture = 0;
            if (panel == "edit-materials-storage-pick") {
                materialPanel.NewTextureFromStorage();
                // WDX_PICK_FILTER narrows the picker to the files a shot selects among.
                if (const char* filter = std::getenv("WDX_PICK_FILTER"))
                    app.Explorer().FilterPickerForShot(filter);
            }
            if (manyShot)
                materialPanel.shotAdd_ = {"Textures\\Run10.blp", "Textures\\Run2.blp", "Textures\\Run1.blp",
                                          session->Document().textures[0].path};
            return true;
        }
        edit::EditSession* session = app.Edit().Session();
        if (!session)
            return false;
        // The first material a geoset wears: the Delete popup then names its
        // users and asks for the replacement it requires (§4.4).
        const wem::Model& model = session->Document().models[session->ModelIndex()];
        if (model.meshes.empty() || model.meshes[0].sections.empty())
            return panel == "edit-materials";
        session->MaterialPicks().slot = model.meshes[0].sections[0].materialSlot;
        // An `.m3` layer shot: WDX_MAT_SLOT names the material slot, and
        // WDX_M3_SLOT the `MAT_` layer slot (0-17) its form opens on. The
        // plain panel reads them too, for a form shown from its top.
        if ((layerShot || panel == "edit-materials") && wem::IsStarCraft(session->Profile())) {
            if (const char* at = std::getenv("WDX_MAT_SLOT"))
                session->MaterialPicks().slot = static_cast<u32>(std::atoi(at));
            if (const char* at = std::getenv("WDX_M3_SLOT"))
                materialPanel.shotLayer_ = static_cast<u32>(std::clamp(std::atoi(at), 0, 17));
            // WDX_M3_NEW: a material of that kind (displacement, composite,
            // volume_noise, ...) made through New first, over texture 0 and,
            // for a composite, drawing the WDX_MAT_SLOT material; its form is
            // the one shown.
            if (const char* made = std::getenv("WDX_M3_NEW")) {
                session->MaterialPicks().texture = session->Document().textures.empty() ? wem::kInvalidIndex : 0u;
                const auto& kinds = edit::M3NewKinds();
                const auto kind = std::find_if(kinds.begin(), kinds.end(), [&](const edit::M3NewKind& k) {
                    return std::string_view(k.key).substr(std::string_view("mat.m3.kind.").size()) == made;
                });
                if (kind == kinds.end())
                    return false;
                const u32 before = static_cast<u32>(model.materialSlots.size());
                materialPanel.NewM3Material(kind->kind);
                if (session->Document().models[session->ModelIndex()].materialSlots.size() == before)
                    return false;
            }
            // WDX_M3_FRESNEL: that layer given a clamped, masked fresnel
            // first, through the form's own write.
            if (std::getenv("WDX_M3_FRESNEL") != nullptr) {
                const u32 slot = session->MaterialPicks().slot;
                const wem::ProfileMaterialSet* set = model.setFor(session->Profile());
                if (!set || slot >= set->slotBindings.size() || set->slotBindings[slot].byLook.empty())
                    return false;
                const u32 material = set->slotBindings[slot].byLook[0];
                const auto* found = std::get_if<wem::native::M3Material>(&set->materials[material].Native());
                if (!found || !std::holds_alternative<wem::native::M3Standard>(found->body))
                    return false;
                wem::native::M3Material block = *found;
                const char* at = std::getenv("WDX_M3_SLOT");
                const u32 layerSlot = at ? static_cast<u32>(std::clamp(std::atoi(at), 0, 17)) : 0u;
                auto& layer = std::get<wem::native::M3Standard>(block.body).*edit::M3LayerSlots()[layerSlot].layer;
                if (!layer)
                    return false;
                edit::M3Fresnel fresnel;
                fresnel.mode = edit::M3Fresnel::Mode::Standard;
                fresnel.exponent = 2.0f;
                fresnel.min = 0.2f;
                fresnel.max = 0.8f;
                fresnel.clampPosition = true;
                fresnel.noMirror = true;
                fresnel.mask = Vector3f(0.0f, 0.0f, 0.5f);
                edit::WriteM3Fresnel(fresnel, *layer);
                if (!session->Commit(edit::SetM3MaterialBlock(session->Document(), session->ModelIndex(),
                                                              session->Profile(), material, block)))
                    return false;
            }
        }
        if (panel == "edit-materials-delete")
            materialPanel.RequestDelete();
        if (panel == "edit-materials-options") {
            edit::MaterialPreviewOptions& options = session->PreviewOptions();
            options.shape = edit::PreviewShape::Cylinder;
            options.tiling = 2;
            options.view = DebugView::Normal;
        }
        if (setShot) {
            materialPanel.shotScrollToLayer_ = true;
            wem::Document& document = session->Document();
            const u32 index = session->ModelIndex();
            const wem::ProfileId profile = session->Profile();
            const bool loop = panel == "edit-materials-texset-loop";
            const edit::TextureSetKind wanted = loop ? edit::TextureSetKind::Loop : edit::TextureSetKind::Keyed;
            // The first HD layer met, for a slot's set made here.
            u32 hdSlot = wem::kInvalidIndex;
            u32 hdLayer = 0;
            for (u32 slot = 0; slot < model.materialSlots.size(); ++slot) {
                for (u32 layer = 0;; ++layer) {
                    if (!edit::TextureSetOf(document, index, profile, slot, layer, 0).valid)
                        break;
                    for (u32 map = slotShot ? 1 : 0; map < wem::kLayerTextureSlots; ++map) {
                        const edit::TextureSetView view =
                            edit::TextureSetOf(document, index, profile, slot, layer, map);
                        if (!view.valid)
                            break;
                        if (slotShot && hdSlot == wem::kInvalidIndex) {
                            hdSlot = slot;
                            hdLayer = layer;
                        }
                        if (slotShot ? view.kind == edit::TextureSetKind::Single : view.kind != wanted)
                            continue;
                        session->MaterialPicks().slot = slot;
                        materialPanel.shotLayer_ = layer;
                        materialPanel.shotMap_ = map;
                        return true;
                    }
                }
            }
            if (slotShot) {
                if (hdSlot == wem::kInvalidIndex)
                    return false;
                session->MaterialPicks().slot = hdSlot;
                materialPanel.shotLayer_ = hdLayer;
                materialPanel.shotMap_ = 1;
                std::vector<edit::LoopFrame> frames;
                for (u32 t = 0; t < document.textures.size() && t < 3; ++t)
                    frames.push_back({t, 120});
                return edit::CommitTextureSet(
                    *session, edit::SetTextureLoop(document, index, profile, hdSlot, hdLayer, 1, frames), "shot");
            }
            const u32 slot = session->MaterialPicks().slot;
            if (loop) {
                std::vector<edit::LoopFrame> frames;
                for (u32 t = 0; t < document.textures.size() && t < 4; ++t)
                    frames.push_back({t, 100});
                return edit::CommitTextureSet(
                    *session, edit::SetTextureLoop(document, index, profile, slot, 0, 0, frames), "shot");
            }
            // Offered two textures, and the second keyed halfway through the
            // first animation: one keyed row, one waiting.
            for (u32 t = 0; t < document.textures.size() && t < 3; ++t)
                session->TextureSets().Offer(document, index, profile, slot, 0, 0, t);
            const edit::TimelineClips clips = edit::ListTimelineClips(document, index);
            if (clips.animations.empty() || document.textures.size() < 2)
                return true;
            const u32 clip = clips.animations.front();
            const wem::TrackTarget target = edit::TextureTrack(profile, slot, 0, 0);
            session->Commit(edit::AnimateTrack(document, index, clip, target, wem::geom::AttrType::U32,
                                               edit::Controller::Step));
            const edit::TextureSetView view = edit::TextureSetOf(document, index, profile, slot, 0, 0);
            const u32 other = view.texture == 0 ? 1u : 0u;
            const edit::AnimCapture capture = edit::CaptureClips(
                document, index, edit::ClipsForTrack(document, index, clip, target, wem::geom::AttrType::U32));
            const std::span<const u8> value(reinterpret_cast<const u8*>(&other), sizeof(other));
            const std::span<const u8> before(reinterpret_cast<const u8*>(&view.texture), sizeof(view.texture));
            edit::WriteTrackKey(document, index, clip, target, wem::geom::AttrType::U32,
                                edit::ClipMs(document.clips[clip]) / 2, value, before);
            session->Commit(edit::DiffClips(document, index, capture));
            return true;
        }
        if (layerShot) {
            materialPanel.shotScrollToLayer_ = true;
            const bool crystal = panel == "edit-materials-layer-crystal";
            if (crystal || panel == "edit-materials-layer-sd-on-hd") {
                const u32 slot = session->MaterialPicks().slot;
                const wem::ProfileMaterialSet* set = model.setFor(session->Profile());
                if (!set || slot >= set->slotBindings.size() || set->slotBindings[slot].byLook.empty())
                    return false;
                const auto shader = crystal ? wem::native::MdxShaderType::Crystal
                                            : wem::native::MdxShaderType::SDOnHD;
                return session->Commit(edit::SetLayerShader(session->Document(), session->ModelIndex(),
                                                            session->Profile(),
                                                            set->slotBindings[slot].byLook[0], 0, shader));
            }
        }
        return true;
    }
    return false;
}

namespace shots {

namespace {

// The shots this file takes, as scripts/ui-shots.ps1 runs them (shot_table.h).
constexpr ShotInstance kRows[] = {
    // Kael'thas's Reforged form; -hd on another HD model, so the two differ.
    {.name = "edit-materials"},
    {.name = "edit-materials-hd", .model = "$SAMPLES/WaterElementalLv2.wem"},
    {.name = "edit-materials-delete"},
    {.name = "edit-materials-textures"},
    {.name = "edit-materials-textures-many"},

    // The picker browses the installed Warcraft III, filtered to the footman.
    {.name = "edit-materials-storage-pick", .env = "WDX_PICK_FILTER=footman"},
    {.name = "edit-materials-library"},
    {.name = "edit-materials-options"},
    {.name = "edit-materials-layer"},
    {.name = "edit-materials-layer-crystal"},
    {.name = "edit-materials-layer-sd-on-hd"},
    {.name = "edit-materials-texset-slot"},
    {.name = "edit-materials-texset-loop"},
    {.name = "edit-materials-texset-keyed"},
    {.id = "edit-materials-m3",
     .name = "edit-materials",
     .model = "$SC2/marinetychus.m3",
     .env = "WDX_M3_SLOT=2\nWDX_MAT_SLOT=1"},
    {.id = "edit-materials-layer-m3",
     .name = "edit-materials-layer",
     .model = "$SC2/marinetychus.m3",
     .env = "WDX_M3_SLOT=2\nWDX_MAT_SLOT=1"},
    {.id = "edit-materials-layer-m3-fresnel",
     .name = "edit-materials-layer",
     .model = "$SC2/marinetychus.m3",
     .env = "WDX_M3_FRESNEL=1\nWDX_M3_SLOT=0"},
    {.id = "edit-materials-layer-m3-displacement",
     .name = "edit-materials-layer",
     .model = "$SC2/marinetychus.m3",
     .env = "WDX_M3_NEW=displacement"},
    {.id = "edit-materials-m3-composite",
     .name = "edit-materials",
     .model = "$SC2/marinetychus.m3",
     .env = "WDX_M3_NEW=composite\nWDX_MAT_SLOT=0"},

    // The StarCraft II forms: New's kinds.
    {.name = "edit-materials-new", .model = "$SC2/marinetychus.m3"},

    // Hovered, the model lights the sections the material under the pointer
    // dresses; measured on edit-materials at 1280 on Kael'thas.
    {.id = "edit-materials-hover", .name = "edit-materials", .args = "--ui-shot-pointer 620 450"},
};

} // namespace

const ShotScenario kMaterialsShots{"materials", kRows, &MaterialsShots::Open};

} // namespace shots

} // namespace whiteout::flakes

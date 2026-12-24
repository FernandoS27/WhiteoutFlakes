// The Fracture tool's Filling section: what the cut faces are drawn with.

#include "ui/workspaces/workshop/fracture/fracture_editor.h"

#include "app/viewer_app.h"
#include "documents/workshop_state.h"
#include "edit/edit_document.h"
#include "edit/edit_session.h"
#include "edit/element_selection.h"
#include "edit/fracture_draft.h"
#include "edit/fracture_edits.h"
#include "edit/physics_list.h"
#include "imgui_ribbon.h"
#include "localization.h"
#include "number_fields.h"
#include "ui/form_kit.h"
#include "ui/pick_lists.h"
#include "ui/widgets.h"
#include "ui/workspaces/workshop/fracture/fracture_overlay.h"
#include "ui/workspaces/workshop/tool_foot.h"

#include <imgui.h>
#include <imgui_stdlib.h>
#include <whiteout/models/wem/geometry/fracture/seeds.h>
#include <whiteout/models/wem/physics/bake.h>
#include <whiteout/models/wem/physics/switches.h>
#include <whiteout/models/wem/profile.h>

#include <cstdio>
#include <string>

namespace whiteout::flakes {

namespace {

namespace wem = ::whiteout::models::wem;

using form_kit::T;
using form_kit::Id;
using form_kit::NoteText;
using form_kit::Tip;

std::string TextureLabel(const wem::TextureRef& texture) {
    const std::size_t slash = texture.path.find_last_of("/\\");
    return slash == std::string::npos ? texture.path : texture.path.substr(slash + 1);
}

} // namespace

void FractureEditor::BuildFilling(edit::EditSession& session) {
    if (!ui::Section("fracture.filling", ui::Icon::Material, false))
        return;
    const WorkshopState::Fracture& f = ctx_.app.Edit().Workshop().fracture;
    const wem::Document& document = session.Document();
    const wem::Model& model = document.models[session.ModelIndex()];
    const std::string same = T("fracture.filling.same");
    const std::string copy = T("fracture.filling.new.copy");
    const std::string over = T("fracture.filling.new.texture");
    std::string shown = same;
    if (editing_.filling == 1)
        shown = copy;
    else if (editing_.filling == 2)
        shown = over + (editing_.fillingTexture < document.textures.size()
                            ? ": " + TextureLabel(document.textures[editing_.fillingTexture])
                            : std::string());
    else if (editing_.inside < model.materialSlots.size())
        shown = model.materialSlots[editing_.inside];
    ImGui::SetNextItemWidth(ImGui::GetFontSize() * 11.0f);
    if (ImGui::BeginCombo(Id("fracture.filling").c_str(), shown.c_str())) {
        if (ImGui::Selectable(same.c_str(), editing_.filling == 0 && editing_.inside == wem::kInvalidIndex)) {
            editing_.filling = 0;
            editing_.inside = wem::kInvalidIndex;
            dirty_ = true;
        }
        for (u32 s = 0; s < model.materialSlots.size(); ++s) {
            ImGui::PushID(static_cast<int>(s));
            if (ImGui::Selectable(model.materialSlots[s].c_str(), editing_.filling == 0 && editing_.inside == s)) {
                editing_.filling = 0;
                editing_.inside = s;
                dirty_ = true;
            }
            ImGui::PopID();
        }
        ImGui::Separator();
        // A material of its own, made with the fracture: one square by default.
        if (ImGui::Selectable(copy.c_str(), editing_.filling == 1)) {
            editing_.filling = 1;
            editing_.inside = wem::kInvalidIndex;
            editing_.fillingUvs = 1;
            dirty_ = true;
        }
        Tip("fracture.filling.new.copy.tip");
        // Over a texture: Warcraft III's and StarCraft's sets make a material that
        // way (`MaterialGame::append`).
        const wem::Game game = wem::GameOf(document.defaultProfile);
        if ((game == wem::Game::Warcraft || game == wem::Game::StarCraft) && ImGui::BeginMenu(over.c_str())) {
            for (u32 t = 0; t < document.textures.size(); ++t) {
                if (document.textures[t].path.empty())
                    continue;
                ImGui::PushID(static_cast<int>(t));
                if (ImGui::MenuItem(TextureLabel(document.textures[t]).c_str(), nullptr,
                                    editing_.filling == 2 && editing_.fillingTexture == t)) {
                    editing_.filling = 2;
                    editing_.fillingTexture = t;
                    editing_.inside = wem::kInvalidIndex;
                    editing_.fillingUvs = 1;
                    dirty_ = true;
                }
                ImGui::PopID();
            }
            ImGui::EndMenu();
        }
        ImGui::EndCombo();
    }
    Tip("fracture.filling.tip");
    // Laid over the outside's own UVs, one square would cover them.
    const bool own = editing_.filling != 0 || editing_.inside != wem::kInvalidIndex;
    const char* layouts[] = {T("fracture.filling.uvs.tiled"), T("fracture.filling.uvs.square")};
    int layout = own ? editing_.fillingUvs : 0;
    ImGui::BeginDisabled(!own);
    ImGui::SetNextItemWidth(ImGui::GetFontSize() * 7.0f);
    if (ImGui::Combo(Id("fracture.filling.uvs").c_str(), &layout, layouts, 2)) {
        editing_.fillingUvs = static_cast<u8>(layout);
        dirty_ = true;
    }
    ImGui::EndDisabled();
    Tip(own ? "fracture.filling.uvs.tip" : "fracture.filling.uvs.same.tip");
    ImGui::SameLine();
    if (layout == 0) {
        ImGui::SetNextItemWidth(ImGui::GetFontSize() * 4.0f);
        if (ui::DragFloat(Id("fracture.uv_scale").c_str(), &editing_.uvScale, 0.01f, 0.05f, 20.0f, "%.2f"))
            dirty_ = true;
        Tip("fracture.uv_scale.tip");
        return;
    }
    static constexpr u32 kSizes[] = {256, 512, 1024, 2048, 4096};
    char size[16];
    std::snprintf(size, sizeof(size), "%u", editing_.mapSize);
    ImGui::SetNextItemWidth(ImGui::GetFontSize() * 5.0f);
    if (ImGui::BeginCombo(Id("fracture.filling.map").c_str(), size)) {
        for (const u32 option : kSizes) {
            std::snprintf(size, sizeof(size), "%u", option);
            if (ImGui::Selectable(size, editing_.mapSize == option)) {
                editing_.mapSize = option;
                dirty_ = true;
            }
        }
        ImGui::EndCombo();
    }
    Tip("fracture.filling.map.tip");
    // How much texture a unit gets: many pieces are a large filling.
    if (f.draft && f.draft->result.ok() && f.draft->result.fillingIslands > 0) {
        char line[160];
        i18n::Format(line, sizeof(line), "fracture.filling.readout", f.draft->result.fillingIslands,
                     static_cast<double>(f.draft->result.fillingDensity *
                                         static_cast<f32>(f.draft->spec.mapSize)),
                     f.draft->spec.mapSize);
        NoteText(line);
    }
}

} // namespace whiteout::flakes

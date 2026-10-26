#include "ui/new_model_dialog.h"

#include "app/viewer_app.h"
#include "documents/document_loader.h"
#include "edit/edit_scope.h"
#include "io/wem/wem_import.h"
#include "localization.h"
#include "ui/ui_context.h"
#include "ui/ui_metrics.h"

#include <imgui.h>
#include <imgui_stdlib.h>

#include <memory>

namespace whiteout::flakes {

namespace {

namespace wem = ::whiteout::models::wem;

/// What the row says the profile costs or buys, beside its registry name. One
/// key per profile rather than a sentence built from the registry: what is
/// worth saying about Generic is not a longer version of what is worth saying
/// about Reforged.
const char* NoteKey(wem::ProfileId profile) {
    switch (profile) {
    case wem::ProfileId::Wc3Classic:
        return "dialog.new.note.wc3_classic";
    case wem::ProfileId::Wc3Reforged:
        return "dialog.new.note.wc3_reforged";
    case wem::ProfileId::Wc3Definitive:
        return "dialog.new.note.wc3_definitive";
    case wem::ProfileId::Sc2:
        return "dialog.new.note.sc2";
    case wem::ProfileId::Heroes:
        return "dialog.new.note.heroes";
    default:
        return "dialog.new.note.generic";
    }
}

wem::ProfileId ProfileAt(i32 selection) {
    const std::span<const wem::ProfileId> offered = edit::NewModelProfiles();
    return selection >= 0 && selection < static_cast<i32>(offered.size())
               ? offered[static_cast<usize>(selection)]
               : edit::NewModelSpec{}.profile;
}

i32 RowOf(wem::ProfileId profile) {
    const std::span<const wem::ProfileId> offered = edit::NewModelProfiles();
    for (usize i = 0; i < offered.size(); ++i)
        if (offered[i] == profile)
            return static_cast<i32>(i);
    return 0;
}

} // namespace

NewModelDialog::NewModelDialog(UiContext& ctx)
    : ctx_(ctx), selection_(RowOf(edit::NewModelSpec{}.profile)), name_(edit::kDefaultName) {}

void NewModelDialog::Open() {
    openRequested_ = true;
    asking_ = true;
}

bool NewModelDialog::Create() {
    edit::NewModelSpec spec;
    spec.profile = ProfileAt(selection_);
    spec.name = name_;

    auto held = std::make_shared<io::WemDocument>();
    held->document = edit::NewModelDocument(spec);
    // The name the document settled on, which is the spec's or the default it
    // put there: the tab, the model and the file all answer to the one name.
    held->name = held->document.name;
    const std::string title = held->name;
    // Drawn as the profile it is authored in, except Generic — no converter
    // serves it, so it draws as Reforged derived from its own set, which is
    // exactly what a Generic `.wem` opens as (EDIT_MODE_DESIGN.md §1.1).
    return ctx_.app.Loader().OpenNewWemDocument(std::move(held), edit::DrawnProfile(spec.profile),
                                                title);
}

bool NewModelDialog::CreateForShot(wem::ProfileId profile) {
    selection_ = RowOf(profile);
    name_ = edit::kDefaultName;
    return Create();
}

void NewModelDialog::Build() {
    if (openRequested_) {
        ImGui::OpenPopup(i18n::tr("dialog.new.title"));
        openRequested_ = false;
    }
    if (!asking_)
        return;

    const ImVec2 center = ImGui::GetMainViewport()->GetCenter();
    ImGui::SetNextWindowPos(center, ImGuiCond_Appearing, ImVec2(0.5f, 0.5f));
    if (!ImGui::BeginPopupModal(i18n::tr("dialog.new.title"), nullptr,
                                ImGuiWindowFlags_AlwaysAutoResize)) {
        // Esc closes a modal and tells nobody, so the flag is read back off the
        // popup rather than trusted to the two buttons below.
        asking_ = ImGui::IsPopupOpen(i18n::tr("dialog.new.title"));
        return;
    }

    // Label first: every row under this one reads left to right, and ImGui's
    // own label would trail the field.
    ImGui::TextUnformatted(i18n::tr("dialog.new.name"));
    ImGui::SameLine();
    if (ImGui::IsWindowAppearing())
        ImGui::SetKeyboardFocusHere();
    ImGui::SetNextItemWidth(ui::kSettingsFieldWidth);
    // Enter in the name field is Create: the field has the keyboard when the
    // prompt opens, and a name typed into it is an answer, not a draft.
    bool create = ImGui::InputText("##name", &name_, ImGuiInputTextFlags_EnterReturnsTrue);
    ImGui::Separator();
    ImGui::TextUnformatted(i18n::tr("dialog.new.prompt"));
    ImGui::Spacing();

    // The editable ones, in the order edit/model_create.h lists them. None is
    // ever disabled: a profile New offers is one the editor edits, which is the
    // whole of why it is on this list.
    const std::span<const wem::ProfileId> offered = edit::NewModelProfiles();
    for (usize i = 0; i < offered.size(); ++i) {
        const wem::ProfileId profile = offered[i];
        if (ImGui::RadioButton(wem::Profile(profile).displayName, selection_ == static_cast<i32>(i)))
            selection_ = static_cast<i32>(i);
        ImGui::SameLine();
        ImGui::TextDisabled("— %s", i18n::tr(NoteKey(profile)));
    }

    ImGui::Spacing();
    // Said once under the rows rather than on each of them: it is true of the
    // answer, not of any one row.
    ImGui::TextDisabled("%s", i18n::tr("dialog.new.later"));
    ImGui::Spacing();

    create |= ImGui::Button(i18n::tr("dialog.new.create"), ImVec2(ui::kDialogButtonWidth, 0));
    if (create && Create()) {
        asking_ = false;
        ImGui::CloseCurrentPopup();
    }
    ImGui::SameLine();
    if (ImGui::Button(i18n::tr("app.cancel"), ImVec2(ui::kDialogButtonWidth, 0))) {
        asking_ = false;
        ImGui::CloseCurrentPopup();
    }
    ImGui::EndPopup();
}

} // namespace whiteout::flakes

#include "ui/open_dialog.h"

#include "app/viewer_app.h"
#include "documents/document_loader.h"
#include "documents/document_manager.h"
#include "documents/model_formats.h"
#include "edit/edit_scope.h"
#include "imgui_window_chrome.h"
#include "io/wem/interchange_import.h"
#include "io/wem/wem_import.h"
#include "localization.h"
#include "ui/file_dialogs.h"
#include "ui/length_units.h"
#include "ui/text_layout.h"
#include "ui/ui_context.h"
#include "ui/ui_metrics.h"
#include "ui/widgets.h"
#include "whiteout/flakes/util/path_utf8.h"

#include <imgui.h>

#include <algorithm>
#include <cmath>
#include <cstdio>
#include <optional>

namespace whiteout::flakes {

namespace {

namespace wem = ::whiteout::models::wem;

/// Outside these, in centimetres, the largest side is no model's: a game's
/// character read at a hundredth or a hundred times its size.
constexpr f64 kSmallestSide = 5.0;
constexpr f64 kLargestSide = 20000.0;
/// The side a suggested unit brings the largest one nearest: a person's height.
constexpr f64 kTypicalSide = 200.0;

bool SameUnit(f64 a, f64 b) {
    return std::abs(a - b) <= b * 1e-4;
}

} // namespace

OpenDialog::OpenDialog(UiContext& ctx) : ctx_(ctx) {}

void OpenDialog::PickAndOpen() {
    if (const std::optional<std::filesystem::path> picked = PickModelToOpen())
        Open(*picked);
}

void OpenDialog::Open(const std::filesystem::path& path) {
    const ModelFormat* format = FindModelFormat(path);
    if (format && IsInterchangeKind(format->kind)) {
        reading_ = true;
        ctx_.app.Loader().ReadWemDocumentAsync(path, [this, path](std::shared_ptr<io::WemDocument> document) {
            reading_ = false;
            if (document)
                Ask(path, std::move(document));
        });
        return;
    }
    // Async: an `.m2` or `.m3` picked here may need a game install that is not
    // open yet, and that open is seconds long.
    ctx_.app.Loader().OpenModelAsync(path);
}

bool OpenDialog::OpenForShot() {
    const std::filesystem::path& path = ctx_.app.Documents().ActiveState().modelPath;
    auto document = ctx_.app.Loader().PeekWemDocument(path);
    if (!document)
        return false;
    Ask(path, std::move(document));
    return true;
}

void OpenDialog::Ask(const std::filesystem::path& path, std::shared_ptr<io::WemDocument> document) {
    document_ = std::move(document);
    path_ = path;
    // Only what the file carries: a derive is always an approximation, and the
    // Profiles workspace is where one is made on purpose. `Generic` names no
    // game, but the viewer draws it as Reforged and edits it as itself
    // (edit::DrawnProfile), so its row is a choice too.
    options_ = io::WemProfileOptions(document_->document);
    std::erase_if(options_, [](const io::WemProfileOption& option) { return !option.carried; });
    for (io::WemProfileOption& option : options_)
        option.supported = io::WemProfileOpenable(edit::DrawnProfile(option.profile));
    std::stable_partition(options_.begin(), options_.end(),
                          [](const io::WemProfileOption& option) { return option.supported; });
    // The profile it was saved as preselected: the document's default, which
    // Edit Mode keeps on the profile being edited.
    selection_ = 0;
    for (usize i = 0; i < options_.size(); ++i) {
        if (options_[i].supported && options_[i].profile == document_->document.defaultProfile) {
            selection_ = static_cast<i32>(i);
            break;
        }
    }
    unitCentimetres_ = document_->units.readAs;
    openRequested_ = true;
}

void OpenDialog::Clear() {
    document_.reset();
    options_.clear();
}

// Every profile the file carries, the ones this build cannot open last and
// disabled — with the reason, because a file that says "Diablo III" and a
// dialog with no Diablo III row reads as a bug.
void OpenDialog::Build() {
    BuildRefused();
    if (openRequested_) {
        ImGui::OpenPopup(i18n::tr("dialog.wem.title"));
        openRequested_ = false;
    }
    if (!document_)
        return;

    const ImVec2 center = ImGui::GetMainViewport()->GetCenter();
    ImGui::SetNextWindowPos(center, ImGuiCond_Appearing, ImVec2(0.5f, 0.5f));
    if (!ImGui::BeginPopupModal(i18n::tr("dialog.wem.title"), nullptr, ImGuiWindowFlags_AlwaysAutoResize))
        return;

    ImGui::TextUnformatted(io::PathToUtf8(path_.filename()).c_str());
    ImGui::Separator();
    ImGui::TextUnformatted(i18n::tr("dialog.wem.prompt"));
    ImGui::Spacing();

    for (usize i = 0; i < options_.size(); ++i) {
        const io::WemProfileOption& option = options_[i];
        ImGui::BeginDisabled(!option.supported);
        if (ImGui::RadioButton(option.displayName, selection_ == static_cast<i32>(i)))
            selection_ = static_cast<i32>(i);
        ImGui::EndDisabled();

        ImGui::SameLine();
        if (!option.supported)
            ImGui::TextDisabled("— %s", io::WemProfileUnsupportedReason(option.profile));
        else
            ImGui::TextDisabled("— %s", i18n::tr(option.drawn ? "dialog.wem.carried" : "dialog.wem.carried_undrawn"));
    }

    BuildUnits();

    ImGui::Spacing();
    const bool canOpen = selection_ >= 0 && selection_ < static_cast<i32>(options_.size()) &&
                         options_[static_cast<usize>(selection_)].supported;
    ImGui::BeginDisabled(!canOpen);
    if (ImGui::Button(i18n::tr("dialog.wem.open"), ImVec2(ui::kDialogButtonWidth, 0))) {
        // Synchronous, unlike File ▸ Open's model path: the file is parsed, and
        // its textures resolve against whichever install the profile names,
        // which OpenWemAs opens on the way through.
        io::ReadUnitsAs(*document_, unitCentimetres_);
        ctx_.app.Loader().OpenWemAs(path_, document_, options_[static_cast<usize>(selection_)].profile);
        Clear();
        ImGui::CloseCurrentPopup();
    }
    ImGui::EndDisabled();
    ImGui::SameLine();
    if (ImGui::Button(i18n::tr("app.cancel"), ImVec2(ui::kDialogButtonWidth, 0))) {
        Clear();
        ImGui::CloseCurrentPopup();
    }
    ImGui::EndPopup();
}

void OpenDialog::SayRefused(const std::filesystem::path& path, const std::string& why) {
    refused_.push_back({io::PathToUtf8(path.filename()), why});
}

void OpenDialog::BuildRefused() {
    if (refused_.empty())
        return;
    ImGui::SetNextWindowPos(ImGui::GetMainViewport()->GetCenter(), ImGuiCond_Appearing,
                            ImVec2(0.5f, 0.5f));
    const std::string title = std::string(i18n::tr("dialog.refused.title")) + "###open_refused";
    bool open = true;
    if (ui::BeginToolWindow(title.c_str(), &open, ImGuiWindowFlags_AlwaysAutoResize)) {
        const f32 wrap = ImGui::GetFontSize() * 26.0f;
        for (const Refused& file : refused_) {
            ui::WrappedText(i18n::Formatted("dialog.refused.text", file.name.c_str()), wrap);
            if (!file.why.empty())
                ui::WrappedTextDisabled(file.why, wrap);
            ImGui::Spacing();
        }
        if (ImGui::Button(i18n::tr("app.close"), ImVec2(ui::kDialogButtonWidth, 0)))
            open = false;
    }
    ImGui::End();
    if (!open)
        refused_.clear();
}

void OpenDialog::BuildUnits() {
    const io::FileUnits& units = document_->units;
    if (units.source == io::UnitSource::None)
        return;
    ImGui::Separator();

    // The five units, and the file's own first when it is none of them.
    const std::optional<wem::LengthUnit> stated = wem::LengthUnitOf(units.stated);
    const std::optional<wem::LengthUnit> chosen = wem::LengthUnitOf(unitCentimetres_);
    char custom[64];
    std::snprintf(custom, sizeof(custom), i18n::tr("dialog.wem.units_custom"), units.stated);
    ImGui::AlignTextToFramePadding();
    ImGui::TextUnformatted(i18n::tr("dialog.wem.units"));
    ImGui::SameLine();
    ImGui::SetNextItemWidth(ImGui::GetFontSize() * 9.0f);
    if (ImGui::BeginCombo("##units", chosen ? i18n::tr(ui::LengthUnitKey(*chosen)) : custom)) {
        if (!stated && ImGui::Selectable(custom, !chosen))
            unitCentimetres_ = units.stated;
        for (const wem::LengthUnit unit : wem::kLengthUnits) {
            if (ImGui::Selectable(i18n::tr(ui::LengthUnitKey(unit)), chosen == unit))
                unitCentimetres_ = wem::CentimetresPer(unit);
        }
        ImGui::EndCombo();
    }
    ImGui::SameLine();
    const bool declared = units.source == io::UnitSource::Declared;
    if (units.source == io::UnitSource::Assumed) {
        ImGui::TextDisabled("%s", i18n::tr("dialog.wem.units_assumed"));
    } else if (SameUnit(unitCentimetres_, units.stated)) {
        ImGui::TextDisabled("%s", i18n::tr(declared ? "dialog.wem.units_declared" : "dialog.wem.units_format"));
    } else {
        char says[128];
        std::snprintf(says, sizeof(says),
                      i18n::tr(declared ? "dialog.wem.units_instead_file" : "dialog.wem.units_instead_format"),
                      stated ? wem::LengthUnitSymbol(*stated) : custom);
        ImGui::TextDisabled("%s", says);
    }

    // The size the model opens at. The document holds centimetres read at
    // `readAs`, so the choice scales them; WEM's +X is the model's depth, +Y
    // its width and +Z its height.
    const wem::Extent& bounds = document_->document.bounds;
    if (!bounds.valid())
        return;
    const f64 scale = unitCentimetres_ / units.readAs;
    const f64 width = (bounds.maximum.y - bounds.minimum.y) * scale;
    const f64 depth = (bounds.maximum.x - bounds.minimum.x) * scale;
    const f64 height = (bounds.maximum.z - bounds.minimum.z) * scale;
    const wem::LengthUnit shown = chosen.value_or(wem::LengthUnit::Centimetre);
    const f64 per = wem::CentimetresPer(shown);
    ImGui::TextDisabled("%s: %.3g × %.3g × %.3g %s", i18n::tr("dialog.wem.size"), width / per,
                        depth / per, height / per, wem::LengthUnitSymbol(shown));

    // A size no model has is said, with the unit that would make it a
    // person's: a ripped model in metres that declares centimetres is 3 cm.
    const f64 largest = std::max({width, depth, height});
    if (!(largest > 0.0) || (largest >= kSmallestSide && largest <= kLargestSide))
        return;
    const f64 fileUnits = largest / unitCentimetres_;
    const wem::LengthUnit suggested = *std::min_element(
        wem::kLengthUnits.begin(), wem::kLengthUnits.end(), [&](wem::LengthUnit a, wem::LengthUnit b) {
            return std::abs(std::log(fileUnits * wem::CentimetresPer(a) / kTypicalSide)) <
                   std::abs(std::log(fileUnits * wem::CentimetresPer(b) / kTypicalSide));
        });
    ImGui::TextColored(ui::CautionInk(),
                       "%s", i18n::tr(largest < kSmallestSide ? "dialog.wem.units_small" : "dialog.wem.units_large"));
    if (chosen != suggested) {
        char label[96];
        std::snprintf(label, sizeof(label), i18n::tr("dialog.wem.units_try"),
                      i18n::tr(ui::LengthUnitKey(suggested)));
        ImGui::SameLine();
        if (ImGui::SmallButton(label))
            unitCentimetres_ = wem::CentimetresPer(suggested);
    }
}

} // namespace whiteout::flakes

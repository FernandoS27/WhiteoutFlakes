#include "ui/print_dialog.h"

#include "app/viewer_app.h"
#include "documents/document_manager.h"
#include "edit/edit_document.h"
#include "export/model_export_service.h"
#include "export/print/print_export.h"
#include "io/wem/wem_import.h"
#include "localization.h"
#include "number_fields.h"
#include "settings_ini.h"
#include "ui/save_target.h"
#include "ui/text_layout.h"
#include "ui/ui_context.h"
#include "ui/widgets.h"
#include "whiteout/flakes/util/path_utf8.h"

#include <imgui.h>
#include <imgui_stdlib.h>
#include <nfd.hpp>

#include <algorithm>
#include <atomic>
#include <cmath>
#include <cstdio>
#include <thread>
#include <type_traits>

namespace whiteout::flakes {

/// One parts run at a time. Joined, never detached: a dialog that goes away
/// first stops the run's next wait on the host thread.
struct PrintDialog::Listing {
    std::thread thread;
    std::atomic<bool> done{false};
    std::atomic<bool> stop{false};
    std::shared_ptr<PrintExportReport> report = std::make_shared<PrintExportReport>();
    std::string error;
    std::string forKey;

    ~Listing() {
        stop = true;
        if (thread.joinable())
            thread.join();
    }
};

namespace {

constexpr u32 kAtlasSizes = 3; // 1024, 2048, 4096

/// The rows Settings keeps under `[Export]`; the pose and the parts are the
/// model's, and are not.
template <class Choices, class Row>
void KeptRows(Choices& o, Row&& row) {
    row("PrintFor", o.preset, 0, static_cast<f64>(PrintFor::Count) - 1);
    row("PrintHeight", o.heightMm, 5.0, 2000.0);
    row("PrintWall", o.wallMm, 0.1, 10.0);
    row("PrintUnite", o.unite, 0, 1);
    row("PrintBase", o.base, 0, static_cast<f64>(PrintBase::Count) - 1);
    row("Print3mf", o.files.threeMf, 0, 1);
    row("PrintStl", o.files.stl, 0, 1);
    row("PrintGlb", o.files.glb, 0, 1);
    row("PrintObj", o.files.obj, 0, 1);
    row("PrintPly", o.files.ply, 0, 1);
    row("PrintColour", o.colour, 0, 3);
    row("PrintAtlas", o.atlas, 0, kAtlasSizes - 1);
    row("PrintGlow", o.glowAsColour, 0, 1);
    row("PrintLit", o.printLitBuildings, 0, 1);
    row("PrintExactOutline", o.exactOutline, 0, 1);
    row("PrintColourDetail", o.colourDetailMm, 0.1, 5.0);
    row("PrintFilaments", o.filaments, 2, 16);
    row("PrintTeamFilament", o.teamFilament, 0, 1);
    row("PrintSlicerPaint", o.slicerPaint, 0, 1);
}

/// The Colour tab's radio, in the order its values were first kept.
PrintDelivery DeliveryOf(i32 colour) {
    switch (colour) {
    case 1: return PrintDelivery::None;
    case 2: return PrintDelivery::VertexColours;
    case 3: return PrintDelivery::Filaments;
    default: return PrintDelivery::Texture;
    }
}

/// The `#RRGGBB` words of @p text, split at spaces and commas.
std::vector<std::string> ColourWords(const std::string& text) {
    std::vector<std::string> words;
    std::string word;
    for (const char c : text + ' ') {
        if (c == ' ' || c == ',' || c == ';') {
            if (!word.empty())
                words.push_back(std::move(word));
            word.clear();
        } else {
            word += c;
        }
    }
    return words;
}

template <class Choices>
void Recall(Choices& o) {
    std::vector<ExportRow> rows;
    KeptRows(o, [&](const char* key, auto& field, f64, f64) { rows.push_back({key, static_cast<f64>(field)}); });
    LoadExportRows(rows);
    usize i = 0;
    KeptRows(o, [&](const char*, auto& field, f64 low, f64 high) {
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

template <class Choices>
void Remember(const Choices& o) {
    std::vector<ExportRow> rows;
    KeptRows(o, [&](const char* key, const auto& field, f64, f64) { rows.push_back({key, static_cast<f64>(field)}); });
    SaveExportRows(rows);
}

void Tip(const char* key) {
    if (ImGui::IsItemHovered(ImGuiHoveredFlags_AllowWhenDisabled))
        ImGui::SetTooltip("%s", i18n::tr(key));
}

const char* VerdictKey(PrintPartVerdict verdict) {
    switch (verdict) {
    case PrintPartVerdict::Light:
        return "dialog.print.verdict.light";
    case PrintPartVerdict::Faint:
        return "dialog.print.verdict.faint";
    case PrintPartVerdict::ViewHidden:
        return "dialog.print.verdict.view_hidden";
    case PrintPartVerdict::Picked:
    case PrintPartVerdict::PickedOff:
        return "dialog.print.verdict.picked";
    case PrintPartVerdict::Prints:
        break;
    }
    return "dialog.print.verdict.prints";
}

} // namespace

PrintDialog::PrintDialog(UiContext& ctx, RunExportFn runExport) : ctx_(ctx), runExport_(std::move(runExport)) {}

PrintDialog::~PrintDialog() = default;

void PrintDialog::Prepare() {
    ctx_.app.Edit().PrepareExport();
    Choices& o = modal_.Values();
    Recall(o);
    o.current = ctx_.app.Exports().CurrentPose();
    o.pose = o.current ? 0 : 1;
    o.bakeable = ctx_.app.Exports().PhysicsClips();
    o.bakePhysics = LoadExportPhysics().bakePhysics;
    o.showTab = -1;
}

void PrintDialog::Export() {
    // The two files every printer's software opens; the rest are ticked inside.
    const nfdu8filteritem_t filters[] = {{"3MF (3D printing)", "3mf"}, {"STL (3D printing)", "stl"}};
    const std::filesystem::path target = ui::PickSaveTarget(ctx_.app, filters);
    if (target.empty())
        return;
    Prepare();
    modal_.Open(target);
}

void PrintDialog::OpenForShot(const std::filesystem::path& target, int tab) {
    Prepare();
    modal_.Values().showTab = tab;
    modal_.Open(target);
}

bool PrintDialog::Working() const {
    return (listing_ && !listing_->done) || (checking_ && !checking_->done);
}

PrintExportOptions PrintDialog::OptionsOf(const Choices& o, bool remember) const {
    PrintExportOptions options;
    options.preset = static_cast<PrintFor>(std::clamp(o.preset, 0, static_cast<i32>(PrintFor::Count) - 1));
    if (o.pose == 0 && o.current)
        options.pose = *o.current;
    options.heightMm = o.heightMm;
    options.wallMm = o.wallMm;
    options.unite = o.unite;
    options.base = static_cast<PrintBase>(std::clamp(o.base, 0, static_cast<i32>(PrintBase::Count) - 1));
    options.files = o.files;
    options.colour = DeliveryOf(o.colour);
    options.atlasSize = 1024u << std::clamp(o.atlas, 0, static_cast<i32>(kAtlasSizes) - 1);
    options.glowAsColour = o.glowAsColour;
    options.printLitBuildings = o.printLitBuildings;
    options.exactOutline = o.exactOutline;
    options.colourDetailMm = o.colourDetailMm;
    options.filaments = static_cast<u32>(std::clamp(o.filaments, 2, 16));
    options.filamentColours = ColourWords(o.ownColours);
    options.teamFilament = o.teamFilament;
    options.slicerPaint = o.slicerPaint;
    for (const Choices::Part& part : o.parts)
        if (part.pick.prints != part.rulePrints || part.pick.rule != PrintOpenRule::Auto)
            options.parts.push_back(part.pick);
    if (o.bakeable > 0) {
        options.bakePhysics = o.bakePhysics;
        if (o.bakePhysics)
            options.bakeRuns = {ctx_.app.Edit().SharedSimulateRecording()};
        if (remember)
            SaveExportPhysics({o.bakePhysics, LoadExportPhysics().m3BakedKeys});
    }
    if (remember)
        Remember(o);
    return options;
}

void PrintDialog::PrintRows(Choices& o) {
    const f32 em = ImGui::GetFontSize();
    const char* presets[] = {i18n::tr("dialog.print.for.any"), i18n::tr("dialog.print.for.filament"),
                             i18n::tr("dialog.print.for.resin"), i18n::tr("dialog.print.for.powder"),
                             i18n::tr("dialog.print.for.colour")};
    ImGui::SetNextItemWidth(em * 12.0f);
    if (ImGui::Combo(i18n::tr("dialog.print.for"), &o.preset, presets, IM_ARRAYSIZE(presets))) {
        // The preset fills the wall and the files; both stay the user's.
        PrintExportOptions preset = OptionsOf(o, false);
        ApplyPrintPreset(preset, static_cast<PrintFor>(o.preset));
        o.wallMm = preset.wallMm;
        o.files = preset.files;
    }
    Tip("dialog.print.for.tip");

    ImGui::Separator();
    ImGui::TextUnformatted(i18n::tr("dialog.print.pose"));
    ImGui::BeginDisabled(!o.current);
    ImGui::RadioButton(i18n::tr("dialog.print.pose_screen"), &o.pose, 0);
    ImGui::EndDisabled();
    if (o.current) {
        ImGui::SameLine();
        ImGui::TextDisabled("%s @ %.2f s", o.current->clip.c_str(), o.current->seconds);
    }
    ImGui::RadioButton(i18n::tr("dialog.print.pose_bind"), &o.pose, 1);

    ImGui::Separator();
    ImGui::SetNextItemWidth(em * 7.0f);
    ui::InputFloat(i18n::tr("dialog.print.height"), &o.heightMm, 0.0f, 0.0f, "%.1f");
    o.heightMm = std::clamp(o.heightMm, 5.0f, 2000.0f);
    Tip("dialog.print.height.tip");
    ImGui::SetNextItemWidth(em * 7.0f);
    ui::InputFloat(i18n::tr("dialog.print.wall"), &o.wallMm, 0.0f, 0.0f, "%.2f");
    o.wallMm = std::clamp(o.wallMm, 0.1f, 10.0f);
    Tip("dialog.print.wall.tip");
    ImGui::Checkbox(i18n::tr("dialog.print.unite"), &o.unite);
    Tip("dialog.print.unite.tip");
    const char* bases[] = {i18n::tr("dialog.print.base.none"), i18n::tr("dialog.print.base.round"),
                           i18n::tr("dialog.print.base.square")};
    ImGui::SetNextItemWidth(em * 9.0f);
    ImGui::Combo(i18n::tr("dialog.print.base"), &o.base, bases, IM_ARRAYSIZE(bases));
    Tip("dialog.print.base.tip");

    ImGui::Separator();
    ImGui::TextUnformatted(i18n::tr("dialog.print.files"));
    Tip("dialog.print.files.tip");
    ImGui::Checkbox("3MF", &o.files.threeMf);
    ImGui::SameLine();
    ImGui::Checkbox("STL", &o.files.stl);
    ImGui::SameLine();
    ImGui::Checkbox("GLB", &o.files.glb);
    ImGui::SameLine();
    ImGui::Checkbox(i18n::tr("dialog.print.files.obj"), &o.files.obj);
    ImGui::SameLine();
    ImGui::Checkbox("PLY", &o.files.ply);
    ImGui::TextDisabled("%s", i18n::tr("dialog.print.files.named"));

    if (o.bakeable > 0) {
        ImGui::Separator();
        char label[128];
        std::snprintf(label, sizeof(label), i18n::tr("dialog.export.bake_physics"), static_cast<unsigned>(o.bakeable));
        ImGui::Checkbox((std::string(label) + "###bakephysics").c_str(), &o.bakePhysics);
        Tip("dialog.export.bake_physics.tip");
    }
}

void PrintDialog::ColourRows(Choices& o) {
    const f32 em = ImGui::GetFontSize();
    // Listed from the most colour to none; the values keep their first order.
    const std::pair<i32, const char*> choices[] = {{0, "dialog.print.colour.texture"},
                                                   {2, "dialog.print.colour.vertex"},
                                                   {3, "dialog.print.colour.filaments"},
                                                   {1, "dialog.print.colour.none"}};
    const char* hint = "dialog.print.colour.texture.hint";
    for (const auto& [value, key] : choices) {
        ImGui::RadioButton(i18n::tr(key), &o.colour, value);
        if (o.colour == value)
            hint = value == 0 ? "dialog.print.colour.texture.hint"
                 : value == 2 ? "dialog.print.colour.vertex.hint"
                 : value == 3 ? "dialog.print.colour.filaments.hint"
                              : "dialog.print.colour.none.hint";
    }
    ui::WrappedTextDisabled(i18n::tr(hint), em * 30.0f);

    ImGui::Separator();
    ImGui::BeginDisabled(o.colour != 0);
    const char* sizes[] = {"1024", "2048", "4096"};
    ImGui::SetNextItemWidth(em * 7.0f);
    ImGui::Combo(i18n::tr("dialog.print.atlas"), &o.atlas, sizes, IM_ARRAYSIZE(sizes));
    Tip("dialog.print.atlas.tip");
    ImGui::EndDisabled();
    ImGui::BeginDisabled(o.colour != 2);
    ImGui::SetNextItemWidth(em * 7.0f);
    ui::InputFloat(i18n::tr("dialog.print.detail"), &o.colourDetailMm, 0.0f, 0.0f, "%.2f");
    o.colourDetailMm = std::clamp(o.colourDetailMm, 0.1f, 5.0f);
    Tip("dialog.print.detail.tip");
    ImGui::EndDisabled();
    ImGui::BeginDisabled(o.colour != 3);
    ImGui::SetNextItemWidth(em * 7.0f);
    ui::InputInt(i18n::tr("dialog.print.filaments.count"), &o.filaments);
    o.filaments = std::clamp(o.filaments, 2, 16);
    Tip("dialog.print.filaments.count.tip");
    ImGui::SetNextItemWidth(em * 16.0f);
    ImGui::InputTextWithHint(i18n::tr("dialog.print.filaments.own"), "#C0A060 #303030", &o.ownColours);
    Tip("dialog.print.filaments.own.tip");
    ImGui::Checkbox(i18n::tr("dialog.print.filaments.team"), &o.teamFilament);
    Tip("dialog.print.filaments.team.tip");
    ImGui::Checkbox(i18n::tr("dialog.print.filaments.paint"), &o.slicerPaint);
    Tip("dialog.print.filaments.paint.tip");
    ImGui::EndDisabled();
    ImGui::Separator();
    ImGui::BeginDisabled(o.colour == 1);
    ImGui::Checkbox(i18n::tr("dialog.print.glow"), &o.glowAsColour);
    Tip("dialog.print.glow.tip");
    ImGui::Checkbox(i18n::tr("dialog.print.lit"), &o.printLitBuildings);
    Tip("dialog.print.lit.tip");
    ImGui::EndDisabled();
}

std::string PrintDialog::ModelKey(const Choices& o) const {
    const ExportPose* pose = o.pose == 0 && o.current ? &*o.current : nullptr;
    char at[96] = "bind";
    if (pose)
        std::snprintf(at, sizeof(at), "%s@%.3f/%.3f", pose->clip.c_str(), pose->seconds, pose->worldSeconds);
    return io::PathToUtf8(ctx_.app.Documents().ActiveState().modelPath) + '|' + at;
}

std::shared_ptr<PrintDialog::Listing> PrintDialog::RunDry(const Choices& o, std::string key, bool partsOnly) {
    PrintExportOptions options = OptionsOf(o, false);
    if (partsOnly)
        options.parts.clear(); // the rule's verdicts; the picks are laid on in the tab
    auto listing = std::make_shared<Listing>();
    listing->forKey = std::move(key);
    ExportRun run = ctx_.app.Exports().PreparePrintDry(options, listing->report, partsOnly);
    std::shared_ptr<HostCalls> host = ctx_.app.Exports().Host();
    Listing* out = listing.get();
    listing->thread = std::thread([out, run = std::move(run), host] {
        io::ExportProgress progress;
        progress.cancelled = [out] { return out->stop.load(); };
        ExportHooks hooks;
        hooks.progress = &progress;
        hooks.onHost = [&](const std::function<void()>& work) {
            return host->Call(work, [&] { return out->stop.load(); });
        };
        const ExportOutcome outcome = run(hooks);
        out->error = outcome.error;
        out->done = true;
    });
    return listing;
}

void PrintDialog::ListParts(Choices& o) {
    const std::string key = ModelKey(o);
    if (listing_ && listing_->done && listing_->forKey == key) {
        // Each new row keeps the pick the same part had before.
        std::vector<Choices::Part> rows;
        for (const PrintPartSummary& summary : listing_->report->parts) {
            Choices::Part part;
            part.pick = PrintPartPick{summary.model, summary.mesh, summary.section, summary.prints};
            part.pick.actor = summary.actor;
            part.name = summary.name;
            part.verdict = static_cast<u8>(summary.verdict);
            part.rulePrints = summary.prints;
            part.triangles = summary.triangles;
            for (const Choices::Part& was : o.parts)
                if (was.pick.actor == part.pick.actor && was.pick.model == part.pick.model &&
                    was.pick.mesh == part.pick.mesh && was.pick.section == part.pick.section && was.name == part.name)
                    part.pick = was.pick;
            rows.push_back(std::move(part));
        }
        o.parts = std::move(rows);
        o.partsError = o.parts.empty() ? listing_->error : std::string();
        o.partsFor = key;
        listing_.reset();
        return;
    }
    if (o.partsFor == key || (listing_ && !listing_->done))
        return; // listed, or a run for another pose is still out
    listing_.reset();
    listing_ = RunDry(o, key, true);
}

void PrintDialog::PartRows(Choices& o) {
    ListParts(o);
    const f32 em = ImGui::GetFontSize();
    if (o.partsFor.empty() || (listing_ && !listing_->done)) {
        ImGui::TextDisabled("%s", i18n::tr("dialog.print.parts.listing"));
        return;
    }
    if (o.parts.empty()) {
        ImGui::TextUnformatted(i18n::tr("dialog.print.parts.failed"));
        ImGui::TextDisabled("%s", o.partsError.c_str());
        return;
    }
    ImGui::TextDisabled("%s", i18n::tr("dialog.print.parts.tip"));
    const ImGuiTableFlags flags = ImGuiTableFlags_RowBg | ImGuiTableFlags_BordersInnerH | ImGuiTableFlags_ScrollY |
                                  ImGuiTableFlags_SizingFixedFit;
    if (!ImGui::BeginTable("##printparts", 4, flags, ImVec2(em * 40.0f, em * 18.0f)))
        return;
    ImGui::TableSetupScrollFreeze(0, 1);
    ImGui::TableSetupColumn(i18n::tr("dialog.print.parts.part"), ImGuiTableColumnFlags_WidthStretch);
    ImGui::TableSetupColumn(i18n::tr("dialog.print.parts.why"));
    ImGui::TableSetupColumn(i18n::tr("dialog.print.parts.triangles"));
    ImGui::TableSetupColumn(i18n::tr("dialog.print.parts.open"));
    ImGui::TableHeadersRow();
    const char* rules[] = {i18n::tr("dialog.print.rule.auto"), i18n::tr("dialog.print.rule.fill"),
                           i18n::tr("dialog.print.rule.thicken")};
    for (usize i = 0; i < o.parts.size(); ++i) {
        Choices::Part& part = o.parts[i];
        ImGui::PushID(static_cast<int>(i));
        ImGui::TableNextRow();
        ImGui::TableNextColumn();
        ImGui::Checkbox(part.name.c_str(), &part.pick.prints);
        ImGui::TableNextColumn();
        const bool picked = part.pick.prints != part.rulePrints;
        ImGui::TextDisabled("%s", i18n::tr(picked ? "dialog.print.verdict.picked"
                                                  : VerdictKey(static_cast<PrintPartVerdict>(part.verdict))));
        ImGui::TableNextColumn();
        ImGui::Text("%u", part.triangles);
        ImGui::TableNextColumn();
        int rule = static_cast<int>(part.pick.rule);
        ImGui::SetNextItemWidth(em * 7.0f);
        ImGui::BeginDisabled(!part.pick.prints);
        if (ImGui::Combo("##rule", &rule, rules, IM_ARRAYSIZE(rules)))
            part.pick.rule = static_cast<PrintOpenRule>(rule);
        ImGui::EndDisabled();
        Tip("dialog.print.rule.tip");
        ImGui::PopID();
    }
    ImGui::EndTable();
    ImGui::Checkbox(i18n::tr("dialog.print.exact"), &o.exactOutline);
    Tip("dialog.print.exact.tip");
}

bool PrintDialog::Checked(Choices& o) {
    // What the solid depends on. The files, the atlas and the delivery are the
    // write's: the delivery's word under Serves is read as the tab draws.
    std::string key = ModelKey(o);
    char shape[128];
    std::snprintf(shape, sizeof(shape), "|%d|%.3f|%.3f|%d|%d|%d|%d|%d|%d", o.preset, o.heightMm, o.wallMm,
                  o.unite ? 1 : 0, o.base, o.bakePhysics ? 1 : 0, o.glowAsColour ? 1 : 0,
                  o.printLitBuildings ? 1 : 0, o.exactOutline ? 1 : 0);
    key += shape;
    for (const Choices::Part& part : o.parts)
        if (part.pick.prints != part.rulePrints || part.pick.rule != PrintOpenRule::Auto)
            key += '|' + std::to_string(part.pick.actor) + '.' + std::to_string(part.pick.model) + '.' +
                   std::to_string(part.pick.mesh) + '.' + std::to_string(part.pick.section) +
                   (part.pick.prints ? '+' : '-') + std::to_string(static_cast<int>(part.pick.rule));
    if (checking_ && checking_->done && checking_->forKey == key) {
        o.check = checking_->report;
        o.checkError = checking_->error;
        o.checkFor = std::move(key);
        checking_.reset();
        return true;
    }
    if (o.checkFor == key)
        return true;
    if (!checking_ || checking_->done) { // else a run for other choices is still out
        checking_.reset();
        checking_ = RunDry(o, std::move(key), false);
    }
    return false;
}

void PrintDialog::CheckRows(Choices& o) {
    namespace gp = ::whiteout::models::wem::geom::print;
    if (!Checked(o)) {
        ImGui::TextDisabled("%s", i18n::tr("dialog.print.check.running"));
        return;
    }
    const PrintExportReport& report = *o.check;
    if (!report.ok) {
        ui::ErrorText(i18n::tr("dialog.print.check.failed"),
                      (report.error.empty() ? o.checkError : report.error).c_str());
        return;
    }
    const gp::PrintReport& check = report.check;
    const f32 em = ImGui::GetFontSize();
    char text[192];
    const auto say = [&](const char* key, auto... values) -> const char* {
        i18n::Format(text, sizeof(text), key, values...);
        return text;
    };
    if (!ImGui::BeginTable("##printcheck", 2, ImGuiTableFlags_SizingFixedFit))
        return;
    const auto row = [&](const char* label) {
        ImGui::TableNextRow();
        ImGui::TableNextColumn();
        ImGui::TextDisabled("%s", label);
        ImGui::TableNextColumn();
    };
    const auto gap = [&] { ImGui::TableNextRow(0, em * 0.6f); };

    row(i18n::tr("dialog.print.check.level"));
    switch (check.level) {
    case gp::PrintLevel::Broken: {
        ImGui::TextUnformatted(i18n::tr("dialog.print.check.level.broken"));
        const std::pair<u32, const char*> errors[] = {
            {check.openEdges, "dialog.print.check.open_edges"},
            {check.nonManifoldEdges, "dialog.print.check.shared_edges"},
            {check.misWoundEdges, "dialog.print.check.miswound_edges"},
            {check.inwardShells, "dialog.print.check.inward_shells"},
            {check.zeroAreaFaces, "dialog.print.check.flat_faces"},
        };
        for (const auto& [count, key] : errors)
            if (count != 0)
                ImGui::BulletText("%s", say(key, count));
        if (check.tooFewTriangles)
            ImGui::BulletText("%s", i18n::tr("dialog.print.check.too_few"));
        break;
    }
    case gp::PrintLevel::Closed:
        ImGui::TextUnformatted(check.crossingBetween == 0
                                   ? say("dialog.print.check.level.closed", check.crossingWithin)
                                   : say("dialog.print.check.level.crossing", check.crossingBetween,
                                         check.crossingWithin));
        break;
    case gp::PrintLevel::OneSkin:
        ImGui::TextUnformatted(i18n::tr("dialog.print.check.level.one_skin"));
        break;
    }
    if (check.thinShare > 0.0f) {
        row(i18n::tr("dialog.print.check.walls"));
        ImGui::TextUnformatted(check.thinShare >= 0.001f ? say("dialog.print.check.walls.share",
                                                               static_cast<f64>(check.thinShare) * 100.0,
                                                               static_cast<f64>(check.thinnest))
                                                         : say("dialog.print.check.walls.sliver",
                                                               static_cast<f64>(check.thinnest)));
    }
    if (check.cavities != 0) {
        row(i18n::tr("dialog.print.check.voids"));
        ImGui::TextUnformatted(say("dialog.print.check.voids.count", check.cavities));
    }

    gap();
    PrintExportOptions delivered;
    delivered.colour = DeliveryOf(o.colour);
    delivered.wallMm = o.wallMm;
    const PrintServesLine serves = ServesOf(check, delivered);
    const std::pair<const char*, PrintServes> processes[] = {
        {"dialog.print.check.filament", serves.filament},
        {"dialog.print.check.resin", serves.filament},
        {"dialog.print.check.powder", serves.powder},
        {"dialog.print.check.colour", serves.colour},
    };
    for (const auto& [process, word] : processes) {
        row(i18n::tr(process));
        switch (word) {
        case PrintServes::Ok:
            ImGui::TextUnformatted(i18n::tr("dialog.print.serves.ok"));
            break;
        case PrintServes::OkBetterOneSkin:
            ImGui::TextUnformatted(i18n::tr("dialog.print.serves.ok_one_skin"));
            break;
        case PrintServes::NotClosed:
            ImGui::TextUnformatted(i18n::tr("dialog.print.serves.not_closed"));
            break;
        case PrintServes::ThinWalls:
            ImGui::TextUnformatted(i18n::tr("dialog.print.serves.thin_walls"));
            break;
        case PrintServes::LoosePieces:
            ImGui::TextUnformatted(say("dialog.print.serves.loose", check.loosePieces));
            break;
        case PrintServes::NoColour:
            ImGui::TextUnformatted(i18n::tr("dialog.print.serves.no_colour"));
            break;
        case PrintServes::ThinForColour:
            ImGui::TextUnformatted(say("dialog.print.serves.thin_for_colour", static_cast<f64>(o.wallMm)));
            break;
        }
    }

    gap();
    row(i18n::tr("dialog.print.check.size"));
    ImGui::TextUnformatted(say("dialog.print.check.size.mm", static_cast<f64>(report.sizeMm.x),
                               static_cast<f64>(report.sizeMm.y), static_cast<f64>(report.sizeMm.z)));
    if (report.modelCmPerMm > 0.0f) {
        ImGui::SameLine();
        ImGui::TextDisabled("%s", say("dialog.print.check.size.scale", static_cast<f64>(report.modelCmPerMm)));
    }
    if (check.volume > 0.0) {
        row(i18n::tr("dialog.print.check.volume"));
        ImGui::TextUnformatted(say("dialog.print.check.volume.cm3", check.volume / 1000.0)); // mm³
    }
    row(i18n::tr("dialog.print.parts.triangles"));
    ImGui::Text("%u", check.triangles);
    const auto leftOut = static_cast<u32>(
        std::count_if(report.parts.begin(), report.parts.end(), [](const PrintPartSummary& part) { return !part.prints; }));
    if (leftOut != 0) {
        row(i18n::tr("dialog.print.check.left_out"));
        ImGui::TextUnformatted(say("dialog.print.check.left_out.count", leftOut));
    }
    ImGui::EndTable();

    // The print's own findings, in the words the log has them.
    const auto all = report.diagnostics.all();
    if (all.size() > report.conversionDiagnostics) {
        ImGui::Separator();
        ImGui::TextDisabled("%s", i18n::tr("dialog.print.check.notes"));
        for (std::size_t i = report.conversionDiagnostics; i < all.size(); ++i)
            ImGui::BulletText("%s", all[i].message.c_str());
    }
}

void PrintDialog::Build() {
    modal_.Draw(
        "dialog.print.title", "dialog.mdx.export",
        [&](Choices& o) {
            ImGui::TextUnformatted(i18n::tr("dialog.print.prompt"));
            if (!ImGui::BeginTabBar("##printtabs"))
                return;
            const auto tab = [&](const char* key, int index) {
                const ImGuiTabItemFlags flags = o.showTab == index ? ImGuiTabItemFlags_SetSelected : 0;
                return ImGui::BeginTabItem(i18n::tr(key), nullptr, flags);
            };
            if (tab("dialog.print.tab.print", 0)) {
                PrintRows(o);
                ImGui::EndTabItem();
            }
            if (tab("dialog.print.tab.colour", 1)) {
                ColourRows(o);
                ImGui::EndTabItem();
            }
            if (tab("dialog.print.tab.parts", 2)) {
                PartRows(o);
                ImGui::EndTabItem();
            }
            if (tab("dialog.print.tab.check", 3)) {
                CheckRows(o);
                ImGui::EndTabItem();
            }
            o.showTab = -1;
            ImGui::EndTabBar();
        },
        [&](const std::filesystem::path& target, const Choices& o) {
            runExport_("Export 3D print", target, ctx_.app.Exports().PreparePrint(target, OptionsOf(o, true)));
            return true;
        });
}

} // namespace whiteout::flakes

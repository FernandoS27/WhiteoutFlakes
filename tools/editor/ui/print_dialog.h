#pragma once

// ============================================================================
// File ▸ Export ▸ 3D Print (PRINT_EXPORT_DESIGN.md §17, "The dialog"): the
// Print, Colour, Parts and Check tabs over `PrintExportOptions`. Parts lists
// the sections and Check builds the solid, each on a worker as its tab opens,
// the conversion's reads of the model on the host thread, so the modal never
// waits on them.
// ============================================================================

#include "export/export_options.h"
#include "ui/options_modal.h"

#include <filesystem>
#include <functional>
#include <memory>
#include <optional>
#include <string>
#include <vector>

namespace whiteout::flakes {

struct UiContext;
struct ExportOutcome;
struct PrintExportReport;
struct ExportHooks;
using ExportRun = std::function<ExportOutcome(const ExportHooks& hooks)>;

class PrintDialog {
public:
    /// Runs a prepared export behind the progress modal (`ExportDialogs::RunExport`).
    using RunExportFn = std::function<void(std::string operation, const std::filesystem::path& target, ExportRun run)>;

    PrintDialog(UiContext& ctx, RunExportFn runExport);
    ~PrintDialog();

    /// The native picker, then the modal.
    void Export();
    /// The modal; draws nothing until `Export` opened it.
    void Build();
    /// `--ui-shot`: the modal on @p target without the picker, on @p tab
    /// (0 Print, 1 Colour, 2 Parts, 3 Check).
    void OpenForShot(const std::filesystem::path& target, int tab);
    /// A Parts or Check run is out.
    bool Working() const;

private:
    struct Listing; // the Parts and Check tabs' worker
    struct Choices {
        i32 preset = 0;          // PrintFor
        i32 pose = 0;            // 0 = as on screen, 1 = the bind pose
        std::optional<ExportPose> current;
        f32 heightMm = 100.0f;
        f32 wallMm = 1.0f;
        bool unite = true;
        i32 base = 0;            // PrintBase
        PrintFiles files;
        u32 bakeable = 0;
        bool bakePhysics = false;
        i32 colour = 0;          // 0 = texture, 1 = none, 2 = vertex colours, 3 = filaments
        i32 atlas = 1;           // 1024 << atlas
        bool glowAsColour = true;
        bool printLitBuildings = false;
        bool exactOutline = false;
        f32 colourDetailMm = 0.4f;
        i32 filaments = 4;
        bool teamFilament = false;
        bool slicerPaint = false;
        /// `#RRGGBB` a filament, by spaces or commas; the model's own when empty.
        std::string ownColours;
        struct Part {
            PrintPartPick pick;
            std::string name;
            u8 verdict = 0;      // PrintPartVerdict before the pick
            bool rulePrints = true;
            u32 triangles = 0;
        };
        std::vector<Part> parts;
        /// Which model and pose the parts were listed for; another lists them again.
        std::string partsFor;
        std::string partsError;
        /// The Check tab's solid, and the choices it was built for.
        std::shared_ptr<const PrintExportReport> check;
        std::string checkFor;
        std::string checkError;
        int showTab = -1;        // `--ui-shot`
    };

    void Prepare();
    void PrintRows(Choices& o);
    void ColourRows(Choices& o);
    void PartRows(Choices& o);
    void ListParts(Choices& o);
    void CheckRows(Choices& o);
    /// Takes in a finished check, or starts one; true when `o.check` is for
    /// the choices as they stand.
    bool Checked(Choices& o);
    /// The model and the pose a run is for.
    std::string ModelKey(const Choices& o) const;
    std::shared_ptr<Listing> RunDry(const Choices& o, std::string key, bool partsOnly);
    PrintExportOptions OptionsOf(const Choices& o, bool remember) const;

    UiContext& ctx_;
    RunExportFn runExport_;
    ui::OptionsModal<Choices> modal_;
    std::shared_ptr<Listing> listing_;
    std::shared_ptr<Listing> checking_;
};

} // namespace whiteout::flakes

#pragma once

// ============================================================================
// The print export's draft: what each stage hands the next
// (PRINT_EXPORT_DESIGN.md §4). Every field says which stage fills it.
// ============================================================================

#include "print_export.h"

#include "../interchange_export.h"

#include <whiteout/models/wem/document.h>
#include <whiteout/models/wem/geometry/print/place.h>
#include <whiteout/models/wem/geometry/print/surface.h>
#include <whiteout/textures/texture.h>

#include <array>
#include <optional>
#include <vector>

namespace whiteout::flakes::print {

namespace wem = ::whiteout::models::wem;
namespace gp = ::whiteout::models::wem::geom::print;

/// A model hung on the focus actor, staged as the focus is (Gather). One per
/// source and team colour: a map object's hundred chairs are one chair.
struct PrintChildStaged {
    StagedInterchange staged;
    io::IContentProvider* provider = nullptr;
    u32 teamColor = 0x000000FFu;
};

/// One hung model where the screen draws it.
struct PrintChildDraft {
    u32 staged = 0; ///< In `PrintDraft::childStaged`.
    /// The focus document's own model it is, posed there; or none.
    u32 carried = wem::kInvalidIndex;
    /// Pose: its own clip and time.
    std::optional<wem::PoseAt> pose;
    /// Its staged space into the focus actor's staged space (row vectors).
    Matrix44f frame = Matrix44f::identity();
};

/// One section of a staged document, and what the rules and the user made of it.
struct PrintPart {
    u32 actor = 0; ///< 0 the focus actor, k the child `children[k - 1]`.
    u32 model = 0;
    u32 mesh = 0;
    u32 section = 0;
    u32 materialSlot = wem::kInvalidIndex;
    std::string name;
    PrintPartVerdict verdict = PrintPartVerdict::Prints;
    bool prints = true;
    PrintOpenRule rule = PrintOpenRule::Auto;
    u32 triangles = 0;
    /// Pose: the coverage under which its picture cuts it away (§6, §8); 0
    /// for a part its picture does not cut.
    f32 cutAt = 0.0f;
    /// Pose: cut by a blend rather than a key, so a coverage the same all
    /// over is glass or a ghost, printed solid.
    bool softCut = false;
};

class PrintTextures;
class MaterialColour;

struct PrintDraft {
    const PrintExportRequest& request;
    PrintExportReport& report;

    /// Gather: the model as one staged document, in centimetres.
    StagedInterchange staged;
    /// Gather: the models hung on it, each staged alike, and where each hangs;
    /// `children[k]` is `request.children[k]` and part actor k + 1.
    std::vector<PrintChildStaged> childStaged;
    std::vector<PrintChildDraft> children;
    /// Pose: the clip and time, or none for the bind pose.
    std::optional<wem::PoseAt> pose;
    /// Pose: every listed section; `Surface::part` indexes it.
    std::vector<PrintPart> parts;
    /// Pose .. Place: the printed surface. From Size on it is in millimetres
    /// in the file's frame (+Z up, facing the printer's front).
    gp::Surface surface;
    /// Size: millimetres per document unit.
    f32 scale = 1.0f;
    /// Deliver: the print solid, a `Generic` document in centimetres on WEM's axes.
    std::optional<wem::Document> solid;
    /// Deliver: the texture delivery's picture, the solid's document texture 0.
    std::optional<::whiteout::textures::Texture> atlas;
    /// Deliver: the picture's mean colour, sRGB, for the readers that drop it.
    std::array<u8, 4> atlasMean{128, 128, 128, 255};
    /// Deliver: the filaments delivery's colours, sRGB; a face's index is its
    /// `print.filament`.
    std::vector<std::array<u8, 4>> filaments;
    /// Deliver: the 3MF's thumbnail, the solid drawn.
    std::optional<::whiteout::textures::Texture> thumbnail;
};

using PrintStage = bool (*)(PrintDraft& draft);

// One stage a file. Each returns false with `report.error` set to stop the run.
bool GatherForPrint(PrintDraft& draft);   // print_gather.cpp
bool PoseForPrint(PrintDraft& draft);     // print_pose.cpp
bool SizeForPrint(PrintDraft& draft);     // print_size.cpp
bool CutForPrint(PrintDraft& draft);      // print_cut.cpp
bool ShellsForPrint(PrintDraft& draft);   // print_shells.cpp
bool PlaceForPrint(PrintDraft& draft);    // print_place.cpp
bool CheckForPrint(PrintDraft& draft);    // print_check.cpp
bool DeliverForPrint(PrintDraft& draft);  // print_deliver.cpp
bool WriteForPrint(PrintDraft& draft);    // print_write.cpp

// print_colour.cpp: what Cut out and Deliver both read.
/// Each staged document's pictures: the focus actor's, then each hung model's.
std::vector<PrintTextures> TexturesOf(const PrintDraft& draft);
/// Part @p index's evaluator at the pose, its pictures from @p textures; the
/// team colour on screen unless @p team names another (0xAABBGGRR).
MaterialColour PartColour(PrintDraft& draft, u32 index, std::vector<PrintTextures>& textures,
                          std::optional<u32> team = std::nullopt);

/// What faces no material paints (a base) print in, sRGB.
inline constexpr Vector4f kPrintBaseColour{0.25f, 0.25f, 0.25f, 1.0f};

// print_paint.cpp: the vertex-colour and filament deliveries (§11), on the
// placed surface in millimetres. Each splits the faces where the colour varies,
// then leaves each corner's print colour in `surface.colour`.
void PaintCorners(PrintDraft& draft, gp::Surface& surface);
/// Also fills `draft.filaments` and each face's filament in @p filamentOf.
void PaintFilaments(PrintDraft& draft, gp::Surface& surface, std::vector<u32>& filamentOf);

} // namespace whiteout::flakes::print

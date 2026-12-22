#pragma once

// What the icon files share: the grid every glyph is drawn on, its stroke and
// fade, and the glyphs one file draws for another (DrawIcon, in draw_icon.cpp,
// draws them all). imgui_ribbon.cpp takes kPi and Fade from here too.

#include "icon.h"
#include "whiteout/flakes/types.h"

#include <imgui.h>

namespace whiteout::flakes::ui::glyphs {

constexpr f32 kPi = 3.14159265358979323846f;

// ---- The glyphs ----
// Each draws inside a box of side `s` centred on `c`, in the caller's colour, so
// one shape serves the small rail tab and the larger application tile alike.
//
// They share one design grid, which is what makes a row of them read as a set
// rather than as a pile of separate drawings: the ink runs to kUnit of the
// centre along the glyph's long axis and no further than kWide across it, it is
// centred on `c` — the INK, not the construction that produced it — and every
// outline carries the same weight, so none of them looks bolder than the ones
// beside it.
constexpr f32 kUnit = 0.30f;   ///< Half the ink's extent along the long axis.
constexpr f32 kWide = 0.32f;   ///< Half the widest a glyph may run.
constexpr f32 kStroke = 0.07f; ///< Outline weight, as a fraction of the box.

// general.cpp
f32 Stroke(f32 s);
ImU32 Fade(ImU32 col, f32 alpha);
void DrawPage(ImDrawList* dl, ImVec2 c, f32 s, ImU32 col);
void DrawSnowflake(ImDrawList* dl, ImVec2 c, f32 s, ImU32 col);
void DrawFolder(ImDrawList* dl, ImVec2 c, f32 s, ImU32 col);
void DrawFloppy(ImDrawList* dl, ImVec2 c, f32 s, ImU32 col);
void DrawTray(ImDrawList* dl, ImVec2 c, f32 s, ImU32 col);
void DrawFrames(ImDrawList* dl, ImVec2 c, f32 s, ImU32 col);
void DrawGear(ImDrawList* dl, ImVec2 c, f32 s, ImU32 col);
void DrawStack(ImDrawList* dl, ImVec2 c, f32 s, ImU32 col);
void DrawPerson(ImDrawList* dl, ImVec2 c, f32 s, ImU32 col);
void DrawCube(ImDrawList* dl, ImVec2 c, f32 s, ImU32 col);
void DrawNodes(ImDrawList* dl, ImVec2 c, f32 s, ImU32 col);
void DrawAnvil(ImDrawList* dl, ImVec2 c, f32 s, ImU32 col);
void DrawMove(ImDrawList* dl, ImVec2 c, f32 s, ImU32 col);
void DrawRotate(ImDrawList* dl, ImVec2 c, f32 s, ImU32 col);
void DrawUndoArrow(ImDrawList* dl, ImVec2 c, f32 s, ImU32 col, bool mirrored);
void DrawBin(ImDrawList* dl, ImVec2 c, f32 s, ImU32 col);
void DrawChain(ImDrawList* dl, ImVec2 c, f32 s, ImU32 col, bool broken);
void DrawTreeList(ImDrawList* dl, ImVec2 c, f32 s, ImU32 col);
void DrawSampleSphere(ImDrawList* dl, ImVec2 c, f32 s, ImU32 col);
void DrawChecker(ImDrawList* dl, ImVec2 c, f32 s, ImU32 col);
void DrawCopy(ImDrawList* dl, ImVec2 c, f32 s, ImU32 col);
void DrawPurge(ImDrawList* dl, ImVec2 c, f32 s, ImU32 col);
void FillKey(ImDrawList* dl, ImVec2 c, f32 halfW, f32 halfH, ImU32 col);
void DrawRunner(ImDrawList* dl, ImVec2 c, f32 s, ImU32 col);
void DrawScaleBoxes(ImDrawList* dl, ImVec2 c, f32 s, ImU32 col);
void DrawCurve(ImDrawList* dl, ImVec2 c, f32 s, ImU32 col);
void DrawSequences(ImDrawList* dl, ImVec2 c, f32 s, ImU32 col);
void DrawMeshQuad(ImDrawList* dl, ImVec2 c, f32 s, ImU32 col);

// skin.cpp
void DrawSkin(ImDrawList* dl, ImVec2 c, f32 s, ImU32 col);
void DrawPaint(ImDrawList* dl, ImVec2 c, f32 s, ImU32 col);
void DrawEnvelope(ImDrawList* dl, ImVec2 c, f32 s, ImU32 col);
void DrawPose(ImDrawList* dl, ImVec2 c, f32 s, ImU32 col);
void DrawTPose(ImDrawList* dl, ImVec2 c, f32 s, ImU32 col);
void DrawRigging(ImDrawList* dl, ImVec2 c, f32 s, ImU32 col);
void DrawRigid(ImDrawList* dl, ImVec2 c, f32 s, ImU32 col);
void DrawEye(ImDrawList* dl, ImVec2 c, f32 s, ImU32 col, bool shut);
void DrawPadlock(ImDrawList* dl, ImVec2 c, f32 s, ImU32 col);
void DrawSkinGlyph(ImDrawList* dl, Icon icon, ImVec2 c, f32 s, ImU32 col);

// profiles.cpp
void DrawProfiles(ImDrawList* dl, ImVec2 c, f32 s, ImU32 col);
void DrawAuto(ImDrawList* dl, ImVec2 c, f32 s, ImU32 col);
void DrawMerge(ImDrawList* dl, ImVec2 c, f32 s, ImU32 col);
void DrawExtents(ImDrawList* dl, ImVec2 c, f32 s, ImU32 col);
void DrawTransformBox(ImDrawList* dl, ImVec2 c, f32 s, ImU32 col);

// curves.cpp
void DrawCurveTool(ImDrawList* dl, Icon icon, ImVec2 c, f32 s, ImU32 col);
void DrawTimelineTransport(ImDrawList* dl, Icon icon, ImVec2 c, f32 s, ImU32 col);
void DrawTransport(ImDrawList* dl, Icon icon, ImVec2 c, f32 s, ImU32 col);

// mesh.cpp
void Arrow(ImDrawList* dl, ImVec2 a, ImVec2 b, f32 th, f32 head, ImU32 col);
void DrawModellingGlyph(ImDrawList* dl, Icon icon, ImVec2 c, f32 s, ImU32 col);

// mesh_tools.cpp
void DrawMeshToolGlyph(ImDrawList* dl, Icon icon, ImVec2 c, f32 s, ImU32 col);

// physics.cpp
void DrawPhysicsGlyph(ImDrawList* dl, Icon icon, ImVec2 c, f32 s, ImU32 col);

// spaces.cpp
void DrawSpace(ImDrawList* dl, Icon icon, ImVec2 c, f32 s, ImU32 col);

// navigation.cpp
void DrawNavigation(ImDrawList* dl, Icon icon, ImVec2 c, f32 s, ImU32 col);

} // namespace whiteout::flakes::ui::glyphs

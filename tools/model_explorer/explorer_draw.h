#pragma once

// What the panel's views draw their cells and rows with.

#include "storage_explorer.h" // StorageFileKind

#include <imgui.h>

#include <string>
#include <string_view>

namespace whiteout::flakes::tools {

StorageFileKind KindOf(io::BrowseType type, std::string_view name);
bool IsEffectKind(StorageFileKind kind);
// Nothing to render or decode: the cell is its name on a plate.
bool IsPlateKind(StorageFileKind kind);

const char* GameLabel(const BrowseTarget& target);

// Longest start of @p text that fits @p width, with dots where it was cut.
std::string FitLabel(std::string_view text, float width);
// One line at @p at, cut to @p width; centred in it when asked. True when it was cut.
bool DrawLabel(ImDrawList* dl, ImVec2 at, float width, ImU32 color, std::string_view text, bool centred = false);
// The line above the rows of one heading: its words, and a rule to the end of @p width.
void DrawHeading(ImDrawList* dl, ImVec2 at, float width, std::string_view text, float alpha = 1.0f);
// 12345 as `12,345`.
std::string CountText(std::size_t count);

// The checkerboard behind a picture that has an alpha channel, so a transparent
// one reads as transparent rather than as whatever the panel's ground happens to
// be.
void DrawAlphaCheckers(ImDrawList* dl, const ImVec2& p0, const ImVec2& p1, float alpha);
// The rectangle inside [p0, p1] that shows a w x h picture undistorted.
void FitRect(const ImVec2& p0, const ImVec2& p1, int w, int h, ImVec2& outMin, ImVec2& outMax);

// A folder in the square at @p p0. It grows and lights up as @p hover goes from
// 0 to 1 and gives a little while pressed. One made from names, which the game
// does not have, is an outline of dashes.
void DrawFolder(ImDrawList* dl, const ImVec2& p0, float edge, float hover, bool pressed, float alpha, bool made);
// The same with a picture of what is in it on its front.
void DrawFolderCover(ImDrawList* dl, const ImVec2& p0, float edge, float hover, bool pressed, float alpha, bool made,
                     ImTextureID picture);
// The arrow before a row that opens.
void DrawArrow(ImDrawList* dl, const ImVec2& p, float size, bool open, ImU32 color);
// A short word on a plate, its top right corner at @p corner. Returns its size.
ImVec2 DrawBadge(ImDrawList* dl, const ImVec2& corner, const char* text, float alpha, bool lit = false);

// The ink of what is new, or changed, since the last update.
ImU32 ChangeInk(io::StorageChange change, float alpha = 1.0f);

// @p a and @p b as one choice of two, `Smart | Raw`. True when it changed.
bool SwitchOfTwo(const char* id, const char* a, const char* b, bool& first);
float SwitchOfTwoWidth(const char* a, const char* b);

} // namespace whiteout::flakes::tools

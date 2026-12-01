#pragma once

// What the Mesh workspace's two ribbon files share: mesh_ribbon.cpp, which
// defines it, and mesh_level_ribbon.cpp.

#include "ui/ribbon_kit.h"
#include "whiteout/flakes/types.h"

#include <initializer_list>
#include <span>

namespace whiteout::flakes {

class ElementOverlay;
namespace edit {
class EditSession;
enum class LiveTool : u8;
} // namespace edit

namespace mesh_ribbon {

/// A row of @p commands, each disabled until its phase, the first starting the
/// row.
void LevelRow(std::span<const ribbon_kit::LevelCommand> commands);
/// Whether @p tool's preview is the one open, which lights its button.
bool Previewing(const edit::EditSession* session, edit::LiveTool tool);
/// One command not built yet, continuing the row it is in.
void LevelNext(const ribbon_kit::LevelCommand& command);
/// Create's menu, which the Mesh level's group and the Polygon level's Parts
/// group both open (§3.16).
void BuildPrimitiveMenu(bool first, const ribbon_kit::LevelCommand& command, bool live, ElementOverlay* overlay,
                        const char* id);
/// A group of rows.
void LevelGroup(const char* titleKey, ui::Icon icon,
                std::initializer_list<std::span<const ribbon_kit::LevelCommand>> rows);

} // namespace mesh_ribbon

} // namespace whiteout::flakes

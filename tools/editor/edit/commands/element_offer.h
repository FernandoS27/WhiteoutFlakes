#pragma once

// ============================================================================
// The element levels as a command reaches them (MCP_SERVER_PLAN.md M2.1-M2.3):
// the meshes a call names, offered with their views made now on the session's
// own cache, so an element id is in the numbering the user's selection is in;
// the levels by the names an agent uses; a refusal as English; and the user's
// tool options held while a call sets its own (F11).
// ============================================================================

#include "edit/commands/command_args.h"
#include "edit/element_edits.h"
#include "edit/uv_state.h"

#include <optional>
#include <string>
#include <string_view>
#include <vector>

namespace whiteout::flakes::edit::commands {

/// "vertices", "edges", "borders", "faces" (and "meshes" for the Mesh level).
std::optional<MeshLevel> LevelNamed(std::string_view name);
const char* LevelName(MeshLevel level);

/// The sentence the editor shows, in English whatever the user's language.
std::string RefusalText(const ToolRefusal& refusal);
/// A run's own line, not refused: the parts it left (Q2) or that nothing
/// changed (X11), in English; empty when it has none.
std::string RunText(const ToolRefusal& ran);

/// The meshes @p key names, one handle or a list; every mesh with a face when
/// it is absent.
std::vector<u32> MeshesArg(Args& args, const EditSession& session, std::string_view key = "mesh");

/// The meshes a call works on, offered with their views made now.
class Offer {
public:
    Offer(CommandContext& context, std::vector<u32> meshes);

    ElementScope Scope() {
        return {session_, views_, offered_};
    }
    const PreparedMesh* View(u32 mesh) const {
        return views_.Of(mesh);
    }
    const std::vector<u32>& Meshes() const {
        return meshes_;
    }
    /// The views made again: after an edit, before its result is read.
    void Refresh();

private:
    EditSession& session_;
    ElementViews& views_;
    std::vector<u32> meshes_;
    std::vector<u8> offered_;
};

/// The user's element tool options and UV view, put back when a call ends: a
/// call runs on the defaults plus its own arguments, so the user's panel
/// never changes and an agent's result never depends on it (F11).
class ToolOptionsScope {
public:
    explicit ToolOptionsScope(EditSession& session);
    ~ToolOptionsScope();
    ToolOptionsScope(const ToolOptionsScope&) = delete;
    ToolOptionsScope& operator=(const ToolOptionsScope&) = delete;

private:
    EditSession& session_;
    ElementTools tools_;
    UvViewOptions uv_;
};

/// The edge of @p view nearest @p at, among border edges when @p bordersOnly;
/// `kInvalidIndex` when there is none. @p distance gets how far.
u32 NearestEdgeOf(const PreparedMesh& view, const Vector3f& at, bool bordersOnly, f32* distance = nullptr);

/// Per mesh, the counts and revision an element result reports.
json::Value MeshSummary(const EditSession& session, u32 mesh, MeshLevel level);

} // namespace whiteout::flakes::edit::commands

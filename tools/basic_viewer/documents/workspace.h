#pragma once

// ============================================================================
// The editor's workspaces by name: the rail's tabs. In a header of its own so
// that what is keyed on a workspace -- the viewport's table, a test of it --
// names one without holding a document (documents/document.h includes this).
// ============================================================================

#include "whiteout/flakes/types.h"

#include <whiteout/models/wem/profile.h>

#include <optional>
#include <string_view>

namespace whiteout::flakes {

/// Which rail tab is selected. Only meaningful in `Edit`; later workspaces
/// (modelling, UV mapping, Looks) append here. The rail's order is
/// `kWorkspaces`' (ribbon.cpp), not this one: Mesh sits between Nodes and
/// Materials there.
enum class Workspace : u8 {
    Preview,
    Nodes,
    Materials,
    Animations,
    Mesh,
    Skin,
    Profiles,
    Uv,
    Workshop,
    Physics,
    Effects,
    Normals,
};
inline constexpr u32 kWorkspaceCount = static_cast<u32>(Workspace::Normals) + 1;

/// A workspace's name where one is written down -- the settings file, the MCP
/// server -- and back; nullopt for a name no workspace has.
inline const char* WorkspaceKey(Workspace w) {
    constexpr const char* kKeys[kWorkspaceCount] = {"preview", "nodes",    "materials", "animations",
                                                    "mesh",    "skin",     "profiles",  "uv",
                                                    "workshop", "physics", "effects",   "normals"};
    return static_cast<u32>(w) < kWorkspaceCount ? kKeys[static_cast<u32>(w)] : "?";
}
inline std::optional<Workspace> WorkspaceFromKey(std::string_view key) {
    for (u32 i = 0; i < kWorkspaceCount; ++i)
        if (key == WorkspaceKey(static_cast<Workspace>(i)))
            return static_cast<Workspace>(i);
    return std::nullopt;
}

/// Whether a session editing @p profile is offered @p workspace
/// (EDIT_MODE_SC2_PROFILE_PLAN.md P13), the one predicate every way in and the
/// rail ask. A workspace that writes Warcraft III records waits here until
/// another game's side of it is built; since Physics' StarCraft II and Heroes
/// side was (EDIT_MODE_SC2_PHYSICS_PLAN.md S8f), none does.
inline bool WorkspaceOffered(::whiteout::models::wem::ProfileId profile, Workspace workspace) {
    (void)profile;
    (void)workspace;
    return true;
}

} // namespace whiteout::flakes

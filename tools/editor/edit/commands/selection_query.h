#pragma once

// ============================================================================
// Selection by query (MCP_SERVER_PLAN.md M1.4, M2.2, R§6.3): a `where` clause
// of composable predicates, evaluated to indices. An agent says "the bones on
// the left" or "faces facing up above z 1.5" instead of naming numbers it
// cannot see.
//
//   combinators   {"all":[..]}, {"any":[..]}, {"not":{..}}
//   any target    {"name":"glob"}, {"handles":[..]}
//   nodes         {"kind":"bone"}, {"role":"end"}, {"side":"left"}, {"limb":"leg"}
//   meshes        {"material":"handle"}
//   elements      geometry: {"normal":{"dir":[0,0,1],"within_deg":20}},
//                 {"position":{"axis":"z","above":1.5}}, {"in_box":{"min":..,"max":..}},
//                 {"in_sphere":{"center":..,"radius":r}}, {"nearest":{"point":..,"count":1}};
//                 topology: {"loop":{"near":[..]}}, {"ring":{"near":[..]}},
//                 {"grow":{"by":1,"of":{..}}}, {"shrink":{"by":1,"of":{..}}}, {"connected":{..}};
//                 data: {"ids":[..]}, {"material":"handle"}, {"section":0},
//                 {"bone_weight":{"bone":"handle","min":0.5}}, {"side":"left"},
//                 {"border":true}, {"selected":true}
//
// An empty clause, or `{"all":[]}`, is everything. Document space: +X
// forward, +Y left, +Z up, so `side` reads the sign of y.
// ============================================================================

#include "edit/commands/command_registry.h"
#include "edit/element_view.h"

#include <string>
#include <vector>

namespace whiteout::flakes::edit::commands {

/// The nodes @p where selects, ascending; @p error is set when the clause is
/// malformed or names something that does not exist.
std::vector<u32> QueryNodes(const EditSession& session, const json::Value& where, std::string& error);
std::vector<u32> QueryMeshes(const EditSession& session, const json::Value& where, std::string& error);

/// Mesh @p mesh's elements at @p level that @p where selects (M2.2), in its
/// view's numbering, ascending. At the Vertex level a point comes with every
/// member; at the Border level only border edges are ever chosen.
std::vector<u32> QueryElements(const EditSession& session, const PreparedMesh& view, u32 mesh, MeshLevel level,
                               const json::Value& where, std::string& error);

/// Whether @p where names element ids: what a stale `topology_rev` refuses.
bool NamesElementIds(const json::Value& where);

} // namespace whiteout::flakes::edit::commands

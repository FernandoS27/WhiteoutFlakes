#include "ground_decal.h"

#include <whiteout/models/wem/geometry/mesh.h>
#include <whiteout/models/wem/model.h>
#include <whiteout/models/wem/retarget.h>

#include <algorithm>
#include <iterator>
#include <set>
#include <string>
#include <utility>
#include <variant>
#include <vector>

namespace whiteout::flakes {

namespace wem = ::whiteout::models::wem;
namespace geom = ::whiteout::models::wem::geom;

namespace {

/// A card thinner than this lies flat, in Warcraft III's units.
constexpr f32 kFlat = 1.0f;

std::set<u32> VerticesOf(const wem::Mesh& mesh, u32 section) {
    std::set<u32> out;
    const geom::Topology& topology = mesh.topology();
    for (const u32 face : mesh.facesOfSection(section))
        for (const geom::HalfedgeId h : topology.fh(geom::FaceId(face)))
            out.insert(topology.from(h).index());
    return out;
}

} // namespace

void RestateGroundDecals(wem::Document& document, wem::ProfileId target, wem::Diagnostics& diagnostics) {
    if (wem::GameOf(document.defaultProfile) != wem::Game::Wow || !wem::IsWc3(target))
        return;
    const f32 scale = wem::RescaleFactorBetween(document.defaultProfile, target);
    u32 restated = 0;
    for (wem::Model& model : document.models) {
        wem::ProfileMaterialSet* set = model.setFor(document.defaultProfile);
        if (set == nullptr)
            continue;
        const auto materialOf = [&](const wem::MeshSection& section) {
            const u32 slot = section.materialSlot;
            if (slot >= set->slotBindings.size() || !set->slotBindings[slot].bound(set->defaultLook))
                return wem::kInvalidIndex;
            const u32 index = set->slotBindings[slot].byLook[set->defaultLook];
            return index < set->materials.size() ? index : wem::kInvalidIndex;
        };
        const auto projects = [&](u32 material) {
            const auto* block = std::get_if<wem::native::M2Material>(&set->materials[material].Native());
            return block != nullptr && wem::native::ProjectionOf(*block) != wem::native::M2Projection::None;
        };
        std::set<u32> decals;
        std::set<u32> others;
        for (wem::Mesh& mesh : model.meshes) {
            if (!mesh.hasConnectivity())
                continue;
            std::set<u32> lifted;
            for (u32 s = 0; s < mesh.sections.size(); ++s) {
                const u32 material = materialOf(mesh.sections[s]);
                if (material == wem::kInvalidIndex)
                    continue;
                const std::set<u32> card = projects(material) ? VerticesOf(mesh, s) : std::set<u32>{};
                const auto rest = mesh.attributes.get<const Vector3f>(geom::names::kPosition, geom::Domain::Vertex);
                f32 low = 0.0f;
                f32 high = 0.0f;
                for (const u32 v : card) {
                    low = v == *card.begin() ? rest[v].z : std::min(low, rest[v].z);
                    high = v == *card.begin() ? rest[v].z : std::max(high, rest[v].z);
                }
                if (card.empty() || (high - low) * scale > kFlat) {
                    others.insert(material);
                    continue;
                }
                decals.insert(material);
                const f32 lift = kGroundClearance / scale - low;
                if (lift <= 0.0f)
                    continue;
                auto position = mesh.attributes.edit<Vector3f>(geom::names::kPosition, geom::Domain::Vertex);
                for (const u32 v : card)
                    if (lifted.insert(v).second)
                        position[v].z += lift;
            }
            if (!lifted.empty())
                mesh.recomputeBounds();
        }

        // Under everything else, and among themselves as the model orders them.
        i32 floor = 0;
        for (const u32 material : others)
            floor = std::min(floor, set->materials[material].Common().priorityPlane);
        std::set<i32> planes;
        for (const u32 material : decals)
            if (!others.contains(material))
                planes.insert(set->materials[material].Common().priorityPlane);
        for (const u32 material : decals) {
            if (others.contains(material))
                continue;
            const i32 plane = set->materials[material].Common().priorityPlane;
            const auto above = std::distance(planes.find(plane), planes.end());
            set->materials[material].MutableCommon().priorityPlane = floor - static_cast<i32>(above);
        }
        restated += static_cast<u32>(decals.size());
    }
    if (restated > 0)
        diagnostics.info(wem::DiagCode::LossyKindConversion,
                         std::to_string(restated) + " material(s) World of Warcraft projects on the ground: drawn as "
                                                    "flat cards just over it, which do not follow a slope");
}

} // namespace whiteout::flakes

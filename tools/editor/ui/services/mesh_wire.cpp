#include "ui/services/mesh_wire.h"

#include "camera_project.h"
#include "imgui_theme.h"

#include <whiteout/models/wem/geometry/attributes.h>
#include <whiteout/models/wem/geometry/mesh.h>

namespace whiteout::flakes {

namespace geom = ::whiteout::models::wem::geom;

void DrawMeshWire(ImDrawList* dl, const tools::CameraProjection& camera, const ::whiteout::models::wem::Mesh& mesh,
                  const Matrix44f& toRender, ImU32 colour, usize& drawn) {
    const geom::FaceSet& faces = mesh.faceSet();
    const auto positions = mesh.attributes.get<Vector3f>(geom::names::kPosition, geom::Domain::Vertex);
    u32 base = 0;
    for (u32 f = 0; f < faces.faceCount() && drawn < kMostWireEdges; ++f) {
        const u32 n = faces.faceValence[f];
        for (u32 k = 0; k < n; ++k) {
            const u32 a = faces.cornerVertex[base + k];
            const u32 b = faces.cornerVertex[base + (k + 1) % n];
            if (a >= positions.size() || b >= positions.size() || a > b)
                continue;
            ImVec2 p;
            ImVec2 q;
            if (tools::WorldToScreen(camera, ::whiteout::transform_point(positions[a], toRender), &p) &&
                tools::WorldToScreen(camera, ::whiteout::transform_point(positions[b], toRender), &q)) {
                dl->AddLine(p, q, colour, 1.0f * ImGuiDpiScale());
                ++drawn;
            }
        }
        base += n;
    }
}

} // namespace whiteout::flakes

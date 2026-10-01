// ============================================================================
// WhiteoutFlakes Renderer — `.wmo` geometry through the mesh overlay.
//
// The position is vsWmo's: rigid, through the draw's world and the pass's view
// and projection. The overlay constant buffer takes b3, the debug view's slot —
// see m3_overlay.slang.
// ============================================================================

import wmo_uber;
import mesh_overlay;

[[vk::binding(3, 0)]] ConstantBuffer<MeshOverlayData> wmoOverlay : register(b3);

struct WmoOverlayRigid : IMeshOverlaySkin
{
    static float4 ClipPosition(MeshOverlayVertex v)
    {
        let worldPos = mul(float4(v.position, 1.0), draw.world);
        return mul(mul(worldPos, pass.view), pass.projection);
    }
    // The Stretch view compares this against the record's rest position.
    static float3 PosedPosition(MeshOverlayVertex v)
    {
        return v.position;
    }
};

[shader("vertex")]
MeshOverlayVSOut vsWmoOverlay(uint vid : SV_VertexID)
{
    return MeshOverlayVertexStage<WmoOverlayRigid>(wmoOverlay, vid);
}

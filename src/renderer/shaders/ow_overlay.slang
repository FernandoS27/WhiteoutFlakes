// ============================================================================
// WhiteoutFlakes Renderer — Overwatch geometry through the mesh overlay.
//
// The position is ow_material's own, OwSkinBasis then OwClipPosition. The
// overlay constant buffer takes b3, the debug view's slot — see m3_overlay.slang.
// ============================================================================

import ow_inputs;
import ow_material;
import mesh_overlay;

[[vk::binding(3, 0)]] ConstantBuffer<MeshOverlayData> owOverlay : register(b3);

struct OwOverlayRigid : IMeshOverlaySkin
{
    static float4 ClipPosition(MeshOverlayVertex v)
    {
        float4 worldPos;
        return OwClipPosition(v.position, worldPos);
    }
    // The Stretch view compares this against the record's rest position, so it
    // is the skinned position in the same space (EDIT_MODE_SKIN_DESIGN.md §4.2).
    static float3 PosedPosition(MeshOverlayVertex v)
    {
        return v.position;
    }
};

struct OwOverlaySkinned : IMeshOverlaySkin
{
    static float4 ClipPosition(MeshOverlayVertex v)
    {
        float4 worldPos;
        return OwClipPosition(PosedPosition(v), worldPos);
    }
    static float3 PosedPosition(MeshOverlayVertex v)
    {
        float3 pos, nrm, tan;
        OwSkinBasis(v.position, float3(0, 0, 1), float3(1, 0, 0), v.weights, v.indices, pos, nrm, tan);
        return pos;
    }
};

[shader("vertex")]
MeshOverlayVSOut vsOwOverlay(uint vid : SV_VertexID)
{
    return MeshOverlayVertexStage<OwOverlayRigid>(owOverlay, vid);
}

[shader("vertex")]
MeshOverlayVSOut vsOwOverlaySkinned(uint vid : SV_VertexID)
{
    return MeshOverlayVertexStage<OwOverlaySkinned>(owOverlay, vid);
}

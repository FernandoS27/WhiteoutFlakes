#include "renderer/profiles/diablo4/d4_game_constants.h"

#include <whiteout/sno/d4/material.h>
#include <whiteout/sno/d4/shader.h>

#include <cmath>
#include <cstring>

namespace whiteout::flakes::renderer::profiles::diablo4 {

namespace {

// Rows first..first + 3 = mᵀ: row k is m's column k, one output component.
template <size_t N>
void PutTransposed(std::array<Vector4f, N>& cb, u32 first, const Matrix44f& m) {
    for (u32 k = 0; k < 4; ++k)
        cb[first + k] = {m.data[0][k], m.data[1][k], m.data[2][k], m.data[3][k]};
}

} // namespace

void FillD4GameStatic(D4CbStatic& cb, const D4GameView& v) {
    // The scene programs compose their instance's world with these.
    PutTransposed(cb, 34, v.view);
    PutTransposed(cb, 38, v.prevView);
    PutTransposed(cb, 42, Matrix44f::inverse(v.view));
    PutTransposed(cb, 72, v.projection);
    PutTransposed(cb, 80, v.prevProjection);
    // The texture-LOD scale of every SampleGrad, 1 at full resolution.
    cb[107] = {1.0f, 1.0f, 1.0f, 0.0f};
}

void FillD4GameObject(D4CbCommon& cb, const Matrix44f& world, const Matrix44f& prevWorld, const D4GameView& v) {
    const Matrix44f wv = world * v.view;
    PutTransposed(cb, 56, wv);
    PutTransposed(cb, 48, prevWorld * v.prevView);
    // DrawCtx_SetWorldMatrix_q: the adjugate over the determinant, rows in
    // order, so a normal leaves as n' = rows · n.
    const auto& m = wv.data;
    const f32 c00 = m[1][1] * m[2][2] - m[1][2] * m[2][1];
    const f32 c01 = m[1][2] * m[2][0] - m[1][0] * m[2][2];
    const f32 c02 = m[1][0] * m[2][1] - m[1][1] * m[2][0];
    const f32 det = m[0][0] * c00 + m[0][1] * c01 + m[0][2] * c02;
    if (std::fabs(det) <= 1e-20f) {
        cb[6] = {1.0f, 0.0f, 0.0f, 0.0f};
        cb[7] = {0.0f, 1.0f, 0.0f, 0.0f};
        cb[8] = {0.0f, 0.0f, 1.0f, 0.0f};
        return;
    }
    const f32 r = 1.0f / det;
    cb[6] = {c00 * r, (m[0][2] * m[2][1] - m[0][1] * m[2][2]) * r, (m[0][1] * m[1][2] - m[0][2] * m[1][1]) * r, 0.0f};
    cb[7] = {c01 * r, (m[0][0] * m[2][2] - m[0][2] * m[2][0]) * r, (m[0][2] * m[1][0] - m[0][0] * m[1][2]) * r, 0.0f};
    cb[8] = {c02 * r, (m[0][1] * m[2][0] - m[0][0] * m[2][1]) * r, (m[0][0] * m[1][1] - m[0][1] * m[1][0]) * r, 0.0f};
}

D4GameMaterialRows BuildD4GameMaterialRows(const sno::d4::Material& material, const sno::d4::ShaderPass& pass,
                                           const sno::d4::ShaderPerm& perm, const Vector3f& boundsMin,
                                           const Vector3f& boundsMax, const std::map<std::string, f32>& scalars) {
    D4GameMaterialRows out;
    // DrawItem_SetMaterialConstants_q: scalars from float 40, vectors from row 36.
    auto* floats = reinterpret_cast<f32*>(out.common.data());
    for (size_t i = 0; i < pass.scalars.size() && 40 + i < 36 * 4; ++i) {
        const std::string& name = pass.scalars[i].name;
        const auto it = scalars.find(name);
        floats[40 + i] = it != scalars.end() ? it->second
                                             : sno::d4::valueFor(material, pass, name).value_or(Vector4f{}).x;
    }
    for (size_t j = 0; j < pass.vectors.size() && 36 + j < 70; ++j)
        out.common[36 + j] = sno::d4::valueFor(material, pass, pass.vectors[j].name).value_or(Vector4f{});
    out.common[70].w = 1.0f;
    // [inferred] xmmword_142933100 is 1/255 (§10.1 open item 10).
    out.common[71].w = pass.state.alphaTest ? static_cast<f32>(pass.state.alphaRef) / 255.0f : 0.0f;

    out.appearance[8] = {boundsMin.x, boundsMin.y, boundsMin.z, 0.0f};
    out.appearance[9] = {boundsMax.x, boundsMax.y, boundsMax.z, 0.0f};
    // [inferred] DrawItem_DrawMesh_q's two-sided bit is the pass's cull none.
    const u32 flags = pass.state.cull == 1 ? 2u : 0u;
    std::memcpy(&out.appearance[10].y, &flags, 4);
    for (u32 k = 0; k < 8; ++k)
        (&out.appearance[14 + k / 4].x)[k % 4] = static_cast<f32>(material.detailMaps[k]);

    // CBMatTex_Upload_q: a slot the material sets no texture for is identity.
    for (size_t k = 0; k < perm.uvSlots.size() && k < kD4CbMatTexRows / 4; ++k) {
        std::array<Vector3f, 2> m{Vector3f{1, 0, 0}, Vector3f{0, 1, 0}};
        if (const sno::d4::MaterialTexture* tx = material.texture(perm.uvSlots[k]))
            m = sno::d4::uvMatrix(*tx);
        for (u32 r = 0; r < 2; ++r)
            out.matTex[4 * k + r] = {m[r].x, m[r].y, 0.0f, m[r].z};
    }
    return out;
}

void FillD4GameActor(D4CbActor& cb, const D4ActorAppearance& look) {
    cb[2] = {1.0f, 1.0f, 1.0f, 1.0f};
    cb[3].y = 1.0f;
    // The skin programs' HSV shift of the albedo under their skin mask: hue,
    // saturation and value added, then .w scales [inferred]. None here; the
    // game's comes from a skin colour choice, which is not read yet (P15).
    cb[19] = {0.0f, 0.0f, 0.0f, 1.0f};
    for (u32 k = 0; k < look.dye.size(); ++k)
        cb[26 + k] = look.dye[k];
    cb[56] = look.roughness[0];
    cb[57] = look.roughness[1];
    // No tint colour (all ones), and a druid's form at rest: the shapeshift
    // reveal complete.
    const u32 allOnes = 0xFFFFFFFFu;
    std::memcpy(&cb[61].z, &allOnes, 4);
    cb[61].w = -1.0f;
    cb[62].y = 1.0f;
}

} // namespace whiteout::flakes::renderer::profiles::diablo4

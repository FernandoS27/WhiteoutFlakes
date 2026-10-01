#include "wmo_doodads.h"

namespace whiteout::flakes::renderer::profiles::wow {

namespace wmo = ::whiteout::models::wow::wmo;

namespace {

Vector3f UnitRgb(const wmo::Color& c) {
    constexpr f32 k = 0.0039215689f;
    return {static_cast<f32>(c.r) * k, static_cast<f32>(c.g) * k, static_cast<f32>(c.b) * k};
}

} // namespace

Matrix44f WmoDoodadTransform(const wmo::DoodadDef& def) {
    // C44Matrix(C4Quaternion) is the transpose of Matrix44f::rotation.
    return Matrix44f::scaling({def.scale, def.scale, def.scale}) *
           Matrix44f::rotation(def.rotation).transpose() * Matrix44f::translation(def.position);
}

M2LightInfo WmoDoodadLight(const wmo::DoodadLighting& lit, const wmo::DoodadDef& def) {
    M2LightInfo light;
    light.sky = UnitRgb(lit.sky);
    light.horizon = UnitRgb(lit.horizon);
    light.ground = UnitRgb(lit.ground);
    light.diffuse = UnitRgb(lit.direct);
    // The placement's rotation undone: its inverse is the untransposed matrix.
    light.direction = whiteout::transform_normal(lit.direction, Matrix44f::rotation(def.rotation));
    return light;
}

} // namespace whiteout::flakes::renderer::profiles::wow

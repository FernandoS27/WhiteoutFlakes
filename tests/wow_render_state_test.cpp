// World of Warcraft 12.1's model render state (global 0x4): alpha, alpha2,
// fade, diffuse and emissive, folded down attachments, and what reaches the
// batches and effects (M2_FLAGS_RE.md §3.2). Device-free.

#include <catch2/catch_approx.hpp>
#include <catch2/catch_test_macros.hpp>

#include "io/m2/m2_model_adapter.h"
#include "renderer/frame_ticker.h"
#include "renderer/model/model_instance.h"
#include "renderer/profiles/wow/m2_material.h"
#include "renderer/profiles/wow/m2_shading.h"
#include "renderer/profiles/wow/m2_surface_table.h"

#include <memory>
#include <unordered_map>

using Catch::Approx;
using whiteout::Vector3f;
using whiteout::flakes::f32;
using whiteout::flakes::u32;
namespace model = whiteout::flakes::renderer::model;
namespace wow = whiteout::flakes::renderer::profiles::wow;
namespace core = whiteout::flakes::renderer::core;
namespace wm2 = whiteout::m2;

TEST_CASE("an attachment inherits its parent's render state unless it has 0x4",
          "[m2][wow][renderstate]") {
    model::ModelRenderState parent;
    parent.alpha = 0.5f;
    parent.alpha2 = 0.5f;
    parent.fade = 0.25f;
    parent.diffuse = {0.5f, 1.0f, 1.0f};
    parent.emissive = {0.1f, 0.0f, 0.0f};
    model::ModelRenderState own;
    own.emissive = {0.2f, 0.0f, 0.0f};

    const model::ModelRenderState child = model::FoldModelRenderState(own, &parent, false);
    CHECK(child.alpha == Approx(0.5f));
    CHECK(child.alpha2 == Approx(0.5f));
    CHECK(child.fade == Approx(0.25f));
    CHECK(child.diffuse.x == Approx(0.5f));
    CHECK(child.emissive.x == Approx(0.3f)); // emissive adds

    // 0x4: nothing but the fade.
    const model::ModelRenderState own4 = model::FoldModelRenderState(own, &parent, true);
    CHECK(own4.alpha == 1.0f);
    CHECK(own4.alpha2 == 1.0f);
    CHECK(own4.diffuse.x == 1.0f);
    CHECK(own4.emissive.x == Approx(0.2f));
    CHECK(own4.fade == Approx(0.25f));

    // A model's own alpha2 is a factor on its alpha.
    model::ModelRenderState factor;
    factor.alpha = 0.5f;
    factor.alpha2 = 0.5f;
    CHECK(model::FoldModelRenderState(factor, nullptr, false).alpha2 == Approx(0.25f));
}

TEST_CASE("the ticker folds an attached .m2 onto the model it rides", "[m2][wow][renderstate]") {
    wm2::Model plain;
    wm2::Model keepsOwn;
    keepsOwn.globalFlags.value = wm2::GlobalFlag::NoParentRenderState;
    std::unordered_map<u32, std::unique_ptr<model::Actor>> actors;
    auto add = [&](u32 h, u32 parent, model::ActorRole role, const wm2::Model& m) {
        auto a = std::make_unique<model::Actor>();
        a->handle = h;
        a->parent = parent;
        a->role = role;
        a->animation.Bind(std::make_shared<whiteout::flakes::io::M2ModelAdapter>(m));
        actors[h] = std::move(a);
    };
    add(1, 0, model::ActorRole::Unit, plain);
    add(2, 1, model::ActorRole::Attachment, plain);
    add(3, 1, model::ActorRole::Attachment, keepsOwn);
    add(4, 1, model::ActorRole::PE1, plain);
    actors[1]->renderState.alpha = 0.5f;
    actors[1]->renderState.fade = 0.5f;
    const auto find = [&](u32 h) -> const model::Actor* {
        const auto it = actors.find(h);
        return it != actors.end() ? it->second.get() : nullptr;
    };
    for (u32 h : {2u, 3u, 4u})
        whiteout::flakes::renderer::UpdateWowRenderState(*actors[h], find);
    CHECK(actors[2]->renderState.alpha == Approx(0.5f));
    CHECK(actors[2]->renderState.fade == Approx(0.5f));
    CHECK(actors[3]->renderState.alpha == 1.0f);   // 0x4
    CHECK(actors[3]->renderState.fade == Approx(0.5f));
    CHECK(actors[4]->renderState.alpha == 1.0f);   // not attached
}

TEST_CASE("alpha times fade reaches particles, ribbons and lights", "[m2][wow][renderstate]") {
    model::FrameState fs;
    fs.particleStates.emplace_back().modelAlpha = 1.0f;
    fs.ribbonStates.emplace_back().alpha = 0.8f;
    auto& light = fs.lights.emplace_back();
    light.diffuse = {1.0f, 1.0f, 1.0f};
    light.dirIntensity = 2.0f;
    light.ambIntensity = 1.0f;

    model::ModelRenderState s;
    s.alpha = 0.5f;
    s.fade = 0.5f;
    whiteout::flakes::renderer::ApplyWowRenderStateToEffects(fs, s);
    CHECK(fs.particleStates[0].modelAlpha == Approx(0.25f));
    CHECK(fs.ribbonStates[0].alpha == Approx(0.2f));
    CHECK(fs.lights[0].diffuse.x == Approx(0.25f));
    CHECK(fs.lights[0].dirIntensity == Approx(0.5f));
    CHECK(fs.lights[0].ambIntensity == Approx(0.25f));
}

TEST_CASE("the fade culls a batch but never demotes it from the opaque pass",
          "[m2][wow][renderstate]") {
    wow::M2Surface s;
    s.blend = wow::M2Blend::Opaque;
    s.baseBlend = wow::M2Blend::Opaque;
    CHECK(wow::M2ClassifySurface(s, 1.0f, 1.0f, 0.5f).blend == core::BlendClass::Opaque);
    CHECK_FALSE(wow::M2ClassifySurface(s, 0.5f, 1.0f, 0.0001f).visible);
    CHECK(wow::M2ClassifySurface(s, 0.5f, 1.0f, 0.001f).visible);
}

TEST_CASE("a batch's colour takes the model's diffuse, emissive and fade as 12.1 does",
          "[m2][wow][renderstate]") {
    const Vector3f track{0.5f, 0.5f, 0.5f};
    const Vector3f one{1.0f, 1.0f, 1.0f};
    const Vector3f diffuse{0.5f, 1.0f, 1.0f};
    const Vector3f emissive{0.25f, 0.0f, 0.0f};

    // Lit: the diffuse tints the colour, and the emissive joins the three ambients.
    const auto lit = wow::M2BatchColorFor(wow::M2Blend::Alpha, true, track, one, diffuse,
                                          emissive, 0.8f, 0.5f, true);
    CHECK(lit.in.x == Approx(0.25f));
    CHECK(lit.in.y == Approx(0.5f));
    CHECK(lit.ambientAdd.x == Approx(0.25f));
    CHECK(lit.alpha == Approx(0.4f)); // the fade, in the transparent pass

    // Unlit: the emissive joins the colour; opaque passes keep the fade out.
    const auto unlit = wow::M2BatchColorFor(wow::M2Blend::Opaque, false, track, one, diffuse,
                                            emissive, 0.8f, 0.5f, false);
    CHECK(unlit.in.x == Approx(0.5f));
    CHECK(unlit.ambientAdd.x == Approx(0.0f));
    CHECK(unlit.alpha == Approx(0.8f));
    // And 12.1's unlit vertex shader saturates the sum.
    const auto bright = wow::M2BatchColorFor(wow::M2Blend::Opaque, false, one, one, one,
                                             {0.5f, 0.0f, 0.0f}, 1.0f, 1.0f, false);
    CHECK(bright.in.x == Approx(1.0f));

    // Mod2x writes its constant and takes nothing of the model.
    const auto mod2x = wow::M2BatchColorFor(wow::M2Blend::Mod2x, false, track, one, diffuse,
                                            emissive, 1.0f, 1.0f, true);
    CHECK(mod2x.in.x == Approx(0.5f));
    CHECK(mod2x.in.y == Approx(0.5f));
}

TEST_CASE("a batch's model alpha is the geometry's alpha2", "[m2][wow][renderstate]") {
    whiteout::flakes::renderer::render_detail::RenderableView view;
    view.parentVisibility = 0.5f;
    view.renderState.alpha2 = 0.5f;
    model::GPUGeoset geo;
    geo.geosetAlpha = 1.0f;
    CHECK(wow::ModelAlpha(view, geo) == Approx(0.25f));
}

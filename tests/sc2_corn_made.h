#pragma once

// A hand-made `PAR_` for the StarCraft II crossing's tests: written as a bundle,
// built with CornSyrup and loaded into corn_sim (SC2_CORN_EXPORT_DESIGN.md §13).

#include "corn_sim.h"

#include "export/sc2_corn_lanes.h"
#include "export/sc2_corn_writer.h"

#include "renderer/particle/base/emitter_desc.h"
#include "renderer/particle/particle_adapters.h"

#include <catch2/catch_test_macros.hpp>

#include <whiteout/models/m3/structures/base.h>
#include <whiteout/models/wem/nodes/emitters.h>

#include <memory>
#include <string>
#include <utility>
#include <vector>

namespace whiteout::flakes::sc2corn_test {

namespace wem = ::whiteout::models::wem;
using corn_sim::BuildBundle;
using corn_sim::Built;
using corn_sim::BundleFile;
using corn_sim::Effect;
using P = wem::Sc2ParticleProperty;
using AF = ::whiteout::m3::ParticleAdditionalFlag;

inline u32 Sub(P p) {
    return wem::EmitterPropertySub(static_cast<u32>(p));
}

/// A plain world-space point emitter: 20 a second, a second of life, a cone
/// straight up at 2 units a second, no drag, gravity -1.
struct Made {
    renderer::effects::Sc2ParticleEmitterConfig config;
    Sc2CornLanePlan lanes;

    Made() {
        config.additionalFlags = static_cast<u32>(AF::WorldSpace);
        config.drag = 0.0f;
        config.mass = 1.0f;
        config.gravity3 = {0.0f, 0.0f, -1.0f};
        config.maxParticles = 1000;
        Set(P::EmissionRate, {20.0f});
        Set(P::Lifetime, {1.0f});
        Set(P::InitialSpeed, {2.0f});
        Set(P::SizeAnimation, {0.5f, 0.5f, 0.5f});
        Set(P::ColorStart, {1.0f, 0.5f, 0.25f, 1.0f});
        Set(P::ColorMid, {1.0f, 0.5f, 0.25f, 1.0f});
        Set(P::ColorEnd, {1.0f, 0.5f, 0.25f, 0.0f});
    }

    void Set(P p, std::vector<f32> value) {
        Sc2CornRead read;
        read.components = static_cast<u32>(value.size());
        for (std::size_t c = 0; c < value.size(); ++c)
            read.value[c] = value[c];
        lanes.reads[Sub(p)] = read;
    }

    Sc2CornEmitter Emitter() const {
        Sc2CornEmitter e;
        e.desc = renderer::particle::DescFromSc2ParticleConfig(config, {});
        e.lanes = lanes;
        e.sheet.vertexColour = true;
        e.sheet.vertexAlpha = true;
        e.sheet.transparentType = "AlphaBlend";
        return e;
    }
};

/// A piece of the generated code, and what a broken writer would have put
/// there: a check that still passes with it checks nothing.
using Broken = std::pair<std::string, std::string>;

inline std::unique_ptr<Effect> Build(const Sc2CornEmitter& emitter, const std::string& name, const Broken& broken = {}) {
    const Sc2CornBundleText text = WriteSc2CornBundle(emitter);
    std::vector<BundleFile> files;
    for (const CfxLibraryFile& lib : Sc2CfxLibrary())
        files.emplace_back("cfxlib/" + std::string(lib.path), std::string(lib.text));
    for (const auto& [file, body] : text.files) {
        files.emplace_back(name + ".cfxb/" + file, body);
        if (file == "code.cfx" && !broken.first.empty()) {
            const std::size_t at = body.find(broken.first);
            INFO(body);
            REQUIRE(at != std::string::npos);
            files.back().second.replace(at, broken.first.size(), broken.second);
        }
    }
    const Built built = BuildBundle(files, name + ".cfxb");
    INFO(built.log);
    REQUIRE(built.ok);
    std::string error;
    auto loaded = Effect::Load(built.pkb, error);
    INFO(error);
    REQUIRE(loaded);
    return loaded;
}

// Graph order: Root, Emitter, Part.
inline constexpr std::size_t kEmitter = 1;
inline constexpr std::size_t kPart = 2;

inline void RequireClean(const Effect& effect) {
    std::string issues;
    for (const std::string& issue : effect.Issues())
        issues += issue + "\n";
    INFO(issues);
    REQUIRE(effect.Issues().empty());
    REQUIRE(effect.LayerCount() == 3);
}

} // namespace whiteout::flakes::sc2corn_test

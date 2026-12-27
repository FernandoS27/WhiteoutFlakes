#pragma once

// A hand-made `PAR_` for the StarCraft II crossing's tests: written as a bundle,
// built with CornSyrup and loaded into corn_sim (SC2_CORN_EXPORT_DESIGN.md §13).

#include "corn_sim.h"

#include "export/sc2_corn_lanes.h"
#include "export/sc2_corn_sheet.h"
#include "export/sc2_corn_writer.h"

#include "renderer/core/tonemap_math.h"
#include "renderer/particle/base/emitter_desc.h"
#include "renderer/particle/particle_adapters.h"

#include <catch2/catch_test_macros.hpp>

#include <whiteout/models/m3/structures/base.h>
#include <whiteout/models/wem/nodes/emitters.h>

#include <algorithm>
#include <array>
#include <cmath>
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

/// The shade of StarCraft II's a sheet's byte keeps.
inline f32 Shade(u8 byte) {
    return std::pow(static_cast<f32>(byte) / 255.0f, 2.2f / kSc2SheetPower);
}

/// The scene value that Warcraft III's display turns into what StarCraft II's
/// makes of the colour @p c, off the two curves as the viewer has them: 0.95
/// of white at most.
inline std::array<f32, 3> Shown(const std::array<f32, 3>& c) {
    namespace core = renderer::core;
    const f32 luminance = std::max(core::kSc2LumR * c[0] + core::kSc2LumG * c[1] + core::kSc2LumB * c[2], 1e-4f);
    const f32 mapped = core::Sc2Tonemap(luminance, 1, 1.6f, 1.85f) / luminance;
    std::array<f32, 3> out{};
    for (std::size_t k = 0; k < 3; ++k)
        out[k] = core::AcesFilmicInverse(std::pow(std::min(c[k] * mapped, 0.95f), 2.2f));
    return out;
}

/// @ref Shown over a sheet of @p level: the vertex colour that leaves the
/// sheet's shade there what @ref Shown makes of the two together.
inline std::array<f32, 3> ShownOver(const std::array<f32, 3>& c, f32 level) {
    std::array<f32, 3> out = Shown({c[0] * level, c[1] * level, c[2] * level});
    for (f32& v : out)
        v /= std::pow(level, kSc2SheetPower);
    return out;
}

/// How close the runtime's `exp2` and `log2` keep a colour to @ref Shown.
inline constexpr f64 kShown = 2e-3;

/// The colour of @ref Made, as an element keeps it: a byte a channel.
inline constexpr std::array<f32, 3> kPaint{1.0f, 128.0f / 255.0f, 64.0f / 255.0f};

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

/// An event carries 16 elements; the runtime drops the ones past them without
/// a word, and what a newborn then reads there is zero.
inline void RequireEventsFit(const std::string& code) {
    for (std::size_t at = code.find("event "); at != std::string::npos; at = code.find("event ", at + 1)) {
        const std::size_t open = code.find('{', at);
        const std::size_t close = code.find('}', at);
        if (open == std::string::npos || close == std::string::npos || code.find('\n', at) < open)
            continue;
        INFO(code.substr(at, close - at));
        REQUIRE(std::count(code.begin() + open, code.begin() + close, ';') <= 16);
    }
}

inline std::unique_ptr<Effect> Build(const Sc2CornEmitter& emitter, const std::string& name, const Broken& broken = {}) {
    const Sc2CornBundleText text = WriteSc2CornBundle(emitter);
    std::vector<BundleFile> files;
    for (const CfxLibraryFile& lib : Sc2CfxLibrary())
        files.emplace_back("cfxlib/" + std::string(lib.path), std::string(lib.text));
    for (const auto& [file, body] : text.files) {
        files.emplace_back(name + ".cfxb/" + file, body);
        if (file == "code.cfx")
            RequireEventsFit(body);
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

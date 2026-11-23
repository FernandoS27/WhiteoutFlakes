#include "corn_dag.h"

#include "corn_dag/births.h"
#include "corn_dag/classifier.h"
#include "corn_dag/dag_values.h"

#include <algorithm>
#include <cmath>
#include <limits>
#include <string_view>

namespace whiteout::flakes::corn_dag {

// ---------------------------------------------------------------------------
// Classification
// ---------------------------------------------------------------------------

const char* FormName(Form form) {
    switch (form) {
    case Form::Constant:
        return "constant";
    case Form::AffineRandom:
        return "affine in one draw";
    case Form::LifeCurve:
        return "life curve";
    case Form::LifeTimesRandom:
        return "life curve x draw";
    case Form::LinePerParticle:
        return "a line per particle";
    case Form::PerParticle:
        return "each particle its own curve";
    case Form::Unclassified:
        return "unclassified";
    }
    return "?";
}

Lanes StreamReading::At(f64 lifeRatio) const {
    if (table.empty())
        return lo;
    const auto it = std::upper_bound(at.begin(), at.end(), lifeRatio);
    if (it == at.begin())
        return table.front();
    if (it == at.end())
        return table.back();
    const std::size_t i = static_cast<std::size_t>(it - at.begin());
    const f64 u = (lifeRatio - at[i - 1]) / (at[i] - at[i - 1]);
    Lanes v{};
    for (std::size_t k = 0; k < 4; ++k)
        v[k] = table[i - 1][k] + (table[i][k] - table[i - 1][k]) * u;
    return v;
}

std::string Calmed(const corn_read::Layer& layer) {
    bool collides = false, turbulent = false;
    if (layer.evolve)
        for (const corn_read::DagNode& n : layer.evolve->nodes) {
            collides = collides || n.name.rfind("scene.intersect", 0) == 0;
            const corn_read::Sampler* t = layer.FindSampler(n.object);
            turbulent =
                turbulent || (t != nullptr && t->kind == corn_read::SamplerKind::Turbulence);
        }
    return collides && turbulent ? "its collision (P3.6) and turbulence (P2.7)"
           : collides            ? "its collision with the scene (P3.6)"
           : turbulent           ? "its turbulence (P2.7)"
                                 : "";
}

LayerReading Classify(const corn_read::EffectModel& model, const corn_read::Layer& layer,
                      const ClassifyOptions& options) {
    LayerClassifier c(model, layer, options);
    c.ReadLifetime();
    if (const std::optional<ClassifyOptions> fewer = c.FewerBirths())
        return Classify(model, layer, *fewer);
    c.ReadWindow();
    c.ReadStreams();
    c.ReadMotion();
    c.ReadCollision();
    c.ReadDrift();
    c.ReadAlong();
    c.ReadAnchor();
    c.ReadBeam();
    c.ReadBirths();
    c.ReadShape();
    c.ReadFrames();
    c.ReadOrbitBirths();
    c.ReadCarried();
    c.NotePositionReads();
    return c.Take();
}

bool Immortal(const corn_read::EffectModel& model, const corn_read::Layer& layer) {
    if (!layer.init)
        return true;
    Evaluator init(model, layer, *layer.init);
    const Scene scene;
    // The births read, on `ClassifyOptions::seed`'s seeds.
    constexpr u32 kBirths = 4;
    constexpr u64 kSeed = 0x5EEDC0DEull;
    for (u32 i = 0; i < kBirths; ++i) {
        Particle particle;
        Birth(model, layer, &init, Rng(kSeed + i * kSeedStride), particle, scene);
        if (std::isfinite(particle.life))
            return false;
    }
    return true;
}

std::string AxisField(const corn_read::Renderer& renderer, u32 which) {
    const auto input = [&](u32 semantic, std::string_view additional = {}) {
        for (const corn_read::RendererInput& in : renderer.inputs)
            if (additional.empty() ? (in.semantic == semantic && in.additional.empty())
                                   : in.additional == additional)
                return in.field;
        return std::string();
    };
    std::string field = input(which == 0 ? corn_read::kInputAxis0 : corn_read::kInputAxis1);
    for (const char* name : which == 0 ? std::array<const char*, 2>{"Axis0", "Axis"}
                                       : std::array<const char*, 2>{"Axis1", "NormalAxis"})
        if (field.empty())
            field = input(corn_read::kInputPosition, name);
    if (field.empty() && which == 0)
        field = input(corn_read::kInputAxis0Alt);
    return field;
}

} // namespace whiteout::flakes::corn_dag

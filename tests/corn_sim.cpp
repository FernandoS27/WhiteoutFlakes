#include "corn_sim.h"

#include "export/corn_effect_build.h"

#include <cornflakes/interface/asset/pkb_reader.hpp>
#include <cornflakes/interface/binding/layer_program.hpp>
#include <cornflakes/interface/core/arena.hpp>
#include <cornflakes/interface/sim/effect_runtime.hpp>
#include <cornflakes/interface/sim/scene_query.hpp>

#include <algorithm>
#include <atomic>
#include <cmath>
#include <cstdlib>
#include <cstring>
#include <fstream>
#include <system_error>
#include <utility>

#ifdef _WIN32
#include <process.h>
#else
#include <unistd.h>
#endif

namespace whiteout::flakes::corn_sim {

namespace fs = std::filesystem;
namespace cf = ::whiteout::cornflakes;

namespace {

/// Where this process builds, removed when it ends: tests run side by side.
const fs::path& BuildFolder() {
    struct Folder {
        fs::path path;
        ~Folder() {
            std::error_code ec;
            fs::remove_all(path, ec);
        }
    };
#ifdef _WIN32
    const int process = _getpid();
#else
    const int process = getpid();
#endif
    std::error_code ec;
    static const Folder folder{fs::temp_directory_path(ec) / "wf_corn_sim" / ("p" + std::to_string(process))};
    return folder.path;
}

} // namespace

Built BuildBundle(const std::vector<BundleFile>& files, const std::string& bundle) {
    static std::atomic<u32> counter{0};
    Built built;
    std::error_code ec;
    const fs::path dir = BuildFolder() / (std::to_string(counter.fetch_add(1)) + "_" + bundle);
    fs::remove_all(dir, ec);
    for (const auto& [rel, text] : files) {
        const fs::path file = dir / rel;
        fs::create_directories(file.parent_path(), ec);
        std::ofstream out(file, std::ios::binary);
        out.write(text.data(), static_cast<std::streamsize>(text.size()));
    }
    built.pkb = dir / (fs::path(bundle).stem().string() + ".pkb");
    built.log = BuildCfxBundle(dir / bundle, built.pkb);
    built.ok = built.log.empty() && fs::is_regular_file(built.pkb, ec);
    return built;
}

i32 AsInt(f32 lane) {
    i32 v = 0;
    std::memcpy(&v, &lane, sizeof(v));
    return v;
}

struct Effect::Impl {
    std::vector<std::byte> bytes;
    cf::ExpandingArena assetArena{1U << 16};
    cf::ExpandingArena bindArena{1U << 16};
    cf::ExpandingArena frameArena{1U << 20};
    std::optional<cf::EffectAssetModel> model;
    std::unique_ptr<cf::EffectRuntime> runtime;
    cf::EffectFrameInputs inputs;
    std::optional<cf::PlaneSceneQuery> ground;
    f32 age = 0.0f;
    /// Until its first tick is over, what was sent waits here (@ref StartOnDefaults).
    bool onDefaults = false;
    std::vector<std::pair<std::string, Lanes>> waiting;

    /// Whether the file waits for its node's values.
    bool Waits() const {
        for (const auto& layer : runtime->plan()->layers)
            for (const auto& attribute : layer.attributeDefaults)
                if (attribute.name == kScale)
                    return attribute.defaultValue[0] == 0.0f;
        return false;
    }

    static constexpr std::string_view kScale = "__a_Game.Scale";
};

Effect::Effect() : impl_(std::make_unique<Impl>()) {}
Effect::~Effect() = default;

std::unique_ptr<Effect> Effect::Load(const fs::path& pkb, std::string& error) {
    std::ifstream in(pkb, std::ios::binary);
    const std::vector<char> raw((std::istreambuf_iterator<char>(in)),
                                std::istreambuf_iterator<char>());
    if (raw.empty()) {
        error = "cannot read " + pkb.string();
        return nullptr;
    }
    return LoadBytes(std::as_bytes(std::span<const char>(raw)), pkb.string(), error);
}

std::unique_ptr<Effect> Effect::LoadBytes(std::span<const std::byte> bytes, const std::string& path,
                                          std::string& error, bool yUp) {
    std::unique_ptr<Effect> effect(new Effect());
    Impl& im = *effect->impl_;
    im.bytes.assign(bytes.begin(), bytes.end());

    cf::PkbReader reader;
    cf::IssueBag issues;
    cf::BakedSource src{path, std::span<const std::byte>(im.bytes.data(), im.bytes.size())};
    im.model = reader.read(src, im.assetArena, issues);
    if (!im.model || issues.hasFatal()) {
        error = "the .pkb did not parse";
        for (const auto& issue : issues.view())
            error += " | " + std::string(issue.message);
        return nullptr;
    }
    im.runtime = std::make_unique<cf::EffectRuntime>(*im.model, cf::EffectId{1}, im.bindArena,
                                                     im.frameArena, issues, nullptr, nullptr, nullptr, yUp);
    if (!im.runtime->isValid()) {
        error = "the effect did not bind";
        for (const auto& issue : issues.view())
            error += " | " + std::string(issue.message);
        return nullptr;
    }
    for (std::size_t i = 0; i < im.runtime->layerCount(); ++i) {
        im.runtime->setPoolSize(i, 256);
        // The scalar reference interpreter: slower, and what inspection reads.
        im.runtime->setLayerModel(i, cf::EffectRuntime::LayerModel::ModelA);
    }
    // An eye away from the emitter: an effect that normalises (particle - eye)
    // must not divide by zero.
    im.inputs.renderUnitsPerSimUnit = 100.0f;
    effect->SetEye(0.0f, 0.0f, 10.0f);
    if (im.Waits())
        im.runtime->setAttribute(Impl::kScale, {1.0f, 0.0f, 0.0f, 0.0f});
    return effect;
}

void Effect::SetEye(f32 x, f32 y, f32 z) {
    // An unturned view: its translation is the eye's, negated, in render units.
    auto& m = impl_->inputs.view.view.m;
    m[12] = -x * impl_->inputs.renderUnitsPerSimUnit;
    m[13] = -y * impl_->inputs.renderUnitsPerSimUnit;
    m[14] = -z * impl_->inputs.renderUnitsPerSimUnit;
}

void Effect::LookAt(const std::array<f32, 3>& eye, const std::array<f32, 3>& target) {
    using V = std::array<f32, 3>;
    const auto cross = [](const V& a, const V& b) {
        return V{a[1] * b[2] - a[2] * b[1], a[2] * b[0] - a[0] * b[2], a[0] * b[1] - a[1] * b[0]};
    };
    const auto unit = [](const V& v) {
        const f32 l = std::sqrt(v[0] * v[0] + v[1] * v[1] + v[2] * v[2]);
        return V{v[0] / l, v[1] / l, v[2] / l};
    };
    const V back = unit({eye[0] - target[0], eye[1] - target[1], eye[2] - target[2]});
    const V right = unit(cross({0.0f, 0.0f, 1.0f}, back));
    const std::array<V, 3> rows = {right, cross(back, right), back};
    auto& m = impl_->inputs.view.view.m;
    for (std::size_t r = 0; r < 3; ++r) {
        f32 along = 0.0f;
        for (std::size_t k = 0; k < 3; ++k) {
            m[k * 4 + r] = rows[r][k];
            along += rows[r][k] * eye[k];
        }
        m[12 + r] = -along * impl_->inputs.renderUnitsPerSimUnit;
    }
}

void Effect::SetEmitter(const std::array<std::array<f32, 4>, 3>& localToWorld) {
    for (int r = 0; r < 3; ++r)
        for (int c = 0; c < 4; ++c)
            impl_->inputs.emitterL2W.m[r][c] = localToWorld[r][c];
}

void Effect::SetEmitterPosition(f32 x, f32 y, f32 z) {
    impl_->inputs.emitterL2W.m[0][3] = x;
    impl_->inputs.emitterL2W.m[1][3] = y;
    impl_->inputs.emitterL2W.m[2][3] = z;
}

void Effect::SetGround(f32 z) {
    impl_->ground.emplace(z);
    impl_->runtime->setSceneQuery(&*impl_->ground);
}

void Effect::SetAttribute(std::string_view name, const Lanes& value) {
    if (impl_->onDefaults)
        impl_->waiting.emplace_back("__a_" + std::string(name), value);
    else
        impl_->runtime->setAttribute("__a_" + std::string(name), value);
}

void Effect::StartOnDefaults() {
    impl_->onDefaults = true;
    for (const auto& layer : impl_->runtime->plan()->layers)
        for (const auto& attribute : layer.attributeDefaults)
            impl_->runtime->setAttribute(attribute.name, attribute.defaultValue);
    impl_->waiting = {{std::string(Impl::kScale), {1.0f, 0.0f, 0.0f, 0.0f}}};
}

void Effect::Tick(f32 dt) {
    Impl& im = *impl_;
    im.frameArena.reset();
    im.inputs.dt = dt;
    im.inputs.effectAge = im.age;
    im.inputs.effectIsRunning = running_;
    im.runtime->setSpawnerEnabled(spawnerEnabled_);
    cf::IssueBag issues;
    im.runtime->tick(im.inputs, issues);
    for (const auto& issue : issues.view())
        if (issues_.size() < 16)
            issues_.emplace_back(issue.message);
    if (running_)
        im.age += dt;
    im.onDefaults = false;
    for (const auto& [name, value] : std::exchange(im.waiting, {}))
        im.runtime->setAttribute(name, value);
}

void Effect::SetSeed(u32 seed) {
    impl_->inputs.baseRngSeed = seed;
}

void Effect::SetNewbornShare(bool share) {
    impl_->runtime->setNewbornFrameShare(share);
}

std::size_t Effect::LayerCount() const {
    return impl_->runtime->layerCount();
}

std::size_t Effect::Alive(std::size_t layer) const {
    return impl_->runtime->aliveCount(layer);
}

u64 Effect::Spawned(std::size_t layer) const {
    return impl_->runtime->spawnedTotal(layer);
}

std::vector<Lanes> Effect::Field(std::size_t layer, std::string_view name) const {
    std::vector<Lanes> out;
    const cf::EffectExecutionPlan* plan = impl_->runtime->plan();
    if (plan == nullptr || layer >= plan->layers.size())
        return out;
    const cf::ExternalBinding* binding = cf::findBindingAcrossScopes(plan->layers[layer], name);
    if (binding == nullptr)
        return out;
    const u16 slot = cf::resolveExternalSlot(*binding);
    for (std::size_t p = 0; p < impl_->runtime->poolSize(layer); ++p) {
        const cf::ParticleInspection particle = impl_->runtime->inspectParticle(layer, p);
        if (!particle.valid || particle.dead || slot >= particle.externals.size())
            continue;
        const cf::RegisterValue v = particle.externals[slot];
        Lanes lanes{};
        for (int c = 0; c < 4; ++c)
            std::memcpy(&lanes[c], &v.lanes[c], sizeof(f32));
        out.push_back(lanes);
    }
    return out;
}

std::vector<std::string> Effect::FieldNames(std::size_t layer) const {
    std::vector<std::string> out;
    const cf::EffectExecutionPlan* plan = impl_->runtime->plan();
    if (plan == nullptr || layer >= plan->layers.size())
        return out;
    for (const auto& scope : cf::layerScopeExternals(plan->layers[layer]))
        for (const cf::ExternalBinding& b : scope)
            if (std::find(out.begin(), out.end(), b.name) == out.end())
                out.emplace_back(b.name);
    return out;
}

std::vector<std::string> Effect::StorageFieldNames(std::size_t layer) const {
    std::vector<std::string> out;
    const cf::EffectExecutionPlan* plan = impl_->runtime->plan();
    if (plan == nullptr || layer >= plan->layers.size())
        return out;
    for (const std::string_view n : plan->layers[layer].renderFieldNames)
        out.emplace_back(n);
    return out;
}

std::vector<Effect::Renderer> Effect::Renderers(std::size_t layer) const {
    std::vector<Renderer> out;
    const cf::EffectExecutionPlan* plan = impl_->runtime->plan();
    if (plan == nullptr || layer >= plan->layers.size())
        return out;
    for (const cf::LayerRenderer& r : plan->layers[layer].renderers)
        out.push_back({r.billboardingMode, r.textureRotateTexture, r.hasEnableSize2D, r.cls == cf::RendererClass::Ribbon,
                       r.isLit, std::string(r.diffuseTexturePath), r.drawOrder,
                       r.isDistortion ? std::string(r.distortionMapPath) : std::string(),
                       r.blendMode == static_cast<u8>(cf::BlendMode::Opaque)});
    return out;
}

bool Effect::Spread(std::size_t layer, std::array<f32, 3>& lo, std::array<f32, 3>& hi) const {
    return impl_->runtime->positionSpread(layer, lo.data(), hi.data()) > 0;
}

std::vector<Effect::Input> Effect::Inputs(std::size_t layer) const {
    std::vector<Input> out;
    const cf::EffectExecutionPlan* plan = impl_->runtime->plan();
    if (plan == nullptr || layer >= plan->layers.size())
        return out;
    const auto& lp = plan->layers[layer];
    for (std::size_t r = 0; r < lp.renderers.size(); ++r)
        for (const cf::RendererParticleInput& in : lp.renderers[r].particleInputs) {
            Input i;
            i.renderer = static_cast<u32>(r);
            i.semantic = in.semantic;
            i.additional = std::string(in.additionalFieldName);
            if (in.indexInStorage < lp.renderFieldNames.size())
                i.field = std::string(lp.renderFieldNames[in.indexInStorage]);
            out.push_back(std::move(i));
        }
    return out;
}

std::vector<f32> Effect::LifeRatios(std::size_t layer) const {
    std::vector<f32> out;
    for (std::size_t p = 0; p < impl_->runtime->poolSize(layer); ++p) {
        const cf::ParticleInspection particle = impl_->runtime->inspectParticle(layer, p);
        if (particle.valid && !particle.dead)
            out.push_back(particle.lifeRatio);
    }
    return out;
}

std::vector<std::pair<u64, u64>> Effect::Ids(std::size_t layer) const {
    std::vector<std::pair<u64, u64>> out;
    for (std::size_t p = 0; p < impl_->runtime->poolSize(layer); ++p) {
        const cf::ParticleInspection particle = impl_->runtime->inspectParticle(layer, p);
        if (particle.valid && !particle.dead)
            out.emplace_back(particle.selfId, particle.parentSelfId);
    }
    return out;
}

} // namespace whiteout::flakes::corn_sim

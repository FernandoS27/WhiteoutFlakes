#pragma once

// A PopcornFX effect built from CFX text and stepped headless in our runtime:
// the harness under G1 (the `wow` CFX library's contract) and the P0 probes of
// M2_CORN_EMITTER_PLAN.md. A bundle is written to a temp folder, built with
// CornSyrup, and the `.pkb` loaded into `cornflakes::EffectRuntime`, which
// is ticked at a fixed dt with a fixed emitter transform; particles are then
// read back field by field, by name.

#include "whiteout/flakes/types.h"

#include <array>
#include <filesystem>
#include <memory>
#include <optional>
#include <span>
#include <string>
#include <string_view>
#include <utility>
#include <vector>

namespace whiteout::flakes::corn_sim {

/// One file of a bundle or of the library beside it, relative to the build
/// folder: `probe.cfxb/code.cfx`, `cfxlib/wow/motion.cfx`.
using BundleFile = std::pair<std::string, std::string>;

struct Built {
    bool ok = false;
    std::filesystem::path pkb;
    /// Why it failed, as CornSyrup says.
    std::string log;
};

/// Writes @p files under a fresh temp folder and builds `<bundle>` (a folder
/// among them) into a `.pkb` beside it.
Built BuildBundle(const std::vector<BundleFile>& files, const std::string& bundle);

/// A particle's field: its four lanes as floats (an int field's bits come back
/// through `AsInt`).
using Lanes = std::array<f32, 4>;
i32 AsInt(f32 lane);

class Effect {
public:
    /// Nothing, with @p error set, when the `.pkb` does not load or bind.
    static std::unique_ptr<Effect> Load(const std::filesystem::path& pkb, std::string& error);
    /// The same from bytes already read (a game storage's), @p path naming them;
    /// @p yUp binds it for PopcornFX's Y-up frame, as D2R's effects are.
    static std::unique_ptr<Effect> LoadBytes(std::span<const std::byte> bytes, const std::string& path,
                                             std::string& error, bool yUp = false);
    ~Effect();

    /// Sim units; rows of rotation, the last column the translation.
    void SetEmitter(const std::array<std::array<f32, 4>, 3>& localToWorld);
    void SetEmitterPosition(f32 x, f32 y, f32 z);
    /// The camera, in sim units; 10 above the origin until set.
    void SetEye(f32 x, f32 y, f32 z);
    /// The camera at @p eye looking at @p target, +Z up; not straight up or down.
    void LookAt(const std::array<f32, 3>& eye, const std::array<f32, 3>& target);
    /// The ground `scene.intersect` hits, level at @p z sim units; none until set.
    void SetGround(f32 z);
    /// A `Game.*` attribute, by its effect name (`Game.Scale`). An effect that
    /// waits for its node's values (corn_root.h) has a scale of one until set.
    void SetAttribute(std::string_view name, const Lanes& value);
    /// Starts it as the game does: its first tick runs on the defaults the file
    /// declares, and what is set before it arrives with the second.
    void StartOnDefaults();
    /// `effect.isRunning()`: false once the game retires the instance.
    void SetRunning(bool running) {
        running_ = running;
    }
    /// Our host freezes the spawner layers of a retired instance
    /// (`CornEffectsEmitter::RetireLive`); a probe of the effect's own stop
    /// leaves them running.
    void SetSpawnerEnabled(bool enabled) {
        spawnerEnabled_ = enabled;
    }
    /// The seed every layer's own is made from; the same each run until set.
    void SetSeed(u32 seed);
    /// B2: a newborn lives its share of its birth frame (on, as the viewer
    /// runs) or the whole frame (cornflakes upstream).
    void SetNewbornShare(bool share);
    void Tick(f32 dt);
    void Run(u32 frames, f32 dt) {
        for (u32 f = 0; f < frames; ++f)
            Tick(dt);
    }

    /// A `.pkb` keeps no layer names: layers are numbered in the order the
    /// graph reaches them, from the root.
    std::size_t LayerCount() const;
    std::size_t Alive(std::size_t layer) const;
    u64 Spawned(std::size_t layer) const;
    /// Every live particle's field @p name, in pool order; empty when the
    /// layer has no such field.
    std::vector<Lanes> Field(std::size_t layer, std::string_view name) const;
    /// Every name a layer's programs address (fields, intrinsics, attributes).
    std::vector<std::string> FieldNames(std::size_t layer) const;
    /// The layer's `Fields[]` in their order, as the binder names them (a
    /// shipped effect's are hashed: `n28__Position`, `internal_411b4b74`).
    std::vector<std::string> StorageFieldNames(std::size_t layer) const;
    /// The box around a layer's live particles; false when none lives.
    bool Spread(std::size_t layer, std::array<f32, 3>& lo, std::array<f32, 3>& hi) const;
    /// What a layer's renderers read: the semantic, the extra name a material
    /// gives the input (`Blend.BaseUVScaleAndOffset`) and the field behind it.
    struct Input {
        u32 renderer = 0;
        u32 semantic = 0;
        std::string additional;
        std::string field;
    };
    std::vector<Input> Inputs(std::size_t layer) const;
    /// Every live particle's life ratio, in pool order.
    std::vector<f32> LifeRatios(std::size_t layer) const;
    /// Every live particle's `SelfID` and its kicker's (`ParentID`), in pool
    /// order: what a Ribbon renderer strings its strips by.
    std::vector<std::pair<u64, u64>> Ids(std::size_t layer) const;

    /// What a layer's renderers were built with, in their order.
    struct Renderer {
        u32 billboardingMode = 0; ///< 0 ScreenAligned, 2 AxisAligned, 5 PlaneAligned, ...
        bool rotateTexture = false;
        bool size2d = false;
        bool ribbon = false;
        bool lit = false;
        std::string diffuse;
        i32 drawOrder = 0;
        /// The map it bends the scene by, where it does.
        std::string distortion;
        bool opaque = false;
    };
    std::vector<Renderer> Renderers(std::size_t layer) const;
    /// What the runtime reported while ticking (the first 16): an effect whose
    /// bytecode it cannot run says so here and otherwise just never evolves.
    const std::vector<std::string>& Issues() const {
        return issues_;
    }

private:
    Effect();
    struct Impl;
    std::unique_ptr<Impl> impl_;
    bool running_ = true;
    bool spawnerEnabled_ = true;
    std::vector<std::string> issues_;
};

} // namespace whiteout::flakes::corn_sim

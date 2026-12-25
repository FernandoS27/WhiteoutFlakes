#pragma once

#include <cornflakes/interface/binding/layer_program.hpp>
#include <cornflakes/interface/core/arena.hpp>
#include <cornflakes/interface/core/spread.hpp>
#include <cornflakes/interface/diagnostics/issue.hpp>
#include <cornflakes/interface/sim/layer_frame.hpp>
#include <cornflakes/interface/sim/particle_page.hpp>
#include <cornflakes/interface/sim/particle_pool.hpp>
#include <cornflakes/interface/sim/spawn_event.hpp>
#include <cornflakes/interface/simt/packet_register_file.hpp>
#include <cornflakes/interface/vm/bytecode_exec_context.hpp>

#include <array>
#include <cstddef>
#include <span>
#include <vector>

namespace whiteout::cornflakes {

/// Runs a layer's scripts on its particles. What a script needs to know of the
/// layer is looked up once, here; what it needs of the step comes with a
/// `LayerFrame`. Registers belong to the thread that runs the script: a
/// particle keeps only the lasting ones, those its evolve reads before it
/// writes them, in the cells after its fields.
class LayerScripts {
public:
    static constexpr u16 kNoSlot = 0xFFFFU;
    /// How many particles run in a row before others may run beside them.
    static constexpr std::size_t kGroup = 4U * simt::kSimtLanes;

    /// What a group's scripts do to more than their own particles. It waits
    /// until every group has run, and is done in the order of the groups.
    struct GroupOutcome {
        SpawnEventQueue kicked;
        std::vector<ParticleRef> killed;
        IssueBag issues;
    };

    explicit LayerScripts(const LayerProgram& layer);

    std::size_t fieldCount() const noexcept {
        return fields_;
    }
    /// The cells a particle takes: its fields, then its lasting registers.
    std::size_t cellCount() const noexcept {
        return fields_ + kept_.size();
    }

    /// Sets a newborn's fields and runs the init script on it. @p left: how much
    /// of the frame is left at its birth. @p sceneTime: what the init reads.
    void init(ParticleRef born, const LayerFrame& frame, f32 left, f32 sceneTime, IArena& arena,
              IssueBag& issues) const;

    /// Advances the clocks and writes the step's inputs into the fields.
    /// @p running becomes the particles that evolve in this step, in slot order.
    void beginStep(ParticlePool& pool, const LayerFrame& frame,
                   std::vector<ParticleRef>& running) const;

    /// Whether the evolve script may run on many particles at once.
    bool runsInPackets() const noexcept {
        return packets_;
    }

    /// @p packets: 32 particles at a time, where the script allows it, and then
    /// groups of kGroup over @p spread. The result is the same however they are
    /// spread. @p outcomes is room to work in.
    void evolve(std::span<const ParticleRef> running, const LayerFrame& frame, bool packets,
                const Spread& spread, std::vector<GroupOutcome>& outcomes, IArena& arena,
                IssueBag& issues) const;

    /// Those of @p ran that owe an evolve on their death, made ready for it: at
    /// life ratio 1, in an empty window at the frame's end.
    void beginDeaths(std::span<const ParticleRef> ran, std::vector<ParticleRef>& dying) const;

    /// Local fix: a script's store to `self.lifeRatio` is the clock from then on.
    void takeWrittenLives(std::span<const ParticleRef> ran) const;

private:
    struct RegisterId {
        u8 bank = 0U;
        u32 index = 0U;
    };
    struct Scratch;
    static Scratch& scratch();

    void findSlots();
    void findRegisters();
    void buildInitImage();

    void bindLayer(BytecodeExecContext& ctx, const VMProgramDescriptor& program,
                   const LayerFrame& frame) const;
    static void bindParticle(BytecodeExecContext& ctx, ParticleRef p, std::size_t fields,
                             f32 windowStart, f32 windowEnd);
    static void finish(ParticleRef p, const BytecodeExecContext& ctx, const LayerFrame& frame);

    void bindRegisters(BytecodeExecContext& ctx, Scratch& s) const;
    void runAlone(BytecodeExecContext& ctx, const VMProgramDescriptor& program, ParticleRef p,
                  IssueBag& issues) const;
    void evolveGroup(std::span<const ParticleRef> group, const LayerFrame& frame,
                     GroupOutcome& out) const;

    const LayerProgram* layer_;
    std::size_t fields_ = 0U;

    u16 invLifeSlot_ = kNoSlot;
    u16 lifeRatioSlot_ = kNoSlot;
    u16 initTimeSlot_ = kNoSlot;
    std::vector<u16> dtSlots_;
    std::vector<u16> timeSlots_;
    std::vector<RegisterValue> initImage_; ///< Every field as the init script finds it.

    std::array<std::size_t, kScopeRegisterBuckets> registersPerBank_{};
    simt::PacketRegisterLayout evolveLayout_;
    bool packets_ = false; ///< The evolve script may run on many particles at once.

    std::vector<RegisterId> kept_;    ///< The lasting registers.
    std::vector<u32> keptSlots_;      ///< Where a packet holds each.
    std::vector<RegisterId> blank_;   ///< Read by the evolve, but written by nothing.
    std::vector<u32> blankSlots_;
    std::vector<RegisterId> initBlank_; ///< Empty when the init starts.
};

}

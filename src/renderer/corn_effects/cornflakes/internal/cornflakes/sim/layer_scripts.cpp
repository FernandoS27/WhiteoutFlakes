#include <cornflakes/interface/sim/layer_scripts.hpp>

#include <cornflakes/interface/binding/external_binding.hpp>
#include <cornflakes/interface/simt/scratch_validator.hpp>
#include <cornflakes/interface/simt/simt_interpreter.hpp>
#include <cornflakes/interface/simt/simt_packet.hpp>
#include <cornflakes/vm/bytecode_decoder.hpp>
#include <cornflakes/vm/cbem_interpreter.hpp>

#include <algorithm>
#include <memory>
#include <set>
#include <string_view>
#include <utility>

namespace whiteout::cornflakes {

namespace {

// A layer whose programs say nothing about what they use.
constexpr std::size_t kFallbackFields = 1024U;
constexpr std::size_t kFallbackRegisters = 1024U;

std::size_t fieldCountFor(const LayerProgram& layer) noexcept {
    std::size_t needed = 0;
    bool sawAnything = false;
    const auto use = [&](std::size_t slot) {
        sawAnything = true;
        needed = std::max(needed, slot + 1U);
    };

    for (const auto* s : layerScopePrograms(layer)) {
        if (!s->externals.empty()) {
            use(s->externals.size() - 1U);
            for (const auto& b : s->externals) {
                use(resolveExternalSlot(b));
            }
        }
        if (s->decodedInstructions.empty() && !s->cbemBytecode.empty()) {
            return kFallbackFields;
        }
        for (const auto& ins : s->decodedInstructions) {
            if ((ins.opcode == Opcode::LoadExternal || ins.opcode == Opcode::StoreToExternal) &&
                ins.operandCount >= 2) {
                use(static_cast<u16>(ins.operands[1]));
            } else if (ins.opcode == Opcode::ExternalClear && ins.operandCount >= 1) {
                use(static_cast<u16>(ins.operands[0]));
            }
        }
    }
    return sawAnything ? std::min(needed, kFallbackFields) : kFallbackFields;
}

std::array<std::size_t, kScopeRegisterBuckets> registersFor(const LayerProgram& layer) noexcept {
    std::array<std::size_t, kScopeRegisterBuckets> perBank{};
    for (const auto* s : layerScopePrograms(layer)) {
        for (std::size_t bank = 0; bank < kScopeRegisterBuckets; ++bank) {
            perBank[bank] = std::max<std::size_t>(perBank[bank], s->registerCounts[bank + 1U]);
        }
    }
    if (std::all_of(perBank.begin(), perBank.end(), [](std::size_t n) { return n == 0U; })) {
        perBank.fill(kFallbackRegisters);
    }
    return perBank;
}

RegisterValue fourLanes(const std::array<f32, 4>& value) noexcept {
    RegisterValue v;
    std::copy(value.begin(), value.end(), v.lanes);
    v.componentCount = 4;
    return v;
}

}

/// What scripts run on, one per thread: the contexts of a packet's lanes, their
/// kicks until they are put in order, and the registers of a script that runs on
/// one particle. Nothing in it lasts from one run to the next.
struct LayerScripts::Scratch {
    std::array<BytecodeExecContext, simt::kSimtLanes> contexts;
    std::array<SpawnEventQueue, simt::kSimtLanes> kicked;
    std::array<std::vector<RegisterValue>, kScopeRegisterBuckets> registers;
};

LayerScripts::Scratch& LayerScripts::scratch() {
    static thread_local const std::unique_ptr<Scratch> s = std::make_unique<Scratch>();
    return *s;
}

LayerScripts::LayerScripts(const LayerProgram& layer)
    : layer_(&layer), fields_(fieldCountFor(layer)), registersPerBank_(registersFor(layer)) {
    findSlots();
    findRegisters();
    buildInitImage();
}

void LayerScripts::findSlots() {
    const auto& layer = *layer_;
    const auto inField = [&](u16 slot) { return slot < fields_ ? slot : kNoSlot; };
    const auto firstOf = [&](std::initializer_list<const VMProgramDescriptor*> programs,
                             std::string_view name) {
        for (const auto* program : programs) {
            if (const auto* b = findBindingByName(program->externals, name)) {
                return inField(b->canonicalSlot);
            }
        }
        return kNoSlot;
    };
    invLifeSlot_ = firstOf({&layer.initProgram, &layer.physicsProgram}, "self.invLife");
    lifeRatioSlot_ = firstOf({&layer.physicsProgram, &layer.timeFixedProgram,
                              &layer.timeVaryingProgram, &layer.initProgram},
                             "self.lifeRatio");
    if (const auto* time = findBindingByName(layer.initProgram.externals, "scene.time")) {
        initTimeSlot_ = inField(resolveExternalSlot(*time));
    }

    const auto everyEvolve = [&](std::string_view name, std::vector<u16>& slots) {
        for (const auto* program :
             {&layer.physicsProgram, &layer.timeFixedProgram, &layer.timeVaryingProgram}) {
            const u16 slot = firstOf({program}, name);
            if (slot != kNoSlot && std::find(slots.begin(), slots.end(), slot) == slots.end()) {
                slots.push_back(slot);
            }
        }
    };
    // A later bake (Diablo II Resurrected's) steps by `effect.dt`, the effect's
    // own clock; nothing here runs an effect at another rate than the scene, so
    // both read the same step.
    everyEvolve("scene.dt", dtSlots_);
    everyEvolve("effect.dt", dtSlots_);
    everyEvolve("scene.time", timeSlots_);
}

void LayerScripts::findRegisters() {
    const auto& init = layer_->initProgram;
    const auto& evolve = layer_->evolveProgram();
    packets_ = !evolve.decodedInstructions.empty() &&
               !simt::containsUnorderableSideEffects(evolve.decodedInstructions, evolve.functions);
    evolveLayout_.build(evolve.decodedInstructions, evolve.constantsPool.size());

    std::set<std::pair<u8, u32>> written;
    for (const auto* program : {&init, &evolve}) {
        for (const auto& ins : program->decodedInstructions) {
            simt::forEachRegisterOperand(
                ins, [](u32) {},
                [&](u32 regId) {
                    const auto d = decodeRegId(regId);
                    if (!simt::constPoolHit(d, program->constantsPool.size())) {
                        written.emplace(d.scope, d.localIdx);
                    }
                });
        }
    }

    const auto sources = evolveLayout_.slotSources();
    for (const u32 slot : evolveLayout_.liveInSlots()) {
        const auto [bank, index] = sources[slot];
        const bool lasts = written.contains({bank, index});
        (lasts ? kept_ : blank_).push_back({bank, index});
        (lasts ? keptSlots_ : blankSlots_).push_back(slot);
    }

    simt::PacketRegisterLayout initLayout;
    initLayout.build(init.decodedInstructions, init.constantsPool.size());
    initBlank_ = kept_;
    for (const u32 slot : initLayout.liveInSlots()) {
        const auto [bank, index] = initLayout.slotSources()[slot];
        initBlank_.push_back({bank, index});
    }

    const auto outside = [&](const RegisterId& r) { return r.index >= registersPerBank_[r.bank]; };
    std::erase_if(blank_, outside);
    std::erase_if(initBlank_, outside);
}

void LayerScripts::buildInitImage() {
    const auto& layer = *layer_;
    initImage_.assign(fields_, RegisterValue{});
    const auto set = [&](std::string_view name, const RegisterValue& value) {
        const auto* b = findBindingAcrossScopes(layer, name);
        if (b != nullptr && resolveExternalSlot(*b) < fields_) {
            initImage_[resolveExternalSlot(*b)] = value;
        }
    };
    for (const auto& c : layer.fieldConstants) {
        set(c.name, fourLanes(c.defaultValue));
    }
    for (const auto& attr : layer.attributeDefaults) {
        set(attr.name, fourLanes(attr.defaultValue));
    }
    for (const auto& evt : layer.eventExternals) {
        set(evt.externalName, RegisterValue::scalarI(static_cast<i32>(evt.globalEventSlotId)));
    }
}

void LayerScripts::bindLayer(BytecodeExecContext& ctx, const VMProgramDescriptor& program,
                             const LayerFrame& frame) const {
    const auto& layer = *layer_;
    ctx.constantsPool = program.constantsPool;
    ctx.functions = program.functions;
    ctx.externalBindings = program.externals;
    ctx.samplers = layer.samplers;
    ctx.spatialLayers = layer.spatialLayers;
    ctx.kickedEventDecls = layer.kickedEventDecls;
    ctx.rootEventDecl = layer.rootEventDecl;
    ctx.yUp = layer.yUp;
    ctx.inInitScope = &program == &layer.initProgram;

    ctx.spatialHashes = frame.spatialRead;
    ctx.spatialHashesWrite = frame.spatialWrite;
    ctx.effectAge = frame.effectAge;
    ctx.effectIsRunning = frame.effectIsRunning;
    ctx.sceneL2W = frame.sceneL2W;
    ctx.cameras = frame.cameras;
    ctx.sceneQuery = frame.sceneQuery;
    ctx.motion = frame.motion;
    ctx.simLod = frame.simLod;
    ctx.simLodDistanceMin = frame.simLodDistanceMin;
    ctx.simLodDistanceMax = frame.simLodDistanceMax;
    ctx.spawnQueue = frame.spawnQueue;
}

void LayerScripts::bindParticle(BytecodeExecContext& ctx, ParticleRef p, std::size_t fields,
                                f32 windowStart, f32 windowEnd) {
    ctx.resetPerScopeRun();
    ParticleState& state = p.state();
    ctx.externals = ExternalView{p.cells(), fields};
    ctx.rng = &state.rng;
    ctx.birth = &state.birth;
    ctx.currentSelfId = state.selfId;
    ctx.timeWindowStart = windowStart;
    ctx.timeWindowEnd = windowEnd;
}

void LayerScripts::finish(ParticleRef p, const BytecodeExecContext& ctx, const LayerFrame& frame) {
    if (ctx.selfKillRequested) {
        p.page->kill(p.lane, frame.evolveOnDeath);
    }
}

void LayerScripts::bindRegisters(BytecodeExecContext& ctx, Scratch& s) const {
    ctx.packet = nullptr;
    for (std::size_t bank = 0; bank < kScopeRegisterBuckets; ++bank) {
        auto& registers = s.registers[bank];
        if (registers.size() < registersPerBank_[bank]) {
            registers.resize(registersPerBank_[bank]);
        }
        ctx.scopeRegisters[bank] = {registers.data(), registersPerBank_[bank]};
    }
}

// One particle through one script. Registers a script reads before it writes
// them start empty, or as the particle's last script left them.
void LayerScripts::runAlone(BytecodeExecContext& ctx, const VMProgramDescriptor& program,
                            ParticleRef p, IssueBag& issues) const {
    const auto at = [&](const RegisterId& r) -> RegisterValue& {
        return ctx.scopeRegisters[r.bank][r.index];
    };
    const StridedCells<RegisterValue> lasting{p.cells() + fields_ * kPageSlots, kept_.size()};
    for (const auto& r : ctx.inInitScope ? initBlank_ : blank_) {
        at(r) = RegisterValue{};
    }
    if (!ctx.inInitScope) {
        for (std::size_t k = 0; k < kept_.size(); ++k) {
            if (kept_[k].index < registersPerBank_[kept_[k].bank]) {
                at(kept_[k]) = lasting[k];
            }
        }
    }
    (void)CBEMInterpreter{}.run(program.decodedInstructions, ctx, issues);
    for (std::size_t k = 0; k < kept_.size(); ++k) {
        if (kept_[k].index < registersPerBank_[kept_[k].bank]) {
            lasting.set(k, at(kept_[k]));
        }
    }
}

void LayerScripts::init(ParticleRef born, const LayerFrame& frame, f32 left, f32 sceneTime,
                        IArena& arena, IssueBag& issues) const {
    const ExternalView cells{born.cells(), cellCount()};
    for (std::size_t slot = 0; slot < fields_; ++slot) {
        cells.set(slot, initImage_[slot]);
    }
    for (std::size_t slot = fields_; slot < cellCount(); ++slot) {
        cells.set(slot, RegisterValue{});
    }
    for (const auto& attribute : frame.attributes) {
        if (attribute.slot < fields_) {
            cells.set(attribute.slot, attribute.value);
        }
    }
    if (initTimeSlot_ != kNoSlot) {
        cells.set(initTimeSlot_, RegisterValue::scalar(sceneTime));
    }

    const auto& program = layer_->initProgram;
    if (program.decodedInstructions.empty()) {
        if (!program.cbemBytecode.empty()) {
            (void)decodeBytecodeStream(program.cbemBytecode, arena, issues); // Says what is wrong.
        }
        return;
    }
    Scratch& s = scratch();
    auto& ctx = s.contexts[0];
    bindLayer(ctx, program, frame);
    bindRegisters(ctx, s);
    bindParticle(ctx, born, fields_, left, left);
    runAlone(ctx, program, born, issues);
    finish(born, ctx, frame);
}

void LayerScripts::beginStep(ParticlePool& pool, const LayerFrame& frame,
                             std::vector<ParticleRef>& running) const {
    running.clear();
    pool.forEachPage([&](ParticlePage& page) {
        const u32 waiting = page.waiting();
        const u32 lanes = page.living() | page.owing() | waiting;
        page.clearOwing();
        forEachLane(lanes, [&](u32 lane) {
            // Local fix (B2): an evolve's window runs from its step down to the
            // frame's end; a newborn's step is what is left of its spawn frame.
            ParticleState& state = page.state(lane);
            state.step = state.newbornStep >= 0.0F ? state.newbornStep : frame.dt;
            state.newbornStep = -1.0F;

            const ExternalView fields{page.cells(lane), fields_};
            if (invLifeSlot_ != kNoSlot) {
                const f32 ratio = state.lifeRatio + state.step * fields[invLifeSlot_].lanes[0];
                page.setLifeRatio(lane, ratio < 1.0F ? ratio : 1.0F);
            }
            if (lifeRatioSlot_ != kNoSlot) {
                fields.set(lifeRatioSlot_, RegisterValue::scalar(state.lifeRatio));
            }
            for (const u16 slot : dtSlots_) {
                fields.set(slot, RegisterValue::scalar(state.step));
            }
            for (const u16 slot : timeSlots_) {
                fields.set(slot, RegisterValue::scalar(frame.sceneTime));
            }
            for (const auto& attribute : frame.attributes) {
                if (attribute.slot < fields_) {
                    fields.set(attribute.slot, attribute.value);
                }
            }
            if (((waiting >> lane) & 1U) == 0U) {
                running.push_back({&page, lane});
            }
        });
    });
}

void LayerScripts::evolve(std::span<const ParticleRef> running, const LayerFrame& frame,
                          bool packets, const Spread& spread, std::vector<GroupOutcome>& outcomes,
                          IArena& arena, IssueBag& issues) const {
    const auto& program = layer_->evolveProgram();
    if (running.empty() || program.cbemBytecode.empty()) {
        return;
    }
    if (program.decodedInstructions.empty()) {
        (void)decodeBytecodeStream(program.cbemBytecode, arena, issues); // Says what is wrong.
        return;
    }
    if (packets && packets_) {
        const std::size_t groups = (running.size() + kGroup - 1U) / kGroup;
        outcomes.resize(std::max(outcomes.size(), groups));
        const auto run = [&](std::size_t g) {
            const auto rest = running.subspan(g * kGroup);
            evolveGroup(rest.first(std::min(kGroup, rest.size())), frame, outcomes[g]);
        };
        if (spread && groups > 1U) {
            spread(groups, run);
        } else {
            for (std::size_t g = 0; g < groups; ++g) {
                run(g);
            }
        }
        for (const GroupOutcome& out : std::span(outcomes).first(groups)) {
            for (const ParticleRef p : out.killed) {
                p.page->kill(p.lane, frame.evolveOnDeath);
            }
            if (frame.spawnQueue != nullptr) {
                frame.spawnQueue->events.insert(frame.spawnQueue->events.end(),
                                                out.kicked.events.begin(), out.kicked.events.end());
            }
            issues.takeNew(out.issues);
        }
        return;
    }
    Scratch& s = scratch();
    auto& ctx = s.contexts[0];
    bindLayer(ctx, program, frame);
    bindRegisters(ctx, s);
    for (const ParticleRef p : running) {
        bindParticle(ctx, p, fields_, p.state().step, 0.0F);
        runAlone(ctx, program, p, issues);
        finish(p, ctx, frame);
        if (issues.hasFatal()) {
            return;
        }
    }
}

void LayerScripts::evolveGroup(std::span<const ParticleRef> group, const LayerFrame& frame,
                               GroupOutcome& out) const {
    out.kicked.clear();
    out.killed.clear();
    out.issues.clear();
    const auto& program = layer_->evolveProgram();
    Scratch& s = scratch();
    std::array<BytecodeExecContext*, simt::kSimtLanes> lanes{};
    std::array<RegisterValue*, simt::kSimtLanes> lasting{};
    for (std::size_t lane = 0; lane < std::min(simt::kSimtLanes, group.size()); ++lane) {
        bindLayer(s.contexts[lane], program, frame);
        s.contexts[lane].spawnQueue = frame.spawnQueue != nullptr ? &s.kicked[lane] : nullptr;
    }

    simt::SimtPacket packet;
    packet.contexts = lanes;
    packet.lasting = lasting;
    const simt::LastingRegisters registers{keptSlots_, blankSlots_};
    for (std::size_t base = 0; base < group.size(); base += simt::kSimtLanes) {
        const auto now = group.subspan(base, std::min(simt::kSimtLanes, group.size() - base));
        for (std::size_t lane = 0; lane < simt::kSimtLanes; ++lane) {
            if (lane >= now.size()) {
                lanes[lane] = nullptr;
                continue;
            }
            lanes[lane] = &s.contexts[lane];
            lasting[lane] = now[lane].cells() + fields_ * kPageSlots;
            bindParticle(s.contexts[lane], now[lane], fields_, now[lane].state().step, 0.0F);
            s.kicked[lane].clear();
        }
        if (!simt::SimtInterpreter{}.run(program.decodedInstructions, evolveLayout_, registers,
                                         packet, out.issues)) {
            return;
        }
        for (std::size_t lane = 0; lane < now.size(); ++lane) {
            const auto& events = s.kicked[lane].events;
            out.kicked.events.insert(out.kicked.events.end(), events.begin(), events.end());
            if (s.contexts[lane].selfKillRequested) {
                out.killed.push_back(now[lane]);
            }
        }
    }
}

// The game evolves a particle `self.kill` ended once more in the frame it dies
// when its layer needs an evolve on death (the updater's +232, the declaration's
// NeedsEvolveOnDeath), so only what it triggers, its OnDeath, comes of it.
void LayerScripts::beginDeaths(std::span<const ParticleRef> ran,
                               std::vector<ParticleRef>& dying) const {
    dying.clear();
    for (const ParticleRef p : ran) {
        if (((p.page->owing() >> p.lane) & 1U) == 0U) {
            continue;
        }
        p.state().step = 0.0F;
        const ExternalView fields{p.cells(), fields_};
        for (const u16 slot : dtSlots_) {
            fields.set(slot, RegisterValue::scalar(0.0F));
        }
        if (lifeRatioSlot_ != kNoSlot) {
            fields.set(lifeRatioSlot_, RegisterValue::scalar(1.0F));
        }
        dying.push_back(p);
    }
    for (const ParticleRef p : dying) {
        p.page->clearOwing();
    }
}

void LayerScripts::takeWrittenLives(std::span<const ParticleRef> ran) const {
    if (lifeRatioSlot_ == kNoSlot) {
        return;
    }
    // The field held the clock going in, so a layer that does not write it
    // keeps what it had.
    for (const ParticleRef p : ran) {
        if (p.lives()) {
            const f32 written = ConstExternalView{p.cells(), fields_}[lifeRatioSlot_].lanes[0];
            p.page->setLifeRatio(p.lane, written < 1.0F ? written : 1.0F);
        }
    }
}

}

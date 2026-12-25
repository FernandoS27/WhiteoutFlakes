#include <cornflakes/interface/simt/simt_interpreter.hpp>

#include <cornflakes/vm/cbem/cbem_core.hpp>
#include <cornflakes/vm/cbem/cbem_internal.hpp>
#include <cornflakes/vm/cbem/cbem_packet_backend.hpp>

#include <cornflakes/interface/simt/packet_register_file.hpp>
#include <cornflakes/interface/vm/strided_cells.hpp>

namespace whiteout::cornflakes::simt {

bool containsUnorderableSideEffects(std::span<const CBEMInstruction> program,
                                    std::span<const FunctionBinding> functions) noexcept {
    for (const auto& ins : program) {
        if (ins.opcode != Opcode::FunctionCall) {
            continue;
        }
        const u32 extFunc = ins.operands[2];
        if (extFunc >= functions.size() ||
            canonicalizeSymbol(functions[extFunc].symbolName) == "insert") {
            return true;
        }
    }
    return false;
}

bool SimtInterpreter::run(std::span<const CBEMInstruction> program,
                          const PacketRegisterLayout& layout, const LastingRegisters& registers,
                          const SimtPacket& packet, IssueBag& issues) const {
    using Backend = cbem::PacketBackend<kSimtLanes>;
    static thread_local cbem::PacketState<kSimtLanes> state;

    cbem::PacketMask mask{0U};
    state.contexts.fill(nullptr);
    for (std::size_t lane = 0; lane < kSimtLanes && lane < packet.contexts.size(); ++lane) {
        if (packet.contexts[lane] != nullptr) {
            state.contexts[lane] = packet.contexts[lane];
            state.contexts[lane]->packet = &state;
            state.contexts[lane]->lane = static_cast<u32>(lane);
            mask.bits |= LaneMask{1U} << lane;
        }
    }
    if (mask.bits == 0U) {
        return true;
    }
    state.beginScope(layout, Backend::firstContext(state)->constantsPool.size());

    const auto forEachLasting = [&](auto&& body) {
        for (std::size_t lane = 0; lane < kSimtLanes; ++lane) {
            if (mask.live(lane)) {
                body(lane, StridedCells<RegisterValue>{packet.lasting[lane], registers.kept.size()});
            }
        }
    };
    forEachLasting([&](std::size_t lane, StridedCells<RegisterValue> cells) {
        for (std::size_t k = 0; k < cells.size(); ++k) {
            state.file.storeLane(registers.kept[k], lane, cells[k]);
        }
        for (const u32 slot : registers.blank) {
            state.file.storeLane(slot, lane, RegisterValue{});
        }
    });

    bool ok = true;
    for (const auto& ins : program) {
        ok = cbem::step<Backend>(ins, state, mask, issues);
        if (!ok) {
            break;
        }
    }

    forEachLasting([&](std::size_t lane, StridedCells<RegisterValue> cells) {
        for (std::size_t k = 0; k < cells.size(); ++k) {
            cells.set(k, state.file.loadLane(registers.kept[k], lane));
        }
    });
    return ok;
}

}

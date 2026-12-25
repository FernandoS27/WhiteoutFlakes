#pragma once

#include <cornflakes/interface/binding/external_binding.hpp>
#include <cornflakes/interface/binding/ir_to_cbem_lowerer.hpp>
#include <cornflakes/interface/diagnostics/issue.hpp>
#include <cornflakes/interface/simt/simt_packet.hpp>

#include <span>

namespace whiteout::cornflakes::simt {

class PacketRegisterLayout;

/// Whether what a script does to others depends on the order its particles run
/// in, so that they cannot run together.
bool containsUnorderableSideEffects(std::span<const CBEMInstruction> program,
                                    std::span<const FunctionBinding> functions) noexcept;

class SimtInterpreter {
public:
    /// @p layout is the program's. False when an instruction failed.
    bool run(std::span<const CBEMInstruction> program, const PacketRegisterLayout& layout,
             const LastingRegisters& registers, const SimtPacket& packet, IssueBag& issues) const;
};

}

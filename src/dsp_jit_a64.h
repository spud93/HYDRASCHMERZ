#pragma once

#include <array>
#include <atomic>
#include <cstdint>

#include <oaknut/code_block.hpp>
#include <oaknut/oaknut.hpp>

#include "dsp_core.h"

namespace hydra::dsp {

// The AArch64 counterpart of the x86-64 translator (dsp_jit.h): a DspCore's program is translated a basic block
// at a time, with the interpreter's exact semantics (DspCore::interpret stays the reference). The design is the same:
//  - Registers and state stay in the DspCore; compiled code works on them directly.
//    x19 = core, x20 = instructions executed, x21 = budget, x22 = registers, x23 = data memory, x24 = block table,
//    x25 = &flush_, x26 = shared RAM, x27 = &executed (for the exit). x18 is never touched (reserved on Apple).
//  - A block runs only if it fits into the remaining budget; interrupts and idle loops are handled as on x86.
//  - Rare or complex instructions call the interpreter for that one instruction.
// Apple Silicon: JIT memory is write XOR execute per thread, so code is generated between unprotect() and protect().
class DspJit {
public:
    explicit DspJit(DspCore& core);
    // False when the system would not give executable memory (a host without the JIT entitlement): the core then
    // stays on the interpreter.
    bool usable() const { return block_.ptr() != nullptr && block_.ptr() != reinterpret_cast<std::uint32_t*>(-1); }

    // DspCore::run with compiled code.
    std::uint64_t run(std::uint64_t budget);
    void invalidate() { flush_.store(true, std::memory_order_release); }

private:
    enum Exit : std::uint32_t { kNormal, kIdle, kBudget };
    using Enter = std::uint32_t (*)(DspCore* core, const void* code, std::uint64_t* executed, std::uint64_t budget);

    struct Instruction {
        std::uint32_t pc;
        Decoded d;
    };

    void flushAll();        // takes the write scope itself
    void resetCode();       // the caller holds the write scope
    void emitCommon();
    const void* compile(std::uint32_t pc);
    void emitInstruction(const Instruction& in, std::uint32_t length, const void* blockEntry, std::uint32_t blockStart);
    void emitGoto(std::uint32_t target, std::uint32_t length, const void* blockEntry, std::uint32_t blockStart);
    void emitGotoW0(std::uint32_t length);
    void emitBackwardBranch(std::uint32_t target, std::uint32_t length, const void* blockEntry, std::uint32_t blockStart);
    void emitFallback(const Instruction& in, bool controlFlow, std::uint32_t length);

    // Helpers. Branches to code that may be far away (a block, a stub) go through B (+-128 MB); the conditional
    // forms invert the condition over it, because B.cond reaches only +-1 MB.
    void emitCall(const void* function);
    void branchTo(const void* target) { code_.B(target); }
    void branchIf(oaknut::Cond cond, const void* target);
    // Members of the core: some sit beyond the reach of an immediate offset (past its big decode cache).
    void loadCore(oaknut::WReg dst, std::int32_t offset);
    void storeCore(oaknut::WReg src, std::int32_t offset);
    void addConstant(oaknut::XReg dst, oaknut::XReg src, std::uint64_t value);
    void addW(oaknut::WReg dst, oaknut::WReg src, std::uint32_t value);
    void subW(oaknut::WReg dst, oaknut::WReg src, std::uint32_t value);
    void loadReg(oaknut::WReg dst, int index) { code_.LDR(dst, oaknut::util::X22, 4 * index); }
    void storeReg(oaknut::WReg src, int index) { code_.STR(src, oaknut::util::X22, 4 * index); }
    // Data memory with the address in w0 (result in w0), and stores of w2.
    void emitDataLoad();
    void emitDataLoad(std::uint32_t address);
    void emitDataStore();
    void emitDataStore(std::uint32_t address);
    void emitIoRead();
    void emitIoWrite();
    void emitIncrementWrites();
    void emitClampS32(oaknut::XReg value);  // signed 64-bit -> saturated to 32 bits (in the same register)
    bool nativeShift(const Decoded& d) const { return d.shift < 32; }

    DspCore& core_;
    oaknut::CodeBlock block_;
    oaknut::CodeGenerator code_;
    std::array<const void*, DspCore::kProgramWords> blocks_{};
    std::atomic<bool> flush_{false};
    Enter enter_ = nullptr;
    const void* dispatch_ = nullptr;  // w0 = next pc
    const void* exitNormal_ = nullptr;
    const void* exitIdle_ = nullptr;
    const void* exitCommon_ = nullptr;

    // Offsets of the core's state from the DspCore pointer.
    std::int32_t pcOffset_, pendingOffset_, writesOffset_, spOffset_, stackOffset_, inInterruptOffset_, regsOffset_;
};

}  // namespace hydra::dsp

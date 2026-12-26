#include "dsp_jit.h"

#include <vector>

namespace hydra::dsp {

namespace {
using namespace oaknut;
using namespace oaknut::util;

constexpr std::size_t kCodeSize = 4u << 20;
constexpr std::size_t kBlockReserve = 64u << 10;  // more than the largest block can take
constexpr std::uint32_t kMaxBlock = 64;           // instructions

bool isControlFlow(Op op) {
    switch (op) {
    case Op::BranchGreater: case Op::BranchGreaterEqual: case Op::BranchEqual: case Op::BranchNotEqual:
    case Op::BranchHighEqualLow: case Op::BranchHighNotEqualLow: case Op::BranchLowEqual: case Op::BranchLowNotEqual:
    case Op::BranchBitSet: case Op::BranchBitClear:
    case Op::JumpIfZero: case Op::JumpIfNotZero: case Op::Loop: case Op::Call: case Op::JumpLink: case Op::Jump:
    case Op::Return: case Op::JumpRegister: case Op::ReturnFromInterrupt:
        return true;
    default:
        return false;
    }
}

template <typename T>
std::int32_t offsetIn(const DspCore& core, const T& member) {
    return static_cast<std::int32_t>(reinterpret_cast<const char*>(&member) - reinterpret_cast<const char*>(&core));
}

// Code is written only between unprotect() and protect(), on the thread that does it.
struct WriteScope {
    explicit WriteScope(CodeBlock& b) : block(b) { block.unprotect(); }
    ~WriteScope() { block.protect(); }
    CodeBlock& block;
};

}  // namespace

// Entry points for compiled code (AAPCS64: core in x0, arguments in w1, w2).
struct JitThunks {
    static std::uint32_t step(DspCore* core) { return static_cast<std::uint32_t>(core->interpret(2, 1)); }
    static std::uint32_t idle(DspCore* core, std::uint32_t target) { return core->branchIdle(target) ? 1 : 0; }
    static std::uint32_t dataRegRead(DspCore* core, std::uint32_t address) {
        return core->host_.dataRegRead(core->id_, address);
    }
    static void dataRegWrite(DspCore* core, std::uint32_t address, std::uint32_t value) {
        core->host_.dataRegWrite(core->id_, address, value);
    }
    static std::uint32_t ioRead(DspCore* core, std::uint32_t address) { return core->host_.ioRead(core->id_, address); }
    static void ioWrite(DspCore* core, std::uint32_t address, std::uint32_t value) {
        core->host_.ioWrite(core->id_, address, value);
    }
};

DspJit::DspJit(DspCore& core) : core_(core), block_(kCodeSize), code_(block_.ptr()) {
    if (!usable())
        return;
    pcOffset_ = offsetIn(core, core.pc_);
    pendingOffset_ = offsetIn(core, core.pending_);
    writesOffset_ = offsetIn(core, core.writes_);
    spOffset_ = offsetIn(core, core.sp_);
    stackOffset_ = offsetIn(core, core.stack_);
    inInterruptOffset_ = offsetIn(core, core.inInterrupt_);
    regsOffset_ = offsetIn(core, core.r_);
    WriteScope scope(block_);
    emitCommon();
    block_.invalidate(block_.ptr(), static_cast<std::size_t>(code_.offset()));
}

void DspJit::resetCode() {
    code_.set_offset(0);
    blocks_.fill(nullptr);
    emitCommon();
}

void DspJit::flushAll() {
    WriteScope scope(block_);
    resetCode();
    block_.invalidate_all();
}

void DspJit::loadCore(WReg dst, std::int32_t offset) {
    if (offset < 16384) {
        code_.LDR(dst, X19, offset);
    } else {
        code_.MOV(X17, static_cast<std::uint64_t>(offset));
        code_.LDR(dst, X19, X17);
    }
}

void DspJit::storeCore(WReg src, std::int32_t offset) {
    if (offset < 16384) {
        code_.STR(src, X19, offset);
    } else {
        code_.MOV(X17, static_cast<std::uint64_t>(offset));
        code_.STR(src, X19, X17);
    }
}

void DspJit::emitCall(const void* function) {
    code_.MOV(X16, reinterpret_cast<std::uint64_t>(function));
    code_.BLR(X16);
}

void DspJit::branchIf(Cond cond, const void* target) {
    Label skip;
    code_.B(invert(cond), skip);
    code_.B(target);
    code_.l(skip);
}

void DspJit::addConstant(XReg dst, XReg src, std::uint64_t value) {
    code_.MOV(X17, value);
    code_.ADD(dst, src, X17);
}

void DspJit::emitCommon() {
    // enter(core, code, &executed, budget)
    enter_ = reinterpret_cast<Enter>(code_.xptr<void*>());
    code_.STP(X29, X30, SP, PreIndexed{}, -96);
    code_.STP(X19, X20, SP, 16);
    code_.STP(X21, X22, SP, 32);
    code_.STP(X23, X24, SP, 48);
    code_.STP(X25, X26, SP, 64);
    code_.STP(X27, X28, SP, 80);
    code_.MOV(X19, X0);
    code_.MOV(X27, X2);
    code_.LDR(X20, X2);
    code_.MOV(X21, X3);
    addConstant(X22, X0, static_cast<std::uint64_t>(regsOffset_));
    code_.MOV(X23, reinterpret_cast<std::uint64_t>(core_.mem_.data));
    code_.MOV(X24, reinterpret_cast<std::uint64_t>(blocks_.data()));
    code_.MOV(X25, reinterpret_cast<std::uint64_t>(&flush_));
    code_.MOV(X26, reinterpret_cast<std::uint64_t>(core_.mem_.shared));
    code_.BR(X1);

    exitCommon_ = code_.xptr<void*>();
    code_.STR(X20, X27);
    code_.LDP(X27, X28, SP, 80);
    code_.LDP(X25, X26, SP, 64);
    code_.LDP(X23, X24, SP, 48);
    code_.LDP(X21, X22, SP, 32);
    code_.LDP(X19, X20, SP, 16);
    code_.LDP(X29, X30, SP, PostIndexed{}, 96);
    code_.RET();

    exitNormal_ = code_.xptr<void*>();
    code_.MOV(W0, kNormal);
    code_.B(exitCommon_);

    exitIdle_ = code_.xptr<void*>();
    code_.MOV(W0, kIdle);
    code_.B(exitCommon_);

    // w0 = next pc: on to its block if it is compiled, nothing is pending and the budget is not used up;
    // else back to run().
    dispatch_ = code_.xptr<void*>();
    storeCore(W0, pcOffset_);
    loadCore(W1, pendingOffset_);
    code_.CBNZ(W1, exitNormal_);
    code_.LDRB(W1, X25);
    code_.CBNZ(W1, exitNormal_);
    code_.CMP(X20, X21);
    code_.B(Cond::HS, exitNormal_);
    code_.AND(W0, W0, 0xFFF);
    code_.LDR(X1, X24, X0, IndexExt::LSL, 3);
    code_.CBZ(X1, exitNormal_);
    code_.BR(X1);
}

std::uint64_t DspJit::run(std::uint64_t budget) {
    block_.protect();  // this thread executes the code, not writes it
    std::uint64_t executed = 0;
    while (executed < budget) {
        if (core_.trapped_)
            return executed;
        if (flush_.exchange(false, std::memory_order_acq_rel))
            flushAll();
        if (core_.pending_ != 0) {
            core_.takeInterrupt();
            if (core_.pending_ != 0) {  // not deliverable now: step as the interpreter does
                executed += core_.interpret(budget - executed, 1);
                continue;
            }
        }
        const std::uint32_t pc = core_.pc_ & 0xFFF;
        const void* code = blocks_[pc] ? blocks_[pc] : compile(pc);
        if (!code) {
            executed += core_.interpret(budget - executed, 1);
            continue;
        }
        switch (enter_(&core_, code, &executed, budget)) {
        case kIdle: return budget;
        case kBudget: return executed + core_.interpret(budget - executed, budget - executed);
        default: break;
        }
    }
    return executed;
}

const void* DspJit::compile(std::uint32_t start) {
    std::vector<Instruction> block;
    for (std::uint32_t pc = start; block.size() < kMaxBlock; pc = (pc + 1) & 0xFFF) {
        const Decoded d = decode(core_.mem_.program[pc]);
        if (d.op == Op::Invalid)
            break;
        block.push_back({pc, d});
        if (isControlFlow(d.op))
            break;
    }
    if (block.empty())
        return nullptr;

    WriteScope scope(block_);
    if (static_cast<std::size_t>(code_.offset()) + kBlockReserve > kCodeSize) {
        resetCode();  // the thread is in the write scope; the run loop notices through blocks_ being empty
        block_.invalidate_all();
    }

    const auto length = static_cast<std::uint32_t>(block.size());
    code_.align(16);
    std::uint32_t* const first = code_.xptr<std::uint32_t*>();
    const void* entry = first;
    Label overBudget;
    code_.ADD(X0, X20, length);
    code_.CMP(X0, X21);
    code_.B(Cond::HI, overBudget);
    for (const Instruction& in : block)
        emitInstruction(in, length, entry, start);
    if (!isControlFlow(block.back().d.op))
        emitGoto((block.back().pc + 1) & 0xFFF, length, entry, start);
    code_.l(overBudget);
    code_.MOV(W0, start);
    storeCore(W0, pcOffset_);
    code_.MOV(W0, kBudget);
    code_.B(exitCommon_);

    block_.invalidate(first, static_cast<std::size_t>(code_.xptr<std::uint32_t*>() - first) * sizeof(std::uint32_t));
    blocks_[start] = entry;
    return entry;
}

void DspJit::emitGoto(std::uint32_t target, std::uint32_t length, const void* blockEntry, std::uint32_t blockStart) {
    code_.ADD(X20, X20, length);
    code_.MOV(W0, target);
    const void* direct = target == blockStart ? blockEntry : target <= 0xFFF ? blocks_[target] : nullptr;
    if (direct) {
        // Straight on to a compiled block unless the host raised an interrupt meanwhile (the dispatcher hands that
        // over to run()).
        loadCore(W1, pendingOffset_);
        Label none;
        code_.CBZ(W1, none);
        code_.B(dispatch_);
        code_.l(none);
        code_.B(direct);
    } else {
        code_.B(dispatch_);
    }
}

void DspJit::emitGotoW0(std::uint32_t length) {
    code_.ADD(X20, X20, length);
    code_.B(dispatch_);
}

void DspJit::emitBackwardBranch(std::uint32_t target, std::uint32_t length, const void* blockEntry, std::uint32_t blockStart) {
    // As the interpreter: pc_ = target, then ask the idle-loop detection.
    code_.MOV(W0, target);
    storeCore(W0, pcOffset_);
    code_.MOV(X0, X19);
    code_.MOV(W1, target);
    emitCall(reinterpret_cast<const void*>(&JitThunks::idle));
    Label notIdle;
    code_.CBZ(W0, notIdle);
    code_.B(exitIdle_);
    code_.l(notIdle);
    emitGoto(target, length, blockEntry, blockStart);
}

void DspJit::emitFallback(const Instruction& in, bool controlFlow, std::uint32_t length) {
    code_.MOV(W0, in.pc);
    storeCore(W0, pcOffset_);
    code_.MOV(X0, X19);
    emitCall(reinterpret_cast<const void*>(&JitThunks::step));
    if (controlFlow) {
        code_.CMP(W0, 1);
        branchIf(Cond::NE, exitIdle_);
        loadCore(W0, pcOffset_);
        emitGotoW0(length);
    }
}

void DspJit::addW(WReg dst, WReg src, std::uint32_t value) {
    if (value < 4096) {
        code_.ADD(dst, src, value);
    } else {
        code_.MOV(W17, value);
        code_.ADD(dst, src, W17);
    }
}

void DspJit::subW(WReg dst, WReg src, std::uint32_t value) {
    if (value < 4096) {
        code_.SUB(dst, src, value);
    } else {
        code_.MOV(W17, value);
        code_.SUB(dst, src, W17);
    }
}

void DspJit::emitIncrementWrites() {
    code_.MOV(X17, static_cast<std::uint64_t>(writesOffset_));
    code_.LDR(X5, X19, X17);
    code_.ADD(X5, X5, 1);
    code_.STR(X5, X19, X17);
}

void DspJit::emitClampS32(XReg v) {
    code_.MOV(X6, 0x7FFFFFFFull);
    code_.CMP(v, X6);
    code_.CSEL(v, X6, v, Cond::GT);
    code_.MOV(X6, static_cast<std::uint64_t>(-0x80000000LL));
    code_.CMP(v, X6);
    code_.CSEL(v, X6, v, Cond::LT);
}

void DspJit::emitDataLoad() {
    const DspCore::Memory& m = core_.mem_;
    Label notRegister, host, done;
    code_.MOV(W17, m.dataMask);
    code_.AND(W0, W0, W17);
    code_.CMP(W0, 15);
    code_.B(Cond::HI, notRegister);
    code_.LDR(W0, X22, X0, IndexExt::LSL, 2);
    code_.B(done);
    code_.l(notRegister);
    if (m.dataLimit <= m.dataMask) {
        code_.MOV(W17, m.dataLimit);
        code_.CMP(W0, W17);
        code_.B(Cond::HS, host);
    }
    code_.LDR(W0, X23, X0, IndexExt::LSL, 2);
    code_.B(done);
    code_.l(host);
    if (m.dataLimit <= m.dataMask) {
        code_.MOV(W1, W0);
        code_.MOV(X0, X19);
        emitCall(reinterpret_cast<const void*>(&JitThunks::dataRegRead));
    }
    code_.l(done);
}

void DspJit::emitDataLoad(std::uint32_t address) {
    const DspCore::Memory& m = core_.mem_;
    address &= m.dataMask;
    if (address <= 15) {
        loadReg(W0, static_cast<int>(address));
    } else if (address >= m.dataLimit) {
        code_.MOV(W1, address);
        code_.MOV(X0, X19);
        emitCall(reinterpret_cast<const void*>(&JitThunks::dataRegRead));
    } else {
        code_.MOV(X17, static_cast<std::uint64_t>(address) * 4);
        code_.LDR(W0, X23, X17);
    }
}

void DspJit::emitDataStore() {
    const DspCore::Memory& m = core_.mem_;
    Label notRegister, host, done;
    code_.MOV(W17, m.dataMask);
    code_.AND(W0, W0, W17);
    code_.CMP(W0, 15);
    code_.B(Cond::HI, notRegister);
    code_.STR(W2, X22, X0, IndexExt::LSL, 2);
    code_.B(done);
    code_.l(notRegister);
    if (m.dataLimit <= m.dataMask) {
        code_.MOV(W17, m.dataLimit);
        code_.CMP(W0, W17);
        code_.B(Cond::HS, host);
    }
    code_.STR(W2, X23, X0, IndexExt::LSL, 2);
    code_.B(done);
    code_.l(host);
    if (m.dataLimit <= m.dataMask) {
        code_.MOV(W1, W0);
        code_.MOV(X0, X19);
        emitCall(reinterpret_cast<const void*>(&JitThunks::dataRegWrite));
    }
    code_.l(done);
}

void DspJit::emitDataStore(std::uint32_t address) {
    const DspCore::Memory& m = core_.mem_;
    address &= m.dataMask;
    if (address <= 15) {
        storeReg(W2, static_cast<int>(address));
    } else if (address >= m.dataLimit) {
        code_.MOV(W1, address);
        code_.MOV(X0, X19);
        emitCall(reinterpret_cast<const void*>(&JitThunks::dataRegWrite));
    } else {
        code_.MOV(X17, static_cast<std::uint64_t>(address) * 4);
        code_.STR(W2, X23, X17);
    }
}

// Shared RAM at io 0x8000-0xFEFF and 0x10000-0x1FBFF (word = address - 0x8000); the rest goes to the host.
// Address in w0 (17 bits).
void DspJit::emitIoRead() {
    Label shared, done;
    if (core_.mem_.shared) {
        subW(W3, W0, 0x8000);
        code_.MOV(W17, 0xFF00 - 0x8000);
        code_.CMP(W3, W17);
        code_.B(Cond::LO, shared);
        subW(W4, W3, 0x8000);
        code_.MOV(W17, 0x1FC00 - 0x10000);
        code_.CMP(W4, W17);
        code_.B(Cond::LO, shared);
    }
    code_.MOV(W1, W0);
    code_.MOV(X0, X19);
    emitCall(reinterpret_cast<const void*>(&JitThunks::ioRead));
    if (core_.mem_.shared) {
        code_.B(done);
        code_.l(shared);
        code_.LDR(W0, X26, X3, IndexExt::LSL, 2);
    }
    code_.l(done);
}

// Address in w0, value in w2.
void DspJit::emitIoWrite() {
    emitIncrementWrites();
    Label shared, done;
    if (core_.mem_.shared) {
        subW(W3, W0, 0x8000);
        code_.MOV(W17, 0xFF00 - 0x8000);
        code_.CMP(W3, W17);
        code_.B(Cond::LO, shared);
        subW(W4, W3, 0x8000);
        code_.MOV(W17, 0x1FC00 - 0x10000);
        code_.CMP(W4, W17);
        code_.B(Cond::LO, shared);
    }
    code_.MOV(W1, W0);
    code_.MOV(X0, X19);
    emitCall(reinterpret_cast<const void*>(&JitThunks::ioWrite));
    if (core_.mem_.shared) {
        code_.B(done);
        code_.l(shared);
        code_.STR(W2, X26, X3, IndexExt::LSL, 2);
    }
    code_.l(done);
}

void DspJit::emitInstruction(const Instruction& in, std::uint32_t length, const void* blockEntry, std::uint32_t blockStart) {
    const Decoded& d = in.d;
    const std::uint32_t pc = in.pc, next = (pc + 1) & 0xFFF;
    const bool ioHook = static_cast<bool>(core_.onIoWrite);

    // Conditional relative branch: taken -> pc + offset + 1, backward ones with idle-loop detection.
    const auto branch = [&](auto emitJumpIfTaken) {
        Label taken;
        emitJumpIfTaken(taken);
        emitGoto(next, length, blockEntry, blockStart);
        code_.l(taken);
        const std::uint32_t target = (pc + static_cast<std::uint32_t>(d.offset) + 1) & 0xFFF;
        if (d.offset < 0)
            emitBackwardBranch(target, length, blockEntry, blockStart);
        else
            emitGoto(target, length, blockEntry, blockStart);
    };
    // Absolute jump; idle detection when enabled and backward.
    const auto jumpTo = [&](std::uint32_t target) {
        if (core_.jumpIdleDetection_ && target <= pc)
            emitBackwardBranch(target & 0xFFF, length, blockEntry, blockStart);
        else
            emitGoto(target & 0xFFF, length, blockEntry, blockStart);
    };
    const auto compareAB = [&] {
        loadReg(W0, d.a);
        loadReg(W1, d.b);
        code_.CMP(W0, W1);
    };

    switch (d.op) {
    case Op::Nop: break;

    case Op::Load:
        emitDataLoad(d.operand);
        storeReg(W0, d.a);
        break;
    case Op::Store:
        emitIncrementWrites();
        loadReg(W2, d.a);
        emitDataStore(d.operand);
        break;
    case Op::LoadIndexed:
        loadReg(W0, d.b);
        addW(W0, W0, d.operand);
        emitDataLoad();
        storeReg(W0, d.a);
        break;
    case Op::StoreIndexed:
        emitIncrementWrites();
        loadReg(W0, d.b);
        addW(W0, W0, d.operand);
        loadReg(W2, d.a);
        emitDataStore();
        break;
    case Op::LoadReg:
        loadReg(W0, d.b);
        emitDataLoad();
        storeReg(W0, d.a);
        break;
    case Op::LoadRegInc:
        loadReg(W0, d.b);
        code_.ADD(W1, W0, 1);
        storeReg(W1, d.b);
        emitDataLoad();
        storeReg(W0, d.a);
        break;
    case Op::StoreReg:
        emitIncrementWrites();
        loadReg(W0, d.a);
        loadReg(W2, d.b);
        emitDataStore();
        break;
    case Op::StoreRegInc:
        loadReg(W0, d.a);
        code_.ADD(W1, W0, 1);
        storeReg(W1, d.a);
        emitIncrementWrites();
        loadReg(W2, d.b);
        emitDataStore();
        break;

    case Op::IoLoad:
        code_.MOV(W0, d.operand & 0x1FFFF);
        emitIoRead();
        storeReg(W0, d.a);
        break;
    case Op::IoLoadReg:
        loadReg(W0, d.b);
        code_.AND(W0, W0, 0x1FFFF);
        emitIoRead();
        storeReg(W0, d.a);
        break;
    case Op::IoLoadRegInc:
        loadReg(W0, d.b);
        code_.ADD(W1, W0, 1);
        storeReg(W1, d.b);
        code_.AND(W0, W0, 0x1FFFF);
        emitIoRead();
        storeReg(W0, d.a);
        break;
    case Op::IoStore:
        if (ioHook) {
            emitFallback(in, false, length);
            break;
        }
        code_.MOV(W0, d.operand & 0x1FFFF);
        loadReg(W2, d.a);
        emitIoWrite();
        break;
    case Op::IoStoreReg:
        if (ioHook) {
            emitFallback(in, false, length);
            break;
        }
        loadReg(W0, d.a);
        code_.AND(W0, W0, 0x1FFFF);
        loadReg(W2, d.b);
        emitIoWrite();
        break;
    case Op::IoStoreRegInc:
        if (ioHook) {
            emitFallback(in, false, length);
            break;
        }
        loadReg(W0, d.a);
        code_.ADD(W1, W0, 1);
        storeReg(W1, d.a);
        code_.AND(W0, W0, 0x1FFFF);
        loadReg(W2, d.b);
        emitIoWrite();
        break;

    case Op::AddImm:
        loadReg(W0, d.a);
        addW(W0, W0, d.operand);
        storeReg(W0, d.a);
        break;
    case Op::SubImm:
        loadReg(W0, d.a);
        subW(W0, W0, d.operand);
        storeReg(W0, d.a);
        break;
    case Op::MovImm:
        code_.MOV(W0, d.operand);
        storeReg(W0, d.a);
        break;
    case Op::AddImmLow:
    case Op::SubImmLow:
        loadReg(W0, d.a);
        if (d.op == Op::AddImmLow)
            addW(W1, W0, d.operand);
        else
            subW(W1, W0, d.operand);
        code_.BFI(W0, W1, 0, 16);  // the low half replaced, the high half kept
        storeReg(W0, d.a);
        break;
    case Op::MovImmLow:
        loadReg(W0, d.a);
        code_.AND(W0, W0, 0xFFFF0000);
        code_.MOV(W1, d.operand);
        code_.ORR(W0, W0, W1);
        storeReg(W0, d.a);
        break;
    case Op::AndImmLow:
        loadReg(W0, d.a);
        code_.MOV(W1, d.operand | 0xFFFF0000u);
        code_.AND(W0, W0, W1);
        storeReg(W0, d.a);
        break;
    case Op::OrImmLow:
        loadReg(W0, d.a);
        code_.MOV(W1, d.operand);
        code_.ORR(W0, W0, W1);
        storeReg(W0, d.a);
        break;
    case Op::MovImmHigh:
        loadReg(W0, d.a);
        code_.AND(W0, W0, 0xFFFF);
        code_.MOV(W1, d.operand << 16);
        code_.ORR(W0, W0, W1);
        storeReg(W0, d.a);
        break;
    case Op::AndImmHigh:
        loadReg(W0, d.a);
        code_.MOV(W1, d.operand << 16 | 0xFFFFu);
        code_.AND(W0, W0, W1);
        storeReg(W0, d.a);
        break;

    case Op::Mul:
    case Op::MulAcc:
        loadReg(W0, d.a);
        loadReg(W1, d.b);
        code_.SMULL(X0, W0, W1);
        if (d.shift)
            code_.ASR(X0, X0, d.shift);
        if (d.op == Op::Mul) {
            storeReg(W0, d.c);
        } else {
            loadReg(W1, d.c);
            code_.ADD(W1, W1, W0);
            storeReg(W1, d.c);
        }
        break;
    case Op::MulMem:
        emitDataLoad(d.operand);
        loadReg(W1, d.a);
        code_.SMULL(X0, W1, W0);
        if (d.shift)
            code_.ASR(X0, X0, d.shift);
        storeReg(W0, d.a);
        break;
    case Op::AddMem:
        emitDataLoad(d.operand);
        loadReg(W1, d.a);
        code_.ADD(W1, W1, W0);
        storeReg(W1, d.a);
        break;
    case Op::SubMem:
        emitDataLoad(d.operand);
        loadReg(W1, d.a);
        code_.SUB(W1, W1, W0);
        storeReg(W1, d.a);
        break;
    case Op::AddMemSat:
    case Op::AddMemSatStore:
        if (d.op == Op::AddMemSatStore)
            emitIncrementWrites();
        emitDataLoad(d.operand);
        code_.SXTW(X0, W0);
        code_.LDRSW(X1, X22, 4 * d.a);
        code_.ADD(X0, X0, X1);
        emitClampS32(X0);
        if (d.op == Op::AddMemSat) {
            storeReg(W0, d.a);
        } else {
            code_.MOV(W2, W0);
            emitDataStore(d.operand);
        }
        break;

    case Op::Add:
    case Op::Sub:
    case Op::And:
    case Op::Or:
        loadReg(W0, d.a);
        loadReg(W1, d.b);
        if (d.op == Op::Add) code_.ADD(W0, W0, W1);
        else if (d.op == Op::Sub) code_.SUB(W0, W0, W1);
        else if (d.op == Op::And) code_.AND(W0, W0, W1);
        else code_.ORR(W0, W0, W1);
        storeReg(W0, d.c);
        break;
    case Op::AddSat:
    case Op::SubSat:
        code_.LDRSW(X0, X22, 4 * d.a);
        code_.LDRSW(X1, X22, 4 * d.b);
        if (d.op == Op::AddSat)
            code_.ADD(X0, X0, X1);
        else
            code_.SUB(X0, X0, X1);
        emitClampS32(X0);
        storeReg(W0, d.c);
        break;
    case Op::Shl:
    case Op::Sar:
        loadReg(W0, d.a);
        loadReg(W1, d.b);  // register shifts use the count modulo 32, as the interpreter's "& 31"
        if (d.op == Op::Shl)
            code_.LSL(W0, W0, W1);
        else
            code_.ASR(W0, W0, W1);
        storeReg(W0, d.c);
        break;
    case Op::Max:
    case Op::Min:
        compareAB();
        code_.CSEL(W0, W0, W1, d.op == Op::Max ? Cond::GT : Cond::LT);
        storeReg(W0, d.c);
        break;
    case Op::SarImm:
    case Op::ShlImm:
    case Op::ShrImm:
        if (!nativeShift(d)) {
            emitFallback(in, false, length);
            break;
        }
        loadReg(W0, d.a);
        if (d.op == Op::SarImm) {
            code_.ASR(W0, W0, d.shift);
        } else if (d.op == Op::ShlImm) {
            code_.LSL(W0, W0, d.shift);
        } else {
            code_.LSR(W0, W0, d.shift);
        }
        storeReg(W0, d.c);
        break;

    case Op::Mov:
        loadReg(W0, d.b);
        storeReg(W0, d.a);
        break;
    case Op::MovHighToLow:
        loadReg(W0, d.b);
        code_.LSR(W0, W0, 16);
        storeReg(W0, d.a);
        break;
    case Op::MovLowToHigh:
        loadReg(W0, d.b);
        code_.LSL(W0, W0, 16);
        storeReg(W0, d.a);
        break;
    case Op::MovHigh:
        loadReg(W0, d.b);
        code_.AND(W0, W0, 0xFFFF0000);
        storeReg(W0, d.a);
        break;
    case Op::NegSat:
        code_.LDRSW(X0, X22, 4 * d.a);
        code_.NEG(X0, X0);
        code_.MOV(X6, 0x7FFFFFFFull);
        code_.CMP(X0, X6);
        code_.CSEL(X0, X6, X0, Cond::GT);
        storeReg(W0, d.a);
        break;
    case Op::AbsSat:
        code_.LDRSW(X0, X22, 4 * d.a);
        code_.CMP(X0, 0);
        code_.CNEG(X0, X0, Cond::LT);
        code_.MOV(X6, 0x7FFFFFFFull);
        code_.CMP(X0, X6);
        code_.CSEL(X0, X6, X0, Cond::GT);
        storeReg(W0, d.c);
        break;

    case Op::BranchGreater:
        branch([&](Label& taken) { compareAB(); code_.B(Cond::GT, taken); });
        break;
    case Op::BranchGreaterEqual:
        branch([&](Label& taken) { compareAB(); code_.B(Cond::GE, taken); });
        break;
    case Op::BranchEqual:
        branch([&](Label& taken) { compareAB(); code_.B(Cond::EQ, taken); });
        break;
    case Op::BranchNotEqual:
        branch([&](Label& taken) { compareAB(); code_.B(Cond::NE, taken); });
        break;
    case Op::BranchBitSet:
        branch([&](Label& taken) { loadReg(W0, d.a); code_.TBNZ(W0, d.c & 31, taken); });
        break;
    case Op::BranchBitClear:
        branch([&](Label& taken) { loadReg(W0, d.a); code_.TBZ(W0, d.c & 31, taken); });
        break;
    case Op::JumpIfZero:
    case Op::JumpIfNotZero: {
        Label taken;
        loadReg(W0, d.a);
        if (d.op == Op::JumpIfZero)
            code_.CBZ(W0, taken);
        else
            code_.CBNZ(W0, taken);
        emitGoto(next, length, blockEntry, blockStart);
        code_.l(taken);
        jumpTo(d.operand);
        break;
    }
    case Op::Jump: jumpTo(d.operand); break;
    case Op::Loop: {
        // if (ra-- != 1) jump to the operand
        Label done;
        loadReg(W0, d.a);
        code_.SUB(W1, W0, 1);
        storeReg(W1, d.a);
        code_.CMP(W0, 1);
        code_.B(Cond::EQ, done);
        emitGoto(d.operand, length, blockEntry, blockStart);
        code_.l(done);
        emitGoto(next, length, blockEntry, blockStart);
        break;
    }
    case Op::Call:
        loadCore(W0, spOffset_);
        code_.ADD(W1, W0, 1);
        storeCore(W1, spOffset_);
        code_.AND(W0, W0, 0xF);
        code_.MOV(W1, next);
        addConstant(X2, X19, static_cast<std::uint64_t>(stackOffset_));
        code_.STR(W1, X2, X0, IndexExt::LSL, 2);
        emitGoto(d.operand, length, blockEntry, blockStart);
        break;
    case Op::Return:
        loadCore(W0, spOffset_);
        code_.SUB(W0, W0, 1);
        storeCore(W0, spOffset_);
        code_.AND(W0, W0, 0xF);
        addConstant(X2, X19, static_cast<std::uint64_t>(stackOffset_));
        code_.LDR(W0, X2, X0, IndexExt::LSL, 2);
        code_.AND(W0, W0, 0xFFF);
        emitGotoW0(length);
        break;
    case Op::JumpLink:
        code_.MOV(W0, next);
        storeReg(W0, d.a);
        emitGoto(d.operand, length, blockEntry, blockStart);
        break;
    case Op::JumpRegister:
        loadReg(W0, d.a);
        code_.AND(W0, W0, 0xFFF);
        emitGotoW0(length);
        break;
    case Op::ReturnFromInterrupt:
        loadReg(W0, 15);
        code_.LSR(W0, W0, 16);
        code_.AND(W0, W0, 0xFFF);
        code_.MOV(X17, static_cast<std::uint64_t>(inInterruptOffset_));
        code_.STRB(WZR, X19, X17);
        loadReg(W1, 15);
        code_.ORR(W1, W1, 1);
        storeReg(W1, 15);
        emitGotoW0(length);
        break;

    default:  // rare or complex: one step of the interpreter
        emitFallback(in, isControlFlow(d.op), length);
        break;
    }
}

}  // namespace hydra::dsp

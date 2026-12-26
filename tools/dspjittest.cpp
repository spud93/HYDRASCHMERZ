// Differential test for the DSP translators (src/dsp_jit*.cpp): random programs run on two DspCores with the same
// state, one interpreted (the reference) and one compiled, in random-sized slices of the budget, and every visible
// result is compared after each slice: executed count, registers, pc, pending interrupts, trap state, data memory,
// shared memory, and every write to host spaces.
//
//   dspjittest [cases [slice-budget-limit [seed]]]       (defaults 2000 400 1)
//   dspjittest ops                                         lists the instruction coverage of the generated programs

#include <cstdint>
#include <cstdio>
#include <cstdlib>
#include <cstring>
#include <map>
#include <random>
#include <vector>

#include "dsp_core.h"

using namespace hydra::dsp;

namespace {

std::uint32_t initialValue(std::uint32_t space, std::uint32_t address) {
    return address * 2654435761u + space * 0x9E3779B9u;
}

class TestHost : public Host {
public:
    std::map<std::pair<std::uint32_t, std::uint32_t>, std::uint32_t> writes;  // (space, address) -> value
    std::uint64_t writeCount = 0, reads = 0, lastValue = 0;                   // order-sensitive checks

    std::uint32_t ioRead(int, std::uint32_t a) override { return get(0, a); }
    void ioWrite(int, std::uint32_t a, std::uint32_t v) override { put(0, a, v); }
    std::uint32_t extRead(int, std::uint32_t a) override { return get(1, a); }
    void extWrite(int, std::uint32_t a, std::uint32_t v) override { put(1, a, v); }
    std::uint32_t portRead(int, std::uint32_t a) override { return get(2, a); }
    void portWrite(int, std::uint32_t a, std::uint32_t v) override { put(2, a, v); }
    std::uint32_t dataRegRead(int, std::uint32_t a) override { return get(4, a); }
    void dataRegWrite(int, std::uint32_t a, std::uint32_t v) override { put(4, a, v); }

private:
    std::uint32_t get(std::uint32_t space, std::uint32_t a) {
        ++reads;
        const auto it = writes.find({space, a});
        return it != writes.end() ? it->second : initialValue(space, a);
    }
    void put(std::uint32_t space, std::uint32_t a, std::uint32_t v) {
        writes[{space, a}] = v;
        ++writeCount;
        lastValue = v;
    }
};

struct Rig {
    std::vector<std::uint32_t> program, data, shared;
    TestHost host;
    std::unique_ptr<DspCore> core;

    Rig(const std::vector<std::uint32_t>& prog, const std::vector<std::uint32_t>& dat, std::uint32_t dataLimit, bool jit)
        : program(prog), data(dat), shared(DspCore::kSharedWords) {
        for (std::uint32_t i = 0; i < shared.size(); ++i)
            shared[i] = initialValue(3, i);
        DspCore::Memory memory{program.data(), data.data(), 0x1FF, shared.data()};
        memory.dataLimit = dataLimit;
        core = std::make_unique<DspCore>(0, host, memory);
        core->setJit(jit);
    }
};

}  // namespace

int main(int argc, char** argv) {
    const int cases = argc > 1 ? std::atoi(argv[1]) : 2000;
    const std::uint32_t sliceMax = argc > 2 ? static_cast<std::uint32_t>(std::atoi(argv[2])) : 400;
    const std::uint32_t seed = argc > 3 ? static_cast<std::uint32_t>(std::atoi(argv[3])) : 1;
    std::mt19937 rng(seed);
    const auto rand = [&](std::uint32_t n) { return static_cast<std::uint32_t>(rng() % n); };

    // Valid instruction words by op, found with the decoder.
    std::map<int, std::vector<std::uint32_t>> byOp;
    for (int i = 0; i < 600000; ++i) {
        const std::uint32_t word = rng();
        const Decoded d = decode(word);
        if (d.op != Op::Invalid)
            byOp[static_cast<int>(d.op)].push_back(word);
    }
    // Structured encodings for ops random words rarely reach (the layouts the reference test also uses).
    for (std::uint32_t a = 0; a < 16; ++a)
        for (std::uint32_t b = 0; b < 16; ++b)
            for (std::uint32_t c = 0; c < 16; ++c) {
                const std::uint32_t sh = rand(32);
                const std::uint32_t extra[] = {
                    0x80000000u | a << 24 | b << 20 | c | sh << 5, 0x80040000u | a << 24 | b << 20 | c | sh << 5,
                    0xC0000000u | a << 24 | b << 20 | std::uint32_t{0}, 0xE0000000u | a << 24 | b << 20 | (2 + rand(8)) << 16,
                    0xF0040000u | a << 24 | b << 20, 0xF0060000u | a << 24 | c, 0xF0020000u | a << 24 | a,
                    0xD0000000u | a << 24 | (rand(3) * 2) << 16 | c | sh << 5, 0xB00F0000u | a << 24 | rand(0x10000)};
                for (const std::uint32_t word : extra) {
                    const Decoded d = decode(word);
                    if (d.op != Op::Invalid)
                        byOp[static_cast<int>(d.op)].push_back(word);
                }
            }
    std::vector<int> ops;
    for (const auto& [op, words] : byOp)
        ops.push_back(op);

    // A word that decodes to `op` with the given operand (the operand is in the low 16 bits).
    const auto withOperand = [&](Op op, std::uint32_t operand) -> std::uint32_t {
        const std::uint32_t base = byOp[static_cast<int>(op)].front() & 0xFFFF0000u;
        for (std::uint32_t low = 0; low < 0x10000; ++low) {
            const Decoded d = decode(base | low);
            if (d.op == op && d.operand == operand)
                return base | low;
        }
        std::printf("no %d word with operand %u\n", static_cast<int>(op), operand);
        std::exit(2);
    };
    // Calls nested deeper than the 16-entry return stack, then as many returns, then a jump back.
    std::vector<std::uint32_t> deepCalls(DspCore::kProgramWords, 0);
    for (std::uint32_t i = 0; i < 20; ++i)
        deepCalls[i] = withOperand(Op::Call, i + 1);
    for (std::uint32_t i = 20; i < 40; ++i)
        deepCalls[i] = byOp[static_cast<int>(Op::Return)].front();

    const auto regValue = [&]() -> std::uint32_t {
        const auto k = rand(100);
        if (k < 30) return rand(600);
        if (k < 45) return 0x8000 + rand(0x18000);
        if (k < 55) {
            // Also the edges of the io spaces (shared RAM 0x8000-0xFEFF and 0x10000-0x1FBFF) and the data mask.
            const std::uint32_t edge[] = {0, 1, 2, 0x7FFFFFFFu, 0x80000000u, 0xFFFFFFFFu, 0x10000, 0xFFFF, 31, 32, 33, 0x7FFFFFFEu, 0x80000001u,
                                          0x7FFF, 0x8000, 0xFEFF, 0xFF00, 0x1FBFF, 0x1FC00, 0x1FFFF, 0x20000, 0x1FF, 0x200, 15, 16, 0xFFF, 0x1000};
            return edge[rand(27)];
        }
        return rng();
    };

    std::map<int, std::uint64_t> hits;
    int failures = 0;
    for (int n = 0; n < cases && failures < 5; ++n) {
        std::vector<std::uint32_t> program(DspCore::kProgramWords, 0), data(512);
        if (n % 50 == 49) {
            program = deepCalls;
        } else {
            // Mostly straight-line code with random ops, so that every op gets executed, plus jumps and loops.
            const std::uint32_t length = 20 + rand(300);
            for (std::uint32_t i = 0; i < length; ++i) {
                const auto& words = byOp[ops[rand(static_cast<std::uint32_t>(ops.size()))]];
                program[i] = words[rand(static_cast<std::uint32_t>(words.size()))];
            }
        }
        for (auto& w : data)
            w = regValue();
        std::uint32_t regs[16];
        for (auto& r : regs)
            r = regValue();
        const std::uint32_t pending = rand(8) == 0 ? rand(4) : 0;
        // Sometimes the upper data addresses are host registers (the effects DSPs' delay RAM port).
        const std::uint32_t dataLimit = rand(3) == 0 ? 0x100 + rand(0x100) : UINT32_MAX;

        Rig ref(program, data, dataLimit, false), jit(program, data, dataLimit, true);
        for (Rig* rig : {&ref, &jit}) {
            std::memcpy(rig->core->regs().data(), regs, sizeof regs);
            for (int line = 0; line < 32; ++line)
                if (pending >> line & 1)
                    rig->core->raiseInterrupt(line);
        }

        for (std::uint32_t done = 0, slices = 0; done < 3 * sliceMax && slices < 8; ++slices) {
            const std::uint32_t budget = 1 + rand(sliceMax);
            const auto a = ref.core->run(budget), b = jit.core->run(budget);
            done += budget;
            std::string what;
            if (a != b) what = "executed";
            else if (ref.core->regs() != jit.core->regs()) what = "registers";
            else if (ref.core->pc() != jit.core->pc()) what = "pc";
            else if (ref.core->pending() != jit.core->pending()) what = "pending";
            else if (ref.core->inInterrupt() != jit.core->inInterrupt()) what = "inInterrupt";
            else if (ref.core->trapped() != jit.core->trapped()) what = "trapped";
            else if (ref.data != jit.data) what = "data memory";
            else if (ref.shared != jit.shared) what = "shared memory";
            else if (ref.host.writes != jit.host.writes || ref.host.writeCount != jit.host.writeCount || ref.host.lastValue != jit.host.lastValue ||
                     ref.host.reads != jit.host.reads)
                what = "host accesses";
            if (!what.empty()) {
                ++failures;
                std::printf("MISMATCH case %d slice %u budget %u: %s (executed %llu vs %llu, pc %u vs %u)\n", n, slices, budget, what.c_str(),
                            static_cast<unsigned long long>(a), static_cast<unsigned long long>(b), ref.core->pc(), jit.core->pc());
                for (int r = 0; r < 16; ++r)
                    if (ref.core->regs()[r] != jit.core->regs()[r])
                        std::printf("  r%d: interpreter %08x, compiled %08x\n", r, ref.core->regs()[r], jit.core->regs()[r]);
                break;
            }
        }
    }
    std::printf("%d cases, %d mismatches (seed %u)\n", cases, failures, seed);
    return failures ? 1 : 0;
}

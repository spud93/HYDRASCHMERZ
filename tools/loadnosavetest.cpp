// How can the library load a patch into the instrument as its current sound?
//
//   loadnosavetest <firmware.dat> <bank.hydra>
//
// Findings (run with the SAVE flag below set to false to reproduce them):
//   * Sending a patch without the save message puts it only in the RAM bank cache:
//     it does not become the current sound and does not play, and flash is untouched.
//   * Selecting that slot afterwards does not help either: the firmware loads from
//     flash, where the slot is blank, so the sound is silent.
//   * Storing the patch (save message) into a reserved scratch slot (bank E, slot 128)
//     and selecting it does work, and only that slot's flash records change.
// With SAVE true this checks, for three different patches loaded one after another:
//   - each becomes the current sound (name shown by the instrument),
//   - a played note makes sound,
//   - bank A (the user's) gains nothing, and the scratch slot is the only one filled.
// Exit status 0 means every check passed.

#include <algorithm>
#include <chrono>
#include <cmath>
#include <cstdio>
#include <thread>

#include "emulator.h"
#include "patch_bank.h"

using namespace hydra;

namespace {
int failures = 0;
void check(bool ok, const char* what) {
    std::printf("%s  %s\n", ok ? "ok  " : "FAIL", what);
    if (!ok)
        ++failures;
}
}  // namespace

int main(int argc, char** argv) {
    if (argc < 3) {
        std::fprintf(stderr, "usage: %s <firmware.dat> <bank.hydra>\n", argv[0]);
        return 2;
    }
    const std::vector<Patch> bank = loadPatches(argv[2]);

    Emulator emulator;
    Emulator::Config config;
    config.firmwarePath = argv[1];
    config.systemSettings = {{{5, 7}, 1}};
    emulator.start(config);
    while (emulator.state() == Emulator::State::Booting)
        std::this_thread::sleep_for(std::chrono::milliseconds(10));
    if (emulator.state() != Emulator::State::Running)
        return 1;

    std::vector<float> left(4096), right(4096);
    const auto idle = [&](int ms) {
        for (int i = 0; i < ms / 5; ++i) {
            emulator.readAudio(left.data(), right.data(), 4096);
            std::this_thread::sleep_for(std::chrono::milliseconds(5));
        }
    };
    // Peak of the output over `ms` of playing.
    const auto peak = [&](int ms) {
        float p = 0;
        for (int i = 0; i < ms / 5; ++i) {
            const std::size_t n = emulator.readAudio(left.data(), right.data(), 4096);
            for (std::size_t k = 0; k < n; ++k)
                p = std::max({p, std::fabs(left[k]), std::fabs(right[k])});
            std::this_thread::sleep_for(std::chrono::milliseconds(5));
        }
        return p;
    };
    const auto current = [&] {
        Emulator::Patches state;
        std::uint64_t generation = 0;
        emulator.readPatches(state, generation);
        return state;
    };
    constexpr int kScratchBank = 4, kScratchSlot = 127;
    constexpr bool kSave = true;  // false reproduces the findings above
    const auto load = [&](const Patch& p, int slot) {
        Patch copy = p;
        copy.slot = slot;
        emulator.uploadPatches({copy}, kScratchBank, kSave);
        while (emulator.uploading()) {
            emulator.readAudio(left.data(), right.data(), 4096);
            std::this_thread::sleep_for(std::chrono::milliseconds(5));
        }
        idle(1500);
        emulator.selectPatch(kScratchBank, slot);
        idle(2500);
    };

    idle(9000);
    std::vector<Patch> stored;
    emulator.readBank(0, stored);
    check(stored.empty(), "bank A starts empty");

    for (std::size_t n : {3u, 9u, 20u}) {
        const Patch& p = bank[n];
        load(p, kScratchSlot);
        const Emulator::Patches state = current();
        char label[128];
        std::snprintf(label, sizeof label, "'%s' is the current sound without being stored (current name '%s')", p.name.c_str(),
                      state.currentName.c_str());
        check(state.currentName == p.name, label);

        emulator.queueMidi({0x90, 60, 100});
        const float level = peak(1500);
        emulator.queueMidi({0x80, 60, 0});
        idle(1500);
        std::snprintf(label, sizeof label, "'%s' makes sound when a note is played (peak %.3f)", p.name.c_str(), level);
        check(level > 0.005f, label);
    }

    emulator.readBank(0, stored);
    std::printf("     bank A now holds %zu patches\n", stored.size());
    check(stored.empty(), "bank A (the user's) still holds nothing");
    int filled = 0;
    for (int bankIndex = 0; bankIndex < 5; ++bankIndex) {
        std::vector<Patch> inBank;
        emulator.readBank(bankIndex, inBank);
        filled += static_cast<int>(inBank.size());
        if (bankIndex == kScratchBank)
            check(inBank.size() == 1 && inBank[0].slot == kScratchSlot, "the scratch slot (E128) holds the last loaded patch, and only it");
    }
    check(filled == 1, "no other slot in any bank was filled");

    emulator.stop();
    std::printf("%s\n", failures ? "FAILED" : "all checks passed");
    return failures ? 1 : 0;
}

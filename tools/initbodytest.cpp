// Is there a valid "Init" patch inside the firmware that can be loaded the normal way?
// (The firmware's own INIT button gives a sound that drones with no key pressed; this does not.)
//
//   initbodytest <firmware.dat>
//
// The firmware fills the bank cache slots beyond the five user banks (index 640 and up)
// with "Init" patches at boot. Reads one at runtime, loads it into the scratch slot (E128)
// like a library patch, and checks it is silent with no key pressed and sounds when one is.
// Nothing from the firmware is stored in the source: the body is read from the running
// instrument.

#include <algorithm>
#include <chrono>
#include <cmath>
#include <cstdio>
#include <thread>
#include <vector>

#include "emulator.h"

using namespace hydra;

int main(int argc, char** argv) {
    if (argc < 2)
        return 2;
    Emulator emulator;
    Emulator::Config config;
    config.firmwarePath = argv[1];
    config.systemSettings = {{{5, 7}, 1}};
    emulator.start(config);
    while (emulator.state() == Emulator::State::Booting)
        std::this_thread::sleep_for(std::chrono::milliseconds(10));
    std::vector<float> left(4096), right(4096);
    const auto idle = [&](int ms) {
        for (int i = 0; i < ms / 5; ++i) {
            emulator.readAudio(left.data(), right.data(), 4096);
            std::this_thread::sleep_for(std::chrono::milliseconds(5));
        }
    };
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
    idle(9000);

    constexpr std::uint32_t kBankCache = 0x6C50E2, kPatchBytes = 2786;
    for (int index : {638, 639, 640, 641, 700, 1023}) {
        const std::uint8_t* body = emulator.machine()->memory().hostPtr(kBankCache + kPatchBytes * static_cast<std::uint32_t>(index), kPatchBytes);
        if (!body) {
            std::printf("cache index %4d: not mapped\n", index);
            continue;
        }
        int set = 0;
        for (std::uint32_t k = 0; k < kPatchBytes; ++k)
            set += body[k] != 0 && body[k] != 0xFF;
        char name[17] = {};
        for (int k = 0; k < 16; ++k)
            name[k] = body[5 + k] >= 0x20 && body[5 + k] < 0x7F ? static_cast<char>(body[5 + k]) : '.';
        std::printf("cache index %4d: version %u, stamped index %u, name '%s', %d bytes set\n", index, body[0] | body[1] << 8, body[2] | body[3] << 8, name, set);
    }

    const std::uint8_t* body = emulator.machine()->memory().hostPtr(kBankCache + kPatchBytes * 640, kPatchBytes);
    Patch init;
    init.slot = 127;
    init.name = "Init";
    init.body.assign(body, body + kPatchBytes);
    emulator.uploadPatches({init}, 4, true);
    while (emulator.uploading())
        idle(5);
    idle(1500);
    emulator.selectPatch(4, 127);
    idle(3000);
    const float quiet1 = peak(2000), quiet2 = peak(2000);
    emulator.queueMidi({0x90, 60, 100});
    const float played = peak(1500);
    emulator.queueMidi({0x80, 60, 0});
    idle(3000);
    const float afterRelease = peak(2000);
    std::printf("loaded as a patch: no key: peak %.4f then %.4f | key held: peak %.4f | 2 s after release: peak %.4f\n", quiet1, quiet2, played, afterRelease);
    const bool ok = quiet1 < 0.002f && quiet2 < 0.002f && played > 0.005f && afterRelease < 0.002f;
    std::printf("%s\n", ok ? "RESULT: a valid, silent-until-played Init patch" : "RESULT: not usable as it is");
    emulator.stop();
    return ok ? 0 : 1;
}

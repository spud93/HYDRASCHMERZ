// How reliably does a simulated encoder turn reach the firmware?
//
//   encoderstats <firmware.dat> <bank.hydra>
//
// In one running instrument (a library patch loaded the way the plugin loads one), repeats
// each kind of turn on Control knob 1 many times, back and forth so the value stays in range,
// and counts how often the parameter displays change. Display 0 (patch name, oscilloscope) is
// ignored.

#include <algorithm>
#include <chrono>
#include <cstdio>
#include <thread>
#include <vector>

#include "emulator.h"
#include "patch_bank.h"

using namespace hydra;

namespace {
std::size_t changed(const FrontPanel::Lights& a, const FrontPanel::Lights& b) {
    std::size_t n = 0;
    for (std::size_t d = 1; d < a.displays.size(); ++d)
        for (std::size_t k = 0; k < a.displays[d].size(); ++k)
            n += a.displays[d][k] != b.displays[d][k];
    return n;
}
}  // namespace

int main(int argc, char** argv) {
    if (argc < 3)
        return 2;
    const std::vector<Patch> bank = loadPatches(argv[2]);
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
    const auto lights = [&] {
        FrontPanel::Lights l;
        std::uint64_t generation = 0;
        emulator.readPanel(l, generation);
        return l;
    };
    idle(9000);
    Patch p = bank[0];
    p.slot = 127;
    emulator.uploadPatches({p}, 4, true);
    while (emulator.uploading())
        idle(5);
    idle(1500);
    emulator.selectPatch(4, 127);
    idle(3500);

    struct Kind {
        const char* label;
        int detents;     // per event
        int events;      // events per trial
        int gapMs;       // between events
    };
    const Kind kinds[] = {{"1 detent, one event", 1, 1, 0},
                          {"1 detent x 8 events, 60 ms apart", 1, 8, 60},
                          {"4 detents, one event", 4, 1, 0},
                          {"10 detents, one event", 10, 1, 0},
                          {"32 detents, one event", 32, 1, 0}};
    constexpr int kTrials = 12;
    for (const Kind& kind : kinds) {
        int registered = 0;
        for (int t = 0; t < kTrials; ++t) {
            const int sign = t % 2 == 0 ? 1 : -1;  // back and forth
            const FrontPanel::Lights before = lights();
            for (int e = 0; e < kind.events; ++e) {
                emulator.panelInput({Emulator::PanelInput::Kind::Encoder, 0, sign * kind.detents, 0});
                if (kind.gapMs)
                    idle(kind.gapMs);
            }
            idle(900);
            registered += changed(before, lights()) > 0;
        }
        std::printf("%-36s registered in %2d of %d trials\n", kind.label, registered, kTrials);
        std::fflush(stdout);
    }
    emulator.stop();
    return 0;
}

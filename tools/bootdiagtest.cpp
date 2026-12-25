// Two diagnostics for what the plugin does after boot.
//
//   bootdiagtest <firmware.dat> <bank.hydra> [screen-folder]
//
//  A. With the default boot (init sound), is anything sounding when no key is pressed?
//     Measures the output level in several windows after boot, then plays and releases a
//     note and measures again.
//  B. Do the panel's eight encoders (the knobs beside the displays) change anything? With a
//     library patch loaded, sends encoder events in several ways and counts how many display
//     pixels change after each.

#include <algorithm>
#include <chrono>
#include <cmath>
#include <cstdio>
#include <string>
#include <thread>
#include <vector>

#include "emulator.h"
#include "patch_bank.h"

using namespace hydra;

namespace {
struct Instrument {
    Emulator emulator;
    std::vector<float> left = std::vector<float>(4096), right = std::vector<float>(4096);
    void boot(const std::string& firmware) {
        Emulator::Config config;
        config.firmwarePath = firmware;
        config.systemSettings = {{{5, 7}, 1}};
        emulator.start(config);
        while (emulator.state() == Emulator::State::Booting)
            std::this_thread::sleep_for(std::chrono::milliseconds(10));
    }
    void idle(int ms) {
        for (int i = 0; i < ms / 5; ++i) {
            emulator.readAudio(left.data(), right.data(), 4096);
            std::this_thread::sleep_for(std::chrono::milliseconds(5));
        }
    }
    // Peak and RMS over `ms`.
    std::pair<float, float> level(int ms) {
        float peak = 0;
        double sum = 0;
        std::size_t count = 0;
        for (int i = 0; i < ms / 5; ++i) {
            const std::size_t n = emulator.readAudio(left.data(), right.data(), 4096);
            for (std::size_t k = 0; k < n; ++k) {
                peak = std::max({peak, std::fabs(left[k]), std::fabs(right[k])});
                sum += static_cast<double>(left[k]) * left[k];
            }
            count += n;
            std::this_thread::sleep_for(std::chrono::milliseconds(5));
        }
        return {peak, count ? static_cast<float>(std::sqrt(sum / static_cast<double>(count))) : 0.0f};
    }
    FrontPanel::Lights lights() {
        FrontPanel::Lights l;
        std::uint64_t generation = 0;
        emulator.readPanel(l, generation);
        return l;
    }
};
std::size_t changedPixels(const FrontPanel::Lights& a, const FrontPanel::Lights& b) {
    std::size_t n = 0;
    for (std::size_t d = 1; d < a.displays.size(); ++d)  // display 0 has an animated oscilloscope
        for (std::size_t k = 0; k < a.displays[d].size(); ++k)
            n += a.displays[d][k] != b.displays[d][k];
    return n;
}
void save(const FrontPanel::Lights& l, const std::string& path) {
    if (std::FILE* f = std::fopen(path.c_str(), "wb")) {
        std::fprintf(f, "P5\n%d %d\n255\n", 128 * static_cast<int>(l.displays.size()), 64);
        for (int y = 0; y < 64; ++y)
            for (const auto& d : l.displays)
                std::fwrite(d.data() + y * 128, 1, 128, f);
        std::fclose(f);
    }
}
}  // namespace

int main(int argc, char** argv) {
    if (argc < 3) {
        std::fprintf(stderr, "usage: %s <firmware.dat> <bank.hydra> [screen-folder]\n", argv[0]);
        return 2;
    }
    const std::vector<Patch> bank = loadPatches(argv[2]);
    Instrument a;
    a.boot(argv[1]);

    std::printf("== A. sound with no key pressed, default boot (init sound)\n");
    for (int w = 0; w < 4; ++w) {
        const auto [peak, rms] = a.level(2000);
        std::printf("   window %d (2 s): peak %.4f rms %.4f\n", w + 1, peak, rms);
    }
    a.emulator.queueMidi({0x90, 60, 100});
    a.idle(1500);
    a.emulator.queueMidi({0x80, 60, 0});
    a.idle(3000);
    const auto [peakAfter, rmsAfter] = a.level(2000);
    std::printf("   2 s after a played note was released: peak %.4f rms %.4f\n", peakAfter, rmsAfter);

    std::printf("== A2. the same init sound, loaded as a patch (the way a library load works)\n");
    {
        constexpr std::uint32_t kCurrentPatch = 0xB498E2, kPatchBytes = 2786;
        const std::uint8_t* current = a.emulator.machine()->memory().hostPtr(kCurrentPatch, kPatchBytes);
        Patch init;
        init.slot = 127;
        init.name = "Init";
        init.body.assign(current, current + kPatchBytes);
        std::printf("   captured the current patch body: %zu bytes, name field '%.16s'\n", init.body.size(), reinterpret_cast<const char*>(current + 5));
        a.emulator.uploadPatches({init}, 4, true);
        while (a.emulator.uploading())
            a.idle(5);
        a.idle(1500);
        a.emulator.selectPatch(4, 127);
        a.idle(3000);
        for (int w = 0; w < 2; ++w) {
            const auto [peak, rms] = a.level(2000);
            std::printf("   no key pressed, window %d: peak %.4f rms %.4f\n", w + 1, peak, rms);
        }
        a.emulator.queueMidi({0x90, 60, 100});
        const auto [playPeak, playRms] = a.level(1500);
        a.emulator.queueMidi({0x80, 60, 0});
        a.idle(3000);
        const auto [afterPeak, afterRms] = a.level(2000);
        std::printf("   a played note: peak %.4f; 2 s after release: peak %.4f rms %.4f\n", playPeak, afterPeak, afterRms);
    }

    std::printf("== B. do the encoders do anything? (a library patch loaded into E128 and selected)\n");
    Patch p = bank[0];
    p.slot = 127;
    a.emulator.uploadPatches({p}, 4, true);
    while (a.emulator.uploading())
        a.idle(5);
    a.idle(1500);
    a.emulator.selectPatch(4, 127);
    a.idle(3000);
    const std::string dir = argc > 3 ? argv[3] : "";
    const FrontPanel::Lights base = a.lights();
    if (!dir.empty())
        save(base, dir + "/enc-0-base.pgm");
    struct Variant {
        const char* name;
        int amount, repeats, gapMs;
    };
    const Variant variants[] = {{"1 detent x 20, 100 ms apart", 1, 20, 100}, {"1 detent x 20, 20 ms apart", 1, 20, 20},
                                {"one event of 10 detents", 10, 1, 800}, {"one event of 3 detents x 6, 300 ms apart", 3, 6, 300}};
    int n = 1;
    for (const Variant& v : variants) {
        for (int encoder : {0, 4}) {
            const FrontPanel::Lights before = a.lights();
            for (int i = 0; i < v.repeats; ++i) {
                a.emulator.panelInput({Emulator::PanelInput::Kind::Encoder, encoder, v.amount, 0});
                a.idle(v.gapMs);
            }
            a.idle(800);
            const FrontPanel::Lights after = a.lights();
            std::printf("   encoder %d, %-42s -> %zu display pixels changed\n", encoder, v.name, changedPixels(before, after));
            if (!dir.empty())
                save(after, dir + "/enc-" + std::to_string(n++) + ".pgm");
        }
    }
    std::printf("== C. does the encoder respond when its push button (key 33 + encoder) is used?\n");
    for (int encoder : {0, 4}) {
        const int button = 33 + encoder;
        {  // tap the button, then turn
            const FrontPanel::Lights before = a.lights();
            a.emulator.panelInput({Emulator::PanelInput::Kind::Button, button, 1, 0});
            a.idle(300);
            a.emulator.panelInput({Emulator::PanelInput::Kind::Button, button, 0, 0});
            a.idle(500);
            const FrontPanel::Lights tapped = a.lights();
            for (int i = 0; i < 20; ++i) {
                a.emulator.panelInput({Emulator::PanelInput::Kind::Encoder, encoder, 1, 0});
                a.idle(100);
            }
            a.idle(800);
            const FrontPanel::Lights after = a.lights();
            std::printf("   encoder %d: tapping its button changed %zu pixels; then 20 detents changed %zu\n", encoder, changedPixels(before, tapped),
                        changedPixels(tapped, after));
            if (!dir.empty())
                save(after, dir + "/touch-tap-" + std::to_string(encoder) + ".pgm");
        }
        {  // hold the button while turning
            const FrontPanel::Lights before = a.lights();
            a.emulator.panelInput({Emulator::PanelInput::Kind::Button, button, 1, 0});
            a.idle(300);
            for (int i = 0; i < 20; ++i) {
                a.emulator.panelInput({Emulator::PanelInput::Kind::Encoder, encoder, 1, 0});
                a.idle(100);
            }
            a.idle(300);
            a.emulator.panelInput({Emulator::PanelInput::Kind::Button, button, 0, 0});
            a.idle(800);
            const FrontPanel::Lights after = a.lights();
            std::printf("   encoder %d: holding its button while turning 20 detents changed %zu pixels\n", encoder, changedPixels(before, after));
            if (!dir.empty())
                save(after, dir + "/touch-hold-" + std::to_string(encoder) + ".pgm");
        }
    }
    a.emulator.stop();

    std::printf("== D. encoder turns in a fresh instrument, by where the loaded patch lives\n");
    struct Target {
        const char* label;
        int bank, slot;
    };
    for (const Target& t : {Target{"A001", 0, 0}, Target{"E128 (the library's scratch slot)", 4, 127}, Target{"B010", 1, 9}}) {
        Instrument d;
        d.boot(argv[1]);
        d.idle(1500);
        Patch q = bank[0];
        q.slot = t.slot;
        d.emulator.uploadPatches({q}, t.bank, true);
        while (d.emulator.uploading())
            d.idle(5);
        d.idle(1500);
        d.emulator.selectPatch(t.bank, t.slot);
        d.idle(2500);
        const FrontPanel::Lights before = d.lights();
        d.idle(1500);
        const FrontPanel::Lights quiet = d.lights();  // control: nothing sent
        d.emulator.panelInput({Emulator::PanelInput::Kind::Encoder, 0, 10, 0});
        d.idle(1500);
        const FrontPanel::Lights after = d.lights();
        std::printf("   patch in %-36s -> no input: %zu px; then one event of 10 detents: %zu px (parameter displays only)\n", t.label,
                    changedPixels(before, quiet), changedPixels(quiet, after));
        if (!dir.empty())
            save(after, dir + "/slot-" + std::to_string(t.bank) + "-" + std::to_string(t.slot) + ".pgm");
        d.emulator.stop();
    }
    return 0;
}

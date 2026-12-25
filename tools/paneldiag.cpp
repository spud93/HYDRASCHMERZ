// Do the panel's analogue controls and the pads do what they should?
//
//   paneldiag <firmware.dat> <bank.hydra>
//
// Loads the firmware's own Init patch (a plain saw), holds a note and measures the sound:
//  K. the cutoff knob (panel ADC path): "brightness" with the knob open and closed.
//  P. a pad (main ADC path): is a note played, and are there clicks or glitches compared
//     with the same note played over MIDI?
// Brightness is the mean absolute first difference over the mean absolute level: it falls
// as the filter closes.

#include <algorithm>
#include <chrono>
#include <cmath>
#include <cstdio>
#include <cstdlib>
#include <string>
#include <thread>
#include <vector>

#include "emulator.h"

using namespace hydra;

namespace {
struct Capture;
void dump(const char* folder, const char* name, const std::vector<float>& samples) {
    if (!folder)
        return;
    const std::string path = std::string(folder) + "/" + name + ".f32";
    if (std::FILE* f = std::fopen(path.c_str(), "wb")) {
        std::fwrite(samples.data(), sizeof(float), samples.size(), f);
        std::fclose(f);
    }
}
struct Capture {
    std::vector<float> samples;  // left channel
    double brightness() const {
        double d = 0, a = 0;
        for (std::size_t i = 1; i < samples.size(); ++i) {
            d += std::fabs(static_cast<double>(samples[i]) - samples[i - 1]);
            a += std::fabs(static_cast<double>(samples[i]));
        }
        return a > 0 ? d / a : 0;
    }
    float peak() const {
        float p = 0;
        for (float s : samples)
            p = std::max(p, std::fabs(s));
        return p;
    }
    // The largest jump between neighbouring samples, relative to the peak: a click shows as a big one.
    double maxStep() const {
        float p = peak();
        double m = 0;
        for (std::size_t i = 1; i < samples.size(); ++i)
            m = std::max(m, static_cast<double>(std::fabs(samples[i] - samples[i - 1])));
        return p > 0 ? m / p : 0;
    }
    bool hasBadValues() const {
        for (float s : samples)
            if (!std::isfinite(s))
                return true;
        return false;
    }
};
}  // namespace

int main(int argc, char** argv) {
    if (argc < 3)
        return 2;
    Emulator emulator;
    Emulator::Config config;
    config.firmwarePath = argv[1];
    config.systemSettings = {{{5, 7}, 1}};
    if (const char* setting = std::getenv("HYDRA_SETTING")) {  // page.entry=value, e.g. 2.4=0 (aftertouch off)
        int page = 0, entry = 0, value = 0;
        if (std::sscanf(setting, "%d.%d=%d", &page, &entry, &value) == 3)
            config.systemSettings[{page, entry}] = static_cast<std::int16_t>(value);
    }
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
    const auto record = [&](int ms) {
        Capture c;
        for (int i = 0; i < ms / 5; ++i) {
            const std::size_t n = emulator.readAudio(left.data(), right.data(), 4096);
            c.samples.insert(c.samples.end(), left.begin(), left.begin() + static_cast<std::ptrdiff_t>(n));
            std::this_thread::sleep_for(std::chrono::milliseconds(5));
        }
        return c;
    };
    idle(9000);
    Patch init;
    for (int wait = 0; wait < 100 && !emulator.initPatch(init); ++wait)
        idle(50);
    init.slot = 127;
    emulator.uploadPatches({init}, 4, true);
    while (emulator.uploading())
        idle(5);
    idle(1500);
    emulator.selectPatch(4, 127);
    idle(3000);

    std::printf("== K. cutoff knob (panel ADC path), Init patch, note C4 held over MIDI\n");
    emulator.queueMidi({0x90, 60, 100});
    idle(800);
    const Capture reference = record(1200);
    std::printf("   knob untouched          : brightness %.4f, peak %.3f\n", reference.brightness(), reference.peak());
    for (float value : {0.05f, 0.5f, 1.0f, 0.05f}) {
        emulator.panelInput({Emulator::PanelInput::Kind::Knob, FrontPanel::kCutoff, 0, value});
        idle(1500);
        const Capture c = record(1200);
        std::printf("   cutoff knob set to %.2f : brightness %.4f, peak %.3f\n", static_cast<double>(value), c.brightness(), c.peak());
    }
    emulator.queueMidi({0x80, 60, 0});
    idle(2000);
    emulator.panelInput({Emulator::PanelInput::Kind::Knob, FrontPanel::kCutoff, 0, 1.0f});
    idle(1500);

    std::printf("== P. pads (main ADC path)\n");
    const char* folder = argc > 3 ? argv[3] : nullptr;
    emulator.queueMidi({0x90, 60, 100});
    Capture viaMidi = record(1200);
    emulator.queueMidi({0x80, 60, 0});
    {
        const Capture tail = record(1500);
        Capture all = viaMidi;
        all.samples.insert(all.samples.end(), tail.samples.begin(), tail.samples.end());
        dump(folder, "midi-note", all.samples);
    }
    idle(2500);
    std::printf("   note over MIDI          : peak %.3f, biggest step %.3f of peak, bad values: %s\n", viaMidi.peak(), viaMidi.maxStep(),
                viaMidi.hasBadValues() ? "YES" : "no");
    for (int pad : {16, 17, 0}) {  // row 2 col 0 (Chromatic), col 1, row 0 col 0
        for (float pressure : {0.3f, 0.8f}) {
            emulator.panelInput({Emulator::PanelInput::Kind::Pad, pad, 0, pressure});
            idle(100);
            const Capture held = record(1200);
            emulator.panelInput({Emulator::PanelInput::Kind::Pad, pad, 0, 0.0f});
            const Capture tail = record(1500);
            if (pad == 16 && pressure > 0.5f) {
                Capture all = held;
                all.samples.insert(all.samples.end(), tail.samples.begin(), tail.samples.end());
                dump(folder, "pad16", all.samples);
            }
            std::printf("   pad %2d pressure %.1f    : held peak %.3f, biggest step %.3f, bad values: %s | after release peak %.3f\n", pad,
                        static_cast<double>(pressure), held.peak(), held.maxStep(), held.hasBadValues() ? "YES" : "no", tail.peak());
            idle(1500);
        }
    }
    emulator.stop();
    return 0;
}

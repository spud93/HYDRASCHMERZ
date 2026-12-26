// Research tool: where does the firmware keep what a panel knob sets, and how does it follow the knob?
// Boots the firmware, then sweeps one knob and prints which bytes of the current patch (the firmware's edit copy in
// RAM) differ from before, after each step.
//
//   knobprobe <firmware.dat> <bank.hydra> <patch index> <knob 0-2 | arp 10-13> [filter-button-id]

#include <algorithm>
#include <chrono>
#include <cmath>
#include <cstdio>
#include <cstdlib>
#include <thread>
#include <string>
#include <vector>

#include "emulator.h"
#include "front_panel.h"
#include "machine.h"
#include "patch_bank.h"

using namespace hydra;

namespace {
constexpr std::uint32_t kCurrentPatch = 0xB498E2, kPatchBytes = 2786;
}

int main(int argc, char** argv) {
    if (argc < 5)
        return 2;
    Emulator emulator;
    Emulator::Config config;
    config.firmwarePath = argv[1];
    config.systemSettings[{5, 7}] = 1;  // program change reception, as the plugin sets it
    emulator.start(config);
    while (emulator.state() == Emulator::State::Booting)
        std::this_thread::sleep_for(std::chrono::milliseconds(10));
    if (emulator.state() != Emulator::State::Running)
        return 1;
    std::vector<float> left(512), right(512);
    auto next = std::chrono::steady_clock::now();
    const auto pull = [&](double s) {
        const auto stop = std::chrono::steady_clock::now() + std::chrono::duration<double>(s);
        while (std::chrono::steady_clock::now() < stop) {
            next += std::chrono::microseconds(11610);
            std::this_thread::sleep_until(next);
            emulator.readAudio(left.data(), right.data(), 512);
        }
    };
    const auto snapshot = [&] {
        const std::uint8_t* p = emulator.machine()->memory().hostPtr(kCurrentPatch, kPatchBytes);
        return std::vector<std::uint8_t>(p, p + kPatchBytes);
    };
    pull(3.0);
    {  // load a patch as the plugin does: into a bank slot, then select it
        auto patches = loadPatches(argv[2]);
        Patch patch = patches.at(static_cast<std::size_t>(std::atoi(argv[3])));
        patch.slot = 0;
        emulator.uploadPatches({patch}, 4, true);
        while (emulator.uploading())
            pull(0.2);
        pull(1.0);
        emulator.selectPatch(4, 0);
        pull(2.0);
    }
    if (argc > 5) {  // press a button (e.g. FILTER 2 = 80)
        const int id = std::atoi(argv[5]);
        emulator.panelInput({Emulator::PanelInput::Kind::Button, id, 1});
        pull(0.2);
        emulator.panelInput({Emulator::PanelInput::Kind::Button, id, 0});
        pull(0.5);
    }
    if (std::string(argv[4]) == "ram") {  // which RAM follows a knob? argv[5]: knob 0-2, argv[6]: filter button id (optional)
        for (const auto& r : emulator.machine()->memory().regions())
            std::printf("region %-12s base %08x size %8zu%s\n", r.name.c_str(), r.base, r.bytes.size(), r.readOnly ? " (ro)" : "");
        const int knob = std::atoi(argv[5]);
        if (argc > 6) {
            const int id = std::atoi(argv[6]);
            emulator.panelInput({Emulator::PanelInput::Kind::Button, id, 1});
            pull(0.2);
            emulator.panelInput({Emulator::PanelInput::Kind::Button, id, 0});
            pull(0.8);
        }
        const auto grab = [&] {
            std::vector<std::vector<std::uint8_t>> all;
            for (const auto& r : emulator.machine()->memory().regions())
                all.push_back(r.readOnly || r.bytes.size() > (64u << 20) ? std::vector<std::uint8_t>{} : r.bytes);
            return all;
        };
        const auto setKnob = [&](float v) { emulator.panelInput({Emulator::PanelInput::Kind::Knob, knob, 0, v}); };
        setKnob(0.1f);
        pull(1.5);
        const auto a1 = grab();
        pull(0.7);
        const auto a2 = grab();  // idle: what changes by itself
        setKnob(0.4f);
        pull(1.0);
        const auto k1 = grab();
        setKnob(0.7f);
        pull(1.0);
        const auto k2 = grab();
        setKnob(1.0f);
        pull(1.0);
        const auto k3 = grab();
        if (const char* watch = std::getenv("WATCH")) {  // addresses (hex, comma separated) in dram: their value after each stage
            for (const char* p = watch; *p;) {
                char* end = nullptr;
                const auto address = std::strtoul(p, &end, 16);
                std::printf("dram %08lx: idle %u %u | knob 0.4 -> %u | 0.7 -> %u | 1.0 -> %u\n", address, a1[0][address], a2[0][address], k1[0][address], k2[0][address], k3[0][address]);
                p = *end ? end + 1 : end;
            }
        }
        std::size_t region = 0;
        for (const auto& r : emulator.machine()->memory().regions()) {
            if (true) break;
            if (a1[region].empty()) {
                ++region;
                continue;
            }
            for (std::size_t o = 0; o + 1 < r.bytes.size(); ++o)
                if (a1[region][o] == a2[region][o] && a2[region][o] != k1[region][o] && k1[region][o] != k2[region][o] && k2[region][o] != k3[region][o])
                    std::printf("%s+%06zx (%08zx): %u -> %u -> %u -> %u\n", r.name.c_str(), o, r.base + o, a2[region][o], k1[region][o], k2[region][o], k3[region][o]);
            ++region;
        }
        std::fflush(stdout);
        std::_Exit(0);
    }
    if (std::string(argv[4]) == "cc") {  // where does a MIDI CC (argv[5]) put its value? A / B / A comparison of all RAM, with CC values argv[6] and argv[7]
        const int cc = std::atoi(argv[5]), va = std::atoi(argv[6]), vb = std::atoi(argv[7]);
        const auto grab = [&] {
            std::vector<std::vector<std::uint8_t>> all;
            for (const auto& r : emulator.machine()->memory().regions())
                all.push_back(r.readOnly || r.bytes.size() > (64u << 20) ? std::vector<std::uint8_t>{} : r.bytes);
            return all;
        };
        const auto send = [&](int v) {
            const std::uint8_t m[3] = {0xB0, static_cast<std::uint8_t>(cc), static_cast<std::uint8_t>(v)};
            emulator.sendMidi(m, 3);
            pull(1.0);
        };
        send(va);
        const auto a1 = grab();
        send(vb);
        const auto b = grab();
        send(va);
        const auto a2 = grab();
        std::size_t region = 0;
        for (const auto& r : emulator.machine()->memory().regions()) {
            if (!a1[region].empty())
                for (std::size_t o = 0; o < r.bytes.size(); ++o)
                    if (a1[region][o] == a2[region][o] && a1[region][o] != b[region][o])
                        std::printf("%s %08zx: A=%u B=%u\n", r.name.c_str(), r.base + o, a1[region][o], b[region][o]);
            ++region;
        }
        std::fflush(stdout);
        std::_Exit(0);
    }
    if (std::string(argv[4]) == "aba") {  // the knob (argv[5]) swept through its range first (so that the firmware has picked it up), then A / B / A positions
        const int knob = std::atoi(argv[5]);
        if (argc > 6) {
            const int id = std::atoi(argv[6]);
            emulator.panelInput({Emulator::PanelInput::Kind::Button, id, 1});
            pull(0.2);
            emulator.panelInput({Emulator::PanelInput::Kind::Button, id, 0});
            pull(0.8);
        }
        const auto grab = [&] {
            std::vector<std::vector<std::uint8_t>> all;
            for (const auto& r : emulator.machine()->memory().regions())
                all.push_back(r.readOnly || r.bytes.size() > (64u << 20) ? std::vector<std::uint8_t>{} : r.bytes);
            return all;
        };
        const auto setKnob = [&](float v, double wait = 1.0) {
            emulator.panelInput({Emulator::PanelInput::Kind::Knob, knob, 0, v});
            pull(wait);
        };
        for (float v : {0.0f, 0.25f, 0.5f, 0.75f, 1.0f, 0.5f, 0.0f})
            setKnob(v, 0.5);
        const float pa = std::getenv("A") ? static_cast<float>(std::atof(std::getenv("A"))) : 0.2f, pb = std::getenv("B") ? static_cast<float>(std::atof(std::getenv("B"))) : 0.8f;
        setKnob(pa);
        const auto a1 = grab();
        setKnob(pb);
        const auto b = grab();
        setKnob(pa);
        const auto a2 = grab();
        std::size_t region = 0;
        for (const auto& r : emulator.machine()->memory().regions()) {
            if (!a1[region].empty())
                for (std::size_t o = 0; o < r.bytes.size(); ++o)
                    if (a1[region][o] == a2[region][o] && a1[region][o] != b[region][o])
                        std::printf("%s %08zx: A=%u B=%u\n", r.name.c_str(), r.base + o, a1[region][o], b[region][o]);
            ++region;
        }
        std::fflush(stdout);
        std::_Exit(0);
    }
    if (std::string(argv[4]) == "pickup") {  // CC (argv[5]) sets a value; then the knob (argv[6]) is moved around: when does the firmware take it?
        const int cc = std::atoi(argv[5]), knob = std::atoi(argv[6]);
        const auto word = [&](std::uint32_t a) { return emulator.machine()->memory().hostPtr(a, 4); };
        const auto show = [&](const char* what) {
            std::printf("%-34s", what);
            for (std::uint32_t a : {0x602bd4u, 0x602becu, 0x602c20u, 0x602c34u, 0x602c38u})
                std::printf(" %08x=%-4u", a, *word(a));
            std::printf("\n");
        };
        const auto setKnob = [&](float v) {
            emulator.panelInput({Emulator::PanelInput::Kind::Knob, knob, 0, v});
            pull(1.0);
        };
        const std::uint8_t m[3] = {0xB0, static_cast<std::uint8_t>(cc), 100};
        emulator.sendMidi(m, 3);
        pull(1.0);
        show("CC = 100");
        for (float v : {0.2f, 0.25f, 0.3f, 0.5f, 0.7f, 0.79f, 0.82f, 0.6f, 0.3f, 0.2f})
            if (setKnob(v), true) {
                char label[40];
                std::snprintf(label, sizeof label, "knob %.2f", v);
                show(label);
            }
        std::fflush(stdout);
        std::_Exit(0);
    }
    if (std::string(argv[4]) == "see") {  // a held note; the knob (argv[5]) at positions argv[6..]: how bright is the sound, and what does the main display show (argv[7+] as PGM files)
        const int knob = std::atoi(argv[5]);
        const std::uint8_t on[3] = {0x90, 48, 110};
        emulator.sendMidi(on, 3);
        pull(1.0);
        int n = 0;
        for (float v : {0.05f, 0.5f, 0.95f, 0.05f}) {
            emulator.panelInput({Emulator::PanelInput::Kind::Knob, knob, 0, v});
            double energy = 0, change = 0;
            const auto stop = std::chrono::steady_clock::now() + std::chrono::milliseconds(2500);
            bool first = true;
            while (std::chrono::steady_clock::now() < stop) {
                next += std::chrono::microseconds(11610);
                std::this_thread::sleep_until(next);
                emulator.readAudio(left.data(), right.data(), 512);
                if (std::chrono::steady_clock::now() + std::chrono::milliseconds(800) > stop)  // the last 0.8 s only
                    for (int i = 0; i < 512; ++i) {
                        energy += left[i] * left[i];
                        if (!first || i)
                            change += (left[i] - left[i ? i - 1 : 0]) * (left[i] - left[i ? i - 1 : 0]);
                        first = false;
                    }
            }
            FrontPanel::Lights lights;
            std::uint64_t generation = 0;
            emulator.readPanel(lights, generation);
            char name[64];
            std::snprintf(name, sizeof name, "/tmp/knobsee%d.pgm", n++);
            if (std::FILE* f = std::fopen(name, "wb")) {
                std::fprintf(f, "P5 %d %d 255\n", Oled::kWidth, Oled::kHeight);
                for (int i = 0; i < Oled::kWidth * Oled::kHeight; ++i)
                    std::fputc(lights.displays[0][static_cast<std::size_t>(i)], f);
                std::fclose(f);
            }
            std::printf("knob %.2f: level %.4f, brightness (difference / level) %.3f, display saved to %s\n", v, std::sqrt(energy), energy > 0 ? std::sqrt(change / energy) : 0.0, name);
        }
        std::fflush(stdout);
        std::_Exit(0);
    }
    if (std::string(argv[4]) == "words") {  // the CC 74 words right after the patch (argv[3]) was loaded
        for (std::uint32_t a : {0x602bd4u, 0x602becu, 0x602c20u, 0x602c34u, 0x602c38u})
            std::printf("%08x=%-4u ", a, *emulator.machine()->memory().hostPtr(a, 4));
        Emulator::Patches patches;
        std::uint64_t generation = 0;
        emulator.readPatches(patches, generation);
        std::printf(" patch \"%s\"\n", patches.currentName.c_str());
        std::fflush(stdout);
        std::_Exit(0);
    }
    const int control = std::atoi(argv[4]);
    const auto base = snapshot();
    auto previous = base;
    {
        Emulator::Patches patches;
        std::uint64_t generation = 0;
        emulator.readPatches(patches, generation);
        std::printf("current %d \"%s\"; first bytes:", patches.current, patches.currentName.c_str());
        for (int i = 0; i < 24; ++i)
            std::printf(" %02x", base[static_cast<std::size_t>(i)]);
        std::printf("\n");
    }
    std::printf("patch name bytes: %.16s\n", reinterpret_cast<const char*>(&base[5]));
    const int steps = 10;
    for (int i = 0; i <= steps; ++i) {
        const float v = static_cast<float>(i) / steps;
        if (control < 10)
            emulator.panelInput({Emulator::PanelInput::Kind::Knob, control, 0, v});
        else
            emulator.panelInput({Emulator::PanelInput::Kind::ArpSwitch, control - 10, static_cast<int>(v * 3.99f)});
        pull(i == 0 ? 1.5 : 0.6);
        const auto now = snapshot();
        std::printf("knob %.2f: changed since last step:", v);
        int shown = 0;
        for (std::size_t o = 0; o < now.size(); ++o)
            if (now[o] != previous[o] && shown++ < 12)
                std::printf(" [%zu]%u->%u", o, previous[o], now[o]);
        std::printf("%s\n", shown > 12 ? " ..." : "");
        previous = now;
    }
    std::fflush(stdout);
    std::_Exit(0);
}

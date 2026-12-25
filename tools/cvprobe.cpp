// Which analog inputs does the firmware sample? Boots it, runs a few seconds of real-time audio and
// prints how often the main CPU read each ADC input (mux * 8 + channel) and the panel MCU sampled
// each of its own (channel * 8 + mux). Inputs read but not wired to a control are candidates for the
// CV jacks.
//
//   cvprobe <firmware.dat> [seconds]

#include <array>
#include <chrono>
#include <format>
#include <string>
#include <cstdio>
#include <cstdlib>
#include <map>
#include <thread>
#include <vector>

#include "emulator.h"
#include "front_panel.h"
#include "machine.h"
#include "panel_mcu.h"

using namespace hydra;

int main(int argc, char** argv) {
    if (argc < 2) {
        std::fprintf(stderr, "usage: %s <firmware.dat> [seconds]\n", argv[0]);
        return 2;
    }
    Emulator emulator;
    Emulator::Config config;
    config.firmwarePath = argv[1];
    emulator.start(config);
    while (emulator.state() == Emulator::State::Booting)
        std::this_thread::sleep_for(std::chrono::milliseconds(10));
    if (emulator.state() != Emulator::State::Running) {
        std::fprintf(stderr, "%s\n", emulator.status().c_str());
        return 1;
    }
    const double seconds = argc > 2 ? std::atof(argv[2]) : 5.0;
    std::vector<float> left(512), right(512);
    const auto end = std::chrono::steady_clock::now() + std::chrono::duration<double>(seconds);
    auto next = std::chrono::steady_clock::now();
    while (std::chrono::steady_clock::now() < end) {
        next += std::chrono::microseconds(11610);
        std::this_thread::sleep_until(next);
        emulator.readAudio(left.data(), right.data(), 512);
    }
    Machine& machine = *emulator.machine();
    const auto pull = [&](double s) {
        const auto stop = std::chrono::steady_clock::now() + std::chrono::duration<double>(s);
        while (std::chrono::steady_clock::now() < stop) {
            next += std::chrono::microseconds(11610);
            std::this_thread::sleep_until(next);
            emulator.readAudio(left.data(), right.data(), 512);
        }
    };
    if (std::getenv("OUTPUTS")) {  // where do Pitch / Gate / Mod / Clock go? hold a low note, then a high one, and see which registers and pins differ
        struct Snapshot {
            std::map<std::string, std::pair<std::uint64_t, std::uint32_t>> panelLog;  // device@addr -> writes, last value
            std::array<std::uint16_t, 5> panelGpio{};
            std::array<std::uint32_t, 8> mainGpio{};
        };
        const auto take = [&] {
            Snapshot s;
            for (const auto& [key, entry] : machine.panel().bus().log().entries)
                if (entry.write)
                    s.panelLog[std::format("panel {}@{:08x}", entry.device, entry.addr)] = {entry.count, entry.lastValue};
            for (const auto& [key, entry] : machine.bus().log().entries)
                s.panelLog[std::format("main {} {}@{:08x}", entry.write ? "W" : "R", entry.device, entry.addr)] = {entry.count, entry.lastValue};
            for (int p = 0; p < 5; ++p)
                s.panelGpio[static_cast<std::size_t>(p)] = machine.panel().gpio(p).output();
            for (int p = 0; p < 8; ++p)
                s.mainGpio[static_cast<std::size_t>(p)] = machine.gpio().output(p);
            return s;
        };
        const auto note = [&](int key, bool on) {
            const std::uint8_t m[3] = {static_cast<std::uint8_t>(on ? 0x90 : 0x80), static_cast<std::uint8_t>(key), static_cast<std::uint8_t>(on ? 100 : 0)};
            emulator.sendMidi(m, 3);
        };
        const auto show = [&](const char* name, const Snapshot& s) {
            std::printf("%s\n  panel gpio A-E:", name);
            for (auto v : s.panelGpio)
                std::printf(" %04x", v);
            std::printf("\n  i2c addresses nobody answered (bus 0, bus 1): %llu %llu", (unsigned long long)machine.i2cBuses()[0].nackedAddresses(),
                        (unsigned long long)machine.i2cBuses()[1].nackedAddresses());
            std::printf("\n  main gpio 0-7:");
            for (auto v : s.mainGpio)
                std::printf(" %08x", v);
            std::printf("\n");
        };
        std::vector<std::uint8_t> spi3Bytes;
        machine.panel().spi3().onMasterTransfer = [&](std::uint8_t b) {
            if (spi3Bytes.size() < 4000)
                spi3Bytes.push_back(b);
            return std::uint8_t{0xFF};
        };
        const auto spiDump = [&](const char* name) {
            std::printf("spi3 after %s: %zu bytes; last 24:", name, spi3Bytes.size());
            for (std::size_t i = spi3Bytes.size() > 24 ? spi3Bytes.size() - 24 : 0; i < spi3Bytes.size(); ++i)
                std::printf(" %02x", spi3Bytes[i]);
            std::printf("\n");
            spi3Bytes.clear();
        };
        machine.panel().bus().log().all = true;
        machine.bus().log().all = true;
        pull(1.0);
        spiDump("boot and idle");
        const Snapshot idle = take();
        note(36, true);
        pull(1.2);
        const Snapshot low = take();
        spiDump("C2 on");
        note(36, false);
        pull(1.5);
        const Snapshot released = take();
        spiDump("C2 off");
        note(84, true);
        pull(1.2);
        const Snapshot high = take();
        spiDump("C6 on");
        show("idle", idle);
        show("C2 held", low);
        show("C2 released", released);
        show("C6 held", high);
        std::printf("panel registers that changed (count / last value): idle -> C2 held -> released -> C6 held\n");
        for (const auto& [key, v] : high.panelLog) {
            const auto get = [&](const Snapshot& s) {
                const auto f = s.panelLog.find(key);
                return f == s.panelLog.end() ? std::pair<std::uint64_t, std::uint32_t>{0, 0} : f->second;
            };
            const auto a1 = get(idle), a2 = get(low), a3 = get(released), a4 = v;
            if (a1.second != a2.second || a2.second != a3.second || a3.second != a4.second)
                std::printf("  %-22s %llu/%x -> %llu/%x -> %llu/%x -> %llu/%x\n", key.c_str(), (unsigned long long)a1.first, a1.second, (unsigned long long)a2.first,
                            a2.second, (unsigned long long)a3.first, a3.second, (unsigned long long)a4.first, a4.second);
        }
        std::fflush(stdout);
        std::_Exit(0);
    }
    if (std::getenv("PERTURB")) {  // drive each unassigned panel input to the rails; which reply bytes appear that were not there at rest?
        const auto window = [&](int index, std::uint16_t value) {
            if (index >= 0)
                machine.frontPanel().setPanelAdc(index, value);
            pull(0.4);  // settle
            machine.replyLog().clear();
            machine.recordReplies(true);
            pull(0.5);
            machine.recordReplies(false);
            std::array<std::uint64_t, 256> histogram{};
            for (const std::uint8_t b : machine.replyLog())
                ++histogram[b];
            return histogram;
        };
        const auto rest1 = window(-1, 0), rest2 = window(-1, 0);
        std::printf("at rest, byte values seen:");
        for (int v = 0; v < 256; ++v)
            if (rest1[static_cast<std::size_t>(v)] && v != 0xFF)
                std::printf(" %02x", v);
        std::printf("\n");
        const auto fresh = [&](const std::array<std::uint64_t, 256>& now) {
            std::string r;
            for (int v = 0; v < 256; ++v)
                if (now[static_cast<std::size_t>(v)] > 3 && !rest1[static_cast<std::size_t>(v)] && !rest2[static_cast<std::size_t>(v)])
                    r += std::format(" {:02x}x{}", v, now[static_cast<std::size_t>(v)]);
            return r.empty() ? std::string(" nothing new") : r;
        };
        std::printf("rest vs rest: new bytes:%s\n", fresh(window(-1, 0)).c_str());
        for (int ch : {3, 2, 5, 4, 6, 7})
            for (int mux = 0; mux < 8; ++mux) {
                const bool assigned = (ch == 2 && (mux == 0 || mux == 3 || mux == 4 || mux == 5 || mux == 7)) || (ch == 5 && (mux == 0 || mux == 3));
                if (assigned)
                    continue;
                const int index = ch * 8 + mux;
                const auto high = window(index, 4000);
                const auto low = window(index, 100);
                window(index, 2048);
                std::printf("ch %d mux %d: at 4000 new bytes:%s | at 100 new bytes:%s\n", ch, mux, fresh(high).c_str(), fresh(low).c_str());
            }
        std::fflush(stdout);
        std::_Exit(0);
    }
    std::printf("main ADC reads (mux, channel): count\n");
    const auto& main = machine.adc().readCounts();
    for (int i = 0; i < 64; ++i)
        if (main[static_cast<std::size_t>(i)])
            std::printf("  mux %d ch %d: %llu\n", i / 8, i % 8, static_cast<unsigned long long>(main[static_cast<std::size_t>(i)]));
    std::printf("panel ADC samples (channel, mux): count\n");
    const auto& panel = machine.frontPanel().panelAdcReads();
    for (int i = 0; i < 144; ++i)
        if (panel[static_cast<std::size_t>(i)])
            std::printf("  ch %d mux %d: %llu\n", i / 8, i % 8, static_cast<unsigned long long>(panel[static_cast<std::size_t>(i)]));
    std::fflush(stdout);
    std::_Exit(0);
}

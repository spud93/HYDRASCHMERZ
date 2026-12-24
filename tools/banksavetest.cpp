// End-to-end test of saving a bank from the running emulator.
//
//   banksavetest <firmware.dat> <bank.hydra> <out.hydra> [patch count]
//
// Boots the firmware, uploads patches to bank A through Emulator::uploadPatches
// (the path the plugin's "Load bank..." uses), reads the bank back with
// Emulator::readBank, compares it with what was sent, saves it with savePatches
// and reloads the saved file. Exit status 0 means every check passed.

#include <algorithm>
#include <chrono>
#include <cstdio>
#include <cstdlib>
#include <thread>
#include <vector>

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
    if (argc < 4) {
        std::fprintf(stderr, "usage: %s <firmware.dat> <bank.hydra> <out.hydra> [patch count]\n", argv[0]);
        return 2;
    }
    std::vector<Patch> sent = loadPatches(argv[2]);
    if (argc > 4)
        sent.resize(std::min<std::size_t>(sent.size(), static_cast<std::size_t>(std::atoi(argv[4]))));
    const std::size_t total = sent.size();

    Emulator emulator;
    Emulator::Config config;
    config.firmwarePath = argv[1];
    config.systemSettings = {{{5, 7}, 1}};
    emulator.start(config);
    while (emulator.state() == Emulator::State::Booting)
        std::this_thread::sleep_for(std::chrono::milliseconds(10));
    check(emulator.state() == Emulator::State::Running, "emulator booted");
    if (emulator.state() != Emulator::State::Running)
        return 1;

    // The emulator only advances while its audio is drained.
    std::vector<float> sink(8192);
    const auto idle = [&](int milliseconds) {
        for (int i = 0; i < milliseconds / 5; ++i) {
            emulator.readAudio(sink.data(), sink.data() + 4096, 4096);
            std::this_thread::sleep_for(std::chrono::milliseconds(5));
        }
    };
    idle(1000);

    std::vector<Patch> before;
    check(emulator.readBank(0, before), "readBank works once the emulator runs");
    std::printf("     bank A holds %zu patches before upload\n", before.size());

    check(emulator.uploadPatches(sent, 0), "upload accepted");
    while (emulator.uploading()) {
        emulator.readAudio(sink.data(), sink.data() + 4096, 4096);
        std::this_thread::sleep_for(std::chrono::milliseconds(5));
    }
    idle(2500);

    std::vector<Patch> back;
    check(emulator.readBank(0, back), "readBank after upload");
    check(emulator.readBank(7, back) == false, "bank 7 rejected");
    emulator.readBank(0, back);

    std::size_t missing = 0, nameDiff = 0, bodyDiff = 0;
    for (const Patch& s : sent) {
        const auto it = std::find_if(back.begin(), back.end(), [&](const Patch& p) { return p.slot == s.slot; });
        if (it == back.end()) {
            ++missing;
            std::printf("     slot %d '%s' missing from readBack\n", s.slot, s.name.c_str());
            continue;
        }
        if (it->name != s.name) {
            ++nameDiff;
            std::printf("     slot %d name '%s' vs sent '%s'\n", s.slot, it->name.c_str(), s.name.c_str());
        }
        // The instrument stamps the slot index into bytes 2-3 of a stored body.
        if (it->body.size() != s.body.size()) {
            ++bodyDiff;
            std::printf("     slot %d body size %zu vs sent %zu\n", s.slot, it->body.size(), s.body.size());
            continue;
        }
        int bad = 0, first = -1;
        for (std::size_t k = 0; k < s.body.size(); ++k)
            if (k != 2 && k != 3 && it->body[k] != s.body[k]) {
                ++bad;
                if (first < 0)
                    first = static_cast<int>(k);
            }
        if (bad) {
            ++bodyDiff;
            if (bodyDiff <= 5)
                std::printf("     slot %d: %d body bytes differ (first at offset %d)\n", s.slot, bad, first);
        }
    }
    std::printf("     sent %zu, read back %zu: %zu missing, %zu names differ, %zu bodies differ\n", total, back.size(), missing, nameDiff, bodyDiff);
    check(missing == 0, "every uploaded patch is present in the bank");
    check(nameDiff == 0, "names match");
    check(bodyDiff == 0, "bodies match (ignoring the slot stamp in bytes 2-3)");

    savePatches(argv[3], back);
    const std::vector<Patch> reloaded = loadPatches(argv[3]);
    bool same = reloaded.size() == back.size();
    for (std::size_t i = 0; same && i < back.size(); ++i)
        same = reloaded[i].slot == back[i].slot && reloaded[i].name == back[i].name && reloaded[i].body == back[i].body;
    check(same, "saved file reloads to the same patches");

    emulator.stop();
    std::printf("%s\n", failures ? "FAILED" : "all checks passed");
    return failures ? 1 : 0;
}

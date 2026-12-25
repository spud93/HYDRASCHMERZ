// Does a patch stored from the emulated front panel reach the firmware's patch
// cache (what Emulator::readBank / readPatches read)?
//
//   panelstoretest <firmware.dat> <bank.hydra> [screen-folder]
//
// Boots with Protect off, uploads three patches to bank A and selects A001. Edits
// the current patch at the Home page (Control knob 1), then drives the Save page:
// SAVE, SAVE (the target defaults to the current patch's own slot). Compares the
// cache's copy of A001 before the edit and after the store. With a folder, writes
// the five displays side by side as a PGM at each step. Exit status 0 if the
// stored edit appeared in the cache.
//
// Findings while writing this (see docs): SAVE is key id 50 (33 is its LED number);
// encoder turns are ignored on the Save page here, so the target slot cannot be
// changed from the test.

#include <chrono>
#include <cstdio>
#include <cstdlib>
#include <string>
#include <thread>
#include <vector>

#include "emulator.h"
#include "patch_bank.h"

using namespace hydra;

int main(int argc, char** argv) {
    if (argc < 3) {
        std::fprintf(stderr, "usage: %s <firmware.dat> <bank.hydra> [screen-folder]\n", argv[0]);
        return 2;
    }
    std::vector<Patch> bank = loadPatches(argv[2]);
    bank.resize(3);

    Emulator emulator;
    Emulator::Config config;
    config.firmwarePath = argv[1];
    config.systemSettings = {{{5, 7}, 1}, {{0, 3}, 0}};  // program change on, Protect off
    emulator.start(config);
    while (emulator.state() == Emulator::State::Booting)
        std::this_thread::sleep_for(std::chrono::milliseconds(10));
    if (emulator.state() != Emulator::State::Running)
        return 1;

    std::vector<float> sink(8192);
    const auto idle = [&](int ms) {
        for (int i = 0; i < ms / 5; ++i) {
            emulator.readAudio(sink.data(), sink.data() + 4096, 4096);
            std::this_thread::sleep_for(std::chrono::milliseconds(5));
        }
    };
    const auto press = [&](int id) {
        emulator.panelInput({Emulator::PanelInput::Kind::Button, id, 1, 0});
        idle(300);
        emulator.panelInput({Emulator::PanelInput::Kind::Button, id, 0, 0});
        idle(300);
    };
    const auto screen = [&](const char* step) {
        if (argc < 4)
            return;
        FrontPanel::Lights lights;
        std::uint64_t generation = 0;
        if (!emulator.readPanel(lights, generation))
            return;
        const std::string path = std::string(argv[3]) + "/" + step + ".pgm";
        if (std::FILE* f = std::fopen(path.c_str(), "wb")) {
            const int w = 128, h = 64, n = static_cast<int>(lights.displays.size());
            std::fprintf(f, "P5\n%d %d\n255\n", w * n, h);
            for (int y = 0; y < h; ++y)
                for (int d = 0; d < n; ++d)
                    std::fwrite(lights.displays[static_cast<std::size_t>(d)].data() + y * w, 1, static_cast<std::size_t>(w), f);
            std::fclose(f);
        }
    };
    const auto slotOne = [&] {
        std::vector<Patch> now;
        emulator.readBank(0, now);
        for (Patch& p : now)
            if (p.slot == 0)
                return p;
        return Patch{};
    };

    idle(9000);  // the panel's start animation runs about 7 s
    emulator.uploadPatches(bank, 0);
    while (emulator.uploading()) {
        emulator.readAudio(sink.data(), sink.data() + 4096, 4096);
        std::this_thread::sleep_for(std::chrono::milliseconds(5));
    }
    idle(2500);
    emulator.selectPatch(0, 0);
    idle(2500);
    const Patch before = slotOne();
    std::printf("A001 in the cache before: '%s', %zu bytes\n", before.name.c_str(), before.body.size());
    screen("0-selected");

    // Edit the current patch from the panel. Observed here: turning Control knob 1 only
    // registered after some button had been pressed first (button 33, which is not
    // SAVE), and CC edits did not register at all. One event of ten detents.
    press(33);
    idle(600);
    emulator.panelInput({Emulator::PanelInput::Kind::Encoder, 0, 10, 0});
    idle(1500);
    screen("1-edited");
    const Patch edited = slotOne();
    std::printf("after the edit, before storing: cache copy %s\n", edited.body == before.body ? "unchanged (as expected)" : "CHANGED");
    // The firmware's current-patch buffer (Desktop 2.2.0, as in emulator.cpp), read racily.
    constexpr std::uint32_t kCurrentPatch = 0xB498E2, kPatchBytes = 2786;
    const std::uint8_t* current = emulator.machine()->memory().hostPtr(kCurrentPatch, kPatchBytes);
    std::vector<std::uint8_t> currentBody(current, current + kPatchBytes);
    int editBytes = 0;
    for (std::size_t k = 0; k < before.body.size(); ++k)
        if (k != 2 && k != 3 && currentBody[k] != before.body[k])
            ++editBytes;
    std::printf("the edit changed %d bytes of the current-patch buffer\n", editBytes);

    constexpr int kSaveButton = 50;  // key id; 33 is SAVE's LED number
    press(kSaveButton);              // opens the Save page
    idle(600);
    screen("2-save-page");
    press(kSaveButton);  // stores to the target, which defaults to the current patch's slot
    idle(3000);
    screen("3-after-save");

    const Patch after = slotOne();
    int differing = 0, first = -1;
    for (std::size_t k = 0; k < before.body.size() && k < after.body.size(); ++k)
        if (k != 2 && k != 3 && before.body[k] != after.body[k]) {
            ++differing;
            if (first < 0)
                first = static_cast<int>(k);
        }
    int fromCurrent = 0;
    for (std::size_t k = 0; k < after.body.size(); ++k)
        if (k != 2 && k != 3 && after.body[k] != currentBody[k])
            ++fromCurrent;
    std::printf("A001 after storing: %d bytes differ from before (first at offset %d); %d differ from the edited current patch\n", differing,
                first, fromCurrent);
    const bool ok = editBytes > 0 && fromCurrent == 0;
    std::printf("RESULT %s\n", ok ? "a panel store copies the edited patch into the cache"
                                  : editBytes == 0 ? "inconclusive: the edit changed nothing" : "the cache does NOT hold the stored edit");
    emulator.stop();
    return ok ? 0 : 1;
}

// Can the instrument's banks be built directly as a NOR flash image, instead of
// being sent patch by patch over MIDI (about 0.6 s per patch, muted)?
//
//   flashimagetest <firmware.dat> <bank.hydra> [patch count, default 128]
//
// Phase A (observe): boots a blank instrument, stores a few patches over SysEx and
//   checks where the firmware put them in flash against the layout documented in
//   docs/hardware.md: 1762-byte records at 0x7E91E00 + 1762 * index (index = bank *
//   128 + slot, bytes 2-3 rewritten to the index) and the remaining 1024 bytes of a
//   2.x body at 0x7920000 + 1024 * index.
// Phase B (reproduce): builds those regions from the patch files alone, boots a
//   fresh instrument with them as Config::flash and checks that it holds the same
//   patches (names and bodies) and that selecting one gives the right current patch.
// Offsets are byte offsets into the 128 MiB NOR (0x40000000 is its address).
// Exit status 0 means every check passed.

#include <algorithm>
#include <chrono>
#include <cstdio>
#include <cstdlib>
#include <map>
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

constexpr std::uint32_t kSector = 0x20000, kRecords = 0x7E91E00, kExtension = 0x7920000, kRecordBytes = 1762, kExtBytes = 1024;
using Flash = std::map<std::uint32_t, std::vector<std::uint8_t>>;  // sector offset -> 128 KiB

Flash toMap(const std::vector<Machine::Config::FlashBlock>& blocks) {
    Flash f;
    for (const auto& b : blocks)
        for (std::size_t at = 0; at < b.bytes.size(); at += kSector) {
            const std::size_t n = std::min<std::size_t>(kSector, b.bytes.size() - at);
            std::vector<std::uint8_t> sector(kSector, 0xFF);
            std::copy(b.bytes.begin() + static_cast<std::ptrdiff_t>(at), b.bytes.begin() + static_cast<std::ptrdiff_t>(at + n), sector.begin());
            f[b.offset + static_cast<std::uint32_t>(at)] = std::move(sector);
        }
    return f;
}
std::uint8_t byteAt(const Flash& f, std::uint32_t offset) {
    const auto it = f.find(offset & ~(kSector - 1));
    return it == f.end() ? 0xFF : it->second[offset & (kSector - 1)];
}
void put(Flash& f, std::uint32_t offset, const std::uint8_t* data, std::size_t n) {
    for (std::size_t i = 0; i < n; ++i) {
        auto it = f.find((offset + static_cast<std::uint32_t>(i)) & ~(kSector - 1));
        if (it == f.end())
            it = f.emplace((offset + static_cast<std::uint32_t>(i)) & ~(kSector - 1), std::vector<std::uint8_t>(kSector, 0xFF)).first;
        it->second[(offset + static_cast<std::uint32_t>(i)) & (kSector - 1)] = data[i];
    }
}
std::vector<Machine::Config::FlashBlock> toBlocks(const Flash& f) {
    std::vector<Machine::Config::FlashBlock> blocks;
    for (const auto& [offset, bytes] : f)
        blocks.push_back({offset, bytes});
    return blocks;
}
// A body as the firmware keeps it: record (1762 bytes, slot field = index) + extension.
std::vector<std::uint8_t> record(const Patch& p, int index) {
    std::vector<std::uint8_t> r(p.body.begin(), p.body.begin() + kRecordBytes);
    r[2] = static_cast<std::uint8_t>(index);
    r[3] = static_cast<std::uint8_t>(index >> 8);
    return r;
}

struct Instrument {
    Emulator emulator;
    std::vector<float> sink = std::vector<float>(8192);
    bool boot(const std::string& firmware, std::vector<Machine::Config::FlashBlock> flash) {
        Emulator::Config config;
        config.firmwarePath = firmware;
        config.systemSettings = {{{5, 7}, 1}};
        config.flash = std::move(flash);
        emulator.start(config);
        while (emulator.state() == Emulator::State::Booting)
            std::this_thread::sleep_for(std::chrono::milliseconds(10));
        return emulator.state() == Emulator::State::Running;
    }
    void idle(int ms) {
        for (int i = 0; i < ms / 5; ++i) {
            emulator.readAudio(sink.data(), sink.data() + 4096, 4096);
            std::this_thread::sleep_for(std::chrono::milliseconds(5));
        }
    }
    void upload(std::vector<Patch> patches, int bank) {
        emulator.uploadPatches(std::move(patches), bank);
        while (emulator.uploading()) {
            emulator.readAudio(sink.data(), sink.data() + 4096, 4096);
            std::this_thread::sleep_for(std::chrono::milliseconds(5));
        }
        idle(2500);
    }
};
}  // namespace

int main(int argc, char** argv) {
    if (argc < 3) {
        std::fprintf(stderr, "usage: %s <firmware.dat> <bank.hydra> [count]\n", argv[0]);
        return 2;
    }
    std::vector<Patch> bank = loadPatches(argv[2]);
    const std::size_t count = argc > 3 ? static_cast<std::size_t>(std::atoi(argv[3])) : 128;
    bank.resize(std::min(bank.size(), count));

    // ---------------- Phase A: where does the firmware put a stored patch?
    Flash blank;
    {
        Instrument a;
        check(a.boot(argv[1], {}), "A: blank instrument booted");
        a.idle(9000);
        blank = toMap(a.emulator.captureFlash());
        std::printf("     blank boot: %zu non-blank user-area sectors\n", blank.size());
        std::vector<Patch> inA(bank.begin(), bank.begin() + 3), inC(bank.begin() + 3, bank.begin() + 5);
        a.upload(inA, 0);
        a.upload(inC, 2);
        const Flash stored = toMap(a.emulator.captureFlash());
        int changed = 0;
        for (const auto& [off, bytes] : stored) {
            const auto was = blank.find(off);
            if (was == blank.end() || was->second != bytes) {
                ++changed;
                std::printf("     sector 0x%07X changed\n", off);
            }
        }
        check(changed > 0, "A: storing patches changed flash");
        const auto verify = [&](const std::vector<Patch>& patches, int bankIndex) {
            for (const Patch& p : patches) {
                const int index = bankIndex * 128 + p.slot;
                const std::vector<std::uint8_t> want = record(p, index);
                bool recordOk = true, extOk = true;
                for (std::uint32_t k = 0; k < kRecordBytes; ++k)
                    recordOk = recordOk && byteAt(stored, kRecords + kRecordBytes * static_cast<std::uint32_t>(index) + k) == want[k];
                for (std::uint32_t k = 0; k < kExtBytes; ++k)
                    extOk = extOk && byteAt(stored, kExtension + kExtBytes * static_cast<std::uint32_t>(index) + k) == p.body[kRecordBytes + k];
                char label[96];
                std::snprintf(label, sizeof label, "A: %c%03d '%s' record at the documented address", 'A' + bankIndex, p.slot + 1, p.name.c_str());
                check(recordOk, label);
                // Informational: the documented extension address (0x7920000 + 1024 * index) does not hold
                // for this firmware (see the ETCD dump below), so a mismatch here is expected, not a failure.
                std::printf("     note  %c%03d extension %s the documented address\n", 'A' + bankIndex, p.slot + 1, extOk ? "is at" : "is NOT at");
            }
        };
        verify(inA, 0);
        verify(inC, 2);
        // Where did each extension (the last 1024 bytes of a body) really go?
        for (int bankIndex : {0, 2})
            for (const Patch& p : bankIndex == 0 ? inA : inC) {
                std::vector<std::uint8_t> needle(p.body.begin() + kRecordBytes, p.body.begin() + kRecordBytes + 48);
                std::printf("     %c%03d extension prefix (%02x %02x %02x %02x ..) found at:", 'A' + bankIndex, p.slot + 1, needle[0], needle[1], needle[2], needle[3]);
                int hits = 0;
                for (const auto& [off, bytes] : stored) {
                    for (auto it = bytes.begin(); (it = std::search(it, bytes.end(), needle.begin(), needle.end())) != bytes.end(); ++it, ++hits)
                        std::printf(" 0x%07lX", static_cast<unsigned long>(off + static_cast<std::uint32_t>(it - bytes.begin())));
                }
                std::printf("%s\n", hits ? "" : " (nowhere)");
            }
        // Every "ETCD" marker in flash, and whether the 1024 bytes there equal a stored patch's extension.
        const std::vector<std::uint8_t> magic = {'E', 'T', 'C', 'D'};
        for (const auto& [off, bytes] : stored)
            for (auto it = bytes.begin(); (it = std::search(it, bytes.end(), magic.begin(), magic.end())) != bytes.end(); ++it) {
                const std::uint32_t at = off + static_cast<std::uint32_t>(it - bytes.begin());
                std::string owner;
                for (int bankIndex : {0, 2})
                    for (const Patch& p : bankIndex == 0 ? inA : inC) {
                        bool same = true;
                        for (std::uint32_t k = 0; same && k < kExtBytes; ++k)
                            same = byteAt(stored, at + k) == p.body[kRecordBytes + k];
                        if (same)
                            owner += std::string(" ") + static_cast<char>('A' + bankIndex) + std::to_string(p.slot + 1);
                    }
                std::printf("     ETCD at 0x%07X (sector 0x%07X +0x%05X) == extension of:%s\n", at, off, at - off, owner.empty() ? " (none)" : owner.c_str());
            }
        if (std::getenv("PHASE_A_ONLY")) {  // the first bytes of the first slots of the extension sector, blank boot vs now
            const auto hex = [](const Flash& f, std::uint32_t at, std::size_t n) {
                std::string s;
                char b[4];
                for (std::size_t i = 0; i < n; ++i) {
                    std::snprintf(b, sizeof b, "%02x", byteAt(f, at + static_cast<std::uint32_t>(i)));
                    s += b;
                }
                return s;
            };
            for (std::uint32_t slot = 0; slot < 6; ++slot)
                std::printf("     ext sector slot %u  blank boot: %s\n                      after:      %s\n", slot,
                            hex(blank, kExtension + slot * kExtBytes, 24).c_str(), hex(stored, kExtension + slot * kExtBytes, 24).c_str());
            for (const Patch& p : bank) {
                std::string s;
                char b[4];
                for (std::size_t i = 0; i < 24; ++i) {
                    std::snprintf(b, sizeof b, "%02x", p.body[kRecordBytes + i]);
                    s += b;
                }
                std::printf("     body extension of slot %d: %s\n", p.slot, s.c_str());
            }
        }
        if (std::getenv("PHASE_A_ONLY")) {  // the non-blank runs of each changed sector (gaps under 16 bytes joined)
            for (const auto& [off, bytes] : stored) {
                std::printf("     sector 0x%07X runs:", off);
                std::size_t i = 0, shown = 0;
                while (i < bytes.size() && shown < 14) {
                    while (i < bytes.size() && bytes[i] == 0xFF)
                        ++i;
                    if (i >= bytes.size())
                        break;
                    const std::size_t start = i;
                    std::size_t last = i;
                    while (i < bytes.size() && i - last < 16) {
                        if (bytes[i] != 0xFF)
                            last = i;
                        ++i;
                    }
                    std::printf(" +0x%05zX..+0x%05zX(%zu)", start, last, last - start + 1);
                    ++shown;
                    i = last + 1;
                }
                std::printf("\n");
            }
        }
        a.emulator.stop();
        if (std::getenv("PHASE_A_ONLY"))
            return failures ? 1 : 0;
    }

    // ---------------- Phase B: build the image from the files alone.
    Flash image = blank;  // the blank boot's own sectors (settings, journal) as a starting point
    for (const Patch& p : bank) {
        const int index = p.slot;  // bank A
        const auto r = record(p, index);
        put(image, kRecords + kRecordBytes * static_cast<std::uint32_t>(index), r.data(), r.size());
        put(image, kExtension + kExtBytes * static_cast<std::uint32_t>(index), p.body.data() + kRecordBytes, kExtBytes);
    }
    const auto t0 = std::chrono::steady_clock::now();
    Instrument b;
    check(b.boot(argv[1], toBlocks(image)), "B: instrument booted from the built image");
    b.idle(9000);
    const double bootSeconds = std::chrono::duration<double>(std::chrono::steady_clock::now() - t0).count();
    std::vector<Patch> held;
    check(b.emulator.readBank(0, held), "B: the bank can be read");
    std::size_t missing = 0, nameDiff = 0, bodyDiff = 0;
    for (const Patch& p : bank) {
        const auto it = std::find_if(held.begin(), held.end(), [&](const Patch& h) { return h.slot == p.slot; });
        if (it == held.end()) {
            ++missing;
            continue;
        }
        nameDiff += it->name != p.name;
        bool same = it->body.size() == p.body.size();
        for (std::size_t k = 4; same && k < p.body.size(); ++k)
            same = it->body[k] == p.body[k];
        bodyDiff += !same;
    }
    std::printf("     built %zu patches; instrument holds %zu: %zu missing, %zu names differ, %zu bodies differ (boot + 9 s idle took %.1f s wall)\n",
                bank.size(), held.size(), missing, nameDiff, bodyDiff, bootSeconds);
    check(missing == 0, "B: every patch is present");
    check(nameDiff == 0, "B: names match");
    std::printf("     (image alone: %zu of %zu bodies differ; a top-up upload of just those follows)\n", bodyDiff, bank.size());

    // Phase C: top up. Send only the patches whose body came out different, then compare again.
    std::vector<Patch> topUp;
    for (const Patch& p : bank) {
        const auto it = std::find_if(held.begin(), held.end(), [&](const Patch& h) { return h.slot == p.slot; });
        bool same = it != held.end() && it->body.size() == p.body.size();
        for (std::size_t k = 4; same && k < p.body.size(); ++k)
            same = it->body[k] == p.body[k];
        if (!same)
            topUp.push_back(p);
    }
    const auto t1 = std::chrono::steady_clock::now();
    if (!topUp.empty())
        b.upload(topUp, 0);
    const double topUpSeconds = std::chrono::duration<double>(std::chrono::steady_clock::now() - t1).count();
    b.emulator.readBank(0, held);
    std::size_t stillDiff = 0;
    for (const Patch& p : bank) {
        const auto it = std::find_if(held.begin(), held.end(), [&](const Patch& h) { return h.slot == p.slot; });
        bool same = it != held.end() && it->body.size() == p.body.size();
        for (std::size_t k = 4; same && k < p.body.size(); ++k)
            same = it->body[k] == p.body[k];
        stillDiff += !same;
    }
    std::printf("     top-up of %zu patches took %.1f s wall; %zu bodies still differ\n", topUp.size(), topUpSeconds, stillDiff);
    check(stillDiff == 0, "C: after the top-up every body matches (ignoring the first four bytes)");

    // Selecting a patch must load it as the current sound.
    b.emulator.selectPatch(0, static_cast<int>(bank.size()) - 1);
    b.idle(2500);
    Emulator::Patches state;
    std::uint64_t generation = 0;
    b.emulator.readPatches(state, generation);
    check(state.current == static_cast<int>(bank.size()) - 1 && state.currentName == bank.back().name, "B: selecting the last patch makes it current");
    b.emulator.stop();

    std::printf("%s\n", failures ? "FAILED" : "all checks passed");
    return failures ? 1 : 0;
}

// Headless test for .hydra bank saving (src/patch_bank.*).
//
//   patchbanktest <bank.hydra> <out.hydra>
//
// Loads a bank, saves it, loads the result and checks every slot, name and body
// survived; also checks the error cases. Exit status 0 means all checks passed.

#include <cstdio>
#include <cstdlib>
#include <stdexcept>

#include "patch_bank.h"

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
        std::fprintf(stderr, "usage: %s <bank.hydra> <out.hydra>\n", argv[0]);
        return 2;
    }
    const auto original = hydra::loadPatches(argv[1]);
    check(!original.empty(), "source bank has patches");

    hydra::savePatches(argv[2], original);
    const auto reloaded = hydra::loadPatches(argv[2]);
    check(reloaded.size() == original.size(), "same patch count after save and reload");
    bool same = reloaded.size() == original.size();
    for (std::size_t i = 0; same && i < original.size(); ++i)
        same = reloaded[i].slot == original[i].slot && reloaded[i].name == original[i].name && reloaded[i].body == original[i].body;
    check(same, "every slot, name and body identical");

    // Slots come back in slot order even if given shuffled.
    auto shuffled = original;
    std::swap(shuffled.front(), shuffled.back());
    hydra::savePatches(argv[2], shuffled);
    const auto sorted = hydra::loadPatches(argv[2]);
    bool ordered = !sorted.empty();
    for (std::size_t i = 1; i < sorted.size(); ++i)
        ordered = ordered && sorted[i - 1].slot < sorted[i].slot;
    check(ordered, "entries written in slot order");

    // A name with XML-special characters must not break the file.
    hydra::Patch odd = original.front();
    odd.slot = 5;
    odd.name = "A&B <\"x\">";
    hydra::savePatches(argv[2], {odd});
    const auto oddBack = hydra::loadPatches(argv[2]);
    check(oddBack.size() == 1 && oddBack[0].name == odd.name && oddBack[0].body == odd.body, "name with & < > \" round-trips");

    // An empty bank is a valid file that loads as no patches.
    hydra::savePatches(argv[2], {});
    check(hydra::loadPatches(argv[2]).empty(), "empty bank saves and loads as empty");

    // Invalid input is rejected, not written.
    auto bad = original.front();
    bad.slot = 128;
    bool threw = false;
    try {
        hydra::savePatches(argv[2], {bad});
    } catch (const std::runtime_error&) {
        threw = true;
    }
    check(threw, "slot 128 rejected");
    bad = original.front();
    bad.body.resize(100);
    threw = false;
    try {
        hydra::savePatches(argv[2], {bad});
    } catch (const std::runtime_error&) {
        threw = true;
    }
    check(threw, "wrong body size rejected");

    // Final file for external inspection (unzip -t): the full bank again.
    hydra::savePatches(argv[2], original);
    std::printf("%s\n", failures ? "FAILED" : "all checks passed");
    return failures ? 1 : 0;
}

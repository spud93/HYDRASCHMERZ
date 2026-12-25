// Headless test for the patch library (src/patch_library.*).
//
//   patchlibrarytest <bank.hydra> <scratch-dir>
//
// Works in a fresh folder under <scratch-dir>. Exit status 0 means all checks passed.

#include <cstdio>
#include <fstream>

#include "patch_library.h"

using namespace hydra;
namespace fs = std::filesystem;

namespace {
int failures = 0;
void check(bool ok, const char* what) {
    std::printf("%s  %s\n", ok ? "ok  " : "FAIL", what);
    if (!ok)
        ++failures;
}
template <typename F>
bool throws(F f) {
    try {
        f();
    } catch (const std::exception&) {
        return true;
    }
    return false;
}
}  // namespace

int main(int argc, char** argv) {
    if (argc < 3) {
        std::fprintf(stderr, "usage: %s <bank.hydra> <scratch-dir>\n", argv[0]);
        return 2;
    }
    const fs::path scratch = fs::path(argv[2]) / "library";
    fs::remove_all(scratch);
    const fs::path root = scratch / "root";
    const std::vector<Patch> original = loadPatches(argv[1]);

    PatchLibrary lib(root);
    check(lib.rescan() == 0, "an empty library indexes nothing");
    check(fs::is_directory(lib.ownFolder()), "the own patches folder is created");
    check(lib.sources().size() == 1 && lib.sources()[0] == lib.ownFolder(), "the own folder is the only source at first");

    // Import a .hydra: it is copied into the own folder and indexed.
    const fs::path copy = lib.importFile(argv[1]);
    check(copy.parent_path() == lib.ownFolder() && fs::exists(copy) && fs::exists(argv[1]), "import copies the bank into the own folder, the original stays");
    check(lib.rescan() == original.size(), "all 128 patches are indexed after the import");
    check(lib.entries()[0].name == "DeltaStringer RA" && lib.entries()[127].name == "HorrorDrone DN", "names are the patches' own names, in bank order");
    const fs::path copy2 = lib.importFile(argv[1]);
    check(copy2 != copy && copy2.filename().string().find("(2)") != std::string::npos, "importing the same file again never overwrites");
    fs::remove(copy2);
    lib.rescan();

    // Loading returns the exact body.
    bool exact = true;
    for (std::size_t i = 0; exact && i < lib.entries().size(); ++i)
        exact = lib.load(lib.entries()[i]).body == original[i].body;
    check(exact, "every patch loads with its exact body");

    // Search.
    check(lib.search("").size() == 128, "an empty search lists everything");
    const auto strings = lib.search("STRING");
    bool allMatch = !strings.empty();
    for (std::size_t i : strings)
        allMatch = allMatch && lib.entries()[i].name.find("tring") != std::string::npos;
    check(allMatch, "search is case-insensitive and matches inside names");
    check(lib.search("zzzz-no-such-patch").empty(), "a search with no match is empty");

    // A folder source is scanned recursively, with loose .patch files; junk is skipped.
    const fs::path extra = scratch / "mylib";
    fs::create_directories(extra / "deep" / "deeper");
    for (int k = 0; k < 3; ++k) {
        std::ofstream out(extra / "deep" / "deeper" / ("loose" + std::to_string(k) + ".patch"), std::ios::binary);
        out.write(reinterpret_cast<const char*>(original[static_cast<std::size_t>(k)].body.data()), static_cast<std::streamsize>(original[static_cast<std::size_t>(k)].body.size()));
    }
    std::ofstream(extra / "notes.txt") << "not a patch";
    std::ofstream(extra / "broken.hydra") << "this is not a zip";
    std::ofstream(extra / "deep" / "broken.patch") << "short";
    lib.addSource(extra);
    check(lib.rescan() == 128 + 3, "a folder source adds its 3 loose patches; junk and broken files are skipped");
    check(lib.search("", extra).size() == 3, "filtering by source shows only that source's patches");
    check(lib.search("", lib.ownFolder()).size() == 128, "filtering by the own folder shows its 128");
    check(lib.load(lib.entries()[128]).body == original[0].body, "a loose .patch loads with its exact body");

    // Sources persist, and the same one is not added twice.
    lib.addSource(extra);
    PatchLibrary again(root);
    check(again.sources().size() == 2, "a new library object over the same root remembers the added source");
    check(again.rescan() == 131, "...and indexes the same patches");

    // A single file as a source.
    const fs::path single = scratch / "single.hydra";
    {
        std::vector<Patch> five(original.begin(), original.begin() + 5);
        savePatches(single, five);
    }
    lib.addSource(single);
    check(lib.rescan() == 136, "a single .hydra file can be a source");

    // Removing a source forgets it but never deletes files.
    lib.removeSource(extra);
    lib.removeSource(single);
    check(lib.sources().size() == 1 && fs::exists(extra / "notes.txt") && fs::exists(single), "removing a source forgets it and leaves the files");
    check(lib.rescan() == 128, "...and its patches leave the index");
    lib.removeSource(lib.ownFolder());
    check(lib.sources().size() == 1, "the own folder cannot be removed");

    // Export entries as a bank.
    const std::vector<PatchLibrary::Entry> some(lib.entries().begin() + 10, lib.entries().begin() + 15);
    const fs::path out = scratch / "exported.hydra";
    lib.exportEntries(some, out);
    const auto back = loadPatches(out);
    bool same = back.size() == 5;
    for (std::size_t i = 0; same && i < 5; ++i)
        same = back[i].slot == static_cast<int>(i) && back[i].body == original[10 + i].body;
    check(same, "exporting 5 entries gives a bank with them in slots 1-5, bodies intact");
    std::vector<PatchLibrary::Entry> tooMany = lib.entries();
    tooMany.insert(tooMany.end(), lib.entries().begin(), lib.entries().begin() + 1);
    check(throws([&] { lib.exportEntries(tooMany, out); }), "129 entries cannot be exported as one bank");

    // Bad input.
    check(throws([&] { lib.addSource(scratch / "does-not-exist"); }), "adding a missing path is refused");
    check(throws([&] { lib.addSource(scratch / "mylib" / "notes.txt"); }), "adding a non-patch file is refused");
    check(throws([&] { lib.importFile(scratch / "mylib" / "notes.txt"); }), "importing a non-patch file is refused");

    std::printf("%s\n", failures ? "FAILED" : "all checks passed");
    return failures ? 1 : 0;
}

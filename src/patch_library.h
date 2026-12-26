#pragma once

#include <filesystem>
#include <string>
#include <vector>

#include "patch_bank.h"

namespace hydra {

// A browsable library of patches made of data sources. A data source is a folder
// (scanned recursively for .hydra banks and .patch files) or a single such file.
// Nothing in a source is ever modified or deleted by the library.
//
//   <root>/patches/   the library's own folder: always a source; imports land here
//   <root>/sources.txt  the other sources added by the user, one path per line
//
// The index keeps only names and where each patch lives; a patch body is read from
// disk when it is loaded.
class PatchLibrary {
public:
    struct Entry {
        std::string name;    // as the instrument shows it (the patch's own 16 characters)
        std::string source;  // the file or folder it belongs to, for display
        std::filesystem::path file;
        int index = 0;  // slot within a .hydra bank; 0 for a loose .patch
        int category = 0;  // the patch's category byte
    };

    explicit PatchLibrary(std::filesystem::path root);

    // ~/Documents/HYDRASCHMERZ
    static std::filesystem::path defaultRoot();
    const std::filesystem::path& root() const { return root_; }
    std::filesystem::path ownFolder() const { return root_ / "patches"; }

    // The sources: the own folder first, then the added ones.
    std::vector<std::filesystem::path> sources() const;
    void addSource(const std::filesystem::path& path);     // a folder, .hydra or .patch; remembered
    void removeSource(const std::filesystem::path& path);  // forgets it (the files stay); the own folder cannot be removed

    // Reads every source again. Files that are not valid patches or banks are
    // skipped. Returns the number of patches indexed.
    std::size_t rescan();
    const std::vector<Entry>& entries() const { return entries_; }

    // Indices into entries() whose name contains `text` (case-insensitive) and, when
    // `source` is not empty, that belong to that source path (a folder or file).
    std::vector<std::size_t> search(const std::string& text, const std::filesystem::path& source = {}) const;

    // The patch (body read from disk, slot 0) for an entry. Throws on a bad file.
    Patch load(const Entry& entry) const;

    // Copies a .hydra or .patch into the own folder (never overwriting: a clash gets
    // " (2)" and so on). Returns the copy's path.
    std::filesystem::path importFile(const std::filesystem::path& file);

    // Writes the given entries as one .hydra bank, in order, into slots 0, 1, 2 ...
    // Throws std::runtime_error if there are more than 128 or on an I/O error.
    void exportEntries(const std::vector<Entry>& entries, const std::filesystem::path& file) const;

private:
    void saveSources() const;

    std::filesystem::path root_;
    std::vector<std::filesystem::path> added_;
    std::vector<Entry> entries_;
};

}  // namespace hydra

#pragma once

#include <cstdint>
#include <filesystem>
#include <string>
#include <vector>

namespace hydra {

struct Patch {
    int slot = 0;  // 0-127 within the bank
    std::string name;
    std::vector<std::uint8_t> body;  // 1762 (1.x) or 2786 (2.x) bytes
};

// Reads a Hydrasynth Manager bank (.hydra, a ZIP of "<NN><name>.patch" files
// stored without compression, NN the slot in hex) or a single .patch file.
std::vector<Patch> loadPatches(const std::filesystem::path& path);

// Writes `patches` as a .hydra bank in the layout loadPatches() reads: a ZIP of
// stored "<NN><name>.patch" entries (NN the slot in hex), then the Manager's
// list.xml. Entries are written in slot order. Throws std::runtime_error on an
// invalid patch (bad slot or body size) or if the file cannot be written.
void savePatches(const std::filesystem::path& path, const std::vector<Patch>& patches);

}  // namespace hydra

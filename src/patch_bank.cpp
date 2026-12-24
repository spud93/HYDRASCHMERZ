#include "patch_bank.h"

#include <algorithm>
#include <array>
#include <cstdio>
#include <cstring>
#include <fstream>
#include <stdexcept>

namespace hydra {

namespace {

std::uint32_t le32(const std::uint8_t* p) { return p[0] | p[1] << 8 | p[2] << 16 | static_cast<std::uint32_t>(p[3]) << 24; }
std::uint16_t le16(const std::uint8_t* p) { return static_cast<std::uint16_t>(p[0] | p[1] << 8); }

bool validBody(std::size_t size) { return size == 1762 || size == 2786; }

}  // namespace

std::vector<Patch> loadPatches(const std::filesystem::path& path) {
    std::ifstream file(path, std::ios::binary);
    if (!file)
        throw std::runtime_error("cannot open " + path.string());
    const std::vector<std::uint8_t> bytes((std::istreambuf_iterator<char>(file)), std::istreambuf_iterator<char>());

    if (bytes.size() < 4 || le32(bytes.data()) != 0x04034B50) {  // not a ZIP: a single .patch
        if (!validBody(bytes.size()))
            throw std::runtime_error("unsupported patch file " + path.string());
        return {Patch{0, path.stem().string(), bytes}};
    }

    std::vector<Patch> patches;
    std::size_t offset = 0;
    while (offset + 30 <= bytes.size() && le32(bytes.data() + offset) == 0x04034B50) {
        const std::uint8_t* h = bytes.data() + offset;
        const std::uint16_t flags = le16(h + 6), method = le16(h + 8);
        const std::uint32_t size = le32(h + 18);
        const std::uint16_t nameLength = le16(h + 26), extraLength = le16(h + 28);
        if (flags & 0x08)
            throw std::runtime_error("ZIP entries with data descriptors are not supported");
        const std::size_t dataOffset = offset + 30 + nameLength + extraLength;
        if (dataOffset + size > bytes.size())
            throw std::runtime_error("truncated bank " + path.string());
        std::string name(reinterpret_cast<const char*>(h + 30), nameLength);
        if (method == 0 && validBody(size) && name.size() > 2 && name.ends_with(".patch")) {
            Patch patch;
            patch.slot = std::stoi(name.substr(0, 2), nullptr, 16);  // two hex digits, 00-7f
            patch.name = name.substr(2, name.size() - 2 - 6);
            patch.body.assign(bytes.begin() + static_cast<std::ptrdiff_t>(dataOffset),
                              bytes.begin() + static_cast<std::ptrdiff_t>(dataOffset + size));
            patches.push_back(std::move(patch));
        }
        offset = dataOffset + size;
    }
    return patches;
}

namespace {

std::uint32_t crc32(const std::uint8_t* data, std::size_t size) {
    static const auto table = [] {
        std::array<std::uint32_t, 256> t{};
        for (std::uint32_t i = 0; i < 256; ++i) {
            std::uint32_t c = i;
            for (int k = 0; k < 8; ++k)
                c = c & 1 ? 0xEDB88320u ^ (c >> 1) : c >> 1;
            t[i] = c;
        }
        return t;
    }();
    std::uint32_t crc = 0xFFFFFFFFu;
    for (std::size_t i = 0; i < size; ++i)
        crc = table[(crc ^ data[i]) & 0xFF] ^ (crc >> 8);
    return ~crc;
}

void put16(std::vector<std::uint8_t>& out, std::uint32_t v) {
    out.push_back(static_cast<std::uint8_t>(v));
    out.push_back(static_cast<std::uint8_t>(v >> 8));
}
void put32(std::vector<std::uint8_t>& out, std::uint32_t v) {
    put16(out, v & 0xFFFF);
    put16(out, v >> 16);
}

struct ZipEntry {
    std::string name;
    std::vector<std::uint8_t> data;
    std::uint32_t crc = 0, offset = 0;
};

std::string xmlEscape(const std::string& s) {
    std::string out;
    for (char c : s) {
        switch (c) {
        case '&': out += "&amp;"; break;
        case '<': out += "&lt;"; break;
        case '>': out += "&gt;"; break;
        case '"': out += "&quot;"; break;
        default: out.push_back(c);
        }
    }
    return out;
}

}  // namespace

void savePatches(const std::filesystem::path& path, const std::vector<Patch>& patches) {
    std::vector<const Patch*> sorted;
    for (const Patch& p : patches) {
        if (p.slot < 0 || p.slot > 127 || !validBody(p.body.size()))
            throw std::runtime_error("cannot save patch in slot " + std::to_string(p.slot) + ": bad slot or body size");
        sorted.push_back(&p);
    }
    std::sort(sorted.begin(), sorted.end(), [](const Patch* a, const Patch* b) { return a->slot < b->slot; });

    std::vector<ZipEntry> entries;
    std::string list = "<?xml version=\"1.0\" encoding=\"UTF-8\"?>\r\n\r\n<list>\r\n";
    for (const Patch* p : sorted) {
        char prefix[4];
        std::snprintf(prefix, sizeof prefix, "%02x", p->slot);
        const std::string base = prefix + p->name;
        entries.push_back({base + ".patch", p->body});
        list += "  <patch name=\"" + xmlEscape(base) + "\" id=\"" + std::to_string(p->slot) + "\"/>\r\n";
    }
    list += "</list>\r\n";
    entries.push_back({"list.xml", std::vector<std::uint8_t>(list.begin(), list.end())});

    std::vector<std::uint8_t> out;
    constexpr std::uint32_t kDate = 0x0021;  // 1980-01-01, no time
    for (ZipEntry& e : entries) {
        e.crc = crc32(e.data.data(), e.data.size());
        e.offset = static_cast<std::uint32_t>(out.size());
        put32(out, 0x04034B50);
        put16(out, 10);  // version needed
        put16(out, 0);   // flags
        put16(out, 0);   // method: stored
        put16(out, 0);   // time
        put16(out, kDate);
        put32(out, e.crc);
        put32(out, static_cast<std::uint32_t>(e.data.size()));
        put32(out, static_cast<std::uint32_t>(e.data.size()));
        put16(out, static_cast<std::uint32_t>(e.name.size()));
        put16(out, 0);  // extra length
        out.insert(out.end(), e.name.begin(), e.name.end());
        out.insert(out.end(), e.data.begin(), e.data.end());
    }
    const std::uint32_t directoryOffset = static_cast<std::uint32_t>(out.size());
    for (const ZipEntry& e : entries) {
        put32(out, 0x02014B50);
        put16(out, 10);  // version made by
        put16(out, 10);  // version needed
        put16(out, 0);
        put16(out, 0);
        put16(out, 0);
        put16(out, kDate);
        put32(out, e.crc);
        put32(out, static_cast<std::uint32_t>(e.data.size()));
        put32(out, static_cast<std::uint32_t>(e.data.size()));
        put16(out, static_cast<std::uint32_t>(e.name.size()));
        put16(out, 0);  // extra
        put16(out, 0);  // comment
        put16(out, 0);  // disk
        put16(out, 0);  // internal attributes
        put32(out, 0);  // external attributes
        put32(out, e.offset);
        out.insert(out.end(), e.name.begin(), e.name.end());
    }
    const std::uint32_t directorySize = static_cast<std::uint32_t>(out.size()) - directoryOffset;
    put32(out, 0x06054B50);
    put16(out, 0);
    put16(out, 0);
    put16(out, static_cast<std::uint32_t>(entries.size()));
    put16(out, static_cast<std::uint32_t>(entries.size()));
    put32(out, directorySize);
    put32(out, directoryOffset);
    put16(out, 0);  // comment length

    std::ofstream file(path, std::ios::binary | std::ios::trunc);
    if (!file || !file.write(reinterpret_cast<const char*>(out.data()), static_cast<std::streamsize>(out.size())))
        throw std::runtime_error("cannot write " + path.string());
}

}  // namespace hydra

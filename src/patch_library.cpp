#include "patch_library.h"

#include <algorithm>
#include <cctype>
#include <cstdlib>
#include <fstream>
#include <stdexcept>
#include <system_error>

namespace hydra {

namespace fs = std::filesystem;

namespace {

bool endsWith(std::string s, const std::string& suffix) {
    std::transform(s.begin(), s.end(), s.begin(), [](unsigned char c) { return static_cast<char>(std::tolower(c)); });
    return s.size() >= suffix.size() && s.compare(s.size() - suffix.size(), suffix.size(), suffix) == 0;
}
bool isPatchFile(const fs::path& p) { return endsWith(p.filename().string(), ".hydra") || endsWith(p.filename().string(), ".patch"); }

std::string lower(std::string s) {
    std::transform(s.begin(), s.end(), s.begin(), [](unsigned char c) { return static_cast<char>(std::tolower(c)); });
    return s;
}

// The patch's own name (16 characters at offset 5), as the instrument shows it.
std::string bodyName(const std::vector<std::uint8_t>& body, const std::string& fallback) {
    std::string s;
    for (std::size_t i = 5; i < 21 && i < body.size() && body[i] >= 0x20 && body[i] <= 0x7E; ++i)
        s.push_back(static_cast<char>(body[i]));
    while (!s.empty() && s.back() == ' ')
        s.pop_back();
    return s.empty() ? fallback : s;
}

bool inside(const fs::path& file, const fs::path& source) {
    std::error_code ec;
    if (fs::equivalent(file, source, ec))
        return true;
    const fs::path f = fs::weakly_canonical(file, ec), s = fs::weakly_canonical(source, ec);
    auto fi = f.begin();
    for (auto si = s.begin(); si != s.end(); ++si, ++fi)
        if (fi == f.end() || *fi != *si)
            return false;
    return true;
}

}  // namespace

PatchLibrary::PatchLibrary(fs::path root) : root_(std::move(root)) {
    std::ifstream in(root_ / "sources.txt");
    for (std::string line; std::getline(in, line);)
        if (!line.empty())
            added_.emplace_back(line);
}

fs::path PatchLibrary::defaultRoot() {
    const char* home = std::getenv("HOME");
    return fs::path(home ? home : ".") / "Documents" / "HYDRASCHMERZ";
}

std::vector<fs::path> PatchLibrary::sources() const {
    std::vector<fs::path> all = {ownFolder()};
    all.insert(all.end(), added_.begin(), added_.end());
    return all;
}

void PatchLibrary::saveSources() const {
    std::error_code ec;
    fs::create_directories(root_, ec);
    std::ofstream out(root_ / "sources.txt", std::ios::trunc);
    for (const fs::path& p : added_)
        out << p.string() << '\n';
    if (!out)
        throw std::runtime_error("cannot write " + (root_ / "sources.txt").string());
}

void PatchLibrary::addSource(const fs::path& path) {
    std::error_code ec;
    if (!fs::exists(path, ec))
        throw std::runtime_error("no such file or folder: " + path.string());
    if (fs::is_regular_file(path, ec) && !isPatchFile(path))
        throw std::runtime_error("not a .hydra or .patch file: " + path.string());
    for (const fs::path& s : sources())
        if (fs::equivalent(s, path, ec))
            return;  // already a source
    added_.push_back(path);
    saveSources();
}

void PatchLibrary::removeSource(const fs::path& path) {
    std::error_code ec;
    const auto it = std::remove_if(added_.begin(), added_.end(), [&](const fs::path& p) { return fs::equivalent(p, path, ec) || p == path; });
    if (it == added_.end())
        return;
    added_.erase(it, added_.end());
    saveSources();
}

std::size_t PatchLibrary::rescan() {
    entries_.clear();
    std::error_code ec;
    fs::create_directories(ownFolder(), ec);
    const auto indexFile = [&](const fs::path& file, const std::string& sourceLabel) {
        try {
            for (const Patch& p : loadPatches(file)) {
                Entry e;
                e.name = bodyName(p.body, p.name);
                e.source = sourceLabel;
                e.file = file;
                e.index = endsWith(file.filename().string(), ".hydra") ? p.slot : 0;
                e.category = p.body.size() > 4 ? p.body[4] : 0;
                entries_.push_back(std::move(e));
            }
        } catch (const std::exception&) {
            // not a valid bank or patch: skipped
        }
    };
    for (const fs::path& source : sources()) {
        if (fs::is_regular_file(source, ec)) {
            if (isPatchFile(source))
                indexFile(source, source.filename().string());
        } else if (fs::is_directory(source, ec)) {
            std::vector<fs::path> files;
            for (auto it = fs::recursive_directory_iterator(source, fs::directory_options::skip_permission_denied, ec);
                 it != fs::recursive_directory_iterator(); it.increment(ec))
                if (!ec && it->is_regular_file(ec) && isPatchFile(it->path()))
                    files.push_back(it->path());
            std::sort(files.begin(), files.end());
            for (const fs::path& f : files)
                indexFile(f, f.parent_path() == source ? f.filename().string() : fs::relative(f.parent_path(), source, ec).string() + "/" + f.filename().string());
        }
    }
    return entries_.size();
}

std::vector<std::size_t> PatchLibrary::search(const std::string& text, const fs::path& source) const {
    const std::string needle = lower(text);
    std::vector<std::size_t> found;
    for (std::size_t i = 0; i < entries_.size(); ++i) {
        if (!needle.empty() && lower(entries_[i].name).find(needle) == std::string::npos)
            continue;
        if (!source.empty() && !inside(entries_[i].file, source))
            continue;
        found.push_back(i);
    }
    return found;
}

Patch PatchLibrary::load(const Entry& entry) const {
    for (Patch& p : loadPatches(entry.file)) {
        const int index = endsWith(entry.file.filename().string(), ".hydra") ? p.slot : 0;
        if (index == entry.index) {
            p.slot = 0;
            p.name = entry.name;
            return std::move(p);
        }
    }
    throw std::runtime_error("patch no longer in " + entry.file.string());
}

fs::path PatchLibrary::importFile(const fs::path& file) {
    std::error_code ec;
    if (!fs::is_regular_file(file, ec) || !isPatchFile(file))
        throw std::runtime_error("not a .hydra or .patch file: " + file.string());
    fs::create_directories(ownFolder(), ec);
    fs::path target = ownFolder() / file.filename();
    for (int n = 2; fs::exists(target, ec); ++n)
        target = ownFolder() / (file.stem().string() + " (" + std::to_string(n) + ")" + file.extension().string());
    fs::copy_file(file, target, fs::copy_options::none, ec);
    if (ec)
        throw std::runtime_error("cannot copy " + file.string() + ": " + ec.message());
    return target;
}

void PatchLibrary::exportEntries(const std::vector<Entry>& entries, const fs::path& file) const {
    if (entries.size() > 128)
        throw std::runtime_error("a bank holds at most 128 patches (" + std::to_string(entries.size()) + " selected)");
    std::vector<Patch> patches;
    for (std::size_t i = 0; i < entries.size(); ++i) {
        Patch p = load(entries[i]);
        p.slot = static_cast<int>(i);
        patches.push_back(std::move(p));
    }
    savePatches(file, patches);
}

}  // namespace hydra

#include "pch.h"

#include "core/Config.h"
#include "core/Prefetch.h"

#include <memoryapi.h>

namespace litedock {

namespace {

// Upper bound on files queued per start-up: the icon cache can hold hundreds of entries, and pulling all
// of them would compete with the files the first frame actually needs.
constexpr size_t kMaxPrefetchEntries = 40;

// Name of the list IconLoader writes on shutdown: the cache files the previous session actually read.
// File-time heuristics get the pinned set wrong (those entries are the oldest ones in the directory).
constexpr wchar_t kRecentListName[] = L"icon-recent.txt";

std::vector<std::wstring> ReadRecentList(const std::filesystem::path& file) {
    std::vector<std::wstring> out;
    HANDLE f = CreateFileW(file.c_str(), GENERIC_READ, FILE_SHARE_READ | FILE_SHARE_WRITE, nullptr, OPEN_EXISTING,
                           FILE_ATTRIBUTE_NORMAL, nullptr);
    if (f == INVALID_HANDLE_VALUE) return out;

    LARGE_INTEGER size{};
    if (GetFileSizeEx(f, &size) && size.QuadPart > 0 && size.QuadPart < 64 * 1024) {
        std::wstring buf(static_cast<size_t>(size.QuadPart) / sizeof(wchar_t), L'\0');
        DWORD read = 0;
        if (ReadFile(f, buf.data(), static_cast<DWORD>(buf.size() * sizeof(wchar_t)), &read, nullptr) && read > 0) {
            buf.resize(read / sizeof(wchar_t));
            size_t start = 0;
            while (start < buf.size()) {
                const size_t nl = buf.find(L'\n', start);
                const size_t end = (nl == std::wstring::npos) ? buf.size() : nl;
                std::wstring line = buf.substr(start, end - start);
                if (!line.empty() && line.back() == L'\r') line.pop_back();
                if (!line.empty()) out.push_back(std::move(line));
                if (nl == std::wstring::npos) break;
                start = nl + 1;
            }
        }
    }
    CloseHandle(f);
    return out;
}

struct Mapping {
    HANDLE file = INVALID_HANDLE_VALUE;
    void* view = nullptr;
};

}  // namespace

void PrefetchFiles(const std::vector<std::wstring>& paths) {
    if (paths.empty()) return;

    std::vector<Mapping> mappings;
    std::vector<WIN32_MEMORY_RANGE_ENTRY> ranges;
    mappings.reserve(paths.size());
    ranges.reserve(paths.size());

    for (const auto& path : paths) {
        if (path.empty()) continue;
        HANDLE file = CreateFileW(path.c_str(), GENERIC_READ,
                                  FILE_SHARE_READ | FILE_SHARE_WRITE | FILE_SHARE_DELETE, nullptr, OPEN_EXISTING,
                                  FILE_ATTRIBUTE_NORMAL | FILE_FLAG_SEQUENTIAL_SCAN, nullptr);
        if (file == INVALID_HANDLE_VALUE) continue;

        LARGE_INTEGER size{};
        if (!GetFileSizeEx(file, &size) || size.QuadPart <= 0) {
            CloseHandle(file);
            continue;
        }

        HANDLE mapping = CreateFileMappingW(file, nullptr, PAGE_READONLY, 0, 0, nullptr);
        if (!mapping) {
            CloseHandle(file);
            continue;
        }
        void* view = MapViewOfFile(mapping, FILE_MAP_READ, 0, 0, 0);
        CloseHandle(mapping);
        if (!view) {
            CloseHandle(file);
            continue;
        }

        ranges.push_back(WIN32_MEMORY_RANGE_ENTRY{view, static_cast<SIZE_T>(size.QuadPart)});
        mappings.push_back(Mapping{file, view});
    }

    if (!ranges.empty()) {
        // The pages stay in the standby list after the views are released, so the later reads hit RAM
        // instead of waiting for the disk again.
        PrefetchVirtualMemory(GetCurrentProcess(), ranges.size(), ranges.data(), 0);
    }

    for (auto& m : mappings) {
        if (m.view) UnmapViewOfFile(m.view);
        if (m.file != INVALID_HANDLE_VALUE) CloseHandle(m.file);
    }
}

void PrefetchStartupData() {
    std::vector<std::wstring> paths;
    paths.reserve(kMaxPrefetchEntries + 2);

    if (const std::wstring cfg = ResolveConfigPath(); !cfg.empty()) {
        paths.push_back(cfg);
    }

    const std::wstring cacheDir = ResolveCacheDir();
    if (cacheDir.empty()) {
        PrefetchFiles(paths);
        return;
    }

    const std::filesystem::path cache(cacheDir);
    paths.push_back((cache / L"wallpaper.luma").wstring());

    // The exact files the previous session read. Falls back to the newest directory entries on the very
    // first run, when no list exists yet.
    std::vector<std::wstring> icons = ReadRecentList(cache / kRecentListName);
    if (icons.empty()) {
        std::vector<std::pair<std::filesystem::file_time_type, std::wstring>> found;
        std::error_code ec;
        const std::filesystem::path iconDir = cache / L"iconcache";
        for (std::filesystem::directory_iterator it(iconDir, ec);
             !ec && it != std::filesystem::directory_iterator(); it.increment(ec)) {
            std::error_code fileEc;
            if (!it->is_regular_file(fileEc)) continue;
            found.emplace_back(it->last_write_time(fileEc), it->path().wstring());
        }
        std::sort(found.begin(), found.end(), [](const auto& a, const auto& b) { return a.first > b.first; });
        if (found.size() > 16) found.resize(16);
        for (auto& entry : found) icons.push_back(std::move(entry.second));
    }
    if (icons.size() > kMaxPrefetchEntries) icons.resize(kMaxPrefetchEntries);
    for (auto& icon : icons) paths.push_back(std::move(icon));

    PrefetchFiles(paths);
}

}  // namespace litedock

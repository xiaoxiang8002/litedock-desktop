#pragma once

#include <string>
#include <vector>

namespace litedock {

enum class AppCategory {
    All = 0,
    Office = 1,
    Social = 2,
    Media = 3,
    DevTools = 4,
    Games = 5,
    Other = 6,
};

struct InstalledApp {
    std::wstring name;
    std::wstring parsingName;  // Relative parsing name under shell:AppsFolder, or .lnk/.exe path
    std::wstring targetPath;   // Resolved exe path if Win32 shortcut, else AppsFolder URI
    std::wstring lowerName;
    AppCategory category = AppCategory::Other;
    wchar_t initial = L'#';
    bool isPrimary = true;
    bool isFolder = false;
    std::vector<InstalledApp> children;
};

wchar_t ComputeAppInitial(const std::wstring& name);
bool IsPrimaryUserApp(const std::wstring& name, const std::wstring& targetPath, const std::wstring& parsingName);
bool IsFolderJunkShortcut(const std::wstring& name, const std::wstring& targetPath);
size_t SelectPrimaryChildIndex(const std::wstring& folderName, const std::vector<InstalledApp>& children);
AppCategory ClassifyApp(const std::wstring& name, const std::wstring& targetPath, const std::wstring& parsingName);

std::vector<InstalledApp> EnumerateInstalledApps();

// Snapshot of the last enumeration, kept next to the icon cache. Reading it costs a few milliseconds, so
// the all-apps grid can be filled on the very first click after logon instead of walking the Start Menu
// (~0.7 s) or showing an empty panel. The background enumeration still runs and replaces it.
bool LoadCachedInstalledApps(std::vector<InstalledApp>& out);
void SaveCachedInstalledApps(const std::vector<InstalledApp>& apps);

}  // namespace litedock

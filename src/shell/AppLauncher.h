#pragma once

#include "core/Config.h"

#include <optional>
#include <string>

namespace litedock {

bool LaunchApp(const std::wstring& path, const std::wstring& args = L"");
bool LaunchShellApp(const std::wstring& parsingName);
// Shell items can hand out paths relative to a known folder ("{6D809377-...}\App\App.exe"), which no
// launcher can open. Expands the GUID prefix into a real path; anything else is returned unchanged.
std::wstring ExpandKnownFolderPath(const std::wstring& raw);
bool IsProtectedSystemApp(const std::wstring& displayName, const std::wstring& targetPath,
                          const std::wstring& parsingName);
bool CanUninstallApp(const std::wstring& displayName, const std::wstring& targetPath,
                     const std::wstring& parsingName);
bool UninstallApp(HWND ownerHwnd, const std::wstring& displayName, const std::wstring& targetPath,
                  const std::wstring& parsingName);
std::optional<PinnedApp> ResolveDroppedFile(const std::wstring& filePath);
void OpenFileLocation(const std::wstring& path);

bool GetAutoStartEnabled();
bool SetAutoStartEnabled(bool enable);
// Keeps the Run entry pointing at the executable that is actually running. A stale path starts an old copy
// (or nothing) at login while the settings page still says "start at login".
void SyncAutoStartPathIfEnabled();

}  // namespace litedock

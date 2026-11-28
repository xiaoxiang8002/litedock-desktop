#pragma once

#include <string>

namespace litedock {

// LiteDock is started by a scheduled task rather than by the Run key. Task Scheduler fires a logon
// trigger the moment the logon session exists, in parallel with explorer.exe; the Run key is only
// handled by explorer once the shell has finished coming up, which on a cold boot is tens of seconds
// later and is the reason the dock used to appear long after the desktop.
inline constexpr wchar_t kStartupTaskName[] = L"LiteDock";

// True when the logon task exists in the root task folder.
bool IsStartupTaskInstalled();

// Creates or replaces the logon task for this executable. Returns false when Task Scheduler refuses
// (hardened policy, no task folder write access).
bool InstallStartupTask(const std::wstring& exePath);

bool RemoveStartupTask();

// Executable the installed task points at; empty when the task is missing or unreadable.
std::wstring QueryStartupTaskPath();

}  // namespace litedock

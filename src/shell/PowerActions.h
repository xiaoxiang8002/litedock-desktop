#pragma once

#include <windows.h>

namespace litedock {

// Session-ending actions shared by the top bar and the All Apps panel.
enum class PowerAction {
    None = 0,
    Sleep,     // S3/S0ix suspend; needs SeShutdownPrivilege for a non-admin token
    Lock,      // LockWorkStation(), same as Win+L
    Restart,   // ExitWindowsEx(EWX_REBOOT); asks for confirmation first
    Shutdown,  // ExitWindowsEx(EWX_POWEROFF); asks for confirmation first
};

// Enables SeShutdownPrivilege on the current process token. Required by SetSuspendState and ExitWindowsEx.
// Safe to call repeatedly; returns false when the token cannot be adjusted (restricted user, policy).
bool EnableShutdownPrivilege();

// Runs `action`. Restart and Shutdown show a modal confirmation owned by `ownerHwnd` first, and Sleep reports
// a failure with a message box instead of failing silently.
// Returns true when the request reached the OS (or when the user cancelled the confirmation).
bool ExecutePowerAction(PowerAction action, HWND ownerHwnd);

}  // namespace litedock

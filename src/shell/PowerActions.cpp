#include "pch.h"

#include "core/Log.h"
#include "shell/PowerActions.h"

#include <powrprof.h>

namespace litedock {

bool EnableShutdownPrivilege() {
    HANDLE token = nullptr;
    if (!OpenProcessToken(GetCurrentProcess(), TOKEN_ADJUST_PRIVILEGES | TOKEN_QUERY, &token)) {
        LD_LOG(L"EnableShutdownPrivilege: OpenProcessToken failed (%lu)", GetLastError());
        return false;
    }

    LUID luid{};
    bool ok = false;
    if (LookupPrivilegeValueW(nullptr, SE_SHUTDOWN_NAME, &luid)) {
        TOKEN_PRIVILEGES tp{};
        tp.PrivilegeCount = 1;
        tp.Privileges[0].Luid = luid;
        tp.Privileges[0].Attributes = SE_PRIVILEGE_ENABLED;
        // AdjustTokenPrivileges reports success even when it enabled nothing, so GetLastError decides.
        SetLastError(ERROR_SUCCESS);
        if (AdjustTokenPrivileges(token, FALSE, &tp, 0, nullptr, nullptr)) {
            ok = (GetLastError() == ERROR_SUCCESS);
        }
    }
    CloseHandle(token);

    if (!ok) {
        LD_LOG(L"EnableShutdownPrivilege: unavailable (err=%lu)", GetLastError());
    }
    return ok;
}

namespace {

constexpr UINT kShutdownReason = SHTDN_REASON_MAJOR_OPERATINGSYSTEM | SHTDN_REASON_MINOR_OTHER |
                                 SHTDN_REASON_FLAG_PLANNED;

bool ConfirmPowerOff(HWND owner, PowerAction action) {
    const bool restart = (action == PowerAction::Restart);
    const wchar_t* text = restart ? L"确定要立即重新启动电脑吗？\n未保存的内容可能丢失。"
                                  : L"确定要立即关闭电脑吗？\n未保存的内容可能丢失。";
    return MessageBoxW(owner, text, L"LiteDock 电源确认",
                       MB_YESNO | (restart ? MB_ICONQUESTION : MB_ICONWARNING) | MB_DEFBUTTON2) == IDYES;
}

void ShowActionFailed(HWND owner, PowerAction action) {
    const wchar_t* what = L"操作";
    switch (action) {
        case PowerAction::Sleep: what = L"睡眠"; break;
        case PowerAction::Lock: what = L"锁屏"; break;
        case PowerAction::Restart: what = L"重新启动"; break;
        case PowerAction::Shutdown: what = L"关机"; break;
        default: break;
    }
    const std::wstring msg = std::wstring(what) + L"失败。请检查系统电源策略或当前账户权限。";
    MessageBoxW(owner, msg.c_str(), L"LiteDock", MB_OK | MB_ICONERROR);
}

}  // namespace

bool ExecutePowerAction(PowerAction action, HWND ownerHwnd) {
    switch (action) {
        case PowerAction::Lock: {
            if (!LockWorkStation()) {
                LD_LOG(L"LockWorkStation failed (%lu)", GetLastError());
                ShowActionFailed(ownerHwnd, action);
                return false;
            }
            return true;
        }

        case PowerAction::Sleep: {
            EnableShutdownPrivilege();
            if (!SetSuspendState(FALSE, FALSE, FALSE)) {
                LD_LOG(L"SetSuspendState failed (%lu)", GetLastError());
                ShowActionFailed(ownerHwnd, action);
                return false;
            }
            return true;
        }

        case PowerAction::Restart:
        case PowerAction::Shutdown: {
            if (!ConfirmPowerOff(ownerHwnd, action)) return true;

            const bool restart = (action == PowerAction::Restart);
            EnableShutdownPrivilege();
            const UINT flags = (restart ? EWX_REBOOT : EWX_POWEROFF) | EWX_FORCEIFHUNG;
            if (ExitWindowsEx(flags, kShutdownReason)) return true;

            const DWORD err = GetLastError();
            LD_LOG(L"ExitWindowsEx(0x%X) failed (%lu); falling back to shutdown.exe", flags, err);
            // ExitWindowsEx can be blocked by policy or by a token that cannot take the privilege; the
            // command-line tool goes through the same checks but succeeds more often on locked-down boxes.
            const wchar_t* args = restart ? L"/r /t 0" : L"/s /t 0";
            HINSTANCE res = ShellExecuteW(nullptr, L"open", L"shutdown.exe", args, nullptr, SW_HIDE);
            if (reinterpret_cast<INT_PTR>(res) <= 32) {
                LD_LOG(L"shutdown.exe fallback failed (%lld)", static_cast<long long>(reinterpret_cast<INT_PTR>(res)));
                ShowActionFailed(ownerHwnd, action);
                return false;
            }
            return true;
        }

        default:
            return false;
    }
}

}  // namespace litedock

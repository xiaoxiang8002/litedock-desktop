#pragma once

namespace litedock {

class TaskbarManager {
public:
    ~TaskbarManager();

    void Initialize(HINSTANCE hInst);
    void SetMonitor(HMONITOR monitor);
    void SetEdgeGuardBelow(HWND hwnd);

    void HideSystemTaskbars(bool deferWatchdog = false);
    void RestoreSystemTaskbars();
    // Started after the first frame instead of inside HideSystemTaskbars: CreateProcessW of the watchdog
    // was one of the slowest steps at logon (image scan) and it sat right in front of the first paint.
    void EnsureExternalWatchdog();
    void SetFullscreenPaused(bool paused);
    void HandleTaskbarCreated();

    bool IsHiddenByUs() const noexcept { return m_hiddenByUs; }

    static void EmergencyRestore(UINT savedAutoHideState);
    static int RunWatchdogMode(DWORD parentPid, UINT savedState, const std::wstring& cancelEventName);

private:
    void InstallWinEventWatchdog();
    void UninstallWinEventWatchdog();
    void SpawnExternalWatchdog();
    void StopExternalWatchdog();
    void UpdateEdgeGuard();

    static void CALLBACK WinEventProc(HWINEVENTHOOK, DWORD event, HWND hwnd, LONG idObject,
                                      LONG idChild, DWORD, DWORD);
    static LRESULT CALLBACK EdgeGuardProc(HWND hwnd, UINT msg, WPARAM wParam, LPARAM lParam);

    HINSTANCE m_hInst = nullptr;
    HMONITOR m_monitor = nullptr;
    HWND m_edgeGuardHwnd = nullptr;
    HWND m_belowHwnd = nullptr;
    HWINEVENTHOOK m_winEventHook = nullptr;
    HANDLE m_watchdogCancelEvent = nullptr;
    HANDLE m_watchdogProcess = nullptr;
    UINT m_savedAutoHideState = 0;
    bool m_hasSavedState = false;
    bool m_hiddenByUs = false;
    bool m_fullscreenPaused = false;
};

}  // namespace litedock

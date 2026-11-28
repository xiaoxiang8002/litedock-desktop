#include "pch.h"

#include "core/Log.h"
#include "shell/TaskbarManager.h"

namespace litedock {

namespace {

constexpr wchar_t kEdgeGuardClass[] = L"LiteDockEdgeGuard";

std::atomic<bool> g_taskbarHidden{false};
std::atomic<bool> g_savedValid{false};
std::atomic<UINT> g_savedState{0};

bool IsTaskbarClass(HWND hwnd) {
    if (!hwnd) return false;
    wchar_t cls[64]{};
    if (GetClassNameW(hwnd, cls, ARRAYSIZE(cls)) == 0) return false;
    return wcscmp(cls, L"Shell_TrayWnd") == 0 || wcscmp(cls, L"Shell_SecondaryTrayWnd") == 0;
}

void SuppressTaskbarWindow(HWND hwnd) {
    if (!hwnd || !IsWindow(hwnd)) return;
    EnableWindow(hwnd, FALSE);
    ShowWindow(hwnd, SW_HIDE);
    SetWindowPos(hwnd, HWND_BOTTOM, 0, 0, 0, 0,
                 SWP_NOMOVE | SWP_NOSIZE | SWP_NOACTIVATE | SWP_HIDEWINDOW);
}

void RestoreTaskbarWindow(HWND hwnd) {
    if (!hwnd || !IsWindow(hwnd)) return;
    EnableWindow(hwnd, TRUE);
    ShowWindow(hwnd, SW_SHOW);
    SetWindowPos(hwnd, HWND_TOPMOST, 0, 0, 0, 0,
                 SWP_NOMOVE | SWP_NOSIZE | SWP_NOACTIVATE | SWP_SHOWWINDOW);
}

void ApplyExplorerAutoHide(bool hide, UINT& outSaved, bool& outHasSaved) {
    HWND primary = FindWindowW(L"Shell_TrayWnd", nullptr);
    if (!primary) return;

    APPBARDATA abd{};
    abd.cbSize = sizeof(abd);
    abd.hWnd = primary;

    if (hide) {
        if (!outHasSaved) {
            outSaved = static_cast<UINT>(SHAppBarMessage(ABM_GETSTATE, &abd));
            outHasSaved = true;
            g_savedState.store(outSaved);
            g_savedValid.store(true);
        }
        abd.lParam = ABS_AUTOHIDE;
        SHAppBarMessage(ABM_SETSTATE, &abd);
    } else {
        // Put the user's own setting back instead of clearing it: forcing auto-hide off changed the
        // taskbar behaviour of everyone who had it on before LiteDock ever started.
        abd.lParam = outHasSaved ? (outSaved & (ABS_AUTOHIDE | ABS_ALWAYSONTOP)) : 0;
        SHAppBarMessage(ABM_SETSTATE, &abd);
        outHasSaved = false;
        g_savedValid.store(false);
    }
}

void SetAllSystemTaskbarsVisible(bool visible) {
    if (HWND primary = FindWindowW(L"Shell_TrayWnd", nullptr)) {
        if (visible) RestoreTaskbarWindow(primary);
        else SuppressTaskbarWindow(primary);
    }
    HWND sec = nullptr;
    while ((sec = FindWindowExW(nullptr, sec, L"Shell_SecondaryTrayWnd", nullptr)) != nullptr) {
        if (visible) RestoreTaskbarWindow(sec);
        else SuppressTaskbarWindow(sec);
    }
}

}  // namespace

TaskbarManager::~TaskbarManager() {
    RestoreSystemTaskbars();
    if (m_edgeGuardHwnd) {
        DestroyWindow(m_edgeGuardHwnd);
        m_edgeGuardHwnd = nullptr;
    }
}

void TaskbarManager::Initialize(HINSTANCE hInst) {
    m_hInst = hInst;
    if (m_edgeGuardHwnd || !hInst) return;

    WNDCLASSEXW wc{};
    wc.cbSize = sizeof(wc);
    wc.hInstance = hInst;
    wc.hCursor = LoadCursorW(nullptr, IDC_ARROW);
    wc.lpfnWndProc = &TaskbarManager::EdgeGuardProc;
    wc.lpszClassName = kEdgeGuardClass;
    RegisterClassExW(&wc);

    m_edgeGuardHwnd = CreateWindowExW(
        WS_EX_NOREDIRECTIONBITMAP | WS_EX_TOOLWINDOW | WS_EX_TOPMOST | WS_EX_NOACTIVATE,
        kEdgeGuardClass, L"LiteDockEdgeGuard", WS_POPUP, 0, 0, 100, 2, nullptr, nullptr, hInst, nullptr);
}

void TaskbarManager::SetMonitor(HMONITOR monitor) {
    m_monitor = monitor;
    UpdateEdgeGuard();
}

void TaskbarManager::SetEdgeGuardBelow(HWND hwnd) {
    m_belowHwnd = hwnd;
    UpdateEdgeGuard();
}

void TaskbarManager::HideSystemTaskbars(bool deferWatchdog) {
    if (m_hiddenByUs) {
        SetAllSystemTaskbarsVisible(false);
        UpdateEdgeGuard();
        if (!deferWatchdog) EnsureExternalWatchdog();
        return;
    }

    ApplyExplorerAutoHide(true, m_savedAutoHideState, m_hasSavedState);
    g_taskbarHidden.store(true);
    SetAllSystemTaskbarsVisible(false);
    m_hiddenByUs = true;

    InstallWinEventWatchdog();
    if (!deferWatchdog) EnsureExternalWatchdog();
    UpdateEdgeGuard();
    LD_LOG(L"System taskbars hidden (savedState=%u)", m_savedAutoHideState);
}

void TaskbarManager::EnsureExternalWatchdog() {
    if (!m_hiddenByUs) return;
    if (m_watchdogProcess || m_watchdogCancelEvent) return;
    SpawnExternalWatchdog();
}

void TaskbarManager::RestoreSystemTaskbars() {
    UninstallWinEventWatchdog();
    StopExternalWatchdog();

    g_taskbarHidden.store(false);
    ApplyExplorerAutoHide(false, m_savedAutoHideState, m_hasSavedState);
    SetAllSystemTaskbarsVisible(true);
    m_hiddenByUs = false;
    UpdateEdgeGuard();
    LD_LOG(L"System taskbars restored");
}

void TaskbarManager::SetFullscreenPaused(bool paused) {
    if (m_fullscreenPaused == paused) return;
    m_fullscreenPaused = paused;
    UpdateEdgeGuard();
}

void TaskbarManager::HandleTaskbarCreated() {
    if (!m_hiddenByUs) return;
    ApplyExplorerAutoHide(true, m_savedAutoHideState, m_hasSavedState);
    SetAllSystemTaskbarsVisible(false);
    UpdateEdgeGuard();
}

void TaskbarManager::EmergencyRestore(UINT savedAutoHideState) {
    g_taskbarHidden.store(false);
    if (HWND primary = FindWindowW(L"Shell_TrayWnd", nullptr)) {
        APPBARDATA abd{};
        abd.cbSize = sizeof(abd);
        abd.hWnd = primary;
        // The watchdog carries the state it saved before hiding; the crash handler has none and falls
        // back to the process-wide copy. Either way the user's own auto-hide setting survives.
        const UINT source = savedAutoHideState != 0
                                ? savedAutoHideState
                                : (g_savedValid.load() ? g_savedState.load() : 0U);
        abd.lParam = source & (ABS_AUTOHIDE | ABS_ALWAYSONTOP);
        SHAppBarMessage(ABM_SETSTATE, &abd);
    }
    SetAllSystemTaskbarsVisible(true);
}

void TaskbarManager::InstallWinEventWatchdog() {
    if (m_winEventHook) return;
    m_winEventHook = SetWinEventHook(EVENT_OBJECT_SHOW, EVENT_OBJECT_LOCATIONCHANGE, nullptr,
                                     &TaskbarManager::WinEventProc, 0, 0,
                                     WINEVENT_OUTOFCONTEXT | WINEVENT_SKIPOWNPROCESS);
}

void TaskbarManager::UninstallWinEventWatchdog() {
    if (m_winEventHook) {
        UnhookWinEvent(m_winEventHook);
        m_winEventHook = nullptr;
    }
}

void CALLBACK TaskbarManager::WinEventProc(HWINEVENTHOOK, DWORD event, HWND hwnd, LONG idObject,
                                           LONG idChild, DWORD, DWORD) {
    if (!g_taskbarHidden.load() || !hwnd) return;
    if (idObject != OBJID_WINDOW || idChild != CHILDID_SELF) return;
    if (event != EVENT_OBJECT_SHOW && event != EVENT_OBJECT_LOCATIONCHANGE) return;
    if (IsTaskbarClass(hwnd)) {
        SuppressTaskbarWindow(hwnd);
    }
}

LRESULT CALLBACK TaskbarManager::EdgeGuardProc(HWND hwnd, UINT msg, WPARAM wParam, LPARAM lParam) {
    if (msg == WM_MOUSEACTIVATE) return MA_NOACTIVATE;
    if (msg == WM_MOUSEMOVE || msg == WM_LBUTTONDOWN || msg == WM_LBUTTONUP || msg == WM_RBUTTONUP) return 0;
    return DefWindowProcW(hwnd, msg, wParam, lParam);
}

void TaskbarManager::UpdateEdgeGuard() {
    if (!m_edgeGuardHwnd) return;
    if (!m_hiddenByUs || m_fullscreenPaused) {
        ShowWindow(m_edgeGuardHwnd, SW_HIDE);
        return;
    }
    HMONITOR mon = m_monitor ? m_monitor : MonitorFromPoint(POINT{0, 0}, MONITOR_DEFAULTTOPRIMARY);
    MONITORINFO mi{sizeof(mi)};
    if (!GetMonitorInfoW(mon, &mi)) return;

    const int x = mi.rcMonitor.left;
    const int w = mi.rcMonitor.right - mi.rcMonitor.left;
    const int y = mi.rcMonitor.bottom - 2;
    HWND insertAfter = (m_belowHwnd && IsWindow(m_belowHwnd)) ? m_belowHwnd : HWND_TOPMOST;
    SetWindowPos(m_edgeGuardHwnd, insertAfter, x, y, w, 2, SWP_NOACTIVATE | SWP_SHOWWINDOW);
}

void TaskbarManager::SpawnExternalWatchdog() {
    StopExternalWatchdog();

    wchar_t eventName[128]{};
    const DWORD pid = GetCurrentProcessId();
    swprintf_s(eventName, L"Local\\LiteDock_WatchdogCancel_%lu", static_cast<unsigned long>(pid));
    m_watchdogCancelEvent = CreateEventW(nullptr, TRUE, FALSE, eventName);
    if (!m_watchdogCancelEvent) return;

    wchar_t exePath[MAX_PATH]{};
    GetModuleFileNameW(nullptr, exePath, MAX_PATH);

    wchar_t cmdLine[MAX_PATH * 2]{};
    swprintf_s(cmdLine, L"\"%s\" --watchdog %lu 0 %s", exePath, static_cast<unsigned long>(pid), eventName);

    STARTUPINFOW si{};
    si.cb = sizeof(si);
    PROCESS_INFORMATION pi{};
    if (CreateProcessW(exePath, cmdLine, nullptr, nullptr, FALSE, CREATE_NO_WINDOW, nullptr, nullptr, &si, &pi)) {
        CloseHandle(pi.hThread);
        m_watchdogProcess = pi.hProcess;
    }
}

void TaskbarManager::StopExternalWatchdog() {
    if (m_watchdogCancelEvent) {
        SetEvent(m_watchdogCancelEvent);
        CloseHandle(m_watchdogCancelEvent);
        m_watchdogCancelEvent = nullptr;
    }
    if (m_watchdogProcess) {
        WaitForSingleObject(m_watchdogProcess, 400);
        CloseHandle(m_watchdogProcess);
        m_watchdogProcess = nullptr;
    }
}

int TaskbarManager::RunWatchdogMode(DWORD parentPid, UINT savedState, const std::wstring& cancelEventName) {
    HANDLE hParent = OpenProcess(SYNCHRONIZE, FALSE, parentPid);
    HANDLE hCancel = OpenEventW(SYNCHRONIZE, FALSE, cancelEventName.c_str());

    if (!hParent) {
        // The parent is already gone: without this the hidden taskbar would stay hidden behind a dead
        // app, with nothing left alive to bring it back.
        EmergencyRestore(savedState);
        if (hCancel) CloseHandle(hCancel);
        return 0;
    }

    HANDLE handles[2] = {hParent, hCancel};
    const DWORD count = hCancel ? 2u : 1u;
    SetProcessWorkingSetSize(GetCurrentProcess(), static_cast<SIZE_T>(-1), static_cast<SIZE_T>(-1));
    const DWORD wait = WaitForMultipleObjects(count, handles, FALSE, INFINITE);

    if (wait == WAIT_OBJECT_0) {
        // Parent exited without signaling cancel event -> crash or forced termination: restore taskbar!
        EmergencyRestore(savedState);
    }

    if (hCancel) CloseHandle(hCancel);
    CloseHandle(hParent);
    return 0;
}

}  // namespace litedock

#include "pch.h"

#include "core/Log.h"
#include "core/Log.h"
#include "dock/DockWindow.h"
#include "shell/StartupTask.h"
#include "shell/TaskbarManager.h"

#include <shellapi.h>

namespace {

LONG WINAPI CrashRestoreFilter(EXCEPTION_POINTERS* info) {
    // Leave a trace first: an exception that ends here is otherwise invisible (no WER report, no dump).
    litedock::WriteCrashReport(info);
    litedock::TaskbarManager::EmergencyRestore(0);
    return EXCEPTION_EXECUTE_HANDLER;
}

}  // namespace

int WINAPI wWinMain(HINSTANCE hInstance, HINSTANCE, LPWSTR, int) {
    int argc = 0;
    LPWSTR* argv = CommandLineToArgvW(GetCommandLineW(), &argc);

    bool keepTaskbar = false;
    bool debugLog = false;
    bool installStartup = false;
    bool uninstallStartup = false;
    UINT testAllAppsDelay = 0;
    for (int i = 1; i < argc; ++i) {
        if (wcscmp(argv[i], L"--watchdog") == 0 && i + 3 < argc) {
            const DWORD pid = static_cast<DWORD>(_wtoi(argv[i + 1]));
            const UINT savedState = static_cast<UINT>(_wtoi(argv[i + 2]));
            const std::wstring cancelEvent = argv[i + 3];
            LocalFree(argv);
            return litedock::TaskbarManager::RunWatchdogMode(pid, savedState, cancelEvent);
        }
        if (wcscmp(argv[i], L"--restore-taskbar") == 0) {
            LocalFree(argv);
            litedock::TaskbarManager::EmergencyRestore(0);
            return 0;
        }
        if (wcscmp(argv[i], L"--keep-taskbar") == 0) {
            keepTaskbar = true;
        } else if (wcscmp(argv[i], L"--debug-log") == 0) {
            debugLog = true;
        } else if (wcscmp(argv[i], L"--install-startup") == 0) {
            installStartup = true;
        } else if (wcscmp(argv[i], L"--uninstall-startup") == 0) {
            uninstallStartup = true;
        } else if (wcscmp(argv[i], L"--test-allapps") == 0 && i + 1 < argc) {
            testAllAppsDelay = static_cast<UINT>(_wtoi(argv[++i]));
        }
    }
    if (argv) LocalFree(argv);

    // Anything started within the first minutes after boot is a logon start: log its phases. That window
    // is the only one where start-up timing matters, and a --debug-log restart is not something to ask of
    // a machine that just came up.
    if (!debugLog && GetTickCount64() < 5ULL * 60 * 1000) {
        debugLog = true;
    }

    HANDLE hMutex = CreateMutexW(nullptr, TRUE, L"Local\\LiteDock_SingleInstance");
    if (hMutex && GetLastError() == ERROR_ALREADY_EXISTS) {
        CloseHandle(hMutex);
        return 0;
    }

    litedock::InitLogging(debugLog);

    // Standalone entry points for the start-up registration: they let the logon task be created or
    // repaired from a shell without going through the settings UI.
    if (installStartup || uninstallStartup) {
        // The Task Scheduler is a COM service; this branch runs before the normal OleInitialize below.
        const HRESULT hrCom = CoInitializeEx(nullptr, COINIT_APARTMENTTHREADED);
        wchar_t exePath[MAX_PATH]{};
        GetModuleFileNameW(nullptr, exePath, MAX_PATH);
        const bool ok = installStartup ? litedock::InstallStartupTask(exePath) : litedock::RemoveStartupTask();
        LD_LOG(L"startup task %s: %s (com=0x%08X)", installStartup ? L"install" : L"remove", ok ? L"ok" : L"failed",
               static_cast<unsigned>(hrCom));
        if (SUCCEEDED(hrCom)) CoUninitialize();
        return ok ? 0 : 2;
    }

    SetUnhandledExceptionFilter(CrashRestoreFilter);

    // Outrun the other launch items while the dock is coming up. The class is dropped by DockWindow once
    // the first frames are on screen, so the rest of the logon burst is not starved for long.
    SetPriorityClass(GetCurrentProcess(), HIGH_PRIORITY_CLASS);
    {
        // Windows 11 parks background processes on the efficient cores; a shell replacement must not be
        // one of them while it is establishing its windows.
        PROCESS_POWER_THROTTLING_STATE throttling{};
        throttling.Version = PROCESS_POWER_THROTTLING_CURRENT_VERSION;
        throttling.ControlMask = PROCESS_POWER_THROTTLING_EXECUTION_SPEED;
        throttling.StateMask = 0;
        SetProcessInformation(GetCurrentProcess(), ProcessPowerThrottling, &throttling, sizeof(throttling));
    }

    INITCOMMONCONTROLSEX icc{sizeof(icc), ICC_BAR_CLASSES | ICC_STANDARD_CLASSES};
    InitCommonControlsEx(&icc);

    if (FAILED(OleInitialize(nullptr))) {
        if (hMutex) CloseHandle(hMutex);
        return 1;
    }

    int exitCode = 0;
    {
        litedock::DockWindow dock;
        if (!dock.Initialize(hInstance, keepTaskbar)) {
            LD_LOG(L"LiteDock initialization failed");
            exitCode = 1;
        } else {
            dock.ScheduleTestAllApps(testAllAppsDelay);
            LARGE_INTEGER freq{}, prev{}, now{};
            QueryPerformanceFrequency(&freq);
            QueryPerformanceCounter(&prev);

            MSG msg{};
            bool running = true;
            bool wasAnimating = dock.IsAnimating();
            if (!wasAnimating) {
                dock.OnAnimationSettled();
            }
            while (running) {
                if (dock.IsAnimating()) {
                    wasAnimating = true;
                    while (PeekMessageW(&msg, nullptr, 0, 0, PM_REMOVE)) {
                        if (msg.message == WM_QUIT) {
                            running = false;
                            break;
                        }
                        TranslateMessage(&msg);
                        DispatchMessageW(&msg);
                    }
                    if (!running) break;

                    QueryPerformanceCounter(&now);
                    const float dt = static_cast<float>(now.QuadPart - prev.QuadPart) /
                                     static_cast<float>(freq.QuadPart);
                    prev = now;
                    dock.StepAnimation(dt);
                    if (!dock.IsAnimating()) {
                        wasAnimating = false;
                        dock.OnAnimationSettled();
                    }
                    DwmFlush();
                } else {
                    if (wasAnimating) {
                        wasAnimating = false;
                        dock.OnAnimationSettled();
                    }
                    const BOOL ret = GetMessageW(&msg, nullptr, 0, 0);
                    if (ret <= 0) {
                        LD_LOG(L"exit: message loop ended (ret=%d, msg=0x%04X)", static_cast<int>(ret),
                               ret == 0 ? msg.message : 0u);
                        running = false;
                        break;
                    }
                    TranslateMessage(&msg);
                    DispatchMessageW(&msg);
                    while (PeekMessageW(&msg, nullptr, 0, 0, PM_REMOVE)) {
                        if (msg.message == WM_QUIT) {
                            running = false;
                            break;
                        }
                        TranslateMessage(&msg);
                        DispatchMessageW(&msg);
                    }
                    QueryPerformanceCounter(&prev);
                    if (running && dock.IsAnimating()) {
                        wasAnimating = true;
                        dock.StepAnimation(1.0f / 120.0f);
                        if (!dock.IsAnimating()) {
                            wasAnimating = false;
                            dock.OnAnimationSettled();
                        }
                    }
                }
            }
            dock.Shutdown();
        }
    }

    OleUninitialize();
    if (hMutex) CloseHandle(hMutex);
    return exitCode;
}

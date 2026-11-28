#pragma once

#include "dock/DockModel.h"

#include <functional>
#include <vector>

namespace litedock {

class WindowTracker {
public:
    ~WindowTracker();

    void Initialize(HWND listenerHwnd, std::vector<HWND> ignoredHwnds);
    void Shutdown();

    std::vector<WindowGroup> CollectGroups() const;

    static bool ActivateOrToggleGroup(const std::vector<HWND>& windows);
    static void CloseWindows(const std::vector<HWND>& windows);
    static bool IsForegroundFullscreen(HMONITOR monitor);
    static bool IsForegroundFullscreenOrMaximized(HMONITOR monitor);
    static std::wstring GetWindowTitle(HWND hwnd);

private:
    bool IsTaskbarEligible(HWND hwnd) const;
    static std::wstring QueryExePath(HWND hwnd);
    static std::wstring QueryAppUserModelId(HWND hwnd);

    HWND m_listenerHwnd = nullptr;
    std::vector<HWND> m_ignoredHwnds;
    HWINEVENTHOOK m_fgHook = nullptr;
    HWINEVENTHOOK m_objHook = nullptr;
    HWINEVENTHOOK m_minHook = nullptr;
};

}  // namespace litedock

#include "pch.h"

#include "core/Log.h"
#include "shell/WindowTracker.h"

namespace litedock {

namespace {

constexpr UINT WM_LITEDOCK_WIN_EVENT = WM_APP + 42;
HWND g_notifyTarget = nullptr;

void CALLBACK TrackerWinEventProc(HWINEVENTHOOK, DWORD, HWND, LONG idObject, LONG idChild, DWORD, DWORD) {
    if (!g_notifyTarget) return;
    if (idObject != OBJID_WINDOW && idObject != OBJID_CURSOR) {
        if (idObject != 0) return;
    }
    if (idChild != CHILDID_SELF && idObject == OBJID_WINDOW) return;
    PostMessageW(g_notifyTarget, WM_LITEDOCK_WIN_EVENT, 0, 0);
}

bool IsIgnoredSystemClass(HWND hwnd) {
    wchar_t cls[64]{};
    if (GetClassNameW(hwnd, cls, ARRAYSIZE(cls)) == 0) return true;
    return wcscmp(cls, L"Shell_TrayWnd") == 0 || wcscmp(cls, L"Shell_SecondaryTrayWnd") == 0 ||
           wcscmp(cls, L"Progman") == 0 || wcscmp(cls, L"WorkerW") == 0 ||
           wcscmp(cls, L"Windows.UI.Core.CoreWindow") == 0;
}

bool IsIgnoredHelperProcess(const std::wstring& exeLower) {
    const size_t pos = exeLower.find_last_of(L"\\/");
    const std::wstring_view fn = (pos == std::wstring::npos) ? std::wstring_view(exeLower)
                                                             : std::wstring_view(exeLower).substr(pos + 1);
    static constexpr const wchar_t* kHelpers[] = {
        L"textinputhost.exe",        L"searchhost.exe",           L"searchapp.exe",
        L"startmenuexperiencehost.exe", L"shellexperiencehost.exe", L"lockapp.exe",
        L"systemsettingsbroker.exe", L"runtimebroker.exe",        L"widgets.exe",
        L"widgetservice.exe",        L"gamebar.exe",              L"nvidiaoverlay.exe",
        L"nvdisplay.container.exe",  L"conhost.exe",              L"openconsole.exe",
        L"dllhost.exe",              L"sihost.exe",               L"ctfmon.exe",
        L"dwm.exe",                  L"smartscreen.exe",          L"securityhealthsystray.exe",
        L"useroobebroker.exe",       L"screenclippinghost.exe",   L"shellhost.exe",
        L"crossdeviceresume.exe",    L"phoneexperiencehost.exe",  L"backgroundtaskhost.exe",
    };
    for (const wchar_t* h : kHelpers) {
        if (fn == h) return true;
    }
    return false;
}

std::wstring FileNameNoExt(const std::wstring& path) {
    std::filesystem::path p(path);
    std::wstring stem = p.stem().wstring();
    return stem.empty() ? L"App" : stem;
}

}  // namespace

WindowTracker::~WindowTracker() {
    Shutdown();
}

void WindowTracker::Initialize(HWND listenerHwnd, std::vector<HWND> ignoredHwnds) {
    m_listenerHwnd = listenerHwnd;
    m_ignoredHwnds = std::move(ignoredHwnds);
    g_notifyTarget = listenerHwnd;

    RegisterShellHookWindow(listenerHwnd);

    constexpr DWORD flags = WINEVENT_OUTOFCONTEXT | WINEVENT_SKIPOWNPROCESS;
    m_fgHook = SetWinEventHook(EVENT_SYSTEM_FOREGROUND, EVENT_SYSTEM_FOREGROUND, nullptr, TrackerWinEventProc, 0, 0, flags);
    m_minHook = SetWinEventHook(EVENT_SYSTEM_MINIMIZESTART, EVENT_SYSTEM_MINIMIZEEND, nullptr, TrackerWinEventProc, 0, 0, flags);
    m_objHook = SetWinEventHook(EVENT_OBJECT_CREATE, EVENT_OBJECT_HIDE, nullptr, TrackerWinEventProc, 0, 0, flags);
}

void WindowTracker::Shutdown() {
    g_notifyTarget = nullptr;
    if (m_fgHook) { UnhookWinEvent(m_fgHook); m_fgHook = nullptr; }
    if (m_minHook) { UnhookWinEvent(m_minHook); m_minHook = nullptr; }
    if (m_objHook) { UnhookWinEvent(m_objHook); m_objHook = nullptr; }
    if (m_listenerHwnd) {
        DeregisterShellHookWindow(m_listenerHwnd);
        m_listenerHwnd = nullptr;
    }
}

bool WindowTracker::IsTaskbarEligible(HWND hwnd) const {
    if (!hwnd || !IsWindow(hwnd) || !IsWindowVisible(hwnd)) return false;

    for (HWND ignored : m_ignoredHwnds) {
        if (ignored == hwnd) return false;
    }
    DWORD pid = 0;
    GetWindowThreadProcessId(hwnd, &pid);
    if (pid == GetCurrentProcessId()) return false;

    const LONG_PTR exStyle = GetWindowLongPtrW(hwnd, GWL_EXSTYLE);
    if (exStyle & WS_EX_NOACTIVATE) return false;
    if ((exStyle & WS_EX_TOOLWINDOW) && !(exStyle & WS_EX_APPWINDOW)) return false;

    HWND owner = GetWindow(hwnd, GW_OWNER);
    if (owner && !(exStyle & WS_EX_APPWINDOW)) return false;

    DWORD cloaked = 0;
    if (SUCCEEDED(DwmGetWindowAttribute(hwnd, DWMWA_CLOAKED, &cloaked, sizeof(cloaked))) && cloaked != 0) {
        return false;
    }

    if (IsIgnoredSystemClass(hwnd)) return false;

    RECT rc{};
    // Zero-area windows are helpers, not apps. A minimized window reports a degenerate rect too, which
    // is why that case is exempt.
    if (!GetWindowRect(hwnd, &rc) ||
        ((rc.right <= rc.left || rc.bottom <= rc.top) && !IsIconic(hwnd))) {
        return false;
    }
    return true;
}

std::wstring WindowTracker::QueryExePath(HWND hwnd) {
    DWORD pid = 0;
    GetWindowThreadProcessId(hwnd, &pid);
    if (!pid) return {};
    HANDLE hProc = OpenProcess(PROCESS_QUERY_LIMITED_INFORMATION, FALSE, pid);
    if (!hProc) return {};
    wchar_t buf[MAX_PATH * 2]{};
    DWORD len = ARRAYSIZE(buf);
    std::wstring path;
    if (QueryFullProcessImageNameW(hProc, 0, buf, &len)) {
        path.assign(buf, len);
    }
    CloseHandle(hProc);
    return path;
}

std::wstring WindowTracker::QueryAppUserModelId(HWND hwnd) {
    winrt::com_ptr<IPropertyStore> ps;
    if (FAILED(SHGetPropertyStoreForWindow(hwnd, IID_PPV_ARGS(ps.put()))) || !ps) return {};
    PROPVARIANT pv{};
    std::wstring result;
    if (SUCCEEDED(ps->GetValue(PKEY_AppUserModel_ID, &pv))) {
        if (pv.vt == VT_LPWSTR && pv.pwszVal) {
            result = pv.pwszVal;
        }
        PropVariantClear(&pv);
    }
    return result;
}

std::wstring WindowTracker::GetWindowTitle(HWND hwnd) {
    wchar_t title[256]{};
    GetWindowTextW(hwnd, title, ARRAYSIZE(title));
    return title;
}

std::vector<WindowGroup> WindowTracker::CollectGroups() const {
    struct EnumCtx {
        const WindowTracker* self;
        HWND fg;
        std::vector<WindowGroup> groups;
        std::unordered_map<std::wstring, size_t> indexMap;
    } ctx{this, GetForegroundWindow(), {}, {}};

    EnumWindows(
        [](HWND hwnd, LPARAM lParam) -> BOOL {
            auto* c = reinterpret_cast<EnumCtx*>(lParam);
            if (!c->self->IsTaskbarEligible(hwnd)) return TRUE;

            std::wstring exe = QueryExePath(hwnd);
            if (exe.empty()) return TRUE;

            const std::wstring exeLow = NormalizeKey(exe);
            if (IsIgnoredHelperProcess(exeLow)) return TRUE;

            if (GetWindowTextLengthW(hwnd) == 0 && !(GetWindowLongPtrW(hwnd, GWL_STYLE) & WS_CAPTION)) {
                return TRUE;
            }

            std::wstring aumid = QueryAppUserModelId(hwnd);
            std::wstring key = !aumid.empty() ? NormalizeKey(aumid) : exeLow;

            // Handle UWP ApplicationFrameHost by grouping per window AUMID or title
            if (exeLow.find(L"applicationframehost.exe") != std::wstring::npos && aumid.empty()) {
                key = L"uwp::" + NormalizeKey(GetWindowTitle(hwnd));
            }

            auto it = c->indexMap.find(key);
            if (it == c->indexMap.end()) {
                WindowGroup g;
                g.appKey = key;
                g.exePath = exe;
                g.displayName = FileNameNoExt(exe);
                if (g.displayName == L"ApplicationFrameHost") {
                    std::wstring wt = GetWindowTitle(hwnd);
                    if (!wt.empty()) g.displayName = wt;
                }
                g.windows.push_back(hwnd);
                g.isActive = (hwnd == c->fg);
                c->indexMap[key] = c->groups.size();
                c->groups.push_back(std::move(g));
            } else {
                auto& g = c->groups[it->second];
                g.windows.push_back(hwnd);
                if (hwnd == c->fg) g.isActive = true;
            }
            return TRUE;
        },
        reinterpret_cast<LPARAM>(&ctx));

    for (auto& g : ctx.groups) {
        bool allMinimized = !g.windows.empty();
        for (HWND hw : g.windows) {
            if (!IsIconic(hw)) {
                allMinimized = false;
                break;
            }
        }
        g.isMinimized = allMinimized;
        if (g.isMinimized) g.isActive = false;
    }

    return ctx.groups;
}

namespace {

void ForceFocusWindow(HWND w) {
    if (!w || !IsWindow(w)) return;
    AllowSetForegroundWindow(ASFW_ANY);
    if (IsIconic(w)) {
        ShowWindowAsync(w, SW_RESTORE);
    } else if (!IsWindowVisible(w)) {
        ShowWindowAsync(w, SW_SHOW);
    }
    if (SetForegroundWindow(w)) return;

    HWND fg = GetForegroundWindow();
    const DWORD fgTid = fg ? GetWindowThreadProcessId(fg, nullptr) : 0;
    const DWORD curTid = GetCurrentThreadId();
    if (fgTid != 0 && fgTid != curTid) {
        AttachThreadInput(curTid, fgTid, TRUE);
        BringWindowToTop(w);
        SetForegroundWindow(w);
        AttachThreadInput(curTid, fgTid, FALSE);
    } else {
        BringWindowToTop(w);
        SetForegroundWindow(w);
    }
}

}  // namespace

bool WindowTracker::ActivateOrToggleGroup(const std::vector<HWND>& windows) {
    if (windows.empty()) return false;
    HWND fg = GetForegroundWindow();

    // If a single window is already foreground and not minimized, minimize it (Windows taskbar convention)
    if (windows.size() == 1) {
        HWND w = windows[0];
        if (!IsWindow(w)) return false;
        if (w == fg && !IsIconic(w)) {
            ShowWindowAsync(w, SW_MINIMIZE);
            return true;
        }
        ForceFocusWindow(w);
        return true;
    }

    // Multiple windows: cycle to next window after foreground, or activate the first
    size_t targetIdx = 0;
    for (size_t i = 0; i < windows.size(); ++i) {
        if (windows[i] == fg) {
            targetIdx = (i + 1) % windows.size();
            break;
        }
    }
    HWND target = windows[targetIdx];
    if (!IsWindow(target)) return false;
    ForceFocusWindow(target);
    return true;
}

void WindowTracker::CloseWindows(const std::vector<HWND>& windows) {
    for (HWND w : windows) {
        if (IsWindow(w)) {
            PostMessageW(w, WM_CLOSE, 0, 0);
        }
    }
}

bool WindowTracker::IsForegroundFullscreen(HMONITOR monitor) {
    HWND fg = GetForegroundWindow();
    if (!fg || !IsWindowVisible(fg) || IsIconic(fg)) return false;
    if (IsIgnoredSystemClass(fg)) return false;

    DWORD pid = 0;
    GetWindowThreadProcessId(fg, &pid);
    if (pid == GetCurrentProcessId()) return false;

    HMONITOR fgMon = MonitorFromWindow(fg, MONITOR_DEFAULTTONEAREST);
    if (monitor && fgMon != monitor) return false;

    RECT wr{};
    if (!GetWindowRect(fg, &wr)) return false;
    MONITORINFO mi{sizeof(mi)};
    if (!GetMonitorInfoW(fgMon, &mi)) return false;

    return wr.left <= mi.rcMonitor.left && wr.top <= mi.rcMonitor.top &&
           wr.right >= mi.rcMonitor.right && wr.bottom >= mi.rcMonitor.bottom;
}

bool WindowTracker::IsForegroundFullscreenOrMaximized(HMONITOR monitor) {
    HWND fg = GetForegroundWindow();
    if (!fg) return false;
    if (HWND root = GetAncestor(fg, GA_ROOT)) fg = root;
    if (!IsWindowVisible(fg) || IsIconic(fg)) return false;
    if (IsIgnoredSystemClass(fg)) return false;

    DWORD pid = 0;
    GetWindowThreadProcessId(fg, &pid);
    if (pid == GetCurrentProcessId()) return false;

    DWORD cloaked = 0;
    if (SUCCEEDED(DwmGetWindowAttribute(fg, DWMWA_CLOAKED, &cloaked, sizeof(cloaked))) && cloaked != 0) {
        return false;
    }

    HMONITOR fgMon = MonitorFromWindow(fg, MONITOR_DEFAULTTONEAREST);
    if (monitor && fgMon != monitor) return false;

    if (IsZoomed(fg)) return true;

    RECT wr{};
    if (!GetWindowRect(fg, &wr)) return false;
    MONITORINFO mi{sizeof(mi)};
    if (!GetMonitorInfoW(fgMon, &mi)) return false;

    if (wr.left <= mi.rcMonitor.left + 2 && wr.top <= mi.rcMonitor.top + 2 &&
        wr.right >= mi.rcMonitor.right - 2 && wr.bottom >= mi.rcMonitor.bottom - 2) {
        return true;
    }
    return wr.left <= mi.rcWork.left + 8 && wr.top <= mi.rcWork.top + 8 &&
           wr.right >= mi.rcWork.right - 8 && wr.bottom >= mi.rcWork.bottom - 8;
}

}  // namespace litedock

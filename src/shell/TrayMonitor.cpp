#include "pch.h"

#include "core/Config.h"
#include "core/Log.h"
#include "shell/TrayMonitor.h"

#include <commctrl.h>
#include <shlobj.h>
#include <tlhelp32.h>
#include <winver.h>
#include <wrl/client.h>
#include <uiautomation.h>
#include <uiautomationclient.h>
#include <chrono>
#include <condition_variable>
#include <mutex>
#include <thread>
#include <unordered_map>
#include <unordered_set>

#pragma comment(lib, "version.lib")

namespace litedock {

namespace {

bool IsIgnoredTrayProcessName(const std::wstring& exeLow) {
    const size_t pos = exeLow.find_last_of(L"\\/");
    const std::wstring_view fn = (pos == std::wstring::npos) ? std::wstring_view(exeLow)
                                                             : std::wstring_view(exeLow).substr(pos + 1);
    static constexpr const wchar_t* kSkip[] = {
        L"explorer.exe",   L"litedock.exe",   L"sihost.exe",         L"ctfmon.exe",
        L"searchhost.exe", L"runtimebroker.exe", L"narrator.exe",   L"textinputhost.exe",
        L"shellhost.exe",  L"conhost.exe",    L"dllhost.exe",
    };
    for (const wchar_t* s : kSkip) {
        if (fn == s) return true;
    }
    return false;
}

std::wstring CleanTrayLabel(const std::wstring& tooltip, const std::wstring& exePath) {
    if (!tooltip.empty()) {
        std::wstring s = tooltip;
        const size_t nl = s.find_first_of(L"\r\n");
        if (nl != std::wstring::npos) s.resize(nl);
        while (!s.empty() && (s.back() == L' ' || s.back() == L'\t')) s.pop_back();
        if (!s.empty()) return s;
    }
    std::filesystem::path p(exePath);
    std::wstring stem = p.stem().wstring();
    return stem.empty() ? L"应用" : stem;
}

using RunningProcessMap = std::unordered_map<std::wstring, std::pair<std::vector<DWORD>, std::wstring>>;

RunningProcessMap SnapshotRunningProcesses() {
    RunningProcessMap out;
    const DWORD selfPid = GetCurrentProcessId();

    HANDLE snap = CreateToolhelp32Snapshot(TH32CS_SNAPPROCESS, 0);
    if (snap == INVALID_HANDLE_VALUE) return out;

    PROCESSENTRY32W pe{};
    pe.dwSize = sizeof(pe);
    if (Process32FirstW(snap, &pe)) {
        do {
            if (pe.th32ProcessID <= 4 || pe.th32ProcessID == selfPid) continue;
            HANDLE hProc = OpenProcess(PROCESS_QUERY_LIMITED_INFORMATION, FALSE, pe.th32ProcessID);
            if (!hProc) continue;
            wchar_t buf[MAX_PATH * 2]{};
            DWORD len = ARRAYSIZE(buf);
            if (QueryFullProcessImageNameW(hProc, 0, buf, &len) && len > 0) {
                std::wstring fullPath(buf, len);
                std::wstring key = NormalizeKey(fullPath);
                if (!IsIgnoredTrayProcessName(key)) {
                    auto [it, inserted] = out.try_emplace(std::move(key));
                    it->second.first.push_back(pe.th32ProcessID);
                    if (it->second.second.empty()) it->second.second = std::move(fullPath);
                }
            }
            CloseHandle(hProc);
        } while (Process32NextW(snap, &pe));
    }
    CloseHandle(snap);
    return out;
}

// Reads the buttons of a classic notification-area toolbar (Win10 / legacy Win11).
// `overflow`=true marks every button as "hidden in the overflow flyout"; otherwise TBSTATE_HIDDEN decides.
void EnumClassicToolbarIcons(HWND toolbarHwnd, bool overflow, std::unordered_map<std::wstring, TrayAppIcon>& byKey) {
    if (!toolbarHwnd || !IsWindow(toolbarHwnd)) return;
    DWORD pid = 0;
    GetWindowThreadProcessId(toolbarHwnd, &pid);
    if (!pid) return;

    HANDLE hProc = OpenProcess(PROCESS_VM_OPERATION | PROCESS_VM_READ, FALSE, pid);
    if (!hProc) return;

    // The toolbar lives in explorer: a plain SendMessage blocks forever if explorer stops pumping
    // messages, which would freeze every later tray pass with it.
    auto sendToolbar = [toolbarHwnd](UINT msg, WPARAM wParam, LPARAM lParam, LRESULT& out) -> bool {
        DWORD_PTR result = 0;
        if (!SendMessageTimeoutW(toolbarHwnd, msg, wParam, lParam, SMTO_ABORTIFHUNG | SMTO_BLOCK, 150,
                                 &result)) {
            return false;
        }
        out = static_cast<LRESULT>(result);
        return true;
    };

    void* remoteBuf = VirtualAllocEx(hProc, nullptr, 4096, MEM_COMMIT | MEM_RESERVE, PAGE_READWRITE);
    if (remoteBuf) {
        LRESULT count = 0;
        if (!sendToolbar(TB_BUTTONCOUNT, 0, 0, count)) count = 0;
        struct TrayDataStub {
            HWND hwnd;
            UINT uID;
            UINT uCallbackMessage;
        };

        for (LRESULT i = 0; i < count && i < 256; ++i) {
            LRESULT got = 0;
            if (!sendToolbar(TB_GETBUTTON, static_cast<WPARAM>(i), reinterpret_cast<LPARAM>(remoteBuf), got) ||
                !got) {
                continue;
            }
            TBBUTTON btn{};
            SIZE_T readBytes = 0;
            if (!ReadProcessMemory(hProc, remoteBuf, &btn, sizeof(btn), &readBytes)) continue;
            if (btn.dwData == 0) continue;
            const bool hidden = overflow || (btn.fsState & TBSTATE_HIDDEN) != 0;

            TrayDataStub td{};
            if (!ReadProcessMemory(hProc, reinterpret_cast<LPCVOID>(btn.dwData), &td, sizeof(td), &readBytes)) {
                continue;
            }
            if (!td.hwnd || !IsWindow(td.hwnd)) continue;

            DWORD targetPid = 0;
            GetWindowThreadProcessId(td.hwnd, &targetPid);
            if (!targetPid) continue;

            HANDLE hApp = OpenProcess(PROCESS_QUERY_LIMITED_INFORMATION, FALSE, targetPid);
            if (!hApp) continue;
            wchar_t pathBuf[MAX_PATH * 2]{};
            DWORD pathLen = ARRAYSIZE(pathBuf);
            std::wstring exePath;
            if (QueryFullProcessImageNameW(hApp, 0, pathBuf, &pathLen)) {
                exePath.assign(pathBuf, pathLen);
            }
            CloseHandle(hApp);
            if (exePath.empty()) continue;

            const std::wstring key = NormalizeKey(exePath);
            if (IsIgnoredTrayProcessName(key)) continue;

            std::wstring tip;
            if (btn.iString != 0 && btn.iString != -1) {
                wchar_t tipBuf[128]{};
                if (ReadProcessMemory(hProc, reinterpret_cast<LPCVOID>(btn.iString), tipBuf, sizeof(tipBuf) - 2,
                                      &readBytes)) {
                    tipBuf[(sizeof(tipBuf) / sizeof(tipBuf[0])) - 1] = L'\0';
                    tip = tipBuf;
                }
            }

            TrayAppIcon item;
            item.key = key;
            item.exePath = exePath;
            item.name = CleanTrayLabel(tip, exePath);
            item.pid = targetPid;
            item.promoted = !hidden;
            item.win10TrayHwnd = td.hwnd;
            item.win10Uid = td.uID;
            item.win10CallbackMsg = td.uCallbackMessage;

            auto existing = byKey.find(key);
            if (existing == byKey.end()) {
                byKey.emplace(key, std::move(item));
            } else if (item.promoted && !existing->second.promoted) {
                existing->second = std::move(item);
            }
        }
        VirtualFreeEx(hProc, remoteBuf, 0, MEM_RELEASE);
    }
    CloseHandle(hProc);
}

// Exact source on Win10 / legacy Win11: both toolbars exist while explorer's taskbar is alive.
// Returns false when the classic notification area is absent (Win11 XAML taskbar).
bool ReadClassicTrayIcons(std::vector<TrayAppIcon>& out) {
    HWND mainToolbar = nullptr;
    HWND overflowToolbar = nullptr;
    if (HWND trayWnd = FindWindowW(L"Shell_TrayWnd", nullptr)) {
        if (HWND notifyWnd = FindWindowExW(trayWnd, nullptr, L"TrayNotifyWnd", nullptr)) {
            if (HWND pager = FindWindowExW(notifyWnd, nullptr, L"SysPager", nullptr)) {
                mainToolbar = FindWindowExW(pager, nullptr, L"ToolbarWindow32", nullptr);
            }
        }
    }
    if (HWND overWnd = FindWindowW(L"NotifyIconOverflowWindow", nullptr)) {
        overflowToolbar = FindWindowExW(overWnd, nullptr, L"ToolbarWindow32", nullptr);
    }
    if (!mainToolbar && !overflowToolbar) return false;

    std::unordered_map<std::wstring, TrayAppIcon> byKey;
    EnumClassicToolbarIcons(mainToolbar, false, byKey);
    EnumClassicToolbarIcons(overflowToolbar, true, byKey);
    out.clear();
    out.reserve(byKey.size());
    for (auto& [k, v] : byKey) out.push_back(std::move(v));
    return true;
}

// ---------------------------------------------------------------------------
// Win11 XAML taskbar: the icons on the bar are only exposed through UI Automation.
// ---------------------------------------------------------------------------

struct LiveTrayIconRect {
    RECT rect{};
    std::wstring name;
    bool claimed = false;
};

std::wstring TrimTrayText(std::wstring_view s) {
    size_t b = 0;
    size_t e = s.size();
    while (b < e && iswspace(static_cast<wint_t>(s[b]))) ++b;
    while (e > b && iswspace(static_cast<wint_t>(s[e - 1]))) --e;
    return std::wstring(s.substr(b, e - b));
}

Microsoft::WRL::ComPtr<IUIAutomation> CreateTrayAutomation() {
    Microsoft::WRL::ComPtr<IUIAutomation> uia;
    if (FAILED(CoCreateInstance(CLSID_CUIAutomation, nullptr, CLSCTX_INPROC_SERVER, IID_PPV_ARGS(&uia))) ||
        !uia) {
        uia.Reset();
    }
    // Bound every cross-process call so a busy explorer cannot stall the worker.
    if (uia) {
        Microsoft::WRL::ComPtr<IUIAutomation2> uia2;
        if (SUCCEEDED(uia.As(&uia2)) && uia2) {
            uia2->put_ConnectionTimeout(400);
            uia2->put_TransactionTimeout(2000);
        }
    }
    return uia;
}

// Collects every element with the given AutomationId below `root` as (name, bounding rect).
bool ReadXamlElements(IUIAutomation* uia, HWND root, const wchar_t* automationId,
                      std::vector<LiveTrayIconRect>& out) {
    if (!uia || !root || !IsWindow(root)) return false;

    Microsoft::WRL::ComPtr<IUIAutomationCacheRequest> cache;
    Microsoft::WRL::ComPtr<IUIAutomationCondition> cond;
    Microsoft::WRL::ComPtr<IUIAutomationElement> elem;
    Microsoft::WRL::ComPtr<IUIAutomationElementArray> all;
    VARIANT value{};
    value.vt = VT_BSTR;
    value.bstrVal = SysAllocString(automationId);

    const bool ok = value.bstrVal != nullptr &&
                    SUCCEEDED(uia->CreateCacheRequest(&cache)) && cache &&
                    SUCCEEDED(cache->AddProperty(UIA_NamePropertyId)) &&
                    SUCCEEDED(cache->AddProperty(UIA_BoundingRectanglePropertyId)) &&
                    SUCCEEDED(cache->put_AutomationElementMode(AutomationElementMode_None)) &&
                    SUCCEEDED(uia->CreatePropertyCondition(UIA_AutomationIdPropertyId, value, &cond)) && cond &&
                    SUCCEEDED(uia->ElementFromHandle(root, &elem)) && elem &&
                    SUCCEEDED(elem->FindAllBuildCache(TreeScope_Descendants, cond.Get(), cache.Get(), &all)) && all;
    VariantClear(&value);
    if (!ok) return false;

    int count = 0;
    if (FAILED(all->get_Length(&count))) return false;
    out.reserve(out.size() + static_cast<size_t>(count));
    for (int i = 0; i < count; ++i) {
        Microsoft::WRL::ComPtr<IUIAutomationElement> item;
        if (FAILED(all->GetElement(i, &item)) || !item) continue;
        LiveTrayIconRect entry;
        BSTR name = nullptr;
        if (SUCCEEDED(item->get_CachedName(&name)) && name) {
            entry.name = TrimTrayText(name);
            SysFreeString(name);
        }
        item->get_CachedBoundingRectangle(&entry.rect);
        out.push_back(std::move(entry));
    }
    return true;
}

// Returns the XAML island hosted by the primary taskbar, or null on the classic (Win10) taskbar.
HWND FindTaskbarXamlIsland() {
    const HWND trayWnd = FindWindowW(L"Shell_TrayWnd", nullptr);
    if (!trayWnd) return nullptr;
    for (HWND child = FindWindowExW(trayWnd, nullptr, nullptr, nullptr); child;
         child = FindWindowExW(trayWnd, child, nullptr, nullptr)) {
        wchar_t cls[96]{};
        if (GetClassNameW(child, cls, ARRAYSIZE(cls)) > 0 &&
            _wcsicmp(cls, L"Windows.UI.Composition.DesktopWindowContentBridge") == 0) {
            return child;
        }
    }
    return nullptr;
}

// The app icons currently shown on the taskbar bar. Icons inside the hidden-icons flyout are not
// listed: the flyout exposes no tree while it is closed. False = UI Automation is unavailable.
bool ReadXamlBarIcons(IUIAutomation* uia, std::vector<LiveTrayIconRect>& out) {
    const HWND island = FindTaskbarXamlIsland();
    return island && ReadXamlElements(uia, island, L"NotifyItemIcon", out);
}

bool EqualsIgnoreCase(std::wstring_view a, std::wstring_view b) noexcept {
    return a.size() == b.size() && _wcsnicmp(a.data(), b.data(), a.size()) == 0;
}

bool ContainsIgnoreCase(std::wstring_view hay, std::wstring_view needle) noexcept {
    if (needle.empty() || hay.size() < needle.size()) return false;
    for (size_t i = 0; i + needle.size() <= hay.size(); ++i) {
        if (_wcsnicmp(hay.data() + i, needle.data(), needle.size()) == 0) return true;
    }
    return false;
}

std::unordered_set<DWORD> CollectPidsForExes(const std::vector<std::wstring>& exePaths, DWORD fallbackPid) {
    std::unordered_set<DWORD> pids;
    if (fallbackPid != 0) pids.insert(fallbackPid);
    std::unordered_set<std::wstring> targetKeys;
    for (const auto& p : exePaths) {
        if (!p.empty()) targetKeys.insert(NormalizeKey(p));
    }
    if (targetKeys.empty()) return pids;

    HANDLE snap = CreateToolhelp32Snapshot(TH32CS_SNAPPROCESS, 0);
    if (snap == INVALID_HANDLE_VALUE) return pids;

    PROCESSENTRY32W pe{};
    pe.dwSize = sizeof(pe);
    if (Process32FirstW(snap, &pe)) {
        do {
            if (pe.th32ProcessID <= 4) continue;
            HANDLE hProc = OpenProcess(PROCESS_QUERY_LIMITED_INFORMATION, FALSE, pe.th32ProcessID);
            if (!hProc) continue;
            wchar_t buf[MAX_PATH * 2]{};
            DWORD len = ARRAYSIZE(buf);
            if (QueryFullProcessImageNameW(hProc, 0, buf, &len) && len > 0) {
                if (targetKeys.count(NormalizeKey(std::wstring_view(buf, len))) > 0) {
                    pids.insert(pe.th32ProcessID);
                }
            }
            CloseHandle(hProc);
        } while (Process32NextW(snap, &pe));
    }
    CloseHandle(snap);
    return pids;
}

void ForceActivateVisibleWindowAsync(HWND hwnd) {
    if (!hwnd || !IsWindow(hwnd)) return;
    AllowSetForegroundWindow(ASFW_ANY);

    if (IsIconic(hwnd)) {
        ShowWindowAsync(hwnd, SW_RESTORE);
    }

    if (SetForegroundWindow(hwnd) && GetForegroundWindow() == hwnd) {
        return;
    }

    HWND fg = GetForegroundWindow();
    const DWORD fgTid = fg ? GetWindowThreadProcessId(fg, nullptr) : 0;
    const DWORD curTid = GetCurrentThreadId();
    if (fgTid != 0 && fgTid != curTid) {
        AttachThreadInput(curTid, fgTid, TRUE);
        BringWindowToTop(hwnd);
        SetForegroundWindow(hwnd);
        AttachThreadInput(curTid, fgTid, FALSE);
    } else {
        BringWindowToTop(hwnd);
        SetForegroundWindow(hwnd);
    }
}

}  // namespace

bool IsIgnoredTrayWindowClass(std::wstring_view className) noexcept {
    if (className.empty()) return true;
    static constexpr const wchar_t* kExactIgnored[] = {
        L"IME",
        L"MSCTFIME UI",
        L"OleDdeWndClass",
        L"OleMainThreadWndClass",
        L"GDI+ Hook Window Class",
        L"Base_PowerMessageWindow",
        L"Electron_NotifyIconHostWindow",
        L"Chrome_StatusTrayWindow",
        L"Chrome_WidgetWin_0",
        L"crashpad_SessionEndWatcher",
        L"global_hotkey_app",
        L"SoPY_Comp",
        L"SoPY_Status",
        L"SoPY_Hint",
        L"SoPY_UI",
        L"Sogou_TSF_UI",
        L"FlClashSystemProxySession",
        L"FlClashTray",
        L"Shell_TrayWnd",
        L"Tooltips_class32",
        L"ComboLBox",
        L"#32768",
    };
    for (const wchar_t* cls : kExactIgnored) {
        if (EqualsIgnoreCase(className, cls)) return true;
    }
    return ContainsIgnoreCase(className, L"NotifyIcon") || ContainsIgnoreCase(className, L"MessageWindow") ||
           ContainsIgnoreCase(className, L"SessionWatcher") || ContainsIgnoreCase(className, L"TrayWnd") ||
           ContainsIgnoreCase(className, L"IME");
}

std::wstring ResolveKnownFolderPrefix(const std::wstring& rawPath) {
    if (rawPath.size() < 38 || rawPath[0] != L'{') return rawPath;
    const size_t closePos = rawPath.find(L'}');
    if (closePos == std::wstring::npos || closePos < 10) return rawPath;

    const std::wstring guidStr = rawPath.substr(0, closePos + 1);
    KNOWNFOLDERID folderId{};
    if (FAILED(CLSIDFromString(guidStr.c_str(), &folderId))) {
        return rawPath;
    }

    PWSTR base = nullptr;
    if (FAILED(SHGetKnownFolderPath(folderId, 0, nullptr, &base)) || !base) {
        return rawPath;
    }

    std::wstring rest = rawPath.substr(closePos + 1);
    while (!rest.empty() && (rest.front() == L'\\' || rest.front() == L'/')) {
        rest.erase(rest.begin());
    }
    std::filesystem::path resolved = std::filesystem::path(base) / rest;
    CoTaskMemFree(base);
    return resolved.wstring();
}

// ---------------------------------------------------------------------------
// Every message-only window on the desktop, as (window, process id). EnumWindows never sees them, yet
// many tray icons are owned by one. They all share a single desktop-wide parent window, which makes them
// siblings of a helper window of our own: walking that sibling list reaches every process.
// ---------------------------------------------------------------------------

void EnumerateDesktopMessageOnlyWindows(std::vector<std::pair<HWND, DWORD>>& out) {
    // The helper dies with its thread, so each thread keeps its own and never touches a stale handle.
    thread_local HWND helper = nullptr;
    if (!helper) {
        WNDCLASSW wc{};
        wc.lpfnWndProc = DefWindowProcW;
        wc.hInstance = GetModuleHandleW(nullptr);
        wc.lpszClassName = L"LiteDockTrayMessageWindowProbe";
        RegisterClassW(&wc);
        helper = CreateWindowExW(0, wc.lpszClassName, L"", 0, 0, 0, 0, 0, HWND_MESSAGE, nullptr, wc.hInstance,
                                 nullptr);
    }

    out.clear();
    if (!helper) return;
    constexpr UINT kMaxSiblings = 16384;
    for (const UINT direction : {GW_HWNDNEXT, GW_HWNDPREV}) {
        HWND current = helper;
        for (UINT n = 0; n < kMaxSiblings; ++n) {
            current = GetWindow(current, direction);
            if (!current) break;
            DWORD pid = 0;
            GetWindowThreadProcessId(current, &pid);
            out.emplace_back(current, pid);
        }
    }
}

// ---------------------------------------------------------------------------
// Registry candidates: HKCU\Control Panel\NotifyIconSettings is a history of every app that ever
// registered an icon. It only yields candidates; presence is verified against the live tray.
// ---------------------------------------------------------------------------

namespace {

struct TrayCandidate {
    std::wstring key;
    std::wstring exePath;
    std::vector<DWORD> pids;
    std::wstring name;
    std::vector<std::wstring> tooltips;
    std::vector<UINT> uids;
    bool explicitPromoted = false;
    bool explicitHidden = false;
};

std::vector<TrayCandidate> ReadTrayRegistryCandidates(
    const std::unordered_map<std::wstring, std::pair<std::vector<DWORD>, std::wstring>>& runningByExe) {
    std::vector<TrayCandidate> out;
    std::unordered_map<std::wstring, size_t> index;

    HKEY hRoot = nullptr;
    if (RegOpenKeyExW(HKEY_CURRENT_USER, L"Control Panel\\NotifyIconSettings", 0, KEY_READ, &hRoot) ==
        ERROR_SUCCESS) {
        DWORD idx = 0;
        wchar_t subName[128]{};
        DWORD subLen = ARRAYSIZE(subName);
        while (RegEnumKeyExW(hRoot, idx++, subName, &subLen, nullptr, nullptr, nullptr, nullptr) == ERROR_SUCCESS) {
            HKEY hSub = nullptr;
            if (RegOpenKeyExW(hRoot, subName, 0, KEY_READ, &hSub) == ERROR_SUCCESS) {
                wchar_t rawExe[MAX_PATH * 2]{};
                DWORD cbExe = sizeof(rawExe);
                DWORD typeExe = 0;
                if (RegQueryValueExW(hSub, L"ExecutablePath", nullptr, &typeExe,
                                     reinterpret_cast<LPBYTE>(rawExe), &cbExe) == ERROR_SUCCESS &&
                    (typeExe == REG_SZ || typeExe == REG_EXPAND_SZ) && rawExe[0] != L'\0') {
                    const std::wstring resolvedExe = ResolveKnownFolderPrefix(rawExe);
                    const std::wstring key = NormalizeKey(resolvedExe);
                    auto procIt = runningByExe.find(key);
                    if (procIt != runningByExe.end()) {
                        wchar_t tipBuf[256]{};
                        DWORD cbTip = sizeof(tipBuf);
                        DWORD typeTip = 0;
                        std::wstring tip;
                        if (RegQueryValueExW(hSub, L"InitialTooltip", nullptr, &typeTip,
                                             reinterpret_cast<LPBYTE>(tipBuf), &cbTip) == ERROR_SUCCESS &&
                            (typeTip == REG_SZ || typeTip == REG_EXPAND_SZ)) {
                            tipBuf[ARRAYSIZE(tipBuf) - 1] = L'\0';
                            tip = tipBuf;
                        }

                        DWORD prom = 0;
                        DWORD cbProm = sizeof(prom);
                        const bool hasPromotedValue =
                            RegQueryValueExW(hSub, L"IsPromoted", nullptr, nullptr,
                                             reinterpret_cast<LPBYTE>(&prom), &cbProm) == ERROR_SUCCESS &&
                            cbProm == sizeof(prom);
                        DWORD uid = 0;
                        DWORD cbUid = sizeof(uid);
                        const bool hasUid =
                            RegQueryValueExW(hSub, L"UID", nullptr, nullptr, reinterpret_cast<LPBYTE>(&uid),
                                             &cbUid) == ERROR_SUCCESS &&
                            cbUid == sizeof(uid);

                        auto [it, inserted] = index.try_emplace(key, out.size());
                        if (inserted) {
                            TrayCandidate item;
                            item.key = key;
                            item.exePath = procIt->second.second;
                            item.pids = procIt->second.first;
                            out.push_back(std::move(item));
                        }
                        TrayCandidate& item = out[it->second];
                        if (!tip.empty()) {
                            const std::wstring label = CleanTrayLabel(tip, item.exePath);
                            if (std::find(item.tooltips.begin(), item.tooltips.end(), tip) == item.tooltips.end()) {
                                item.tooltips.push_back(tip);
                            }
                            if (label.size() > item.name.size()) item.name = label;
                        }
                        if (hasUid && std::find(item.uids.begin(), item.uids.end(), uid) == item.uids.end()) {
                            item.uids.push_back(uid);
                        }
                        if (hasPromotedValue) {
                            if (prom != 0) {
                                item.explicitPromoted = true;
                            } else {
                                item.explicitHidden = true;
                            }
                        }
                    }
                }
                RegCloseKey(hSub);
            }
            subLen = ARRAYSIZE(subName);
        }
        RegCloseKey(hRoot);
    }

    for (auto& c : out) {
        if (c.name.empty()) c.name = CleanTrayLabel(L"", c.exePath);
        if (c.uids.empty()) c.uids = {0, 1, 2, 3};
    }
    return out;
}

void AppendVersionInfoNames(const std::wstring& exePath, std::vector<std::wstring>& out) {
    static std::mutex mutex;
    static std::unordered_map<std::wstring, std::vector<std::wstring>> cache;

    std::lock_guard<std::mutex> lock(mutex);
    auto it = cache.find(exePath);
    if (it == cache.end()) {
        std::vector<std::wstring> names;
        DWORD handle = 0;
        const DWORD size = GetFileVersionInfoSizeW(exePath.c_str(), &handle);
        if (size > 0) {
            std::vector<BYTE> data(size);
            struct LangCodePage {
                WORD language;
                WORD codePage;
            };
            UINT count = 0;
            LPVOID lang = nullptr;
            if (GetFileVersionInfoW(exePath.c_str(), 0, size, data.data()) &&
                VerQueryValueW(data.data(), L"\\VarFileInfo\\Translation", &lang, &count) && count > 0) {
                const auto* langs = static_cast<const LangCodePage*>(lang);
                for (const wchar_t* field :
                     {L"FileDescription", L"ProductName", L"InternalName", L"OriginalFilename"}) {
                    wchar_t sub[160]{};
                    swprintf_s(sub, L"\\StringFileInfo\\%04X%04X\\%s", langs[0].language, langs[0].codePage, field);
                    LPWSTR value = nullptr;
                    UINT len = 0;
                    if (VerQueryValueW(data.data(), sub, reinterpret_cast<LPVOID*>(&value), &len) && value && len > 0) {
                        names.emplace_back(value);
                    }
                }
            }
        }
        it = cache.emplace(exePath, std::move(names)).first;
    }
    out.insert(out.end(), it->second.begin(), it->second.end());
}

std::vector<std::wstring> BuildTrayNameCandidates(const TrayCandidate& c) {
    std::vector<std::wstring> out = c.tooltips;
    const std::wstring stem = std::filesystem::path(c.exePath).stem().wstring();
    out.push_back(stem);
    std::wstring spaced = stem;
    for (wchar_t& ch : spaced) {
        if (ch == L'.' || ch == L'_' || ch == L'-') ch = L' ';
    }
    out.push_back(std::move(spaced));
    AppendVersionInfoNames(c.exePath, out);
    return out;
}

bool IsTrayProbeSkipClass(std::wstring_view cls) noexcept {
    static constexpr const wchar_t* kExact[] = {
        L"IME", L"MSCTFIME UI", L"tooltips_class32", L"OleDdeWndClass", L"OleMainThreadWndClass",
        L"#32768", L"Shell_TrayWnd", L"GDI+ Hook Window Class",
    };
    for (const wchar_t* e : kExact) {
        if (EqualsIgnoreCase(cls, e)) return true;
    }
    return cls.size() >= 16 && _wcsnicmp(cls.data(), L"Chrome_WidgetWin", 16) == 0;
}

bool RectsOverlap(const RECT& a, const RECT& b) noexcept {
    return a.left < b.right && b.left < a.right && a.top < b.bottom && b.top < a.bottom;
}

std::vector<TrayAppIcon> SortTrayApps(std::vector<TrayAppIcon> list) {
    std::sort(list.begin(), list.end(), [](const TrayAppIcon& a, const TrayAppIcon& b) {
        if (a.promoted != b.promoted) return a.promoted > b.promoted;
        const int cmp = _wcsicmp(a.name.c_str(), b.name.c_str());
        return cmp != 0 ? cmp < 0 : _wcsicmp(a.key.c_str(), b.key.c_str()) < 0;
    });
    return list;
}

// Top-level windows (hidden ones included) of every candidate process, plus their message-only windows.
void CollectCandidateWindows(const std::unordered_set<DWORD>& pids,
                             std::unordered_map<DWORD, std::vector<HWND>>& out) {
    struct EnumCtx {
        const std::unordered_set<DWORD>* pids;
        std::unordered_map<DWORD, std::vector<HWND>>* windows;
    } enumCtx{&pids, &out};
    EnumWindows(
        [](HWND hwnd, LPARAM lp) -> BOOL {
            auto* c = reinterpret_cast<EnumCtx*>(lp);
            DWORD pid = 0;
            GetWindowThreadProcessId(hwnd, &pid);
            if (c->pids->count(pid) != 0) (*c->windows)[pid].push_back(hwnd);
            return TRUE;
        },
        reinterpret_cast<LPARAM>(&enumCtx));

    std::vector<std::pair<HWND, DWORD>> messageOnly;
    EnumerateDesktopMessageOnlyWindows(messageOnly);
    for (const auto& [hwnd, pid] : messageOnly) {
        if (pids.count(pid) != 0) out[pid].push_back(hwnd);
    }

    // Classes that never own a tray icon (IME, OLE, tooltips, ...): fewer probes, same result.
    for (auto& [pid, windows] : out) {
        windows.erase(std::remove_if(windows.begin(), windows.end(), [](HWND hwnd) {
            wchar_t cls[96]{};
            const int clsLen = GetClassNameW(hwnd, cls, ARRAYSIZE(cls));
            return clsLen > 0 && IsTrayProbeSkipClass(std::wstring_view(cls, static_cast<size_t>(clsLen)));
        }),
                      windows.end());
    }
}

bool GetTrayIconRect(HWND hwnd, UINT uid, RECT& rect) noexcept {
    NOTIFYICONIDENTIFIER id{};
    id.cbSize = sizeof(id);
    id.hWnd = hwnd;
    id.uID = uid;
    return SUCCEEDED(Shell_NotifyIconGetRect(&id, &rect));
}

// One entry per executable. An entry is kept only with positive proof that its icon is registered right
// now:
//  1. Shell_NotifyIconGetRect succeeds for one of the process's (window, uid) pairs. That is exact for
//     icons on the bar as well as for icons inside the hidden-icons flyout, and it fails the moment the
//     icon is removed or its owner exits.
//  2. An icon currently on the bar carries the app's name (covers an icon whose window cannot be reached).
// Everything else is dropped: a process that keeps running after dropping its icon gets no entry.
std::vector<TrayAppIcon> ComputeRunningTrayApps(IUIAutomation* uia, const RunningProcessMap& runningByExe) {
    std::vector<TrayAppIcon> classic;
    if (ReadClassicTrayIcons(classic)) return SortTrayApps(std::move(classic));

    const std::vector<TrayCandidate> candidates = ReadTrayRegistryCandidates(runningByExe);
    if (candidates.empty()) return {};

    std::vector<LiveTrayIconRect> barIcons;
    const bool barKnown = ReadXamlBarIcons(uia, barIcons);

    std::unordered_set<DWORD> candidatePids;
    for (const auto& c : candidates) candidatePids.insert(c.pids.begin(), c.pids.end());
    std::unordered_map<DWORD, std::vector<HWND>> windowsByPid;
    CollectCandidateWindows(candidatePids, windowsByPid);

    enum class TrayState { Absent, Promoted, Hidden };
    struct Resolved {
        TrayState state = TrayState::Absent;
        bool exact = false;
        HWND hwnd = nullptr;
        UINT uid = 0;
        std::wstring liveName;
    };
    std::vector<Resolved> resolved(candidates.size());

    for (size_t i = 0; i < candidates.size(); ++i) {
        const TrayCandidate& c = candidates[i];
        Resolved& res = resolved[i];
        for (const DWORD pid : c.pids) {
            const auto it = windowsByPid.find(pid);
            if (it == windowsByPid.end()) continue;
            for (const HWND hwnd : it->second) {
                for (const UINT uid : c.uids) {
                    RECT rect{};
                    if (!GetTrayIconRect(hwnd, uid, rect)) continue;
                    if (!res.exact) {
                        res.exact = true;
                        res.state = TrayState::Hidden;
                        res.hwnd = hwnd;
                        res.uid = uid;
                    }
                    // An icon on the bar answers with its own rectangle, a hidden one with the chevron's.
                    for (auto& bar : barIcons) {
                        if (bar.claimed || !RectsOverlap(bar.rect, rect)) continue;
                        bar.claimed = true;
                        res.state = TrayState::Promoted;
                        res.liveName = bar.name;
                        break;
                    }
                }
                if (res.state == TrayState::Promoted) break;
            }
            if (res.state == TrayState::Promoted) break;
        }
        if (res.exact && !barKnown) {
            res.state = c.explicitPromoted ? TrayState::Promoted : TrayState::Hidden;
        }
    }

    if (barKnown) {
        for (size_t i = 0; i < candidates.size(); ++i) {
            if (resolved[i].exact) continue;
            const std::vector<std::wstring> names = BuildTrayNameCandidates(candidates[i]);
            for (auto& bar : barIcons) {
                if (bar.claimed || !TrayLiveNameMatches(bar.name, names)) continue;
                bar.claimed = true;
                resolved[i].state = TrayState::Promoted;
                resolved[i].liveName = bar.name;
                break;
            }
        }
    }

    std::vector<TrayAppIcon> list;
    list.reserve(candidates.size());
    for (size_t i = 0; i < candidates.size(); ++i) {
        const Resolved& res = resolved[i];
        if (res.state == TrayState::Absent) continue;
        const TrayCandidate& c = candidates[i];
        TrayAppIcon item;
        item.key = c.key;
        item.exePath = c.exePath;
        item.pid = c.pids.empty() ? 0 : c.pids.front();
        item.promoted = (res.state == TrayState::Promoted);
        item.name = (item.promoted && !res.liveName.empty()) ? CleanTrayLabel(res.liveName, c.exePath) : c.name;
        item.win10TrayHwnd = res.hwnd;
        item.win10Uid = res.uid;
        item.win10CallbackMsg = 0;
        list.push_back(std::move(item));
    }
    return SortTrayApps(std::move(list));
}

// ---------------------------------------------------------------------------
// Liveness guard. The enumerators above can only report what the shell still lists; a shell that keeps
// a dead entry (owner exited, registration removed, or a helper that outlived the visible app) would
// make the dock show a tray icon for a program that is gone. So every snapshot is re-checked against
// the process table and the shell before it reaches the UI:
//   - no process left for that executable          -> the owner is gone, drop at once;
//   - owner window destroyed                       -> drop at once;
//   - window alive, shell no longer answers for    -> registration is gone, drop after two consecutive
//     (hwnd, uID)                                     passes so a busy explorer cannot make the tray
//                                                     flicker.
// ---------------------------------------------------------------------------

enum class TrayLiveness { Alive, RegistrationGone, OwnerGone };

TrayLiveness CheckTrayLiveness(const TrayAppIcon& item, const RunningProcessMap& runningByExe) {
    if (runningByExe.find(item.key) == runningByExe.end()) return TrayLiveness::OwnerGone;
    if (!item.win10TrayHwnd) return TrayLiveness::Alive;   // name-matched entry, process check is all we have
    if (!IsWindow(item.win10TrayHwnd)) return TrayLiveness::OwnerGone;
    RECT rect{};
    if (!GetTrayIconRect(item.win10TrayHwnd, item.win10Uid, rect)) return TrayLiveness::RegistrationGone;
    return TrayLiveness::Alive;
}

// ---------------------------------------------------------------------------
// Background refresh. The shell queries talk to explorer and are never run on the UI thread: callers
// just read the latest published snapshot.
// ---------------------------------------------------------------------------

constexpr DWORD kTrayPollIntervalMs = 1000;

struct TrayCacheState {
    std::mutex mutex;
    std::condition_variable publishedCond;
    std::vector<TrayAppIcon> list;
    bool published = false;   // the worker finished its first pass
    bool workerStarted = false;
    std::once_flag workerOnce;
};

TrayCacheState& TrayCache() {
    static TrayCacheState state;
    return state;
}

// ---------------------------------------------------------------------------
// Immediate removal. A closed app keeps its icon until its process is really gone, and the kill itself
// takes a moment: the bar must not wait for either. Keys listed here are withheld from the snapshot the
// UI reads; an entry leaves the list as soon as its process is gone, so a relaunch shows up normally,
// and a failed close cannot hide an icon for longer than the safety window.
// ---------------------------------------------------------------------------

namespace {
std::mutex g_suppressMutex;
std::unordered_map<std::wstring, ULONGLONG> g_suppressedKeys;   // normalized key -> give-up tick
constexpr ULONGLONG kSuppressCeilingMs = 8000;
}  // namespace

namespace {

void ApplyTraySuppression(std::vector<TrayAppIcon>& list, const RunningProcessMap& runningByExe) {
    std::lock_guard<std::mutex> lock(g_suppressMutex);
    if (g_suppressedKeys.empty()) return;

    const ULONGLONG now = GetTickCount64();
    for (auto it = g_suppressedKeys.begin(); it != g_suppressedKeys.end();) {
        // No process left: the app is really closed, so stop withholding its key.
        if (runningByExe.find(it->first) == runningByExe.end() || it->second <= now) {
            it = g_suppressedKeys.erase(it);
        } else {
            ++it;
        }
    }
    if (g_suppressedKeys.empty()) return;

    list.erase(std::remove_if(list.begin(), list.end(),
                              [](const TrayAppIcon& item) { return g_suppressedKeys.count(item.key) != 0; }),
               list.end());
}

}  // namespace

void TrayWorkerLoop() {
    CoInitializeEx(nullptr, COINIT_MULTITHREADED);
    const Microsoft::WRL::ComPtr<IUIAutomation> uia = CreateTrayAutomation();
    std::wstring lastSignature;
    std::unordered_map<std::wstring, int> goneStrikes;
    for (unsigned iteration = 0;; ++iteration) {
        const ULONGLONG started = GetTickCount64();

        std::vector<TrayAppIcon> list;
        bool ok = true;
        RunningProcessMap runningByExe;
        try {
            runningByExe = SnapshotRunningProcesses();
            list = ComputeRunningTrayApps(uia.Get(), runningByExe);
        } catch (...) {
            ok = false;
        }

        if (ok) {
            // Fail-closed: whatever the shell reported, an entry only survives while its owner lives.
            std::vector<TrayAppIcon> kept;
            kept.reserve(list.size());
            for (auto& item : list) {
                switch (CheckTrayLiveness(item, runningByExe)) {
                    case TrayLiveness::Alive:
                        goneStrikes.erase(item.key);
                        kept.push_back(std::move(item));
                        break;
                    case TrayLiveness::OwnerGone:
                        goneStrikes.erase(item.key);
                        LD_LOG(L"TrayMonitor: drop %s - owner process gone", item.key.c_str());
                        break;
                    case TrayLiveness::RegistrationGone:
                        if (++goneStrikes[item.key] >= 2) {
                            LD_LOG(L"TrayMonitor: drop %s - icon registration gone", item.key.c_str());
                        } else {
                            kept.push_back(std::move(item));
                        }
                        break;
                }
            }
            list = std::move(kept);
            ApplyTraySuppression(list, runningByExe);
        }

        if (ok) {
            std::wstring signature;
            for (const auto& item : list) {
                signature += item.name;
                signature += item.promoted ? L"[bar] " : L"[hidden] ";
            }
            if (signature != lastSignature) {
                lastSignature = signature;
                LD_LOG(L"TrayMonitor: %zu live icons: %s", list.size(), signature.c_str());
            }
        }
        if ((iteration % 30) == 0) {
            LD_LOG(L"TrayMonitor: pass %u finished in %llu ms (ok=%d)", iteration,
                   GetTickCount64() - started, ok ? 1 : 0);
        }

        std::vector<TrayAppIcon> revalidatedOld;
        if (!ok && !runningByExe.empty()) {
            // Enumeration failed: never republish the previous snapshot on trust - a stale entry for a
            // program that has exited must not survive a broken pass. Validated outside the cache lock so
            // the UI thread is never blocked on the process scan.
            std::vector<TrayAppIcon> previous;
            {
                std::lock_guard<std::mutex> lock(TrayCache().mutex);
                previous = TrayCache().list;
            }
            revalidatedOld.reserve(previous.size());
            for (const auto& item : previous) {
                if (CheckTrayLiveness(item, runningByExe) != TrayLiveness::OwnerGone) revalidatedOld.push_back(item);
            }
        }

        {
            auto& cache = TrayCache();
            std::lock_guard<std::mutex> lock(cache.mutex);
            if (ok) {
                cache.list = std::move(list);
            } else {
                cache.list = std::move(revalidatedOld);
            }
            cache.published = true;
        }
        TrayCache().publishedCond.notify_all();

        // Wait, and keep this thread's message queue drained: it owns the message-only probe window.
        MsgWaitForMultipleObjectsEx(0, nullptr, kTrayPollIntervalMs, QS_ALLINPUT, MWMO_INPUTAVAILABLE);
        MSG msg{};
        while (PeekMessageW(&msg, nullptr, 0, 0, PM_REMOVE)) {
            TranslateMessage(&msg);
            DispatchMessageW(&msg);
        }
    }
}

void StartTrayWorker() {
    if (HANDLE h = CreateThread(nullptr, 0, [](LPVOID) -> DWORD {
            TrayWorkerLoop();
            return 0;
        }, nullptr, 0, nullptr)) {
        TrayCache().workerStarted = true;
        CloseHandle(h);
    }
}

}  // namespace

void SuppressTrayApp(std::wstring_view key) {
    if (key.empty()) return;
    std::wstring normalized = NormalizeKey(key);
    {
        std::lock_guard<std::mutex> lock(g_suppressMutex);
        g_suppressedKeys[normalized] = GetTickCount64() + kSuppressCeilingMs;
    }
    // Drop it from the snapshot the UI reads as well: a redraw before the next scan would otherwise
    // bring the icon straight back.
    auto& cache = TrayCache();
    std::lock_guard<std::mutex> lock(cache.mutex);
    cache.list.erase(std::remove_if(cache.list.begin(), cache.list.end(),
                                    [&](const TrayAppIcon& item) { return item.key == normalized; }),
                     cache.list.end());
}

void StartTrayEnumerationAsync() {
    auto& cache = TrayCache();
    std::call_once(cache.workerOnce, StartTrayWorker);
}

size_t CountHiddenTrayIcons(const std::vector<TrayAppIcon>& live, const std::vector<std::wstring>& hiddenKeys) {
    if (live.empty() || hiddenKeys.empty()) return 0;
    // Count icons, not apps: one executable can own several notification icons and hiding its key hides
    // all of them. Both sides are normalised so the result never depends on how a key was spelled.
    std::vector<std::wstring> wanted;
    wanted.reserve(hiddenKeys.size());
    for (const auto& key : hiddenKeys) {
        wanted.push_back(NormalizeKey(key));
    }
    size_t count = 0;
    for (const auto& item : live) {
        const std::wstring norm = NormalizeKey(item.key);
        if (std::find(wanted.begin(), wanted.end(), norm) != wanted.end()) {
            ++count;
        }
    }
    return count;
}

std::vector<TrayAppIcon> EnumerateRunningTrayApps() {
    auto& cache = TrayCache();
    std::call_once(cache.workerOnce, StartTrayWorker);
    // Never waits: the snapshot published so far is returned and the caller re-reads it on its next
    // tick. Waiting here meant 500 ms of frozen UI on every cold boot, for icons that the shell had not
    // even created yet.
    std::lock_guard<std::mutex> lock(cache.mutex);
    return cache.list;
}

bool TrayLiveNameMatches(std::wstring_view liveName, const std::vector<std::wstring>& candidates) {
    auto normalize = [](std::wstring_view s) -> std::wstring {
        std::wstring out;
        out.reserve(s.size());
        bool pendingSpace = false;
        for (const wchar_t ch : s) {
            if (iswspace(static_cast<wint_t>(ch))) {
                pendingSpace = !out.empty();
            } else {
                if (pendingSpace) out.push_back(L' ');
                pendingSpace = false;
                out.push_back(static_cast<wchar_t>(std::towlower(ch)));
            }
        }
        return out;
    };
    auto isBreak = [](wchar_t ch) noexcept {
        return ch == L'\0' || iswspace(static_cast<wint_t>(ch)) || ch == L'-' || ch == L'_' || ch == L'(' ||
               ch == L'（' || ch == L'[' || ch == L'［' || ch == L':' || ch == L'|' || ch == L'·' || ch == L'@';
    };

    const std::wstring a = normalize(liveName);
    if (a.size() < 2) return false;
    for (const auto& raw : candidates) {
        const std::wstring b = normalize(raw);
        if (b.size() < 2) continue;
        if (a == b) return true;
        const std::wstring& shorter = a.size() < b.size() ? a : b;
        const std::wstring& longer = a.size() < b.size() ? b : a;
        if (longer.compare(0, shorter.size(), shorter) == 0 && isBreak(longer[shorter.size()])) return true;
    }
    return false;
}

std::vector<uint8_t> NormalizeIconBgraBounds(const std::vector<uint8_t>& srcPbgra, int srcW, int srcH, int dstSize) {
    if (srcW <= 0 || srcH <= 0 || dstSize <= 0) return {};
    const size_t expected = static_cast<size_t>(srcW) * static_cast<size_t>(srcH) * 4u;
    if (srcPbgra.size() != expected) return {};

    auto findBounds = [&](uint8_t alphaThresh, int& minX, int& minY, int& maxX, int& maxY) -> bool {
        minX = srcW;
        minY = srcH;
        maxX = -1;
        maxY = -1;
        for (int y = 0; y < srcH; ++y) {
            for (int x = 0; x < srcW; ++x) {
                const uint8_t a = srcPbgra[(static_cast<size_t>(y) * srcW + x) * 4u + 3u];
                if (a >= alphaThresh) {
                    minX = std::min(minX, x);
                    minY = std::min(minY, y);
                    maxX = std::max(maxX, x);
                    maxY = std::max(maxY, y);
                }
            }
        }
        return maxX >= minX && maxY >= minY;
    };

    int minX = 0, minY = 0, maxX = -1, maxY = -1;
    if (!findBounds(24, minX, minY, maxX, maxY)) {
        if (!findBounds(1, minX, minY, maxX, maxY)) {
            return std::vector<uint8_t>(static_cast<size_t>(dstSize) * static_cast<size_t>(dstSize) * 4u, 0);
        }
    }

    const int contentW = std::max(1, maxX - minX + 1);
    const int contentH = std::max(1, maxY - minY + 1);
    size_t solidCount = 0;
    for (int y = minY; y <= maxY; ++y) {
        for (int x = minX; x <= maxX; ++x) {
            if (srcPbgra[(static_cast<size_t>(y) * srcW + x) * 4u + 3u] >= 128) {
                ++solidCount;
            }
        }
    }
    const float fillRatio = static_cast<float>(solidCount) / static_cast<float>(contentW * contentH);
    const float t = std::clamp((fillRatio - 0.55f) / 0.33f, 0.0f, 1.0f);
    const float targetSpan = static_cast<float>(dstSize) * (0.90f - 0.10f * t);

    // Preserve 1px antialiased margin around detected visible ink
    minX = std::max(0, minX - 1);
    minY = std::max(0, minY - 1);
    maxX = std::min(srcW - 1, maxX + 1);
    maxY = std::min(srcH - 1, maxY + 1);
    const int cropW = std::max(1, maxX - minX + 1);
    const int cropH = std::max(1, maxY - minY + 1);

    const float scale = targetSpan / static_cast<float>(std::max(cropW, cropH));
    const int dstW = std::clamp(static_cast<int>(std::lround(static_cast<float>(cropW) * scale)), 1, dstSize);
    const int dstH = std::clamp(static_cast<int>(std::lround(static_cast<float>(cropH) * scale)), 1, dstSize);
    const int offX = (dstSize - dstW) / 2;
    const int offY = (dstSize - dstH) / 2;

    std::vector<uint8_t> dst(static_cast<size_t>(dstSize) * static_cast<size_t>(dstSize) * 4u, 0);
    const bool downscale = (cropW > dstW || cropH > dstH);

    for (int dy = 0; dy < dstH; ++dy) {
        for (int dx = 0; dx < dstW; ++dx) {
            float cb = 0.0f, cg = 0.0f, cr = 0.0f, ca = 0.0f;
            if (downscale) {
                const float sx0 = static_cast<float>(dx) * static_cast<float>(cropW) / static_cast<float>(dstW);
                const float sx1 = static_cast<float>(dx + 1) * static_cast<float>(cropW) / static_cast<float>(dstW);
                const float sy0 = static_cast<float>(dy) * static_cast<float>(cropH) / static_cast<float>(dstH);
                const float sy1 = static_cast<float>(dy + 1) * static_cast<float>(cropH) / static_cast<float>(dstH);
                const int ix0 = std::clamp(static_cast<int>(std::floor(sx0)), 0, cropW - 1);
                const int ix1 = std::clamp(static_cast<int>(std::ceil(sx1)) - 1, ix0, cropW - 1);
                const int iy0 = std::clamp(static_cast<int>(std::floor(sy0)), 0, cropH - 1);
                const int iy1 = std::clamp(static_cast<int>(std::ceil(sy1)) - 1, iy0, cropH - 1);
                float totalW = 0.0f;
                for (int iy = iy0; iy <= iy1; ++iy) {
                    const float wy = std::min(sy1, static_cast<float>(iy + 1)) - std::max(sy0, static_cast<float>(iy));
                    if (wy <= 0.0f) continue;
                    for (int ix = ix0; ix <= ix1; ++ix) {
                        const float wx = std::min(sx1, static_cast<float>(ix + 1)) - std::max(sx0, static_cast<float>(ix));
                        if (wx <= 0.0f) continue;
                        const float w = wx * wy;
                        const size_t si = (static_cast<size_t>(minY + iy) * srcW + (minX + ix)) * 4u;
                        cb += static_cast<float>(srcPbgra[si + 0]) * w;
                        cg += static_cast<float>(srcPbgra[si + 1]) * w;
                        cr += static_cast<float>(srcPbgra[si + 2]) * w;
                        ca += static_cast<float>(srcPbgra[si + 3]) * w;
                        totalW += w;
                    }
                }
                if (totalW > 0.0f) {
                    cb /= totalW;
                    cg /= totalW;
                    cr /= totalW;
                    ca /= totalW;
                }
            } else {
                const float fx = std::clamp(
                    (static_cast<float>(dx) + 0.5f) * static_cast<float>(cropW) / static_cast<float>(dstW) - 0.5f,
                    0.0f, static_cast<float>(cropW - 1));
                const float fy = std::clamp(
                    (static_cast<float>(dy) + 0.5f) * static_cast<float>(cropH) / static_cast<float>(dstH) - 0.5f,
                    0.0f, static_cast<float>(cropH - 1));
                const int x0 = static_cast<int>(std::floor(fx));
                const int y0 = static_cast<int>(std::floor(fy));
                const int x1 = std::min(cropW - 1, x0 + 1);
                const int y1 = std::min(cropH - 1, y0 + 1);
                const float tx = fx - static_cast<float>(x0);
                const float ty = fy - static_cast<float>(y0);
                const float w00 = (1.0f - tx) * (1.0f - ty);
                const float w10 = tx * (1.0f - ty);
                const float w01 = (1.0f - tx) * ty;
                const float w11 = tx * ty;
                const size_t i00 = (static_cast<size_t>(minY + y0) * srcW + (minX + x0)) * 4u;
                const size_t i10 = (static_cast<size_t>(minY + y0) * srcW + (minX + x1)) * 4u;
                const size_t i01 = (static_cast<size_t>(minY + y1) * srcW + (minX + x0)) * 4u;
                const size_t i11 = (static_cast<size_t>(minY + y1) * srcW + (minX + x1)) * 4u;
                cb = srcPbgra[i00 + 0] * w00 + srcPbgra[i10 + 0] * w10 + srcPbgra[i01 + 0] * w01 + srcPbgra[i11 + 0] * w11;
                cg = srcPbgra[i00 + 1] * w00 + srcPbgra[i10 + 1] * w10 + srcPbgra[i01 + 1] * w01 + srcPbgra[i11 + 1] * w11;
                cr = srcPbgra[i00 + 2] * w00 + srcPbgra[i10 + 2] * w10 + srcPbgra[i01 + 2] * w01 + srcPbgra[i11 + 2] * w11;
                ca = srcPbgra[i00 + 3] * w00 + srcPbgra[i10 + 3] * w10 + srcPbgra[i01 + 3] * w01 + srcPbgra[i11 + 3] * w11;
            }

            const uint8_t aOut = static_cast<uint8_t>(std::clamp(std::lround(ca), 0L, 255L));
            const size_t di = (static_cast<size_t>(offY + dy) * dstSize + (offX + dx)) * 4u;
            dst[di + 0] = static_cast<uint8_t>(std::clamp(std::lround(cb), 0L, static_cast<long>(aOut)));
            dst[di + 1] = static_cast<uint8_t>(std::clamp(std::lround(cg), 0L, static_cast<long>(aOut)));
            dst[di + 2] = static_cast<uint8_t>(std::clamp(std::lround(cr), 0L, static_cast<long>(aOut)));
            dst[di + 3] = aOut;
        }
    }
    return dst;
}

std::vector<uint8_t> ExtractExeIconBgra(const std::wstring& exePath, IWICImagingFactory* wic, int pixelSize) {
    std::vector<uint8_t> pixels;
    if (exePath.empty() || !wic || pixelSize <= 0) return pixels;

    const int reqSize = std::max(64, pixelSize * 2);
    HICON hIcon = nullptr;
    UINT iconId = 0;
    if (PrivateExtractIconsW(exePath.c_str(), 0, reqSize, reqSize, &hIcon, &iconId, 1, 0) == 0 || !hIcon) {
        SHFILEINFOW sfi{};
        if (SHGetFileInfoW(exePath.c_str(), FILE_ATTRIBUTE_NORMAL, &sfi, sizeof(sfi),
                           SHGFI_ICON | SHGFI_LARGEICON | SHGFI_USEFILEATTRIBUTES)) {
            hIcon = sfi.hIcon;
        }
    }
    if (!hIcon) return pixels;

    winrt::com_ptr<IWICBitmap> wicBmp;
    if (SUCCEEDED(wic->CreateBitmapFromHICON(hIcon, wicBmp.put())) && wicBmp) {
        UINT bw = 0, bh = 0;
        if (SUCCEEDED(wicBmp->GetSize(&bw, &bh)) && bw > 0 && bh > 0) {
            winrt::com_ptr<IWICBitmapSource> src = wicBmp;
            UINT sw = bw;
            UINT sh = bh;
            if (std::max(bw, bh) > 128u) {
                winrt::com_ptr<IWICBitmapScaler> scaler;
                if (SUCCEEDED(wic->CreateBitmapScaler(scaler.put())) && scaler &&
                    SUCCEEDED(scaler->Initialize(wicBmp.get(), 128u, 128u, WICBitmapInterpolationModeFant))) {
                    src = scaler;
                    sw = 128u;
                    sh = 128u;
                }
            }
            winrt::com_ptr<IWICFormatConverter> conv;
            if (SUCCEEDED(wic->CreateFormatConverter(conv.put())) && conv &&
                SUCCEEDED(conv->Initialize(src.get(), GUID_WICPixelFormat32bppPBGRA, WICBitmapDitherTypeNone, nullptr,
                                           0.0, WICBitmapPaletteTypeCustom))) {
                std::vector<uint8_t> raw(static_cast<size_t>(sw) * static_cast<size_t>(sh) * 4u);
                if (SUCCEEDED(conv->CopyPixels(nullptr, sw * 4u, static_cast<UINT>(raw.size()), raw.data()))) {
                    pixels = NormalizeIconBgraBounds(raw, static_cast<int>(sw), static_cast<int>(sh), pixelSize);
                }
            }
        }
    }
    DestroyIcon(hIcon);
    return pixels;
}

std::vector<uint8_t> ConvertBgraToMonochrome(const std::vector<uint8_t>& srcPbgra, int pixelSize, bool darkSurface) {
    if (pixelSize <= 0) return {};
    const size_t expected = static_cast<size_t>(pixelSize) * static_cast<size_t>(pixelSize) * 4u;
    if (srcPbgra.size() != expected) return {};

    const size_t pxCount = static_cast<size_t>(pixelSize) * static_cast<size_t>(pixelSize);
    float minL = 1.0f;
    float maxL = 0.0f;
    float sumL = 0.0f;
    float sumA = 0.0f;

    for (size_t i = 0; i < pxCount; ++i) {
        const uint8_t a = srcPbgra[i * 4 + 3];
        if (a < 24) continue;
        const float af = static_cast<float>(a);
        const float b = std::min(255.0f, static_cast<float>(srcPbgra[i * 4 + 0]) * 255.0f / af);
        const float g = std::min(255.0f, static_cast<float>(srcPbgra[i * 4 + 1]) * 255.0f / af);
        const float r = std::min(255.0f, static_cast<float>(srcPbgra[i * 4 + 2]) * 255.0f / af);
        const float luma = (0.299f * r + 0.587f * g + 0.114f * b) / 255.0f;
        minL = std::min(minL, luma);
        maxL = std::max(maxL, luma);
        sumL += luma * (af / 255.0f);
        sumA += (af / 255.0f);
    }

    if (sumA <= 0.001f) return srcPbgra;

    const float meanL = sumL / sumA;
    const float span = maxL - minL;
    std::vector<uint8_t> dst(expected, 0);

    for (size_t i = 0; i < pxCount; ++i) {
        const uint8_t a = srcPbgra[i * 4 + 3];
        if (a == 0) continue;

        const float af = static_cast<float>(a);
        const float b = std::min(255.0f, static_cast<float>(srcPbgra[i * 4 + 0]) * 255.0f / af);
        const float g = std::min(255.0f, static_cast<float>(srcPbgra[i * 4 + 1]) * 255.0f / af);
        const float r = std::min(255.0f, static_cast<float>(srcPbgra[i * 4 + 2]) * 255.0f / af);
        const float luma = (0.299f * r + 0.587f * g + 0.114f * b) / 255.0f;

        float gray01 = 0.0f;
        if (span < 0.18f) {
            gray01 = darkSurface ? 0.98f : 0.07f;
        } else {
            const float n = std::clamp((luma - minL) / span, 0.0f, 1.0f);
            const float meanN = std::clamp((meanL - minL) / span, 0.0f, 1.0f);
            float c = std::clamp((n - 0.5f) * 1.25f + 0.5f, 0.0f, 1.0f);
            if (darkSurface) {
                if (meanN < 0.45f) c = 1.0f - c;
                gray01 = 0.16f + 0.83f * c;
            } else {
                if (meanN > 0.55f) c = 1.0f - c;
                gray01 = 0.06f + 0.86f * c;
            }
        }

        const uint8_t v = static_cast<uint8_t>(std::clamp(std::lround(gray01 * af), 0L, static_cast<long>(a)));
        dst[i * 4 + 0] = v;
        dst[i * 4 + 1] = v;
        dst[i * 4 + 2] = v;
        dst[i * 4 + 3] = a;
    }
    return dst;
}

bool IsTrayHelperExeName(std::wstring_view exeStem) noexcept {
    if (exeStem.empty()) return false;
    static constexpr const wchar_t* kHelperTokens[] = {
        L"applauncher", L"launcher", L"systemtray", L"systray", L"tray",
        L"helper",      L"daemon",   L"agent",      L"broker",  L"monitor",
        L"notifier",    L"service",  L"background",
    };
    for (const wchar_t* tok : kHelperTokens) {
        if (ContainsIgnoreCase(exeStem, tok)) return true;
    }
    return false;
}

std::wstring ResolveTrayAppTargetExe(const std::wstring& exePath, const std::wstring& displayName) {
    if (exePath.empty()) return {};
    std::error_code ec;
    const std::filesystem::path p(exePath);
    const std::filesystem::path dir = p.parent_path();
    const std::wstring stem = p.stem().wstring();
    if (!IsTrayHelperExeName(stem)) return exePath;

    auto isRegularExe = [&](const std::filesystem::path& cand) -> bool {
        if (cand.empty()) return false;
        const DWORD attr = GetFileAttributesW(cand.c_str());
        return attr != INVALID_FILE_ATTRIBUTES && !(attr & FILE_ATTRIBUTE_DIRECTORY);
    };
    auto isExcludedSibling = [&](const std::wstring& s) -> bool {
        if (s.empty()) return true;
        static constexpr const wchar_t* kExcl[] = {L"unins", L"crash", L"update", L"elevat", L"setup"};
        for (const wchar_t* e : kExcl) {
            if (ContainsIgnoreCase(s, e)) return true;
        }
        return IsTrayHelperExeName(s);
    };

    auto searchDir = [&](const std::filesystem::path& folder, bool allowLargestFallback) -> std::wstring {
        if (folder.empty()) return {};
        if (!displayName.empty()) {
            const std::filesystem::path named = folder / (displayName + L".exe");
            if (isRegularExe(named) && !isExcludedSibling(displayName)) return named.wstring();
        }
        static constexpr const wchar_t* kSuffixes[] = {
            L"applauncher", L"launcher", L"systemtray", L"systray", L"tray",
            L"helper",      L"daemon",   L"agent",      L"service",
        };
        const std::wstring stemLow = NormalizeKey(stem);
        for (const wchar_t* suf : kSuffixes) {
            const size_t slen = wcslen(suf);
            if (stemLow.size() > slen && stemLow.compare(stemLow.size() - slen, slen, suf) == 0) {
                std::wstring prefix = stem.substr(0, stem.size() - slen);
                while (!prefix.empty() && (prefix.back() == L'_' || prefix.back() == L'-' || prefix.back() == L' ')) {
                    prefix.pop_back();
                }
                if (!prefix.empty()) {
                    const std::filesystem::path prefExe = folder / (prefix + L".exe");
                    if (isRegularExe(prefExe) && !isExcludedSibling(prefix)) return prefExe.wstring();
                }
            }
        }
        if (allowLargestFallback) {
            std::wstring bestPath;
            uintmax_t bestSize = 0;
            for (const auto& entry : std::filesystem::directory_iterator(
                     folder, std::filesystem::directory_options::skip_permission_denied, ec)) {
                if (ec || !entry.is_regular_file(ec)) continue;
                if (!EqualsIgnoreCase(entry.path().extension().wstring(), L".exe")) continue;
                if (isExcludedSibling(entry.path().stem().wstring())) continue;
                const uintmax_t sz = entry.file_size(ec);
                if (!ec && sz > bestSize) {
                    bestSize = sz;
                    bestPath = entry.path().wstring();
                }
            }
            if (!bestPath.empty()) return bestPath;
        }
        return {};
    };

    if (auto found = searchDir(dir, true); !found.empty()) return found;
    if (dir.has_parent_path() && dir.parent_path() != dir) {
        if (auto foundParent = searchDir(dir.parent_path(), false); !foundParent.empty()) return foundParent;
    }
    return exePath;
}

void ActivateTrayApp(const TrayAppIcon& item) {
    if (item.win10TrayHwnd && IsWindow(item.win10TrayHwnd) && item.win10CallbackMsg != 0) {
        PostMessageW(item.win10TrayHwnd, item.win10CallbackMsg, static_cast<WPARAM>(item.win10Uid), WM_LBUTTONUP);
        PostMessageW(item.win10TrayHwnd, item.win10CallbackMsg, static_cast<WPARAM>(item.win10Uid), WM_LBUTTONDBLCLK);
        return;
    }

    const std::wstring targetExe = ResolveTrayAppTargetExe(item.exePath, item.name);
    const std::unordered_set<DWORD> pids = CollectPidsForExes({item.exePath, targetExe}, item.pid);

    struct SearchCtx {
        const std::unordered_set<DWORD>* pids;
        HWND bestVisibleHwnd;
        int bestVisibleScore;
        HWND bestHiddenHwnd;
        int bestHiddenScore;
    } ctx{&pids, nullptr, -1, nullptr, -1};

    if (!pids.empty()) {
        EnumWindows(
            [](HWND hwnd, LPARAM lp) -> BOOL {
                auto* c = reinterpret_cast<SearchCtx*>(lp);
                DWORD pid = 0;
                GetWindowThreadProcessId(hwnd, &pid);
                if (c->pids->count(pid) == 0) return TRUE;

                const LONG_PTR exStyle = GetWindowLongPtrW(hwnd, GWL_EXSTYLE);
                if (GetWindow(hwnd, GW_OWNER) != nullptr && !(exStyle & WS_EX_APPWINDOW)) return TRUE;
                if ((exStyle & WS_EX_TOOLWINDOW) && !(exStyle & WS_EX_APPWINDOW)) return TRUE;
                if ((exStyle & WS_EX_NOACTIVATE) != 0) return TRUE;

                DWORD cloaked = 0;
                if (SUCCEEDED(DwmGetWindowAttribute(hwnd, DWMWA_CLOAKED, &cloaked, sizeof(cloaked))) && cloaked != 0) {
                    return TRUE;
                }

                wchar_t cls[128]{};
                const int clsLen = GetClassNameW(hwnd, cls, ARRAYSIZE(cls));
                if (clsLen <= 0 || IsIgnoredTrayWindowClass(std::wstring_view(cls, static_cast<size_t>(clsLen)))) {
                    return TRUE;
                }

                const bool iconic = (IsIconic(hwnd) != FALSE);
                const bool visible = (IsWindowVisible(hwnd) != FALSE);
                RECT rc{};
                if (!GetWindowRect(hwnd, &rc)) return TRUE;
                const int w = rc.right - rc.left;
                const int h = rc.bottom - rc.top;
                const LONG_PTR style = GetWindowLongPtrW(hwnd, GWL_STYLE);

                if (!iconic) {
                    if (w < 160 || h < 120) return TRUE;
                    if ((style & (WS_CAPTION | WS_THICKFRAME | WS_SYSMENU | WS_MINIMIZEBOX | WS_MAXIMIZEBOX)) == 0) {
                        return TRUE;
                    }
                }

                const int titleLen = GetWindowTextLengthW(hwnd);
                if (titleLen == 0 && !iconic && (w < 300 || h < 200)) return TRUE;

                int score = (titleLen > 0) ? 200 : 0;
                if (exStyle & WS_EX_APPWINDOW) score += 50;
                if (style & WS_CAPTION) score += 30;
                if (!iconic && w > 0 && h > 0) {
                    const int64_t area = static_cast<int64_t>(w) * static_cast<int64_t>(h);
                    score += static_cast<int>(std::min<int64_t>(40, area / 50000));
                }

                if (visible) {
                    score += iconic ? 100 : 120;
                    if (score > c->bestVisibleScore) {
                        c->bestVisibleScore = score;
                        c->bestVisibleHwnd = hwnd;
                    }
                } else if (w >= 300 && h >= 200) {
                    score += 95;
                    if (score > c->bestHiddenScore) {
                        c->bestHiddenScore = score;
                        c->bestHiddenHwnd = hwnd;
                    }
                }
                return TRUE;
            },
            reinterpret_cast<LPARAM>(&ctx));
    }

    if (ctx.bestVisibleHwnd && IsWindow(ctx.bestVisibleHwnd)) {
        ForceActivateVisibleWindowAsync(ctx.bestVisibleHwnd);
        return;
    }

    // For apps hidden to tray or backed by launcher daemons (e.g. GeminiAppLauncher -> Gemini.exe),
    // launch the resolved main app executable cleanly without freezing hidden framework windows.
    AllowSetForegroundWindow(ASFW_ANY);
    auto tryLaunch = [](const std::wstring& exe) -> bool {
        if (exe.empty()) return false;
        const std::wstring dir = std::filesystem::path(exe).parent_path().wstring();
        const HINSTANCE res = ShellExecuteW(nullptr, L"open", exe.c_str(), nullptr,
                                            dir.empty() ? nullptr : dir.c_str(), SW_SHOWNORMAL);
        return reinterpret_cast<intptr_t>(res) > 32;
    };

    bool launched = tryLaunch(targetExe);
    if (!launched && targetExe != item.exePath) {
        launched = tryLaunch(item.exePath);
    }

    if (!launched && ctx.bestHiddenHwnd && IsWindow(ctx.bestHiddenHwnd)) {
        ShowWindowAsync(ctx.bestHiddenHwnd, SW_SHOW);
        SetForegroundWindow(ctx.bestHiddenHwnd);
    }
}

namespace {

struct ProcTreeEntry {
    DWORD pid = 0;
    DWORD parent = 0;
    std::wstring imagePath;
};

std::vector<ProcTreeEntry> SnapshotProcessTree() {
    std::vector<ProcTreeEntry> out;
    HANDLE snap = CreateToolhelp32Snapshot(TH32CS_SNAPPROCESS, 0);
    if (snap == INVALID_HANDLE_VALUE) return out;
    PROCESSENTRY32W pe{};
    pe.dwSize = sizeof(pe);
    if (Process32FirstW(snap, &pe)) {
        do {
            if (pe.th32ProcessID <= 4) continue;
            ProcTreeEntry e;
            e.pid = pe.th32ProcessID;
            e.parent = pe.th32ParentProcessID;
            HANDLE hProc = OpenProcess(PROCESS_QUERY_LIMITED_INFORMATION, FALSE, pe.th32ProcessID);
            if (hProc) {
                wchar_t buf[MAX_PATH * 2]{};
                DWORD len = ARRAYSIZE(buf);
                if (QueryFullProcessImageNameW(hProc, 0, buf, &len) && len > 0) e.imagePath.assign(buf, len);
                CloseHandle(hProc);
            }
            out.push_back(std::move(e));
        } while (Process32NextW(snap, &pe));
    }
    CloseHandle(snap);
    return out;
}

// A tray icon is often owned by a helper whose real app is the parent, and apps like WeChat or Electron
// shells leave renderer/subprocess children behind when the owner dies. Both directions are walked so
// "close" reaches the whole group.
std::unordered_set<DWORD> ExpandToProcessGroup(const std::unordered_set<DWORD>& roots,
                                               const std::vector<ProcTreeEntry>& tree) {
    std::unordered_set<DWORD> group = roots;
    for (bool changed = true; changed;) {
        changed = false;
        for (const auto& e : tree) {
            if (group.count(e.pid) != 0) continue;
            if (group.count(e.parent) != 0) {
                group.insert(e.pid);
                changed = true;
            }
        }
    }
    // Walk up as well: a child that owns the icon must take its app down with it.
    for (const auto& e : tree) {
        if (roots.count(e.pid) == 0) continue;
        DWORD parent = e.parent;
        for (int depth = 0; depth < 8 && parent > 4; ++depth) {
            const ProcTreeEntry* found = nullptr;
            for (const auto& cand : tree) {
                if (cand.pid == parent) {
                    found = &cand;
                    break;
                }
            }
            if (!found) break;
            if (found->imagePath.empty()) break;   // unknown identity: never escalate to it
            if (IsIgnoredTrayProcessName(NormalizeKey(found->imagePath))) break;
            group.insert(found->pid);
            parent = found->parent;
        }
    }
    return group;
}

// true = still running. An access-denied handle is also treated as running: claiming an exit that was
// never observed would leave a tray entry behind with no explanation.
bool IsProcessAlive(DWORD pid) {
    HANDLE h = OpenProcess(SYNCHRONIZE | PROCESS_QUERY_LIMITED_INFORMATION, FALSE, pid);
    if (!h) return GetLastError() == ERROR_ACCESS_DENIED;
    const DWORD wait = WaitForSingleObject(h, 0);
    CloseHandle(h);
    return wait == WAIT_TIMEOUT;
}

int ProcessDepth(DWORD pid, const std::vector<ProcTreeEntry>& tree) {
    int depth = 0;
    DWORD current = pid;
    for (int i = 0; i < 12; ++i) {
        DWORD parent = 0;
        for (const auto& e : tree) {
            if (e.pid == current) {
                parent = e.parent;
                break;
            }
        }
        if (parent <= 4 || parent == current) break;
        current = parent;
        ++depth;
    }
    return depth;
}

// Close an app the way the user means it: the program must be gone when the call is done.
//  1. WM_CLOSE every top-level window it owns, so apps that flush state on exit still do.
//  2. Wait briefly. Apps that live in the tray by design (WeChat, Electron shells) keep running here:
//     their window closes and the process stays behind, which is exactly the case that used to leave a
//     dead-looking icon in the bar.
//  3. Terminate whatever is left, children first. Nothing else in the group is spared: killing only the
//     icon owner left the sibling processes alive and the icon came straight back.
void CloseTrayAppBlocking(const TrayAppIcon& item) {
    const std::wstring targetExe = ResolveTrayAppTargetExe(item.exePath, item.name);
    const std::unordered_set<DWORD> roots = CollectPidsForExes({item.exePath, targetExe}, item.pid);
    if (roots.empty()) return;

    const std::vector<ProcTreeEntry> tree = SnapshotProcessTree();
    std::unordered_set<DWORD> group = ExpandToProcessGroup(roots, tree);
    group.erase(GetCurrentProcessId());
    // Never touch the shell or the window manager, whatever the caller passed in.
    for (const auto& e : tree) {
        if (group.count(e.pid) != 0 && IsIgnoredTrayProcessName(NormalizeKey(e.imagePath))) group.erase(e.pid);
    }
    if (group.empty()) return;

    struct CloseCtx {
        const std::unordered_set<DWORD>* group;
        int posted;
    } ctx{&group, 0};

    EnumWindows(
        [](HWND hwnd, LPARAM lp) -> BOOL {
            auto* c = reinterpret_cast<CloseCtx*>(lp);
            DWORD pid = 0;
            GetWindowThreadProcessId(hwnd, &pid);
            if (c->group->count(pid) == 0) return TRUE;
            wchar_t cls[128]{};
            const int clsLen = GetClassNameW(hwnd, cls, ARRAYSIZE(cls));
            if (clsLen > 0 && !IsIgnoredTrayWindowClass(std::wstring_view(cls, static_cast<size_t>(clsLen)))) {
                PostMessageW(hwnd, WM_CLOSE, 0, 0);
                ++c->posted;
            }
            return TRUE;
        },
        reinterpret_cast<LPARAM>(&ctx));

    // An app that already dropped its windows (WeChat, Electron shells, anything living in the tray) has
    // nothing to close, so there is nothing to wait for: force it at once. Only a live window earns the
    // grace period, and it is short because the user expects the icon to be gone, not to watch a spinner.
    constexpr int kPolls = 20;       // <= 800 ms
    constexpr DWORD kPollStepMs = 40;
    for (int i = 0; ctx.posted > 0 && i < kPolls; ++i) {
        bool anyAlive = false;
        for (const DWORD pid : group) {
            if (IsProcessAlive(pid)) {
                anyAlive = true;
                break;
            }
        }
        if (!anyAlive) {
            LD_LOG(L"TrayClose: %s exited after WM_CLOSE (%d windows posted)", item.key.c_str(), ctx.posted);
            return;
        }
        Sleep(kPollStepMs);
    }

    std::vector<DWORD> survivors;
    survivors.reserve(group.size());
    for (const DWORD pid : group) {
        if (IsProcessAlive(pid)) survivors.push_back(pid);
    }
    std::sort(survivors.begin(), survivors.end(), [&](DWORD a, DWORD b) {
        return ProcessDepth(a, tree) > ProcessDepth(b, tree);   // children first: a dying parent cannot respawn
    });

    int killed = 0;
    for (const DWORD pid : survivors) {
        HANDLE hProc = OpenProcess(PROCESS_TERMINATE | SYNCHRONIZE | PROCESS_QUERY_LIMITED_INFORMATION, FALSE, pid);
        if (!hProc) {
            LD_LOG(L"TrayClose: %s pid=%lu cannot be terminated (err=%lu)", item.key.c_str(), pid, GetLastError());
            continue;
        }
        // PIDs are recycled. Confirm this is still the process the group was built from before killing
        // it, otherwise the wait above could hand a brand-new process someone else's death sentence.
        std::wstring expected;
        for (const auto& e : tree) {
            if (e.pid == pid) {
                expected = NormalizeKey(e.imagePath);
                break;
            }
        }
        if (!expected.empty()) {
            wchar_t buf[MAX_PATH * 2]{};
            DWORD len = ARRAYSIZE(buf);
            const bool sameImage = QueryFullProcessImageNameW(hProc, 0, buf, &len) && len > 0 &&
                                   NormalizeKey(std::wstring(buf, len)) == expected;
            if (!sameImage) {
                CloseHandle(hProc);
                continue;
            }
        }
        if (TerminateProcess(hProc, 0)) {
            ++killed;
            WaitForSingleObject(hProc, 500);
        } else {
            const DWORD err = GetLastError();
            if (!IsProcessAlive(pid)) {
                ++killed;   // exited between the liveness check and the kill
            } else {
                LD_LOG(L"TrayClose: %s pid=%lu TerminateProcess failed (err=%lu)", item.key.c_str(), pid, err);
            }
        }
        CloseHandle(hProc);
    }

    int survived = 0;
    for (const DWORD pid : group) {
        if (IsProcessAlive(pid)) ++survived;
    }
    LD_LOG(L"TrayClose: %s forced %d of %zu process(es) (windows posted=%d, still running=%d)", item.key.c_str(),
           killed, survivors.size(), ctx.posted, survived);
}

}  // namespace

void CloseTrayApp(const TrayAppIcon& item) {
    // The close sequence waits up to ~2 s for the app to wind down. Running it on the caller's thread
    // would freeze the dock and the top bar for that long, so it owns a worker of its own.
    try {
        std::thread([item]() { CloseTrayAppBlocking(item); }).detach();
    } catch (...) {
        CloseTrayAppBlocking(item);
    }
}

}  // namespace litedock

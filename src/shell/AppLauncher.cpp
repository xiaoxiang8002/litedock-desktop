#include "pch.h"

#include "core/Log.h"
#include "shell/AppLauncher.h"
#include "shell/StartupTask.h"

namespace litedock {

namespace {

constexpr wchar_t kRunRegPath[] = L"Software\\Microsoft\\Windows\\CurrentVersion\\Run";
constexpr wchar_t kRunValueName[] = L"LiteDock";

std::wstring FileStem(const std::wstring& path) {
    std::filesystem::path p(path);
    std::wstring stem = p.stem().wstring();
    if (stem.empty()) stem = p.filename().wstring();
    return stem.empty() ? path : stem;
}

}  // namespace

// AppsFolder reports Win32 entries as paths relative to a known folder, e.g.
// "{6D809377-6AF0-444B-8957-A3773F02200E}\FlClash\FlClash.exe". That is not a path anything can open:
// ShellExecute fails on it and the explorer fallback opens Documents instead. Expand the GUID first.
std::wstring ExpandKnownFolderPath(const std::wstring& raw) {
    if (raw.size() < 38 || raw[0] != L'{') return raw;
    const size_t closePos = raw.find(L'}');
    if (closePos == std::wstring::npos || closePos < 10) return raw;

    const std::wstring guidStr = raw.substr(0, closePos + 1);
    KNOWNFOLDERID folderId{};
    if (FAILED(CLSIDFromString(guidStr.c_str(), &folderId))) return raw;

    PWSTR base = nullptr;
    if (FAILED(SHGetKnownFolderPath(folderId, 0, nullptr, &base)) || !base) return raw;

    std::wstring rest = raw.substr(closePos + 1);
    while (!rest.empty() && (rest.front() == L'\\' || rest.front() == L'/')) rest.erase(rest.begin());
    std::filesystem::path resolved = std::filesystem::path(base) / rest;
    CoTaskMemFree(base);
    return resolved.wstring();
}

bool LaunchApp(const std::wstring& rawPath, const std::wstring& args) {
    if (rawPath.empty()) return false;
    // A pinned entry may still carry a known-folder-relative name from an older config.
    const std::wstring path = ExpandKnownFolderPath(rawPath);
    const std::wstring low = NormalizeKey(path);
    if (low.rfind(L"shell:", 0) == 0 || low.rfind(L"::{", 0) == 0) {
        if (ShellExecuteW(nullptr, L"open", L"explorer.exe", path.c_str(), nullptr, SW_SHOWNORMAL) >
            reinterpret_cast<HINSTANCE>(32)) {
            return true;
        }
        return false;
    }

    if ((low == L"explorer.exe" || low.ends_with(L"\\explorer.exe")) && args.empty()) {
        if (ShellExecuteW(nullptr, L"open", L"explorer.exe", nullptr, nullptr, SW_SHOWNORMAL) >
            reinterpret_cast<HINSTANCE>(32)) {
            return true;
        }
    }

    SHELLEXECUTEINFOW sei{};
    sei.cbSize = sizeof(sei);
    sei.fMask = SEE_MASK_FLAG_NO_UI;
    sei.lpVerb = L"open";
    sei.lpFile = path.c_str();
    sei.lpParameters = args.empty() ? nullptr : args.c_str();
    sei.nShow = SW_SHOWNORMAL;

    std::wstring workDir;
    const bool isAliasOrUri = (low.find(L"\\windowsapps\\") != std::wstring::npos) ||
                              (low.find(L':') != std::wstring::npos && low.find(L":\\") == std::wstring::npos);
    if (!isAliasOrUri) {
        std::error_code ec;
        std::filesystem::path p(path);
        if (!p.parent_path().empty() && std::filesystem::is_directory(p.parent_path(), ec)) {
            workDir = p.parent_path().wstring();
            sei.lpDirectory = workDir.c_str();
        }
    }

    if (!ShellExecuteExW(&sei)) {
        LD_LOG(L"LaunchApp failed (%lu) for %s", static_cast<unsigned long>(GetLastError()), path.c_str());
        return false;
    }
    return true;
}

bool LaunchShellApp(const std::wstring& parsingName) {
    if (parsingName.empty()) return false;
    const std::wstring expanded = ExpandKnownFolderPath(parsingName);
    const std::wstring low = NormalizeKey(expanded);

    // Three kinds of target reach this function:
    //  - a real file (a shortcut's resolved executable, or a known-folder path once expanded);
    //  - a shell namespace name ("shell:...", "::{CLSID}" such as the Control Panel);
    //  - an AppsFolder id: an AUMID ("Pkg_hash!App") or a bare id ("app.motrix.native", "egolite").
    // Only a real file can go straight to ShellExecuteEx. Everything else has to be resolved inside the
    // AppsFolder namespace, which is what explorer does; handing a bare id to ShellExecuteEx fails and
    // its explorer fallback used to land on the Documents folder.
    const bool isShellName = low.rfind(L"shell:", 0) == 0 || low.rfind(L"::{", 0) == 0;
    const bool isFile = !isShellName && GetFileAttributesW(expanded.c_str()) != INVALID_FILE_ATTRIBUTES;
    const bool isAppsFolderId = !isShellName && !isFile && expanded.find(L'!') != std::wstring::npos;
    const bool isBareId = !isShellName && !isFile && !isAppsFolderId && expanded.find(L'\\') == std::wstring::npos &&
                          expanded.find(L'/') == std::wstring::npos;

    if (isFile) {
        SHELLEXECUTEINFOW sei{};
        sei.cbSize = sizeof(sei);
        sei.fMask = SEE_MASK_FLAG_NO_UI;
        sei.lpVerb = L"open";
        sei.lpFile = expanded.c_str();
        sei.nShow = SW_SHOWNORMAL;
        if (ShellExecuteExW(&sei)) return true;
        LD_LOG(L"LaunchShellApp: cannot run '%s' (err=%lu)", expanded.c_str(), GetLastError());
        return false;
    }

    if (!isShellName && !isAppsFolderId && !isBareId) {
        LD_LOG(L"LaunchShellApp: '%s' is neither a file nor an AppsFolder id", parsingName.c_str());
        return false;
    }

    // explorer resolves shell: names, CLSIDs and AppsFolder ids on both Windows 10 and 11.
    const std::wstring target = isShellName ? expanded : (L"shell:AppsFolder\\" + expanded);
    if (ShellExecuteW(nullptr, L"open", L"explorer.exe", target.c_str(), nullptr, SW_SHOWNORMAL) >
        reinterpret_cast<HINSTANCE>(32)) {
        return true;
    }
    LD_LOG(L"LaunchShellApp: explorer could not open '%s'", target.c_str());
    return false;
}

namespace {

std::wstring ReadRegString(HKEY hKey, const wchar_t* valueName) {
    DWORD type = 0;
    DWORD bytes = 0;
    if (RegQueryValueExW(hKey, valueName, nullptr, &type, nullptr, &bytes) != ERROR_SUCCESS ||
        (type != REG_SZ && type != REG_EXPAND_SZ) || bytes < sizeof(wchar_t)) {
        return {};
    }
    std::wstring buf(bytes / sizeof(wchar_t), L'\0');
    if (RegQueryValueExW(hKey, valueName, nullptr, &type, reinterpret_cast<LPBYTE>(buf.data()), &bytes) !=
        ERROR_SUCCESS) {
        return {};
    }
    while (!buf.empty() && buf.back() == L'\0') buf.pop_back();
    if (type == REG_EXPAND_SZ && !buf.empty()) {
        wchar_t exp[MAX_PATH * 2]{};
        const DWORD len = ExpandEnvironmentStringsW(buf.c_str(), exp, ARRAYSIZE(exp));
        if (len > 0 && len < ARRAYSIZE(exp)) return exp;
    }
    return buf;
}

bool LaunchUninstallCommand(HWND ownerHwnd, const std::wstring& rawCmd) {
    std::wstring cmd = rawCmd;
    while (!cmd.empty() && (cmd.front() == L' ' || cmd.front() == L'\t')) cmd.erase(cmd.begin());
    if (cmd.empty()) return false;

    std::wstring exe;
    std::wstring args;
    if (cmd.front() == L'"') {
        const size_t endQ = cmd.find(L'"', 1);
        if (endQ != std::wstring::npos) {
            exe = cmd.substr(1, endQ - 1);
            args = cmd.substr(endQ + 1);
        }
    } else {
        const size_t sp = cmd.find(L' ');
        if (sp == std::wstring::npos) {
            exe = cmd;
        } else {
            exe = cmd.substr(0, sp);
            args = cmd.substr(sp + 1);
        }
    }
    while (!args.empty() && (args.front() == L' ' || args.front() == L'\t')) args.erase(args.begin());

    // Convert MsiExec.exe /I{GUID} into /X{GUID} for uninstall
    if (NormalizeKey(exe).find(L"msiexec") != std::wstring::npos) {
        const size_t pos = args.find(L"/I");
        const size_t posLower = args.find(L"/i");
        if (pos != std::wstring::npos) args[pos + 1] = L'X';
        else if (posLower != std::wstring::npos) args[posLower + 1] = L'X';
    }

    SHELLEXECUTEINFOW sei{};
    sei.cbSize = sizeof(sei);
    sei.hwnd = ownerHwnd;
    sei.lpVerb = L"open";
    sei.lpFile = exe.c_str();
    sei.lpParameters = args.empty() ? nullptr : args.c_str();
    sei.nShow = SW_SHOWNORMAL;
    if (ShellExecuteExW(&sei)) return true;

    if (GetLastError() == ERROR_ELEVATION_REQUIRED) {
        sei.lpVerb = L"runas";
        return ShellExecuteExW(&sei) != FALSE;
    }
    return false;
}

std::wstring FindUninstallCommandInHive(HKEY rootHive, const std::wstring& subKeyPath,
                                        const std::wstring& normName, const std::wstring& normExeDir) {
    HKEY hUninstall = nullptr;
    if (RegOpenKeyExW(rootHive, subKeyPath.c_str(), 0, KEY_READ, &hUninstall) != ERROR_SUCCESS) {
        return {};
    }

    std::wstring bestPartial;
    wchar_t subName[256]{};
    for (DWORD idx = 0;; ++idx) {
        DWORD subLen = ARRAYSIZE(subName);
        if (RegEnumKeyExW(hUninstall, idx, subName, &subLen, nullptr, nullptr, nullptr, nullptr) != ERROR_SUCCESS) {
            break;
        }
        HKEY hApp = nullptr;
        if (RegOpenKeyExW(hUninstall, subName, 0, KEY_READ, &hApp) != ERROR_SUCCESS) continue;

        const std::wstring dispName = NormalizeKey(ReadRegString(hApp, L"DisplayName"));
        const std::wstring installLoc = NormalizeKey(ReadRegString(hApp, L"InstallLocation"));
        const std::wstring dispIcon = NormalizeKey(ReadRegString(hApp, L"DisplayIcon"));
        const std::wstring uninst = ReadRegString(hApp, L"UninstallString");
        RegCloseKey(hApp);

        if (uninst.empty() || dispName.empty()) continue;

        if (!normName.empty() && dispName == normName) {
            RegCloseKey(hUninstall);
            return uninst;
        }
        if (!normExeDir.empty() && normExeDir.size() > 10 &&
            ((!installLoc.empty() && normExeDir.find(installLoc) != std::wstring::npos) ||
             (!dispIcon.empty() && dispIcon.find(normExeDir) != std::wstring::npos))) {
            bestPartial = uninst;
        } else if (bestPartial.empty() && !normName.empty() && normName.size() >= 3 &&
                   (dispName.find(normName) != std::wstring::npos || normName.find(dispName) != std::wstring::npos)) {
            bestPartial = uninst;
        }
    }
    RegCloseKey(hUninstall);
    return bestPartial;
}

bool ContainsAnyStr(const std::wstring& hay, std::initializer_list<const wchar_t*> needles) {
    for (const wchar_t* n : needles) {
        if (hay.find(n) != std::wstring::npos) return true;
    }
    return false;
}

}  // namespace

bool IsProtectedSystemApp(const std::wstring& displayName, const std::wstring& targetPath,
                          const std::wstring& parsingName) {
    const std::wstring lowTarget = NormalizeKey(targetPath);
    const std::wstring lowParse = NormalizeKey(parsingName);
    const std::wstring lowName = NormalizeKey(displayName);
    const size_t pos = lowTarget.find_last_of(L"\\/");
    const std::wstring exe = (pos == std::wstring::npos) ? lowTarget : lowTarget.substr(pos + 1);

    if (lowTarget.find(L"\\windows\\") != std::wstring::npos &&
        lowTarget.find(L"\\windowsapps\\") == std::wstring::npos) {
        return true;
    }

    static constexpr const wchar_t* kSystemExes[] = {
        L"explorer.exe",   L"notepad.exe", L"calc.exe",      L"mspaint.exe",
        L"taskmgr.exe",    L"control.exe", L"cmd.exe",       L"powershell.exe",
        L"msedge.exe",     L"regedit.exe", L"mmc.exe",       L"mstsc.exe",
    };
    for (const wchar_t* sx : kSystemExes) {
        if (exe == sx) return true;
    }

    const std::wstring combined = lowTarget + L" " + lowParse;
    if (ContainsAnyStr(combined, {
            L"microsoft.windowsstore",       L"microsoft.windows.photos",
            L"microsoft.windowscalculator",  L"microsoft.windowsnotepad",
            L"microsoft.paint",              L"microsoft.windowscamera",
            L"microsoft.windowsalarms",      L"microsoft.screensketch",
            L"microsoft.windowsterminal",    L"microsoft.microsoftedge",
            L"microsoft.sechealthui",        L"microsoft.windows.sechealthui",
            L"microsoft.desktopappinstaller",L"microsoft.gethelp",
            L"microsoftwindows.client",      L"windows.immersivecontrolpanel",
            L"microsoft.windows.explorer",   L"microsoft.ui.",
            L"windows.cbspreview",           L"shell:recyclebinfolder",
            L"microsoft.screenclip",         L"microsoft.windowscommunicationsapps",
        })) {
        return true;
    }

    if (lowName == L"文件资源管理器" || lowName == L"microsoft store" || lowName == L"设置" ||
        lowName == L"控制面板" || lowName == L"任务管理器") {
        return true;
    }
    return false;
}

bool CanUninstallApp(const std::wstring& displayName, const std::wstring& targetPath,
                     const std::wstring& parsingName) {
    if (IsProtectedSystemApp(displayName, targetPath, parsingName)) return false;

    const std::wstring normName = NormalizeKey(displayName);
    std::wstring normExeDir;
    if (!targetPath.empty() && NormalizeKey(targetPath).rfind(L"shell:", 0) != 0) {
        std::filesystem::path p(targetPath);
        normExeDir = NormalizeKey(p.parent_path().wstring());
    }

    const std::pair<HKEY, const wchar_t*> hives[] = {
        {HKEY_CURRENT_USER, L"Software\\Microsoft\\Windows\\CurrentVersion\\Uninstall"},
        {HKEY_LOCAL_MACHINE, L"SOFTWARE\\Microsoft\\Windows\\CurrentVersion\\Uninstall"},
        {HKEY_LOCAL_MACHINE, L"SOFTWARE\\WOW6432Node\\Microsoft\\Windows\\CurrentVersion\\Uninstall"},
    };
    for (const auto& [hive, path] : hives) {
        if (!FindUninstallCommandInHive(hive, path, normName, normExeDir).empty()) {
            return true;
        }
    }

    // Third-party Microsoft Store / UWP package (AUMID contains '!')
    if (parsingName.find(L'!') != std::wstring::npos) {
        return true;
    }
    return false;
}

bool UninstallApp(HWND ownerHwnd, const std::wstring& displayName, const std::wstring& targetPath,
                  const std::wstring& parsingName) {
    const std::wstring normName = NormalizeKey(displayName);
    std::wstring normExeDir;
    if (!targetPath.empty() && NormalizeKey(targetPath).rfind(L"shell:", 0) != 0) {
        std::filesystem::path p(targetPath);
        normExeDir = NormalizeKey(p.parent_path().wstring());
    }

    const std::pair<HKEY, const wchar_t*> hives[] = {
        {HKEY_CURRENT_USER, L"Software\\Microsoft\\Windows\\CurrentVersion\\Uninstall"},
        {HKEY_LOCAL_MACHINE, L"SOFTWARE\\Microsoft\\Windows\\CurrentVersion\\Uninstall"},
        {HKEY_LOCAL_MACHINE, L"SOFTWARE\\WOW6432Node\\Microsoft\\Windows\\CurrentVersion\\Uninstall"},
    };
    for (const auto& [hive, path] : hives) {
        const std::wstring cmd = FindUninstallCommandInHive(hive, path, normName, normExeDir);
        if (!cmd.empty() && LaunchUninstallCommand(ownerHwnd, cmd)) {
            return true;
        }
    }

    (void)parsingName;
    return ShellExecuteW(ownerHwnd, L"open", L"ms-settings:appsfeatures", nullptr, nullptr, SW_SHOWNORMAL) >
           reinterpret_cast<HINSTANCE>(32);
}

std::optional<PinnedApp> ResolveDroppedFile(const std::wstring& filePath) {
    if (filePath.empty()) return std::nullopt;
    std::filesystem::path p(filePath);
    std::wstring ext = NormalizeKey(p.extension().wstring());

    PinnedApp out;
    out.name = FileStem(filePath);

    if (ext == L".lnk") {
        winrt::com_ptr<IShellLinkW> link;
        if (SUCCEEDED(CoCreateInstance(CLSID_ShellLink, nullptr, CLSCTX_INPROC_SERVER, IID_PPV_ARGS(link.put())))) {
            winrt::com_ptr<IPersistFile> pf;
            if (SUCCEEDED(link->QueryInterface(IID_PPV_ARGS(pf.put()))) &&
                SUCCEEDED(pf->Load(filePath.c_str(), STGM_READ))) {
                wchar_t target[MAX_PATH]{};
                wchar_t args[512]{};
                if (SUCCEEDED(link->GetPath(target, MAX_PATH, nullptr, SLGP_RAWPATH)) && target[0] != L'\0') {
                    out.path = target;
                    if (SUCCEEDED(link->GetArguments(args, ARRAYSIZE(args)))) {
                        out.args = args;
                    }
                }
                winrt::com_ptr<IPropertyStore> ps;
                if (SUCCEEDED(link->QueryInterface(IID_PPV_ARGS(ps.put())))) {
                    PROPVARIANT pv{};
                    if (SUCCEEDED(ps->GetValue(PKEY_AppUserModel_ID, &pv))) {
                        if (pv.vt == VT_LPWSTR && pv.pwszVal) {
                            out.appId = NormalizeKey(pv.pwszVal);
                        }
                        PropVariantClear(&pv);
                    }
                }
            }
        }
        if (out.path.empty()) {
            out.path = filePath;
        }
    } else {
        out.path = filePath;
    }

    if (out.appId.empty()) {
        out.appId = NormalizeKey(out.path);
    }
    return out;
}

void OpenFileLocation(const std::wstring& rawPath) {
    if (rawPath.empty()) return;
    const std::wstring path = ExpandKnownFolderPath(rawPath);
    PIDLIST_ABSOLUTE pidl = nullptr;
    if (SUCCEEDED(SHParseDisplayName(path.c_str(), nullptr, &pidl, 0, nullptr)) && pidl) {
        SHOpenFolderAndSelectItems(pidl, 0, nullptr, 0);
        CoTaskMemFree(pidl);
    } else {
        std::error_code ec;
        const std::filesystem::path parent = std::filesystem::path(path).parent_path();
        if (!parent.empty() && std::filesystem::is_directory(parent, ec)) {
            ShellExecuteW(nullptr, L"open", parent.c_str(), nullptr, nullptr, SW_SHOWNORMAL);
        }
    }
}

namespace {

bool RunKeyPresent() {
    DWORD type = 0;
    DWORD cb = 0;
    return RegGetValueW(HKEY_CURRENT_USER, kRunRegPath, kRunValueName, RRF_RT_REG_SZ, &type, nullptr, &cb) ==
           ERROR_SUCCESS;
}

void DeleteRunValue() {
    HKEY hKey = nullptr;
    if (RegOpenKeyExW(HKEY_CURRENT_USER, kRunRegPath, 0, KEY_SET_VALUE, &hKey) != ERROR_SUCCESS) return;
    RegDeleteValueW(hKey, kRunValueName);
    RegCloseKey(hKey);
}

std::wstring RunValueText() {
    wchar_t current[MAX_PATH * 2]{};
    DWORD cb = static_cast<DWORD>(sizeof(current));
    DWORD type = 0;
    if (RegGetValueW(HKEY_CURRENT_USER, kRunRegPath, kRunValueName, RRF_RT_REG_SZ, &type, current, &cb) !=
        ERROR_SUCCESS) {
        return {};
    }
    return current;
}

}  // namespace

bool GetAutoStartEnabled() {
    return IsStartupTaskInstalled() || RunKeyPresent();
}

bool SetAutoStartEnabled(bool enable) {
    wchar_t exePath[MAX_PATH]{};
    GetModuleFileNameW(nullptr, exePath, MAX_PATH);

    if (!enable) {
        const bool removed = RemoveStartupTask();
        DeleteRunValue();
        return removed;
    }

    if (!InstallStartupTask(exePath)) {
        // Task Scheduler refused (policy or permissions). The Run key is still a working start path,
        // it just begins after explorer finished building the shell.
        LD_LOG(L"Auto-start: falling back to the Run key");
        HKEY hKey = nullptr;
        if (RegOpenKeyExW(HKEY_CURRENT_USER, kRunRegPath, 0, KEY_SET_VALUE, &hKey) != ERROR_SUCCESS) return false;
        const std::wstring val = L"\"" + std::wstring(exePath) + L"\"";
        const DWORD bytes = static_cast<DWORD>((val.size() + 1) * sizeof(wchar_t));
        const LSTATUS st = RegSetValueExW(hKey, kRunValueName, 0, REG_SZ,
                                          reinterpret_cast<const BYTE*>(val.c_str()), bytes);
        RegCloseKey(hKey);
        return st == ERROR_SUCCESS;
    }
    // Two start paths would race for the single-instance mutex at every logon; keep only the early one.
    DeleteRunValue();
    return true;
}

void SyncAutoStartPathIfEnabled() {
    wchar_t exePath[MAX_PATH]{};
    if (GetModuleFileNameW(nullptr, exePath, MAX_PATH) == 0) return;
    const std::wstring exe{exePath};

    // Migrate a legacy Run-key install. That entry is exactly why the dock used to show up long after
    // the desktop on a cold boot, so it is replaced as soon as a logon task can be created.
    if (RunKeyPresent()) {
        if (InstallStartupTask(exe)) {
            DeleteRunValue();
            LD_LOG(L"Auto-start: migrated Run key to logon task");
        } else {
            const std::wstring current = RunValueText();
            const std::wstring want = L"\"" + exe + L"\"";
            if (!current.empty() && _wcsicmp(current.c_str(), want.c_str()) != 0) {
                LD_LOG(L"Auto-start: stale Run entry kept, logon task unavailable");
            }
            return;
        }
    }

    if (!IsStartupTaskInstalled()) return;
    const std::wstring installed = QueryStartupTaskPath();
    if (installed.empty() || _wcsicmp(installed.c_str(), exe.c_str()) != 0) {
        if (InstallStartupTask(exe)) {
            LD_LOG(L"Auto-start task repointed to %s", exe.c_str());
        }
    }
}

}  // namespace litedock

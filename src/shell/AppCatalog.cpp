#include "pch.h"

#include "core/Config.h"
#include "shell/AppCatalog.h"
#include "shell/AppLauncher.h"

#include <unordered_set>

namespace litedock {

namespace {

bool ContainsAny(const std::wstring& hay, std::initializer_list<const wchar_t*> needles) {
    for (const wchar_t* n : needles) {
        if (hay.find(n) != std::wstring::npos) return true;
    }
    return false;
}

std::wstring BaseNameLower(const std::wstring& path) {
    const size_t pos = path.find_last_of(L"\\/");
    return (pos == std::wstring::npos) ? path : path.substr(pos + 1);
}

std::wstring ExtensionLower(const std::wstring& path) {
    const size_t slash = path.find_last_of(L"\\/");
    const size_t dot = path.find_last_of(L'.');
    if (dot == std::wstring::npos || (slash != std::wstring::npos && dot < slash)) return {};
    return path.substr(dot);
}

bool IsWhitelistedMainExe(const std::wstring& exeName) {
    static constexpr const wchar_t* kMainExes[] = {
        L"explorer.exe",   L"msedge.exe",    L"chrome.exe",    L"firefox.exe",       L"code.exe",
        L"wt.exe",         L"notepad.exe",   L"calc.exe",      L"calculatorapp.exe", L"mspaint.exe",
        L"taskmgr.exe",    L"systemsettings.exe", L"devenv.exe", L"wechat.exe",      L"weixin.exe",
        L"qq.exe",         L"tim.exe",       L"dingtalk.exe",  L"feishu.exe",        L"wps.exe",
    };
    for (const wchar_t* k : kMainExes) {
        if (exeName == k) return true;
    }
    return false;
}

bool IsUninstallerEntry(const std::wstring& lowName, const std::wstring& exeBase) {
    if (ContainsAny(lowName, {L"uninstall", L"卸载"}) || exeBase.find(L"unins") != std::wstring::npos ||
        exeBase.find(L"uninstall") != std::wstring::npos) {
        return true;
    }
    return false;
}

std::wstring GetLocalizedShellName(const std::filesystem::path& p) {
    winrt::com_ptr<IShellItem> item;
    if (SUCCEEDED(SHCreateItemFromParsingName(p.c_str(), nullptr, IID_PPV_ARGS(item.put()))) && item) {
        wchar_t* raw = nullptr;
        if (SUCCEEDED(item->GetDisplayName(SIGDN_NORMALDISPLAY, &raw)) && raw) {
            std::wstring res(raw);
            CoTaskMemFree(raw);
            if (!res.empty()) return res;
        }
    }
    const std::wstring stem = p.stem().wstring();
    return stem.empty() ? p.filename().wstring() : stem;
}

struct StartFolderGroup {
    std::wstring name;
    std::vector<InstalledApp> children;
    std::unordered_set<std::wstring> seenChildNames;
    std::unordered_set<std::wstring> seenChildTargets;
};

void CollectStartMenuFolderGroups(const KNOWNFOLDERID& folderId,
                                  std::vector<StartFolderGroup>& groups,
                                  std::unordered_map<std::wstring, size_t>& groupIndexByName) {
    PWSTR folderPath = nullptr;
    if (FAILED(SHGetKnownFolderPath(folderId, 0, nullptr, &folderPath)) || !folderPath) return;

    std::error_code ec;
    std::filesystem::path root(folderPath);
    CoTaskMemFree(folderPath);

    for (std::filesystem::directory_iterator dirIt(
             root, std::filesystem::directory_options::skip_permission_denied, ec);
         dirIt != std::filesystem::directory_iterator(); dirIt.increment(ec)) {
        if (ec || !dirIt->is_directory(ec)) continue;

        const std::wstring rawDirLower = NormalizeKey(dirIt->path().filename().wstring());
        if (rawDirLower == L"startup" || rawDirLower == L"启动") continue;

        const std::wstring dirDisplay = GetLocalizedShellName(dirIt->path());
        const std::wstring dirKey = NormalizeKey(dirDisplay);
        if (dirKey.empty()) continue;

        size_t gIdx = 0;
        auto git = groupIndexByName.find(dirKey);
        if (git != groupIndexByName.end()) {
            gIdx = git->second;
        } else {
            gIdx = groups.size();
            groupIndexByName[dirKey] = gIdx;
            groups.push_back(StartFolderGroup{dirDisplay, {}, {}, {}});
        }
        auto& group = groups[gIdx];

        for (std::filesystem::recursive_directory_iterator it(
                 dirIt->path(), std::filesystem::directory_options::skip_permission_denied, ec);
             it != std::filesystem::recursive_directory_iterator(); it.increment(ec)) {
            if (ec || !it->is_regular_file(ec)) continue;
            if (NormalizeKey(it->path().extension().wstring()) != L".lnk") continue;

            const std::wstring name = GetLocalizedShellName(it->path());
            const std::wstring nameKey = NormalizeKey(name);
            if (nameKey.empty()) continue;

            const std::wstring lnkPath = it->path().wstring();
            std::wstring targetPath = lnkPath;
            std::wstring args;
            if (auto resolved = ResolveDroppedFile(lnkPath)) {
                targetPath = resolved->path;
                args = resolved->args;
            }
            if (IsFolderJunkShortcut(name, targetPath)) continue;
            if (!group.seenChildNames.insert(nameKey).second) continue;

            const std::wstring normTarget = NormalizeKey(targetPath);
            const std::wstring targetWithArgs = normTarget + L"|" + NormalizeKey(args);
            if (ExtensionLower(normTarget) == L".exe" && !group.seenChildTargets.insert(targetWithArgs).second) {
                continue;
            }

            InstalledApp child;
            child.name = name;
            child.lowerName = nameKey;
            child.parsingName = lnkPath;
            child.targetPath = targetPath;
            child.isPrimary = IsPrimaryUserApp(child.name, child.targetPath, child.parsingName);
            child.category = ClassifyApp(child.name, child.targetPath, child.parsingName);
            child.initial = ComputeAppInitial(child.name);
            group.children.push_back(std::move(child));
        }
    }
}

void ScanStartMenuShortcuts(const KNOWNFOLDERID& folderId, std::unordered_set<std::wstring>& seenNames,
                            std::unordered_set<std::wstring>& seenExePaths, std::vector<InstalledApp>& apps) {
    PWSTR folderPath = nullptr;
    if (FAILED(SHGetKnownFolderPath(folderId, 0, nullptr, &folderPath)) || !folderPath) return;

    std::error_code ec;
    std::filesystem::path root(folderPath);
    CoTaskMemFree(folderPath);

    for (std::filesystem::recursive_directory_iterator it(
             root, std::filesystem::directory_options::skip_permission_denied, ec);
         it != std::filesystem::recursive_directory_iterator(); it.increment(ec)) {
        if (ec) continue;
        if (!it->is_regular_file(ec)) continue;
        if (NormalizeKey(it->path().extension().wstring()) != L".lnk") continue;

        const std::wstring name = it->path().stem().wstring();
        const std::wstring key = NormalizeKey(name);
        if (name.empty()) continue;

        InstalledApp app;
        app.name = name;
        app.lowerName = key;
        if (auto resolved = ResolveDroppedFile(it->path().wstring())) {
            app.targetPath = resolved->path;
            app.parsingName = !resolved->appId.empty() ? resolved->appId : it->path().wstring();
        } else {
            app.targetPath = it->path().wstring();
            app.parsingName = app.targetPath;
        }

        const std::wstring normTarget = NormalizeKey(app.targetPath);
        const std::wstring exeBase = BaseNameLower(normTarget);
        if (IsUninstallerEntry(key, exeBase)) continue;
        if (!seenNames.insert(key).second) continue;
        if (ExtensionLower(normTarget) == L".exe" && !seenExePaths.insert(normTarget).second) continue;

        app.isPrimary = IsPrimaryUserApp(app.name, app.targetPath, app.parsingName);
        app.category = ClassifyApp(app.name, app.targetPath, app.parsingName);
        app.initial = ComputeAppInitial(app.name);
        apps.push_back(std::move(app));
    }
}

wchar_t CjkCharInitial(wchar_t ch) {
    struct OverrideEntry {
        wchar_t ch;
        wchar_t initial;
    };
    static constexpr OverrideEntry kOverrides[] = {
        {L'哔', L'B'}, {L'哩', L'L'}, {L'喵', L'M'}, {L'嘀', L'D'}, {L'哒', L'D'}, {L'嗨', L'H'},
        {L'炫', L'X'}, {L'咪', L'M'}, {L'咕', L'G'}, {L'咚', L'D'}, {L'咔', L'K'}, {L'喔', L'W'},
        {L'咦', L'Y'}, {L'鑫', L'X'}, {L'麒', L'Q'}, {L'麟', L'L'}, {L'鲲', L'K'}, {L'岚', L'L'},
        {L'昇', L'S'}, {L'茗', L'M'}, {L'瑄', L'X'}, {L'睿', L'R'}, {L'魅', L'M'}, {L'讯', L'X'},
    };
    for (const auto& ov : kOverrides) {
        if (ov.ch == ch) return ov.initial;
    }

    char mb[4]{};
    const int n = WideCharToMultiByte(936, 0, &ch, 1, mb, sizeof(mb), nullptr, nullptr);
    if (n != 2) return L'#';
    const unsigned char b1 = static_cast<unsigned char>(mb[0]);
    const unsigned char b2 = static_cast<unsigned char>(mb[1]);
    const int code = (static_cast<int>(b1) << 8) | static_cast<int>(b2);
    if (code < 0xB0A1 || code > 0xD7F9) return L'#';

    // Standard GB2312 Level-1 Pinyin initial boundaries (no I/U/V in Pinyin initials)
    static constexpr int kGbBounds[] = {
        0xB0A1, 0xB0C5, 0xB2C1, 0xB4EE, 0xB6EA, 0xB7A2, 0xB8C1, 0xB9FE,
        0xBBF7, 0xBFA6, 0xC0AC, 0xC2E8, 0xC4C3, 0xC5B6, 0xC5BE, 0xC6DA,
        0xC8BB, 0xC8F6, 0xCBFA, 0xCDDA, 0xCEF4, 0xD1B9, 0xD4D1,
    };
    static constexpr wchar_t kLetters[] = L"ABCDEFGHJKLMNOPQRSTWXYZ";
    for (int i = 22; i >= 0; --i) {
        if (code >= kGbBounds[i]) return kLetters[i];
    }
    return L'#';
}

}  // namespace

wchar_t ComputeAppInitial(const std::wstring& name) {
    for (wchar_t ch : name) {
        if (ch == L' ' || ch == L'\t' || ch == L'[' || ch == L'(' || ch == L'【' || ch == L'（' || ch == L'「') {
            continue;
        }
        if (ch >= L'a' && ch <= L'z') return static_cast<wchar_t>(ch - L'a' + L'A');
        if (ch >= L'A' && ch <= L'Z') return ch;
        if (ch >= L'ａ' && ch <= L'ｚ') return static_cast<wchar_t>(ch - L'ａ' + L'A');
        if (ch >= L'Ａ' && ch <= L'Ｚ') return static_cast<wchar_t>(ch - L'Ａ' + L'A');
        if (ch >= 0x4E00 && ch <= 0x9FFF) return CjkCharInitial(ch);
        return L'#';
    }
    return L'#';
}

AppCategory ClassifyApp(const std::wstring& name, const std::wstring& targetPath, const std::wstring& parsingName) {
    const std::wstring combined =
        NormalizeKey(name) + L" " + NormalizeKey(targetPath) + L" " + NormalizeKey(parsingName);

    if (ContainsAny(combined, {
            L"music", L"音乐", L"网易云", L"qqmusic", L"酷狗", L"kugou", L"酷我", L"spotify", L"foobar",
            L"potplayer", L"vlc", L"mpv", L"video", L"视频", L"爱奇艺", L"iqiyi", L"腾讯视频", L"优酷",
            L"bilibili", L"哔哩哔哩", L"剪映", L"capcut", L"jianying", L"premiere", L"after effects",
            L"davinci", L"obs", L"照片", L"photos", L"相机", L"camera", L"photoshop", L"lightroom",
            L"illustrator", L"画图", L"mspaint", L"gimp", L"blender", L"audacity", L"媒体播放器",
            L"mediaplayer", L"电影", L"movies", L"douyin", L"抖音", L"快手",
        })) {
        return AppCategory::Media;
    }

    if (ContainsAny(combined, {
            L"edge", L"chrome", L"firefox", L"brave", L"opera", L"safari", L"浏览器",
            L"wechat", L"weixin", L"微信", L"qq", L"tim", L"钉钉", L"dingtalk", L"飞书", L"feishu",
            L"lark", L"telegram", L"discord", L"slack", L"zoom", L"teams", L"腾讯会议", L"wemeet",
            L"mail", L"邮件", L"outlook", L"thunderbird", L"迅雷", L"clash", L"v2ray",
        })) {
        return AppCategory::Social;
    }

    if (ContainsAny(combined, {
            L"word", L"excel", L"powerpoint", L"wps", L"office", L"onenote", L"notion", L"obsidian",
            L"typora", L"notepad", L"记事本", L"acrobat", L"pdf", L"xmind", L"mindmaster", L"visio",
            L"日历", L"calendar", L"todo", L"待办", L"便签", L"sticky", L"翻译", L"youdao", L"deepl",
        })) {
        return AppCategory::Office;
    }

    if (ContainsAny(combined, {
            L"code", L"visual studio", L"devenv", L"pycharm", L"idea", L"clion", L"webstorm", L"goland",
            L"rider", L"android studio", L"antigravity", L"cursor", L"sublime", L"git", L"terminal",
            L"终端", L"docker", L"postman", L"wireshark", L"fiddler", L"python", L"node", L"7-zip",
            L"winrar", L"bandizip", L"everything", L"截图", L"snipping", L"计算器", L"calc",
            L"任务管理器", L"taskmgr", L"bambu", L"prusaslicer", L"cura", L"fusion", L"autocad",
            L"vmware", L"virtualbox", L"putty", L"xshell", L"mobaxterm", L"navicat", L"dbeaver",
        })) {
        return AppCategory::DevTools;
    }

    if (ContainsAny(combined, {
            L"steam", L"epic", L"wegame", L"battle.net", L"blizzard", L"riot", L"valorant",
            L"league", L"英雄联盟", L"ea app", L"ubisoft", L"uplay", L"xbox", L"minecraft",
            L"genshin", L"原神", L"starrail", L"星穹铁道", L"mihoyo", L"米哈游", L"playnite",
            L"gog", L"nvidia app", L"geforce",
        })) {
        return AppCategory::Games;
    }

    return AppCategory::Other;
}

bool IsPrimaryUserApp(const std::wstring& name, const std::wstring& targetPath, const std::wstring& parsingName) {
    const std::wstring lowName = NormalizeKey(name);
    const std::wstring lowTarget = NormalizeKey(targetPath);
    const std::wstring lowParse = NormalizeKey(parsingName);
    const std::wstring ext = ExtensionLower(lowTarget);
    const std::wstring exe = BaseNameLower(lowTarget);

    if (lowName.empty()) return false;
    if (IsUninstallerEntry(lowName, exe)) return false;

    // 1. Reject non-app documents, web links, scripts, and installers
    static constexpr const wchar_t* kBadExts[] = {
        L".chm", L".hlp", L".html", L".htm", L".url", L".txt", L".pdf",
        L".doc", L".docx", L".msc", L".cpl", L".bat", L".vbs", L".ps1", L".msi",
    };
    for (const wchar_t* be : kBadExts) {
        if (ext == be) return false;
    }

    // 2. Reject noisy helper / documentation / Windows admin shortcut names
    if (ContainsAny(lowName, {
            L"卸载", L"uninstall", L"帮助", L"使用说明", L"手册", L"文档", L"readme", L"manual",
            L"documentation", L"release notes", L"changelog", L"license", L"website", L"主页", L"官网",
            L"native tools", L"command prompt", L"developer powershell", L"odbc", L"iscsi",
            L"步骤记录器", L"字符映射表", L"内存诊断", L"恢复驱动器", L"组件服务", L"事件查看器",
            L"性能监视器", L"资源监视器", L"本地安全策略", L"打印管理", L"传真和扫描", L"讲述人",
            L"放大镜", L"屏幕键盘", L"快速助手", L"获取帮助", L"反馈中心", L"入门", L"提示",
            L"module docs", L"python manuals", L"idle (", L"git bash", L"git cmd", L"git faqs",
            L"git release", L"node.js command", L"实时字幕", L"语音访问", L"注册表编辑器",
            L"碎片整理", L"磁盘清理", L"系统信息", L"系统配置", L"计划任务", L"计算机管理",
            L"远程桌面", L"写字板", L"power automate", L"cortana", L"microsoft family",
            L"mixed reality", L"3d viewer", L"dev home", L"windows powershell ise", L"powershell ise",
            L"windows 备份", L"windows backup", L"windows 安全中心", L"快速启动", L"修复",
        })) {
        return false;
    }

    // 3. Reject Windows admin/helper/CLI executables and auxiliary background exes
    if (ext == L".exe" && !IsWhitelistedMainExe(exe)) {
        static constexpr const wchar_t* kBadExes[] = {
            L"msiexec.exe",     L"rundll32.exe",      L"hh.exe",          L"mmc.exe",
            L"regedit.exe",     L"cmd.exe",           L"powershell.exe",  L"powershell_ise.exe",
            L"conhost.exe",     L"cscript.exe",       L"wscript.exe",     L"narrator.exe",
            L"magnify.exe",     L"osk.exe",           L"psr.exe",         L"charmap.exe",
            L"mdsched.exe",     L"rstrui.exe",        L"recoverydrive.exe", L"dfrgui.exe",
            L"cleanmgr.exe",    L"msinfo32.exe",      L"perfmon.exe",     L"resmon.exe",
            L"eventvwr.exe",    L"odbcad32.exe",      L"iscsicpl.exe",    L"wfs.exe",
            L"wordpad.exe",     L"quickassist.exe",   L"mstsc.exe",       L"msconfig.exe",
            L"control.exe",     L"dxdiag.exe",        L"winver.exe",      L"taskschd.msc",
            L"werfault.exe",    L"wermgr.exe",        L"migwiz.exe",      L"sethc.exe",
        };
        for (const wchar_t* bx : kBadExes) {
            if (exe == bx) return false;
        }
        if (ContainsAny(exe, {L"unins", L"setup", L"update", L"updater", L"crash", L"helper",
                              L"daemon", L"agent", L"broker", L"elevat", L"dump", L"repair",
                              L"reset", L"diag", L"service", L"console", L"cli.exe"})) {
            return false;
        }
    }

    // 4. Reject noisy Windows UWP internal / stub packages
    if (ContainsAny(lowParse, {
            L"microsoft.gethelp", L"microsoft.getstarted", L"microsoft.windowsfeedbackhub",
            L"microsoft.windows.parentalcontrols", L"microsoft.mixedreality", L"microsoft.powerautomatedesktop",
            L"microsoft.windows.devhome", L"microsoftwindows.client.cbs", L"windows.immersivecontrolpanel",
            L"microsoft.xboxgamingoverlay", L"microsoft.xboxgamecallableui",
        })) {
        return false;
    }

    return true;
}

bool IsFolderJunkShortcut(const std::wstring& name, const std::wstring& targetPath) {
    const std::wstring lowName = NormalizeKey(name);
    const std::wstring lowTarget = NormalizeKey(targetPath);
    const std::wstring ext = ExtensionLower(lowTarget);
    const std::wstring exe = BaseNameLower(lowTarget);

    if (lowName.empty()) return true;
    if (IsUninstallerEntry(lowName, exe)) return true;

    static constexpr const wchar_t* kBadExts[] = {
        L".chm", L".hlp", L".html", L".htm", L".url", L".txt", L".pdf", L".doc", L".docx", L".msi",
    };
    for (const wchar_t* be : kBadExts) {
        if (ext == be) return true;
    }

    if (ContainsAny(lowName, {
            L"卸载",     L"uninstall",   L"帮助",        L"help",      L"使用说明",   L"手册",
            L"文档",     L"readme",      L"manual",      L"documentation", L"release notes",
            L"changelog", L"license",    L"website",     L"主页",      L"官网",       L"官方网站",
            L"意见反馈", L"打字入门",    L"皮肤下载",    L"细胞词库",  L"what is new",
            L"localization reference",   L"skin format reference",     L"samples",
        })) {
        return true;
    }

    return false;
}

size_t SelectPrimaryChildIndex(const std::wstring& folderName, const std::vector<InstalledApp>& children) {
    if (children.empty()) return 0;
    const std::wstring fLow = NormalizeKey(folderName);
    size_t bestIdx = 0;
    int bestScore = -10000;

    for (size_t i = 0; i < children.size(); ++i) {
        const auto& c = children[i];
        const std::wstring cLow = NormalizeKey(c.name);
        int score = 0;

        if (!fLow.empty()) {
            if (cLow == fLow) score += 100;
            else if (cLow.find(fLow) != std::wstring::npos || fLow.find(cLow) != std::wstring::npos) score += 60;
        }
        if (c.isPrimary) score += 35;
        if (ContainsAny(cLow, {L"管理器", L"manager", L"设置", L"settings", L"主程序", L"file manager"})) {
            score += 25;
        }
        if (ContainsAny(cLow, {L"修复", L"向导", L"x86", L"wow", L"debug", L"samples", L"ise", L"cross tools"})) {
            score -= 20;
        }

        if (score > bestScore) {
            bestScore = score;
            bestIdx = i;
        }
    }
    return bestIdx;
}

std::vector<InstalledApp> EnumerateInstalledApps() {
    std::vector<InstalledApp> apps;
    std::unordered_set<std::wstring> seenNames;
    std::unordered_set<std::wstring> seenExePaths;

    // Pass 1: Collect Start Menu subfolder groups (>=2 valid items fold into a primary-icon folder)
    std::vector<StartFolderGroup> folderGroups;
    std::unordered_map<std::wstring, size_t> groupIdxByName;
    CollectStartMenuFolderGroups(FOLDERID_CommonPrograms, folderGroups, groupIdxByName);
    CollectStartMenuFolderGroups(FOLDERID_Programs, folderGroups, groupIdxByName);

    std::unordered_set<std::wstring> groupedNames;
    std::unordered_set<std::wstring> groupedExeTargets;
    for (auto& g : folderGroups) {
        if (g.children.size() < 2) continue;

        const size_t primIdx = SelectPrimaryChildIndex(g.name, g.children);
        InstalledApp primaryChild = g.children[primIdx];
        if (primIdx > 0) {
            std::swap(g.children[0], g.children[primIdx]);
        }
        if (g.children.size() > 2) {
            std::sort(g.children.begin() + 1, g.children.end(), [](const InstalledApp& a, const InstalledApp& b) {
                return CompareStringEx(LOCALE_NAME_USER_DEFAULT, NORM_IGNORECASE, a.name.c_str(), -1,
                                       b.name.c_str(), -1, nullptr, nullptr, 0) == CSTR_LESS_THAN;
            });
        }

        for (const auto& c : g.children) {
            groupedNames.insert(c.lowerName);
            const std::wstring normT = NormalizeKey(c.targetPath);
            if (ExtensionLower(normT) == L".exe") {
                groupedExeTargets.insert(normT);
            }
        }

        InstalledApp folderApp;
        folderApp.name = g.name;
        folderApp.lowerName = NormalizeKey(g.name);
        folderApp.parsingName = primaryChild.parsingName;
        folderApp.targetPath = primaryChild.targetPath;
        folderApp.category = ClassifyApp(folderApp.name, folderApp.targetPath, folderApp.parsingName);
        folderApp.initial = ComputeAppInitial(folderApp.name);
        folderApp.isPrimary = true;
        folderApp.isFolder = true;
        folderApp.children = std::move(g.children);

        if (seenNames.insert(folderApp.lowerName).second) {
            apps.push_back(std::move(folderApp));
        }
    }

    // Pass 2: Enumerate AppsFolder for top-level standalone apps (excluding folder members)
    winrt::com_ptr<IShellItem> appsFolder;
    if (SUCCEEDED(SHGetKnownFolderItem(FOLDERID_AppsFolder, KF_FLAG_DEFAULT, nullptr, IID_PPV_ARGS(appsFolder.put()))) &&
        appsFolder) {
        winrt::com_ptr<IEnumShellItems> enumerator;
        if (SUCCEEDED(appsFolder->BindToHandler(nullptr, BHID_EnumItems, IID_PPV_ARGS(enumerator.put()))) &&
            enumerator) {
            winrt::com_ptr<IShellItem> item;
            ULONG fetched = 0;
            while (enumerator->Next(1, item.put(), &fetched) == S_OK && fetched == 1) {
                wchar_t* rawDisp = nullptr;
                wchar_t* rawParse = nullptr;
                if (SUCCEEDED(item->GetDisplayName(SIGDN_NORMALDISPLAY, &rawDisp)) && rawDisp &&
                    SUCCEEDED(item->GetDisplayName(SIGDN_PARENTRELATIVEPARSING, &rawParse)) && rawParse) {
                    std::wstring name(rawDisp);
                    std::wstring parsing(rawParse);
                    if (!name.empty() && !parsing.empty()) {
                        const std::wstring key = NormalizeKey(name);
                        InstalledApp app;
                        app.name = std::move(name);
                        app.parsingName = std::move(parsing);
                        app.lowerName = key;

                        winrt::com_ptr<IPropertyStore> ps;
                        if (SUCCEEDED(item->BindToHandler(nullptr, BHID_PropertyStore, IID_PPV_ARGS(ps.put()))) && ps) {
                            PROPVARIANT pv{};
                            if (SUCCEEDED(ps->GetValue(PKEY_Link_TargetParsingPath, &pv))) {
                                if (pv.vt == VT_LPWSTR && pv.pwszVal && pv.pwszVal[0] != L'\0') {
                                    app.targetPath = pv.pwszVal;
                                }
                                PropVariantClear(&pv);
                            }
                        }
                        if (app.targetPath.empty()) {
                            app.targetPath = L"shell:AppsFolder\\" + app.parsingName;
                        }

                        const std::wstring normTarget = NormalizeKey(app.targetPath);
                        const std::wstring exeBase = BaseNameLower(normTarget);
                        const bool inFolder = groupedNames.count(key) > 0 ||
                                              (ExtensionLower(normTarget) == L".exe" &&
                                               groupedExeTargets.count(normTarget) > 0);
                        const bool isUninst = IsUninstallerEntry(key, exeBase);
                        const bool dupExe = (ExtensionLower(normTarget) == L".exe") &&
                                            !seenExePaths.insert(normTarget).second;
                        if (!inFolder && !isUninst && !dupExe && seenNames.insert(key).second) {
                            app.isPrimary = IsPrimaryUserApp(app.name, app.targetPath, app.parsingName);
                            app.category = ClassifyApp(app.name, app.targetPath, app.parsingName);
                            app.initial = ComputeAppInitial(app.name);
                            apps.push_back(std::move(app));
                        }
                    }
                }
                if (rawDisp) CoTaskMemFree(rawDisp);
                if (rawParse) CoTaskMemFree(rawParse);
                item = nullptr;
            }
        }
    }

    if (apps.empty()) {
        ScanStartMenuShortcuts(FOLDERID_CommonPrograms, seenNames, seenExePaths, apps);
        ScanStartMenuShortcuts(FOLDERID_Programs, seenNames, seenExePaths, apps);
    }

    std::sort(apps.begin(), apps.end(), [](const InstalledApp& a, const InstalledApp& b) {
        const int rankA = (a.initial >= L'A' && a.initial <= L'Z') ? (a.initial - L'A') : 26;
        const int rankB = (b.initial >= L'A' && b.initial <= L'Z') ? (b.initial - L'A') : 26;
        if (rankA != rankB) return rankA < rankB;
        return CompareStringEx(LOCALE_NAME_USER_DEFAULT, NORM_IGNORECASE, a.name.c_str(), -1,
                               b.name.c_str(), -1, nullptr, nullptr, 0) == CSTR_LESS_THAN;
    });

    return apps;
}

namespace {

constexpr uint32_t kCatalogMagic = 0x4143444CU;  // "LDCA"
constexpr uint32_t kCatalogVersion = 1;

bool WriteU32(FILE* f, uint32_t v) { return fwrite(&v, sizeof(v), 1, f) == 1; }

bool ReadU32(FILE* f, uint32_t& v) { return fread(&v, sizeof(v), 1, f) == 1; }

bool WriteString(FILE* f, const std::wstring& s) {
    const uint32_t len = static_cast<uint32_t>(s.size());
    if (!WriteU32(f, len)) return false;
    if (len == 0) return true;
    return fwrite(s.data(), sizeof(wchar_t), len, f) == len;
}

bool ReadString(FILE* f, std::wstring& s) {
    uint32_t len = 0;
    if (!ReadU32(f, len)) return false;
    if (len > 32768) return false;
    s.resize(len);
    if (len == 0) return true;
    return fread(s.data(), sizeof(wchar_t), len, f) == len;
}

bool WriteApp(FILE* f, const InstalledApp& app) {
    const uint8_t flags = static_cast<uint8_t>((app.isPrimary ? 1u : 0u) | (app.isFolder ? 2u : 0u));
    const uint8_t category = static_cast<uint8_t>(app.category);
    const uint16_t initial = static_cast<uint16_t>(app.initial);
    if (!WriteString(f, app.name) || !WriteString(f, app.parsingName) || !WriteString(f, app.targetPath) ||
        !WriteString(f, app.lowerName)) {
        return false;
    }
    if (fwrite(&flags, 1, 1, f) != 1 || fwrite(&category, 1, 1, f) != 1 ||
        fwrite(&initial, sizeof(initial), 1, f) != 1) {
        return false;
    }
    if (!WriteU32(f, static_cast<uint32_t>(app.children.size()))) return false;
    for (const auto& child : app.children) {
        if (!WriteApp(f, child)) return false;
    }
    return true;
}

bool ReadApp(FILE* f, InstalledApp& app) {
    uint8_t flags = 0;
    uint8_t category = 0;
    uint16_t initial = 0;
    if (!ReadString(f, app.name) || !ReadString(f, app.parsingName) || !ReadString(f, app.targetPath) ||
        !ReadString(f, app.lowerName)) {
        return false;
    }
    if (fread(&flags, 1, 1, f) != 1 || fread(&category, 1, 1, f) != 1 ||
        fread(&initial, sizeof(initial), 1, f) != 1) {
        return false;
    }
    app.isPrimary = (flags & 1u) != 0;
    app.isFolder = (flags & 2u) != 0;
    app.category = static_cast<AppCategory>(category <= static_cast<uint8_t>(AppCategory::Other) ? category : 0);
    app.initial = static_cast<wchar_t>(initial);
    uint32_t childCount = 0;
    if (!ReadU32(f, childCount) || childCount > 512) return false;
    app.children.resize(childCount);
    for (uint32_t i = 0; i < childCount; ++i) {
        if (!ReadApp(f, app.children[i])) return false;
    }
    return true;
}

std::wstring CacheFilePath() {
    const std::wstring dir = ResolveCacheDir();
    if (dir.empty()) return {};
    return (std::filesystem::path(dir) / L"catalog.bin").wstring();
}

}  // namespace

bool LoadCachedInstalledApps(std::vector<InstalledApp>& out) {
    const std::wstring path = CacheFilePath();
    if (path.empty()) return false;
    FILE* f = nullptr;
    if (_wfopen_s(&f, path.c_str(), L"rb") != 0 || !f) return false;

    uint32_t magic = 0;
    uint32_t version = 0;
    uint32_t count = 0;
    bool ok = ReadU32(f, magic) && ReadU32(f, version) && ReadU32(f, count);
    ok = ok && magic == kCatalogMagic && version == kCatalogVersion && count <= 4096;
    std::vector<InstalledApp> apps;
    if (ok) {
        apps.resize(count);
        for (uint32_t i = 0; i < count && ok; ++i) {
            ok = ReadApp(f, apps[i]);
        }
    }
    fclose(f);
    if (!ok) {
        DeleteFileW(path.c_str());
        return false;
    }
    out = std::move(apps);
    return !out.empty();
}

void SaveCachedInstalledApps(const std::vector<InstalledApp>& apps) {
    if (apps.empty()) return;
    const std::wstring path = CacheFilePath();
    if (path.empty()) return;
    std::error_code ec;
    std::filesystem::create_directories(std::filesystem::path(path).parent_path(), ec);
    if (ec) return;

    const std::wstring tmp = path + L".tmp";
    FILE* f = nullptr;
    if (_wfopen_s(&f, tmp.c_str(), L"wb") != 0 || !f) return;
    bool ok = WriteU32(f, kCatalogMagic) && WriteU32(f, kCatalogVersion) &&
              WriteU32(f, static_cast<uint32_t>(apps.size()));
    for (size_t i = 0; i < apps.size() && ok; ++i) {
        ok = WriteApp(f, apps[i]);
    }
    ok = (fflush(f) == 0) && ok;
    fclose(f);
    if (!ok || !MoveFileExW(tmp.c_str(), path.c_str(), MOVEFILE_REPLACE_EXISTING)) {
        DeleteFileW(tmp.c_str());
    }
}

}  // namespace litedock

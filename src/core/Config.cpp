#include "pch.h"

#include "core/Config.h"
#include "core/Log.h"

#include <cstdio>

namespace litedock {

namespace {

std::string WideToUtf8(std::wstring_view w) {
    if (w.empty()) return {};
    const int needed = WideCharToMultiByte(CP_UTF8, 0, w.data(), static_cast<int>(w.size()), nullptr, 0, nullptr, nullptr);
    if (needed <= 0) return {};
    std::string out(static_cast<size_t>(needed), '\0');
    WideCharToMultiByte(CP_UTF8, 0, w.data(), static_cast<int>(w.size()), out.data(), needed, nullptr, nullptr);
    return out;
}

std::wstring Utf8ToWide(std::string_view u) {
    if (u.empty()) return {};
    const int needed = MultiByteToWideChar(CP_UTF8, 0, u.data(), static_cast<int>(u.size()), nullptr, 0);
    if (needed <= 0) return {};
    std::wstring out(static_cast<size_t>(needed), L'\0');
    MultiByteToWideChar(CP_UTF8, 0, u.data(), static_cast<int>(u.size()), out.data(), needed);
    return out;
}

std::string EscapeJson(std::wstring_view w) {
    const std::string s = WideToUtf8(w);
    std::string out;
    out.reserve(s.size() + 8);
    for (unsigned char c : s) {
        switch (c) {
            case '"': out += "\\\""; break;
            case '\\': out += "\\\\"; break;
            case '\b': out += "\\b"; break;
            case '\f': out += "\\f"; break;
            case '\n': out += "\\n"; break;
            case '\r': out += "\\r"; break;
            case '\t': out += "\\t"; break;
            default:
                if (c < 0x20) {
                    char buf[8]{};
                    snprintf(buf, sizeof(buf), "\\u%04x", c);
                    out += buf;
                } else {
                    out.push_back(static_cast<char>(c));
                }
                break;
        }
    }
    return out;
}

struct JsonParser {
    std::string_view s;
    size_t pos = 0;

    void SkipWs() {
        while (pos < s.size() && (s[pos] == ' ' || s[pos] == '\t' || s[pos] == '\r' || s[pos] == '\n')) {
            ++pos;
        }
    }

    bool Consume(char ch) {
        SkipWs();
        if (pos < s.size() && s[pos] == ch) {
            ++pos;
            return true;
        }
        return false;
    }

    bool ParseString(std::wstring& out) {
        SkipWs();
        if (pos >= s.size() || s[pos] != '"') return false;
        ++pos;
        std::string utf8;
        while (pos < s.size()) {
            char c = s[pos++];
            if (c == '"') {
                out = Utf8ToWide(utf8);
                return true;
            }
            if (c == '\\') {
                if (pos >= s.size()) return false;
                char esc = s[pos++];
                switch (esc) {
                    case '"': utf8.push_back('"'); break;
                    case '\\': utf8.push_back('\\'); break;
                    case '/': utf8.push_back('/'); break;
                    case 'b': utf8.push_back('\b'); break;
                    case 'f': utf8.push_back('\f'); break;
                    case 'n': utf8.push_back('\n'); break;
                    case 'r': utf8.push_back('\r'); break;
                    case 't': utf8.push_back('\t'); break;
                    case 'u': {
                        if (pos + 4 > s.size()) return false;
                        unsigned code = 0;
                        for (int i = 0; i < 4; ++i) {
                            char h = s[pos++];
                            code <<= 4;
                            if (h >= '0' && h <= '9') code |= (h - '0');
                            else if (h >= 'a' && h <= 'f') code |= (h - 'a' + 10);
                            else if (h >= 'A' && h <= 'F') code |= (h - 'A' + 10);
                            else return false;
                        }
                        if (code < 0x80) {
                            utf8.push_back(static_cast<char>(code));
                        } else if (code < 0x800) {
                            utf8.push_back(static_cast<char>(0xC0 | (code >> 6)));
                            utf8.push_back(static_cast<char>(0x80 | (code & 0x3F)));
                        } else {
                            utf8.push_back(static_cast<char>(0xE0 | (code >> 12)));
                            utf8.push_back(static_cast<char>(0x80 | ((code >> 6) & 0x3F)));
                            utf8.push_back(static_cast<char>(0x80 | (code & 0x3F)));
                        }
                        break;
                    }
                    default: utf8.push_back(esc); break;
                }
            } else {
                utf8.push_back(c);
            }
        }
        return false;
    }

    bool ParseBool(bool& out) {
        SkipWs();
        if (s.substr(pos, 4) == "true") {
            pos += 4;
            out = true;
            return true;
        }
        if (s.substr(pos, 5) == "false") {
            pos += 5;
            out = false;
            return true;
        }
        return false;
    }

    bool ParseNumber(double& out) {
        SkipWs();
        size_t start = pos;
        if (pos < s.size() && s[pos] == '-') ++pos;
        bool hasDigit = false;
        while (pos < s.size() && s[pos] >= '0' && s[pos] <= '9') {
            hasDigit = true;
            ++pos;
        }
        if (pos < s.size() && s[pos] == '.') {
            ++pos;
            while (pos < s.size() && s[pos] >= '0' && s[pos] <= '9') {
                hasDigit = true;
                ++pos;
            }
        }
        if (!hasDigit) return false;
        std::string numStr(s.substr(start, pos - start));
        out = std::strtod(numStr.c_str(), nullptr);
        return true;
    }

    bool SkipValue() {
        SkipWs();
        if (pos >= s.size()) return false;
        char c = s[pos];
        if (c == '"') {
            std::wstring dummy;
            return ParseString(dummy);
        }
        if (c == '{') {
            ++pos;
            if (Consume('}')) return true;
            while (true) {
                std::wstring key;
                if (!ParseString(key) || !Consume(':') || !SkipValue()) return false;
                if (Consume(',')) continue;
                return Consume('}');
            }
        }
        if (c == '[') {
            ++pos;
            if (Consume(']')) return true;
            while (true) {
                if (!SkipValue()) return false;
                if (Consume(',')) continue;
                return Consume(']');
            }
        }
        if (c == 't' || c == 'f') {
            bool b = false;
            return ParseBool(b);
        }
        if (s.substr(pos, 4) == "null") {
            pos += 4;
            return true;
        }
        double n = 0;
        return ParseNumber(n);
    }
};

std::wstring ExpandEnv(const wchar_t* raw) {
    wchar_t buf[MAX_PATH * 2]{};
    const DWORD len = ExpandEnvironmentStringsW(raw, buf, ARRAYSIZE(buf));
    if (len == 0 || len >= ARRAYSIZE(buf)) return raw;
    return std::wstring(buf);
}

bool FileExists(const std::wstring& path) {
    if (path.empty()) return false;
    const DWORD attr = GetFileAttributesW(path.c_str());
    return attr != INVALID_FILE_ATTRIBUTES && !(attr & FILE_ATTRIBUTE_DIRECTORY);
}

}  // namespace

void DockConfig::Clamp() noexcept {
    iconSize = std::clamp(iconSize, 32.0f, 76.0f);
    magnifyScale = std::clamp(magnifyScale, 1.0f, 2.0f);
    magnifySigma = std::clamp(magnifySigma, 60.0f, 220.0f);
    glassOpacity = std::clamp(glassOpacity, 0.0f, 0.85f);
    allAppsTransparency = std::clamp(allAppsTransparency, 0.0f, 1.0f);
    bottomMargin = std::clamp(bottomMargin, 0, 48);
    const int t = static_cast<int>(theme);
    if (t < 0 || t > 2) theme = GlassTheme::Auto;
}

std::wstring NormalizeKey(std::wstring_view text) {
    std::wstring out;
    out.reserve(text.size());
    for (wchar_t ch : text) {
        if (ch == L'/') ch = L'\\';
        out.push_back(static_cast<wchar_t>(std::towlower(ch)));
    }
    return out;
}

std::vector<std::wstring> MakeDefaultControlCenterTiles() {
    return {
        L"wifi",
        L"bluetooth",
        L"snip",
        L"lock",
        L"screen_off",
        L"desktop_icons",
    };
}

bool IsValidControlCenterTileId(std::wstring_view id) noexcept {
    static constexpr const wchar_t* kValidIds[] = {
        L"wifi",   L"bluetooth", L"snip",       L"lock",       L"keep_awake",
        L"power_mode", L"hotspot", L"project", L"screen_off", L"theme_mode", L"desktop_icons",
    };
    for (const wchar_t* v : kValidIds) {
        if (id == v) return true;
    }
    return false;
}

std::wstring ResolveConfigPath() {
    wchar_t exePath[MAX_PATH]{};
    GetModuleFileNameW(nullptr, exePath, MAX_PATH);
    std::filesystem::path exeDir = std::filesystem::path(exePath).parent_path();
    std::filesystem::path localCfg = exeDir / L"litedock.json";

    if (std::filesystem::exists(localCfg)) {
        return localCfg.wstring();
    }

    // Check if exe directory is writable
    const std::filesystem::path probe = exeDir / L".litedock_write_probe";
    HANDLE hProbe = CreateFileW(probe.c_str(), GENERIC_WRITE, 0, nullptr, CREATE_ALWAYS,
                                FILE_ATTRIBUTE_HIDDEN | FILE_FLAG_DELETE_ON_CLOSE, nullptr);
    if (hProbe != INVALID_HANDLE_VALUE) {
        CloseHandle(hProbe);
        return localCfg.wstring();
    }

    wchar_t localAppData[MAX_PATH]{};
    if (SUCCEEDED(SHGetFolderPathW(nullptr, CSIDL_LOCAL_APPDATA, nullptr, SHGFP_TYPE_CURRENT, localAppData))) {
        std::filesystem::path dir = std::filesystem::path(localAppData) / L"LiteDock";
        std::error_code ec;
        std::filesystem::create_directories(dir, ec);
        return (dir / L"litedock.json").wstring();
    }
    return localCfg.wstring();
}

std::wstring ResolveCacheDir() {
    static std::wstring cached;
    static std::once_flag once;
    std::call_once(once, []() {
        PWSTR localAppData = nullptr;
        if (FAILED(SHGetKnownFolderPath(FOLDERID_LocalAppData, KF_FLAG_CREATE, nullptr, &localAppData)) ||
            !localAppData) {
            return;
        }
        std::filesystem::path dir = std::filesystem::path(localAppData) / L"LiteDock" / L"cache";
        CoTaskMemFree(localAppData);
        std::error_code ec;
        std::filesystem::create_directories(dir, ec);
        if (!ec) cached = dir.wstring();
    });
    return cached;
}

void PopulateDefaultPinned(DockConfig& cfg) {
    cfg.pinned.clear();

    auto tryAdd = [&](const wchar_t* name, std::initializer_list<const wchar_t*> candidates) {
        for (const wchar_t* raw : candidates) {
            std::wstring p = ExpandEnv(raw);
            if (FileExists(p)) {
                cfg.pinned.push_back(PinnedApp{name, p, L"", NormalizeKey(p)});
                return;
            }
        }
    };

    tryAdd(L"文件资源管理器", {L"%WINDIR%\\explorer.exe"});
    tryAdd(L"Microsoft Edge",
           {L"%ProgramFiles(x86)%\\Microsoft\\Edge\\Application\\msedge.exe",
            L"%ProgramFiles%\\Microsoft\\Edge\\Application\\msedge.exe"});
    tryAdd(L"记事本", {L"%WINDIR%\\System32\\notepad.exe"});
    tryAdd(L"终端",
           {L"%LOCALAPPDATA%\\Microsoft\\WindowsApps\\wt.exe",
            L"%WINDIR%\\System32\\WindowsPowerShell\\v1.0\\powershell.exe"});
    tryAdd(L"计算器", {L"%WINDIR%\\System32\\calc.exe"});
}

DockConfig MakeDefaultConfig() {
    DockConfig cfg;
    cfg.controlCenterTiles = MakeDefaultControlCenterTiles();
    cfg.Clamp();
    PopulateDefaultPinned(cfg);
    return cfg;
}

std::string SerializeConfigJson(const DockConfig& cfg) {
    std::string out = "{\n";
    char buf[128]{};
    snprintf(buf, sizeof(buf), "  \"iconSize\": %.1f,\n", cfg.iconSize);
    out += buf;
    out += std::string("  \"magnifyEnabled\": ") + (cfg.magnifyEnabled ? "true" : "false") + ",\n";
    snprintf(buf, sizeof(buf), "  \"magnifyScale\": %.2f,\n", cfg.magnifyScale);
    out += buf;
    snprintf(buf, sizeof(buf), "  \"magnifySigma\": %.1f,\n", cfg.magnifySigma);
    out += buf;
    snprintf(buf, sizeof(buf), "  \"theme\": %d,\n", static_cast<int>(cfg.theme));
    out += buf;
    snprintf(buf, sizeof(buf), "  \"glassOpacity\": %.2f,\n", cfg.glassOpacity);
    out += buf;
    snprintf(buf, sizeof(buf), "  \"allAppsTransparency\": %.2f,\n", cfg.allAppsTransparency);
    out += buf;
    out += std::string("  \"hideTaskbar\": ") + (cfg.hideTaskbar ? "true" : "false") + ",\n";
    out += std::string("  \"hideDockOnFullscreen\": ") + (cfg.hideDockOnFullscreen ? "true" : "false") + ",\n";
    out += std::string("  \"autoStart\": ") + (cfg.autoStart ? "true" : "false") + ",\n";
    out += std::string("  \"useMacIcons\": ") + (cfg.useMacIcons ? "true" : "false") + ",\n";
    out += std::string("  \"showTopBar\": ") + (cfg.showTopBar ? "true" : "false") + ",\n";
    out += std::string("  \"topBarReserveSpace\": ") + (cfg.topBarReserveSpace ? "true" : "false") + ",\n";
    out += std::string("  \"topBarTrayCollapsed\": ") + (cfg.topBarTrayCollapsed ? "true" : "false") + ",\n";
    out += std::string("  \"topBarOriginalTrayIcons\": ") + (cfg.topBarOriginalTrayIcons ? "true" : "false") + ",\n";
    out += std::string("  \"showLunarCalendar\": ") + (cfg.showLunarCalendar ? "true" : "false") + ",\n";
    out += std::string("  \"doNotDisturb\": ") + (cfg.doNotDisturb ? "true" : "false") + ",\n";
    out += "  \"clearedNotifWatermark\": \"" + std::to_string(cfg.clearedNotifWatermark) + "\",\n";
    snprintf(buf, sizeof(buf), "  \"bottomMargin\": %d,\n", cfg.bottomMargin);
    out += buf;
    out += std::string("  \"ccShowBrightness\": ") + (cfg.ccShowBrightness ? "true" : "false") + ",\n";
    out += std::string("  \"ccShowVolume\": ") + (cfg.ccShowVolume ? "true" : "false") + ",\n";
    out += "  \"controlCenterTiles\": [\n";
    for (size_t i = 0; i < cfg.controlCenterTiles.size(); ++i) {
        out += "    \"" + EscapeJson(cfg.controlCenterTiles[i]) + "\"";
        out += (i + 1 < cfg.controlCenterTiles.size()) ? ",\n" : "\n";
    }
    out += "  ],\n";
    out += "  \"pinned\": [\n";
    for (size_t i = 0; i < cfg.pinned.size(); ++i) {
        const auto& app = cfg.pinned[i];
        out += "    {\n";
        out += "      \"name\": \"" + EscapeJson(app.name) + "\",\n";
        out += "      \"path\": \"" + EscapeJson(app.path) + "\",\n";
        out += "      \"args\": \"" + EscapeJson(app.args) + "\",\n";
        out += "      \"appId\": \"" + EscapeJson(app.appId) + "\"\n";
        out += (i + 1 < cfg.pinned.size()) ? "    },\n" : "    }\n";
    }
    out += "  ],\n";
    out += "  \"hiddenApps\": [\n";
    for (size_t i = 0; i < cfg.hiddenApps.size(); ++i) {
        out += "    \"" + EscapeJson(cfg.hiddenApps[i]) + "\"";
        out += (i + 1 < cfg.hiddenApps.size()) ? ",\n" : "\n";
    }
    out += "  ],\n";
    out += "  \"hiddenTrayApps\": [\n";
    for (size_t i = 0; i < cfg.hiddenTrayApps.size(); ++i) {
        out += "    \"" + EscapeJson(cfg.hiddenTrayApps[i]) + "\"";
        out += (i + 1 < cfg.hiddenTrayApps.size()) ? ",\n" : "\n";
    }
    out += "  ]\n";
    out += "}\n";
    return out;
}

bool DeserializeConfigJson(std::string_view json, DockConfig& outCfg) {
    JsonParser p{json, 0};
    if (!p.Consume('{')) return false;

    DockConfig cfg;
    cfg.controlCenterTiles = MakeDefaultControlCenterTiles();
    bool hasPinned = false;
    bool hasControlCenterTiles = false;
    if (!p.Consume('}')) {
        while (true) {
            std::wstring key;
            if (!p.ParseString(key) || !p.Consume(':')) return false;

            if (key == L"iconSize") {
                double v = 0;
                if (!p.ParseNumber(v)) return false;
                cfg.iconSize = static_cast<float>(v);
            } else if (key == L"magnifyEnabled") {
                if (!p.ParseBool(cfg.magnifyEnabled)) return false;
            } else if (key == L"magnifyScale") {
                double v = 0;
                if (!p.ParseNumber(v)) return false;
                cfg.magnifyScale = static_cast<float>(v);
            } else if (key == L"magnifySigma") {
                double v = 0;
                if (!p.ParseNumber(v)) return false;
                cfg.magnifySigma = static_cast<float>(v);
            } else if (key == L"theme") {
                double v = 0;
                if (!p.ParseNumber(v)) return false;
                cfg.theme = static_cast<GlassTheme>(static_cast<int>(v));
            } else if (key == L"glassOpacity") {
                double v = 0;
                if (!p.ParseNumber(v)) return false;
                cfg.glassOpacity = static_cast<float>(v);
            } else if (key == L"allAppsTransparency") {
                double v = 0;
                if (!p.ParseNumber(v)) return false;
                cfg.allAppsTransparency = static_cast<float>(v);
            } else if (key == L"hideTaskbar") {
                if (!p.ParseBool(cfg.hideTaskbar)) return false;
            } else if (key == L"hideDockOnFullscreen") {
                if (!p.ParseBool(cfg.hideDockOnFullscreen)) return false;
            } else if (key == L"autoStart") {
                if (!p.ParseBool(cfg.autoStart)) return false;
            } else if (key == L"useMacIcons") {
                if (!p.ParseBool(cfg.useMacIcons)) return false;
            } else if (key == L"showTopBar") {
                if (!p.ParseBool(cfg.showTopBar)) return false;
            } else if (key == L"topBarReserveSpace") {
                if (!p.ParseBool(cfg.topBarReserveSpace)) return false;
            } else if (key == L"topBarTrayCollapsed") {
                if (!p.ParseBool(cfg.topBarTrayCollapsed)) return false;
            } else if (key == L"topBarOriginalTrayIcons") {
                if (!p.ParseBool(cfg.topBarOriginalTrayIcons)) return false;
            } else if (key == L"showLunarCalendar") {
                if (!p.ParseBool(cfg.showLunarCalendar)) return false;
            } else if (key == L"doNotDisturb") {
                if (!p.ParseBool(cfg.doNotDisturb)) return false;
            } else if (key == L"clearedNotifWatermark") {
                p.SkipWs();
                if (p.pos < p.s.size() && p.s[p.pos] == '"') {
                    std::wstring ws;
                    if (!p.ParseString(ws)) return false;
                    cfg.clearedNotifWatermark = std::wcstoull(ws.c_str(), nullptr, 10);
                } else {
                    double v = 0;
                    if (!p.ParseNumber(v)) return false;
                    cfg.clearedNotifWatermark = (v > 0.0) ? static_cast<uint64_t>(v) : 0ULL;
                }
            } else if (key == L"bottomMargin") {
                double v = 0;
                if (!p.ParseNumber(v)) return false;
                cfg.bottomMargin = static_cast<int>(v);
            } else if (key == L"ccShowBrightness") {
                if (!p.ParseBool(cfg.ccShowBrightness)) return false;
            } else if (key == L"ccShowVolume") {
                if (!p.ParseBool(cfg.ccShowVolume)) return false;
            } else if (key == L"controlCenterTiles") {
                hasControlCenterTiles = true;
                cfg.controlCenterTiles.clear();
                if (!p.Consume('[')) return false;
                if (!p.Consume(']')) {
                    while (true) {
                        std::wstring tileId;
                        if (!p.ParseString(tileId)) return false;
                        const std::wstring norm = NormalizeKey(tileId);
                        if (IsValidControlCenterTileId(norm) &&
                            std::find(cfg.controlCenterTiles.begin(), cfg.controlCenterTiles.end(), norm) ==
                                cfg.controlCenterTiles.end()) {
                            cfg.controlCenterTiles.push_back(norm);
                        }
                        if (p.Consume(',')) continue;
                        if (!p.Consume(']')) return false;
                        break;
                    }
                }
            } else if (key == L"pinned") {
                hasPinned = true;
                if (!p.Consume('[')) return false;
                if (!p.Consume(']')) {
                    while (true) {
                        if (!p.Consume('{')) return false;
                        PinnedApp app;
                        if (!p.Consume('}')) {
                            while (true) {
                                std::wstring ak;
                                if (!p.ParseString(ak) || !p.Consume(':')) return false;
                                if (ak == L"name") {
                                    if (!p.ParseString(app.name)) return false;
                                } else if (ak == L"path") {
                                    if (!p.ParseString(app.path)) return false;
                                } else if (ak == L"args") {
                                    if (!p.ParseString(app.args)) return false;
                                } else if (ak == L"appId") {
                                    if (!p.ParseString(app.appId)) return false;
                                } else {
                                    if (!p.SkipValue()) return false;
                                }
                                if (p.Consume(',')) continue;
                                if (!p.Consume('}')) return false;
                                break;
                            }
                        }
                        if (!app.path.empty()) {
                            if (app.appId.empty()) app.appId = NormalizeKey(app.path);
                            cfg.pinned.push_back(std::move(app));
                        }
                        if (p.Consume(',')) continue;
                        if (!p.Consume(']')) return false;
                        break;
                    }
                }
            } else if (key == L"hiddenApps") {
                if (!p.Consume('[')) return false;
                if (!p.Consume(']')) {
                    while (true) {
                        std::wstring h;
                        if (!p.ParseString(h)) return false;
                        if (!h.empty()) cfg.hiddenApps.push_back(NormalizeKey(h));
                        if (p.Consume(',')) continue;
                        if (!p.Consume(']')) return false;
                        break;
                    }
                }
            } else if (key == L"hiddenTrayApps") {
                if (!p.Consume('[')) return false;
                if (!p.Consume(']')) {
                    while (true) {
                        std::wstring h;
                        if (!p.ParseString(h)) return false;
                        if (!h.empty()) {
                            std::wstring norm = NormalizeKey(h);
                            // A hand-edited or merged config can list the same executable twice; the
                            // list is a set, so keep the first occurrence only.
                            if (std::find(cfg.hiddenTrayApps.begin(), cfg.hiddenTrayApps.end(), norm) ==
                                cfg.hiddenTrayApps.end()) {
                                cfg.hiddenTrayApps.push_back(std::move(norm));
                            }
                        }
                        if (p.Consume(',')) continue;
                        if (!p.Consume(']')) return false;
                        break;
                    }
                }
            } else {
                if (!p.SkipValue()) return false;
            }

            if (p.Consume(',')) continue;
            if (!p.Consume('}')) return false;
            break;
        }
    }

    if (!hasPinned) PopulateDefaultPinned(cfg);
    if (!hasControlCenterTiles && cfg.controlCenterTiles.empty()) {
        cfg.controlCenterTiles = MakeDefaultControlCenterTiles();
    }
    cfg.Clamp();
    outCfg = std::move(cfg);
    return true;
}

DockConfig LoadConfig(const std::wstring& path) {
    FILE* f = nullptr;
    if (_wfopen_s(&f, path.c_str(), L"rb") != 0 || !f) {
        DockConfig def = MakeDefaultConfig();
        SaveConfig(path, def);
        return def;
    }
    fseek(f, 0, SEEK_END);
    const long sz = ftell(f);
    fseek(f, 0, SEEK_SET);
    std::string content;
    if (sz > 0 && sz < 4 * 1024 * 1024) {
        content.resize(static_cast<size_t>(sz));
        const size_t read = fread(content.data(), 1, content.size(), f);
        content.resize(read);
    }
    fclose(f);

    DockConfig cfg;
    if (!DeserializeConfigJson(content, cfg)) {
        LD_LOG(L"Config parse failed, falling back to defaults");
        return MakeDefaultConfig();
    }
    return cfg;
}

bool SaveConfig(const std::wstring& path, const DockConfig& cfg) {
    const std::string json = SerializeConfigJson(cfg);
    std::error_code ec;
    std::filesystem::create_directories(std::filesystem::path(path).parent_path(), ec);

    // Write beside the target, then swap. Writing in place means a crash or a full disk leaves a
    // truncated file, and the next start silently falls back to defaults - the whole layout is gone.
    const std::wstring tmp = path + L".tmp";
    FILE* f = nullptr;
    if (_wfopen_s(&f, tmp.c_str(), L"wb") != 0 || !f) return false;
    const size_t written = fwrite(json.data(), 1, json.size(), f);
    const bool flushed = fflush(f) == 0;
    fclose(f);
    if (written != json.size() || !flushed) {
        DeleteFileW(tmp.c_str());
        return false;
    }
    if (MoveFileExW(tmp.c_str(), path.c_str(), MOVEFILE_REPLACE_EXISTING | MOVEFILE_WRITE_THROUGH)) {
        return true;
    }

    // The swap can be refused (file held open by a scanner). Keep the old content and try a direct write.
    DeleteFileW(tmp.c_str());
    if (_wfopen_s(&f, path.c_str(), L"wb") != 0 || !f) return false;
    const size_t direct = fwrite(json.data(), 1, json.size(), f);
    fclose(f);
    return direct == json.size();
}

}  // namespace litedock

#include "pch.h"

#include "core/Config.h"
#include "shell/AppLauncher.h"
#include "shell/NotificationMonitor.h"
#include "shell/SystemStatus.h"
#include "shell/TrayMonitor.h"

#include <shlobj.h>

namespace litedock {

namespace {

constexpr int kSqliteOk = 0;
constexpr int kSqliteRow = 100;
constexpr int kSqliteOpenReadOnly = 0x00000001;

std::wstring Utf8ToWideStr(std::string_view s) {
    if (s.empty()) return {};
    const int needed = MultiByteToWideChar(CP_UTF8, 0, s.data(), static_cast<int>(s.size()), nullptr, 0);
    if (needed <= 0) return {};
    std::wstring out(static_cast<size_t>(needed), L'\0');
    MultiByteToWideChar(CP_UTF8, 0, s.data(), static_cast<int>(s.size()), out.data(), needed);
    return out;
}

std::string WideToUtf8Str(std::wstring_view w) {
    if (w.empty()) return {};
    const int needed = WideCharToMultiByte(CP_UTF8, 0, w.data(), static_cast<int>(w.size()), nullptr, 0, nullptr, nullptr);
    if (needed <= 0) return {};
    std::string out(static_cast<size_t>(needed), '\0');
    WideCharToMultiByte(CP_UTF8, 0, w.data(), static_cast<int>(w.size()), out.data(), needed, nullptr, nullptr);
    return out;
}

std::string ToLowerAscii(std::string_view s) {
    std::string out(s);
    for (char& ch : out) {
        if (ch >= 'A' && ch <= 'Z') ch = static_cast<char>(ch - 'A' + 'a');
    }
    return out;
}

void AppendUtf8Codepoint(std::string& dst, uint32_t cp) {
    if (cp == 0 || cp > 0x10FFFFu) return;
    if (cp < 0x80u) {
        dst.push_back(static_cast<char>(cp));
    } else if (cp < 0x800u) {
        dst.push_back(static_cast<char>(0xC0u | (cp >> 6)));
        dst.push_back(static_cast<char>(0x80u | (cp & 0x3Fu)));
    } else if (cp < 0x10000u) {
        dst.push_back(static_cast<char>(0xE0u | (cp >> 12)));
        dst.push_back(static_cast<char>(0x80u | ((cp >> 6) & 0x3Fu)));
        dst.push_back(static_cast<char>(0x80u | (cp & 0x3Fu)));
    } else {
        dst.push_back(static_cast<char>(0xF0u | (cp >> 18)));
        dst.push_back(static_cast<char>(0x80u | ((cp >> 12) & 0x3Fu)));
        dst.push_back(static_cast<char>(0x80u | ((cp >> 6) & 0x3Fu)));
        dst.push_back(static_cast<char>(0x80u | (cp & 0x3Fu)));
    }
}

std::string DecodeXmlEntitiesAndStripTags(std::string_view raw) {
    std::string tmp;
    tmp.reserve(raw.size());

    // Handle CDATA blocks or nested XML tags
    for (size_t i = 0; i < raw.size();) {
        if (raw.substr(i, 9) == "<![CDATA[") {
            const size_t endCdata = raw.find("]]>", i + 9);
            if (endCdata != std::string_view::npos) {
                tmp.append(raw.substr(i + 9, endCdata - (i + 9)));
                i = endCdata + 3;
                continue;
            }
        }
        if (raw[i] == '<') {
            const size_t gt = raw.find('>', i + 1);
            if (gt != std::string_view::npos) {
                i = gt + 1;
                continue;
            }
        }
        tmp.push_back(raw[i++]);
    }

    std::string decoded;
    decoded.reserve(tmp.size());
    for (size_t i = 0; i < tmp.size(); ++i) {
        if (tmp[i] == '&') {
            const size_t semi = tmp.find(';', i + 1);
            if (semi != std::string::npos && semi - i <= 12) {
                const std::string_view ent(tmp.data() + i + 1, semi - i - 1);
                if (ent == "amp") {
                    decoded.push_back('&');
                    i = semi;
                    continue;
                }
                if (ent == "lt") {
                    decoded.push_back('<');
                    i = semi;
                    continue;
                }
                if (ent == "gt") {
                    decoded.push_back('>');
                    i = semi;
                    continue;
                }
                if (ent == "quot") {
                    decoded.push_back('"');
                    i = semi;
                    continue;
                }
                if (ent == "apos") {
                    decoded.push_back('\'');
                    i = semi;
                    continue;
                }
                if (!ent.empty() && ent[0] == '#') {
                    uint32_t cp = 0;
                    bool ok = false;
                    if (ent.size() > 2 && (ent[1] == 'x' || ent[1] == 'X')) {
                        ok = true;
                        for (size_t j = 2; j < ent.size(); ++j) {
                            const char c = ent[j];
                            cp <<= 4;
                            if (c >= '0' && c <= '9') cp |= static_cast<uint32_t>(c - '0');
                            else if (c >= 'a' && c <= 'f') cp |= static_cast<uint32_t>(c - 'a' + 10);
                            else if (c >= 'A' && c <= 'F') cp |= static_cast<uint32_t>(c - 'A' + 10);
                            else {
                                ok = false;
                                break;
                            }
                        }
                    } else if (ent.size() > 1) {
                        ok = true;
                        for (size_t j = 1; j < ent.size(); ++j) {
                            const char c = ent[j];
                            if (c >= '0' && c <= '9') cp = cp * 10u + static_cast<uint32_t>(c - '0');
                            else {
                                ok = false;
                                break;
                            }
                        }
                    }
                    if (ok && cp > 0) {
                        AppendUtf8Codepoint(decoded, cp);
                        i = semi;
                        continue;
                    }
                }
            }
        }
        decoded.push_back(tmp[i]);
    }
    return decoded;
}

std::wstring TrimWhitespace(std::wstring s) {
    while (!s.empty() && std::iswspace(s.front())) s.erase(s.begin());
    while (!s.empty() && std::iswspace(s.back())) s.pop_back();
    return s;
}

bool EndsWithNoCase(const std::wstring& s, const std::wstring& suffix) {
    if (s.size() < suffix.size()) return false;
    return _wcsicmp(s.c_str() + (s.size() - suffix.size()), suffix.c_str()) == 0;
}

uint64_t FileTimeToU64(const FILETIME& ft) noexcept {
    return (static_cast<uint64_t>(ft.dwHighDateTime) << 32) | static_cast<uint64_t>(ft.dwLowDateTime);
}

}  // namespace

uint64_t CurrentUtcFileTime() noexcept {
    FILETIME ft{};
    GetSystemTimeAsFileTime(&ft);
    return FileTimeToU64(ft);
}

void ParseToastXmlPayload(std::string_view utf8Xml, std::wstring& outTitle, std::wstring& outBody) {
    outTitle.clear();
    outBody.clear();
    if (utf8Xml.empty()) return;

    const std::string lower = ToLowerAscii(utf8Xml);
    std::vector<std::wstring> lines;
    std::vector<std::wstring> fallbackAttribution;

    size_t pos = 0;
    while (pos < lower.size()) {
        const size_t openPos = lower.find("<text", pos);
        if (openPos == std::string::npos) break;
        const char after = (openPos + 5 < lower.size()) ? lower[openPos + 5] : '\0';
        if (after != '>' && after != ' ' && after != '\t' && after != '\r' && after != '\n' && after != '/') {
            pos = openPos + 5;
            continue;
        }

        const size_t tagEnd = lower.find('>', openPos + 5);
        if (tagEnd == std::string::npos) break;
        if (tagEnd > openPos && lower[tagEnd - 1] == '/') {
            pos = tagEnd + 1;
            continue;
        }

        const std::string_view attrs(lower.data() + openPos + 5, tagEnd - (openPos + 5));
        const bool isAttribution = (attrs.find("attribution") != std::string_view::npos);

        const size_t closePos = lower.find("</text>", tagEnd + 1);
        if (closePos == std::string::npos) break;

        const std::string_view inner(utf8Xml.data() + tagEnd + 1, closePos - (tagEnd + 1));
        std::wstring text = TrimWhitespace(Utf8ToWideStr(DecodeXmlEntitiesAndStripTags(inner)));
        if (!text.empty()) {
            if (isAttribution) fallbackAttribution.push_back(std::move(text));
            else lines.push_back(std::move(text));
        }
        pos = closePos + 7;
    }

    if (lines.empty() && !fallbackAttribution.empty()) {
        lines = std::move(fallbackAttribution);
    }

    if (!lines.empty()) {
        outTitle = lines[0];
        for (size_t i = 1; i < lines.size(); ++i) {
            if (!outBody.empty()) outBody += L"\n";
            outBody += lines[i];
        }
        return;
    }

    // Plain-text fallback when payload has no <text> elements
    if (utf8Xml.find('<') == std::string_view::npos) {
        outBody = TrimWhitespace(Utf8ToWideStr(utf8Xml));
    }
}

std::wstring ResolveNotificationAppName(const std::wstring& primaryId, const std::wstring& assetDisplayName,
                                        std::wstring* outExePath) {
    if (outExePath) outExePath->clear();

    const std::wstring resolvedPath = ResolveKnownFolderPrefix(primaryId);
    const bool looksLikeExe = EndsWithNoCase(resolvedPath, L".exe");
    if (outExePath && looksLikeExe) {
        const DWORD attr = GetFileAttributesW(resolvedPath.c_str());
        if (attr != INVALID_FILE_ATTRIBUTES && !(attr & FILE_ATTRIBUTE_DIRECTORY)) {
            *outExePath = resolvedPath;
        } else if (resolvedPath.find(L'\\') != std::wstring::npos || resolvedPath.find(L'/') != std::wstring::npos) {
            *outExePath = resolvedPath;
        }
    }

    if (!assetDisplayName.empty() && assetDisplayName.rfind(L"ms-resource:", 0) != 0 &&
        assetDisplayName.rfind(L"@{", 0) != 0) {
        return assetDisplayName;
    }

    const std::wstring low = NormalizeKey(primaryId);
    if (low.find(L"windows.defender") != std::wstring::npos) return L"Windows 安全中心";
    if (low.find(L"windows.systemtoast.windowsupdate") != std::wstring::npos ||
        low.find(L"windowsupdate") != std::wstring::npos) {
        return L"Windows 更新";
    }
    if (low.find(L"autoplay") != std::wstring::npos) return L"自动播放";
    if (low.find(L"usbnotify") != std::wstring::npos) return L"USB 设备";
    if (low.find(L"bluetooth") != std::wstring::npos) return L"蓝牙";
    if (low.find(L"securityandmaintenance") != std::wstring::npos) return L"安全和维护";
    if (low.find(L"windows.system.audio") != std::wstring::npos) return L"系统音频";
    if (low.find(L"windows.systemtoast.lowdisk") != std::wstring::npos) return L"存储空间";
    if (low.find(L"powershell") != std::wstring::npos) return L"Windows PowerShell";
    if (low.find(L"explorer") != std::wstring::npos) return L"文件资源管理器";

    if (looksLikeExe) {
        const std::wstring stem = std::filesystem::path(resolvedPath).stem().wstring();
        if (!stem.empty()) return stem;
    }

    // UWP AUMID format: PackageFamily!AppId or Vendor.AppName_hash!App
    std::wstring friendly = primaryId;
    const size_t bang = friendly.find(L'!');
    if (bang != std::wstring::npos) friendly.resize(bang);
    const size_t under = friendly.rfind(L'_');
    if (under != std::wstring::npos && under > 0) friendly.resize(under);
    const size_t dot = friendly.rfind(L'.');
    if (dot != std::wstring::npos && dot + 1 < friendly.size()) {
        friendly = friendly.substr(dot + 1);
    }
    return friendly.empty() ? L"系统通知" : friendly;
}

std::wstring FormatNotificationRelativeTime(uint64_t arrivalFileTime, uint64_t nowFileTime) {
    if (arrivalFileTime == 0 || nowFileTime <= arrivalFileTime) return L"刚刚";
    const uint64_t diffSec = (nowFileTime - arrivalFileTime) / 10000000ULL;
    if (diffSec < 60ULL) return L"刚刚";
    if (diffSec < 3600ULL) {
        return std::to_wstring(diffSec / 60ULL) + L" 分钟前";
    }
    if (diffSec < 86400ULL) {
        return std::to_wstring(diffSec / 3600ULL) + L" 小时前";
    }
    const uint64_t days = diffSec / 86400ULL;
    if (days == 1ULL) return L"昨天";
    if (days < 30ULL) return std::to_wstring(days) + L" 天前";
    return L"较早";
}

void ActivateWindowsNotification(const WindowsNotification& notif) {
    if (!notif.exePath.empty()) {
        const DWORD attr = GetFileAttributesW(notif.exePath.c_str());
        if (attr != INVALID_FILE_ATTRIBUTES && !(attr & FILE_ATTRIBUTE_DIRECTORY)) {
            ShellExecuteW(nullptr, L"open", notif.exePath.c_str(), nullptr, nullptr, SW_SHOWNORMAL);
            return;
        }
    }
    if (notif.isImmersive && !notif.handlerId.empty()) {
        LaunchShellApp(notif.handlerId);
        return;
    }
    if (!notif.handlerId.empty()) {
        const std::wstring low = NormalizeKey(notif.handlerId);
        if (low.find(L"windows.defender") != std::wstring::npos) {
            ShellExecuteW(nullptr, L"open", L"windowsdefender:", nullptr, nullptr, SW_SHOWNORMAL);
            return;
        }
        if (low.find(L"windowsupdate") != std::wstring::npos) {
            ShellExecuteW(nullptr, L"open", L"ms-settings:windowsupdate", nullptr, nullptr, SW_SHOWNORMAL);
            return;
        }
    }
    SendWinKeyCombo('N');
}

NotificationMonitor::~NotificationMonitor() {
    if (m_sql.mod) {
        FreeLibrary(m_sql.mod);
        m_sql.mod = nullptr;
    }
}

bool NotificationMonitor::EnsureSqliteLoaded() {
    if (m_sql.attempted) return m_sql.valid;
    m_sql.attempted = true;

    PWSTR localApp = nullptr;
    if (SUCCEEDED(SHGetKnownFolderPath(FOLDERID_LocalAppData, 0, nullptr, &localApp)) && localApp) {
        const std::filesystem::path dir =
            std::filesystem::path(localApp) / L"Microsoft" / L"Windows" / L"Notifications";
        m_dbPathW = (dir / L"wpndatabase.db").wstring();
        m_walPathW = (dir / L"wpndatabase.db-wal").wstring();
        m_dbPathUtf8 = WideToUtf8Str(m_dbPathW);
        CoTaskMemFree(localApp);
    }
    if (m_dbPathUtf8.empty()) return false;

    // winsqlite3.dll ships with Windows. Loading it by name alone lets a copy dropped next to
    // LiteDock.exe win the search, so it is resolved from System32 only.
    m_sql.mod = LoadLibraryExW(L"winsqlite3.dll", nullptr, LOAD_LIBRARY_SEARCH_SYSTEM32);
    if (!m_sql.mod) return false;

    m_sql.open_v2 = reinterpret_cast<decltype(m_sql.open_v2)>(GetProcAddress(m_sql.mod, "sqlite3_open_v2"));
    m_sql.close = reinterpret_cast<decltype(m_sql.close)>(GetProcAddress(m_sql.mod, "sqlite3_close"));
    m_sql.busy_timeout =
        reinterpret_cast<decltype(m_sql.busy_timeout)>(GetProcAddress(m_sql.mod, "sqlite3_busy_timeout"));
    m_sql.prepare_v2 = reinterpret_cast<decltype(m_sql.prepare_v2)>(GetProcAddress(m_sql.mod, "sqlite3_prepare_v2"));
    m_sql.step = reinterpret_cast<decltype(m_sql.step)>(GetProcAddress(m_sql.mod, "sqlite3_step"));
    m_sql.finalize = reinterpret_cast<decltype(m_sql.finalize)>(GetProcAddress(m_sql.mod, "sqlite3_finalize"));
    m_sql.column_int64 =
        reinterpret_cast<decltype(m_sql.column_int64)>(GetProcAddress(m_sql.mod, "sqlite3_column_int64"));
    m_sql.column_text =
        reinterpret_cast<decltype(m_sql.column_text)>(GetProcAddress(m_sql.mod, "sqlite3_column_text"));
    m_sql.column_blob =
        reinterpret_cast<decltype(m_sql.column_blob)>(GetProcAddress(m_sql.mod, "sqlite3_column_blob"));
    m_sql.column_bytes =
        reinterpret_cast<decltype(m_sql.column_bytes)>(GetProcAddress(m_sql.mod, "sqlite3_column_bytes"));

    m_sql.valid = (m_sql.open_v2 && m_sql.close && m_sql.busy_timeout && m_sql.prepare_v2 && m_sql.step &&
                   m_sql.finalize && m_sql.column_int64 && m_sql.column_text && m_sql.column_blob &&
                   m_sql.column_bytes);
    return m_sql.valid;
}

bool NotificationMonitor::HaveDbFilesChanged(bool updateSnapshot) {
    auto statFile = [](const std::wstring& path, uint64_t& writeTime, uint32_t& sizeLow) {
        WIN32_FILE_ATTRIBUTE_DATA fad{};
        if (!path.empty() && GetFileAttributesExW(path.c_str(), GetFileExInfoStandard, &fad)) {
            writeTime = FileTimeToU64(fad.ftLastWriteTime);
            sizeLow = fad.nFileSizeLow;
        } else {
            writeTime = 0;
            sizeLow = 0;
        }
    };

    uint64_t dbW = 0, walW = 0;
    uint32_t dbS = 0, walS = 0;
    statFile(m_dbPathW, dbW, dbS);
    statFile(m_walPathW, walW, walS);

    const bool changed = (dbW != m_lastDbWrite || dbS != m_lastDbSize || walW != m_lastWalWrite ||
                          walS != m_lastWalSize);
    if (updateSnapshot) {
        m_lastDbWrite = dbW;
        m_lastDbSize = dbS;
        m_lastWalWrite = walW;
        m_lastWalSize = walS;
    }
    return changed;
}

bool NotificationMonitor::Poll(std::vector<WindowsNotification>& outNewBanners, bool force) {
    outNewBanners.clear();
    if (!EnsureSqliteLoaded()) return false;
    if (!force && m_initialized && !HaveDbFilesChanged(false)) {
        return false;
    }
    HaveDbFilesChanged(true);

    if (GetFileAttributesW(m_dbPathW.c_str()) == INVALID_FILE_ATTRIBUTES) {
        return false;
    }

    void* db = nullptr;
    if (m_sql.open_v2(m_dbPathUtf8.c_str(), &db, kSqliteOpenReadOnly, nullptr) != kSqliteOk || !db) {
        if (db) m_sql.close(db);
        return false;
    }
    m_sql.busy_timeout(db, 120);

    static constexpr const char* kSql =
        "SELECT n.Id, n.ArrivalTime, n.ExpiryTime, "
        "COALESCE(h.PrimaryId, ''), COALESCE(h.HandlerType, ''), "
        "COALESCE((SELECT a.AssetValue FROM HandlerAssets a "
        "WHERE a.HandlerId = h.RecordId AND a.AssetKey = 'DisplayName' LIMIT 1), ''), "
        "n.Payload "
        "FROM Notification n "
        "LEFT JOIN NotificationHandler h ON n.HandlerId = h.RecordId "
        "WHERE n.Type = 'toast' "
        "ORDER BY n.ArrivalTime DESC "
        "LIMIT 50";

    void* stmt = nullptr;
    if (m_sql.prepare_v2(db, kSql, -1, &stmt, nullptr) != kSqliteOk || !stmt) {
        m_sql.close(db);
        return false;
    }

    std::unordered_set<int64_t> prevReadIds;
    std::unordered_set<int64_t> prevSeenIds;
    for (const auto& existing : m_items) {
        prevSeenIds.insert(existing.id);
        if (existing.read) prevReadIds.insert(existing.id);
    }

    const uint64_t nowFt = CurrentUtcFileTime();
    std::vector<WindowsNotification> nextItems;
    int64_t maxSeenId = m_highWaterId;

    while (m_sql.step(stmt) == kSqliteRow) {
        const int64_t id = m_sql.column_int64(stmt, 0);
        const uint64_t arrivalFt = static_cast<uint64_t>(std::max<int64_t>(0, m_sql.column_int64(stmt, 1)));
        const uint64_t expiryFt = static_cast<uint64_t>(std::max<int64_t>(0, m_sql.column_int64(stmt, 2)));
        if (id > maxSeenId) maxSeenId = id;

        if (expiryFt > 0 && expiryFt < nowFt) continue;
        if (arrivalFt <= m_clearedWatermark) continue;
        if (m_dismissedIds.count(id) > 0) continue;

        auto readColUtf8 = [&](int col) -> std::string {
            const unsigned char* p = m_sql.column_text(stmt, col);
            return p ? std::string(reinterpret_cast<const char*>(p)) : std::string{};
        };

        const std::wstring primaryId = Utf8ToWideStr(readColUtf8(3));
        const std::string handlerType = readColUtf8(4);
        const std::wstring assetDisplay = Utf8ToWideStr(readColUtf8(5));

        const void* payloadPtr = m_sql.column_blob(stmt, 6);
        const int payloadBytes = m_sql.column_bytes(stmt, 6);
        std::string_view payloadView;
        if (payloadPtr && payloadBytes > 0) {
            payloadView = std::string_view(static_cast<const char*>(payloadPtr), static_cast<size_t>(payloadBytes));
        }

        WindowsNotification item;
        item.id = id;
        item.arrivalFileTime = arrivalFt;
        item.handlerId = primaryId;
        item.isImmersive = (handlerType.find("immersive") != std::string::npos);
        ParseToastXmlPayload(payloadView, item.title, item.body);
        if (item.title.empty() && item.body.empty()) continue;

        item.appName = ResolveNotificationAppName(primaryId, assetDisplay, &item.exePath);

        if (!m_initialized) {
            item.read = true;
        } else if (id > m_highWaterId) {
            item.read = false;
            outNewBanners.push_back(item);
        } else if (prevSeenIds.count(id) > 0) {
            item.read = (prevReadIds.count(id) > 0);
        } else {
            item.read = false;
        }

        nextItems.push_back(std::move(item));
    }

    m_sql.finalize(stmt);
    m_sql.close(db);

    if (!m_initialized) {
        m_initialized = true;
        m_highWaterId = maxSeenId;
        m_items = std::move(nextItems);
        m_unreadCount = 0;
        return !m_items.empty();
    }

    m_highWaterId = maxSeenId;

    int nextUnread = 0;
    for (const auto& it : nextItems) {
        if (!it.read) ++nextUnread;
    }

    bool changed = (nextUnread != m_unreadCount || nextItems.size() != m_items.size() || !outNewBanners.empty());
    if (!changed) {
        for (size_t i = 0; i < nextItems.size(); ++i) {
            if (nextItems[i].id != m_items[i].id || nextItems[i].title != m_items[i].title ||
                nextItems[i].body != m_items[i].body || nextItems[i].read != m_items[i].read) {
                changed = true;
                break;
            }
        }
    }

    m_items = std::move(nextItems);
    m_unreadCount = nextUnread;
    return changed;
}

void NotificationMonitor::Dismiss(int64_t id) {
    m_dismissedIds.insert(id);
    m_items.erase(std::remove_if(m_items.begin(), m_items.end(),
                                 [id](const WindowsNotification& n) { return n.id == id; }),
                  m_items.end());
    int unread = 0;
    for (const auto& n : m_items) {
        if (!n.read) ++unread;
    }
    m_unreadCount = unread;
}

uint64_t NotificationMonitor::ClearAll() {
    uint64_t maxArrival = CurrentUtcFileTime();
    for (const auto& n : m_items) {
        if (n.arrivalFileTime > maxArrival) maxArrival = n.arrivalFileTime;
    }
    m_clearedWatermark = maxArrival;
    m_items.clear();
    m_unreadCount = 0;
    return m_clearedWatermark;
}

void NotificationMonitor::MarkAllRead() {
    for (auto& n : m_items) {
        n.read = true;
    }
    m_unreadCount = 0;
}

}  // namespace litedock

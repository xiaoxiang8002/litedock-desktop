#pragma once

#include <cstdint>
#include <string>
#include <string_view>
#include <unordered_set>
#include <vector>

namespace litedock {

struct WindowsNotification {
    int64_t id = 0;
    uint64_t arrivalFileTime = 0;
    std::wstring handlerId;
    std::wstring appName;
    std::wstring title;
    std::wstring body;
    std::wstring exePath;
    bool isImmersive = false;
    bool read = false;
};

void ParseToastXmlPayload(std::string_view utf8Xml, std::wstring& outTitle, std::wstring& outBody);
std::wstring ResolveNotificationAppName(const std::wstring& primaryId, const std::wstring& assetDisplayName,
                                        std::wstring* outExePath = nullptr);
std::wstring FormatNotificationRelativeTime(uint64_t arrivalFileTime, uint64_t nowFileTime);
uint64_t CurrentUtcFileTime() noexcept;
void ActivateWindowsNotification(const WindowsNotification& notif);

class NotificationMonitor {
public:
    ~NotificationMonitor();

    void SetClearedWatermark(uint64_t watermark) noexcept { m_clearedWatermark = watermark; }
    uint64_t ClearedWatermark() const noexcept { return m_clearedWatermark; }

    bool Poll(std::vector<WindowsNotification>& outNewBanners, bool force = false);
    void Dismiss(int64_t id);
    uint64_t ClearAll();
    void MarkAllRead();

    const std::vector<WindowsNotification>& Items() const noexcept { return m_items; }
    int UnreadCount() const noexcept { return m_unreadCount; }

private:
    struct SqliteApi {
        HMODULE mod = nullptr;
        int (*open_v2)(const char* filename, void** ppDb, int flags, const char* zVfs) = nullptr;
        int (*close)(void* db) = nullptr;
        int (*busy_timeout)(void* db, int ms) = nullptr;
        int (*prepare_v2)(void* db, const char* zSql, int nByte, void** ppStmt, const char** pzTail) = nullptr;
        int (*step)(void* stmt) = nullptr;
        int (*finalize)(void* stmt) = nullptr;
        int64_t (*column_int64)(void* stmt, int iCol) = nullptr;
        const unsigned char* (*column_text)(void* stmt, int iCol) = nullptr;
        const void* (*column_blob)(void* stmt, int iCol) = nullptr;
        int (*column_bytes)(void* stmt, int iCol) = nullptr;
        bool attempted = false;
        bool valid = false;
    };

    bool EnsureSqliteLoaded();
    bool HaveDbFilesChanged(bool updateSnapshot);

    SqliteApi m_sql;
    std::wstring m_dbPathW;
    std::string m_dbPathUtf8;
    std::wstring m_walPathW;

    uint64_t m_lastDbWrite = 0;
    uint32_t m_lastDbSize = 0;
    uint64_t m_lastWalWrite = 0;
    uint32_t m_lastWalSize = 0;

    bool m_initialized = false;
    int64_t m_highWaterId = 0;
    uint64_t m_clearedWatermark = 0;
    std::unordered_set<int64_t> m_dismissedIds;
    std::vector<WindowsNotification> m_items;
    int m_unreadCount = 0;
};

}  // namespace litedock

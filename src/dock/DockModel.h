#pragma once

#include "core/Config.h"

#include <cstdint>
#include <string>
#include <vector>

namespace litedock {

enum class DockItemKind {
    Launchpad,
    App,
    Separator,
    RecycleBin,
    Settings,
};

struct WindowGroup {
    std::wstring appKey;
    std::wstring exePath;
    std::wstring displayName;
    std::vector<HWND> windows;
    bool isActive = false;
    bool isMinimized = false;
};

struct DockItem {
    uint64_t id = 0;
    DockItemKind kind = DockItemKind::App;
    std::wstring name;
    std::wstring path;
    std::wstring args;
    std::wstring appKey;
    bool pinned = false;
    bool running = false;
    bool active = false;
    bool minimized = false;
    std::vector<HWND> windows;
};

class DockModel {
public:
    void LoadFromConfig(const DockConfig& cfg);
    std::vector<PinnedApp> ExportPinned() const;

    bool SyncRunningWindows(const std::vector<WindowGroup>& groups);

    bool PinApp(const PinnedApp& app, int insertItemIndex = -1);
    bool PinById(uint64_t id);
    bool UnpinById(uint64_t id);
    bool MoveApp(int fromItemIndex, int toItemIndex);

    int FirstAppIndex() const noexcept;
    int AppRangeEnd() const noexcept;
    int AppCount() const noexcept;
    bool IsAppIndex(int index) const noexcept;
    int FindIndexById(uint64_t id) const noexcept;

    const std::vector<DockItem>& Items() const noexcept { return m_items; }
    std::vector<DockItem>& Items() noexcept { return m_items; }

private:
    uint64_t m_nextId = 1;
    std::vector<DockItem> m_items;

    void EnsureFixedEndpoints();
    static bool MatchesGroup(const DockItem& item, const WindowGroup& group);
};

}  // namespace litedock

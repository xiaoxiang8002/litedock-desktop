#include "pch.h"

#include "dock/DockModel.h"

namespace litedock {

namespace {

std::wstring FileNameLower(std::wstring_view path) {
    const size_t pos = path.find_last_of(L"\\/");
    std::wstring_view fn = (pos == std::wstring_view::npos) ? path : path.substr(pos + 1);
    return NormalizeKey(fn);
}

}  // namespace

void DockModel::LoadFromConfig(const DockConfig& cfg) {
    m_items.clear();
    EnsureFixedEndpoints();
    int insertAt = FirstAppIndex();
    for (const auto& p : cfg.pinned) {
        if (p.path.empty()) continue;
        DockItem item;
        item.id = m_nextId++;
        item.kind = DockItemKind::App;
        item.name = p.name;
        item.path = p.path;
        item.args = p.args;
        item.appKey = p.appId.empty() ? NormalizeKey(p.path) : NormalizeKey(p.appId);
        item.pinned = true;
        m_items.insert(m_items.begin() + insertAt, std::move(item));
        ++insertAt;
    }
}

void DockModel::EnsureFixedEndpoints() {
    bool hasLaunchpad = false;
    bool hasSep = false;
    bool hasBin = false;
    for (const auto& item : m_items) {
        if (item.kind == DockItemKind::Launchpad) hasLaunchpad = true;
        if (item.kind == DockItemKind::Separator) hasSep = true;
        if (item.kind == DockItemKind::RecycleBin) hasBin = true;
    }
    if (!hasLaunchpad) {
        DockItem lp;
        lp.id = m_nextId++;
        lp.kind = DockItemKind::Launchpad;
        lp.name = L"全部应用";
        lp.appKey = L"::launchpad";
        lp.pinned = true;
        m_items.insert(m_items.begin(), std::move(lp));
    }
    if (!hasSep) {
        DockItem sep;
        sep.id = m_nextId++;
        sep.kind = DockItemKind::Separator;
        m_items.push_back(std::move(sep));
    }
    if (!hasBin) {
        DockItem bin;
        bin.id = m_nextId++;
        bin.kind = DockItemKind::RecycleBin;
        bin.name = L"回收站";
        bin.appKey = L"::recycle_bin";
        bin.pinned = true;
        m_items.push_back(std::move(bin));
    }
}

std::vector<PinnedApp> DockModel::ExportPinned() const {
    std::vector<PinnedApp> out;
    for (const auto& item : m_items) {
        if (item.kind == DockItemKind::App && item.pinned) {
            out.push_back(PinnedApp{item.name, item.path, item.args, item.appKey});
        }
    }
    return out;
}

bool DockModel::MatchesGroup(const DockItem& item, const WindowGroup& group) {
    if (item.kind != DockItemKind::App) return false;
    if (!item.appKey.empty() && item.appKey == group.appKey) return true;
    const std::wstring itemPathNorm = NormalizeKey(item.path);
    const std::wstring groupExeNorm = NormalizeKey(group.exePath);
    if (!itemPathNorm.empty() && !groupExeNorm.empty()) {
        if (itemPathNorm == groupExeNorm) return true;
        const std::wstring fnA = FileNameLower(itemPathNorm);
        const std::wstring fnB = FileNameLower(groupExeNorm);
        if (!fnA.empty() && fnA == fnB) return true;
    }
    return false;
}

bool DockModel::SyncRunningWindows(const std::vector<WindowGroup>& groups) {
    struct ItemSnap {
        uint64_t id;
        bool running;
        bool active;
        bool minimized;
        std::vector<HWND> windows;
    };
    std::vector<ItemSnap> before;
    before.reserve(m_items.size());
    for (const auto& it : m_items) {
        before.push_back(ItemSnap{it.id, it.running, it.active, it.minimized, it.windows});
    }

    for (auto& item : m_items) {
        if (item.kind == DockItemKind::App) {
            item.running = false;
            item.active = false;
            item.minimized = false;
            item.windows.clear();
        }
    }

    std::vector<const WindowGroup*> unmatched;
    for (const auto& g : groups) {
        bool matched = false;
        for (auto& item : m_items) {
            if (MatchesGroup(item, g)) {
                const bool first = !item.running;
                item.running = !g.windows.empty();
                item.active = item.active || g.isActive;
                item.minimized = first ? g.isMinimized : (item.minimized && g.isMinimized);
                item.windows.insert(item.windows.end(), g.windows.begin(), g.windows.end());
                if (item.path.empty() && !g.exePath.empty()) item.path = g.exePath;
                matched = true;
                break;
            }
        }
        if (!matched) {
            unmatched.push_back(&g);
        }
    }

    m_items.erase(std::remove_if(m_items.begin(), m_items.end(), [](const DockItem& it) {
                      return it.kind == DockItemKind::App && !it.pinned && !it.running;
                  }),
                  m_items.end());

    EnsureFixedEndpoints();

    size_t sepPos = m_items.size();
    for (size_t i = 0; i < m_items.size(); ++i) {
        if (m_items[i].kind == DockItemKind::Separator) {
            sepPos = i;
            break;
        }
    }

    for (const WindowGroup* g : unmatched) {
        DockItem item;
        item.id = m_nextId++;
        item.kind = DockItemKind::App;
        item.name = g->displayName;
        item.path = g->exePath;
        item.appKey = g->appKey;
        item.pinned = false;
        item.running = !g->windows.empty();
        item.active = g->isActive;
        item.minimized = g->isMinimized;
        item.windows = g->windows;
        m_items.insert(m_items.begin() + static_cast<ptrdiff_t>(sepPos), std::move(item));
        ++sepPos;
    }

    if (before.size() != m_items.size()) return true;
    for (size_t i = 0; i < m_items.size(); ++i) {
        if (before[i].id != m_items[i].id || before[i].running != m_items[i].running ||
            before[i].active != m_items[i].active || before[i].minimized != m_items[i].minimized ||
            before[i].windows != m_items[i].windows) {
            return true;
        }
    }
    return false;
}

int DockModel::FirstAppIndex() const noexcept {
    for (size_t i = 0; i < m_items.size(); ++i) {
        if (m_items[i].kind != DockItemKind::Launchpad) return static_cast<int>(i);
    }
    return static_cast<int>(m_items.size());
}

int DockModel::AppRangeEnd() const noexcept {
    for (size_t i = static_cast<size_t>(FirstAppIndex()); i < m_items.size(); ++i) {
        if (m_items[i].kind != DockItemKind::App) return static_cast<int>(i);
    }
    return static_cast<int>(m_items.size());
}

int DockModel::AppCount() const noexcept {
    return std::max(0, AppRangeEnd() - FirstAppIndex());
}

bool DockModel::IsAppIndex(int index) const noexcept {
    return index >= FirstAppIndex() && index < AppRangeEnd();
}

int DockModel::FindIndexById(uint64_t id) const noexcept {
    for (size_t i = 0; i < m_items.size(); ++i) {
        if (m_items[i].id == id) return static_cast<int>(i);
    }
    return -1;
}

bool DockModel::PinApp(const PinnedApp& app, int insertItemIndex) {
    if (app.path.empty()) return false;
    const std::wstring normKey = app.appId.empty() ? NormalizeKey(app.path) : NormalizeKey(app.appId);
    const std::wstring normPath = NormalizeKey(app.path);

    for (auto& item : m_items) {
        if (item.kind == DockItemKind::App &&
            (item.appKey == normKey || NormalizeKey(item.path) == normPath)) {
            item.pinned = true;
            if (!app.name.empty()) item.name = app.name;
            if (!app.args.empty()) item.args = app.args;
            return true;
        }
    }

    const int first = FirstAppIndex();
    const int end = AppRangeEnd();
    const int target = (insertItemIndex < 0) ? end : std::clamp(insertItemIndex, first, end);

    DockItem item;
    item.id = m_nextId++;
    item.kind = DockItemKind::App;
    item.name = app.name;
    item.path = app.path;
    item.args = app.args;
    item.appKey = normKey;
    item.pinned = true;
    m_items.insert(m_items.begin() + target, std::move(item));
    return true;
}

bool DockModel::PinById(uint64_t id) {
    const int idx = FindIndexById(id);
    if (idx < 0 || m_items[idx].kind != DockItemKind::App) return false;
    m_items[idx].pinned = true;
    return true;
}

bool DockModel::UnpinById(uint64_t id) {
    const int idx = FindIndexById(id);
    if (idx < 0 || m_items[idx].kind != DockItemKind::App) return false;
    m_items[idx].pinned = false;
    if (!m_items[idx].running) {
        m_items.erase(m_items.begin() + idx);
    }
    return true;
}

bool DockModel::MoveApp(int fromItemIndex, int toItemIndex) {
    if (!IsAppIndex(fromItemIndex) || !IsAppIndex(toItemIndex) || fromItemIndex == toItemIndex) {
        return false;
    }
    DockItem moved = std::move(m_items[fromItemIndex]);
    m_items.erase(m_items.begin() + fromItemIndex);
    m_items.insert(m_items.begin() + toItemIndex, std::move(moved));
    return true;
}

}  // namespace litedock

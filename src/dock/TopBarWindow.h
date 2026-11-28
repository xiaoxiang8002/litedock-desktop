#pragma once

#include "core/Config.h"
#include "dock/NotificationCenterWindow.h"
#include "dock/TopBarPopover.h"
#include "render/CompositionHost.h"
#include "render/FrostedGlass.h"
#include "render/GraphicsDevice.h"
#include "shell/NotificationMonitor.h"
#include "shell/SystemStatus.h"
#include "shell/TrayMonitor.h"
#include "ui/MacMenuWindow.h"

#include <atomic>
#include <functional>
#include <memory>
#include <mutex>
#include <string>
#include <unordered_map>
#include <vector>

namespace litedock {

struct TopBarItem {
    int id = 0;
    float left = 0.0f;
    float right = 0.0f;
    std::wstring label;
    bool isRightZone = false;
};

int ComputeTopBarHitIndex(const std::vector<TopBarItem>& items, float dipX, float dipY,
                          float barHeightDip) noexcept;

class TopBarWindow {
public:
    struct Callbacks {
        std::function<void()> onToggleAllApps;
        std::function<void()> onOpenSettings;
        std::function<void()> onToggleTaskbar;
        std::function<void(GlassTheme)> onChangeTheme;
        std::function<void()> onExit;
        std::function<void()> onIdleHint;
        std::function<void(bool)> onToggleTrayCollapsed;
        std::function<void(const std::vector<std::wstring>&)> onHiddenTrayAppsChanged;
        std::function<void(bool)> onDoNotDisturbChanged;
        std::function<void(uint64_t)> onClearedNotifWatermarkChanged;
    };

    static constexpr float kBarHeightDip = 32.0f;

    ~TopBarWindow();

    void Initialize(HINSTANCE hInst, GraphicsDevice& gfx, CompositionHost& comp, MacMenuWindow& menu, Callbacks cb);
    void Shutdown();

    void ApplyConfig(HMONITOR monitor, const DockConfig& cfg, float dpiScale);
    void RefreshWallpaperLuminance();
    void UpdateActiveApp();
    void SetFullscreenPaused(bool paused);
    void HandleDeviceLost();
    void HandleEndSession();

    float ReservedTopDip() const noexcept {
        return (m_enabled && !m_fullscreenPaused) ? kBarHeightDip : 0.0f;
    }
    HWND Hwnd() const noexcept { return m_hwnd; }

private:
    static LRESULT CALLBACK WndProc(HWND hwnd, UINT msg, WPARAM wParam, LPARAM lParam);
    LRESULT HandleMessage(UINT msg, WPARAM wParam, LPARAM lParam);

    void EnsureWindowCreated();
    void RegisterAppBar();
    void UnregisterAppBar();
    void UpdateAppBarPosition();
    void LayoutItems();
    void RebuildVisibleTrayApps();
    // Icons hidden *right now*: entries currently present in the notification area whose app key is in
    // hiddenTrayApps. The preference list also keeps keys of apps that are not running (so they stay
    // hidden when they come back), so its size is not the number of icons the user cannot see.
    size_t CountCurrentlyHiddenTrayApps() const;
    void OpenNotificationCenter();
    void Redraw();
    void HandleItemClick(const TopBarItem& item);
    int HitTestItem(float dipX, float dipY) const noexcept;
    // Audio endpoint, adapter list, WLAN scan and radio APIs: each can take hundreds of milliseconds while
    // the machine is still booting, so they run off the UI thread and arrive as a message.
    void RequestSlowStatusRefresh();
    void ConsumeAsyncStatus();

    HINSTANCE m_hInst = nullptr;
    GraphicsDevice* m_gfx = nullptr;
    CompositionHost* m_comp = nullptr;
    MacMenuWindow* m_menu = nullptr;
    Callbacks m_cb;
    TopBarPopover m_popover;
    NotificationMonitor m_notifMonitor;
    NotificationCenterWindow m_notifCenter;

    HWND m_hwnd = nullptr;
    wuc::Desktop::DesktopWindowTarget m_target{nullptr};
    wuc::ContainerVisual m_root{nullptr};
    FrostedGlassPlate m_glass;
    wuc::SpriteVisual m_contentVisual{nullptr};
    wuc::CompositionDrawingSurface m_contentSurface{nullptr};
    wuc::CompositionSurfaceBrush m_contentBrush{nullptr};
    int m_contentSurfW = 0;
    int m_contentSurfH = 0;

    HMONITOR m_monitor = nullptr;
    RECT m_monitorRect{};
    float m_dpiScale = 1.0f;
    float m_barWidthDip = 1280.0f;
    DockConfig m_cfg;
    bool m_enabled = true;
    bool m_reserveSpace = true;
    bool m_appBarRegistered = false;
    bool m_fullscreenPaused = false;
    bool m_trackingLeave = false;
    bool m_shuttingDown = false;
    bool m_trayCollapsed = false;

    std::vector<TopBarItem> m_items;
    int m_hoveredId = 0;
    int m_activeId = 0;
    int m_slowTickCount = 0;

    SystemStatusSnapshot m_status;
    ActiveAppInfo m_activeApp;
    // Shared with the query thread so a result that arrives while the bar is being torn down cannot touch
    // a dead object.
    struct AsyncStatusSlot {
        std::mutex mutex;
        std::shared_ptr<SystemStatusSnapshot> value;
    };
    std::shared_ptr<AsyncStatusSlot> m_statusSlot = std::make_shared<AsyncStatusSlot>();
    std::shared_ptr<std::atomic<bool>> m_statusQueryInFlight = std::make_shared<std::atomic<bool>>(false);
    std::vector<TrayAppIcon> m_allTrayApps;
    std::vector<TrayAppIcon> m_visibleTrayApps;
    std::unordered_map<std::wstring, std::vector<uint8_t>> m_trayIconCache;
    std::unordered_map<std::wstring, std::vector<uint8_t>> m_trayMonoCache;
};

}  // namespace litedock

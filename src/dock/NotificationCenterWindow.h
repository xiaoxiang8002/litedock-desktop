#pragma once

#include "core/Config.h"
#include "render/CompositionHost.h"
#include "render/FrostedGlass.h"
#include "render/GraphicsDevice.h"
#include "shell/NotificationMonitor.h"

#include <functional>
#include <string>
#include <unordered_map>
#include <vector>

namespace litedock {

class NotificationCenterWindow {
public:
    struct Callbacks {
        std::function<void(int64_t)> onDismiss;
        std::function<void()> onClearAll;
        std::function<void(bool)> onToggleDnd;
        std::function<void()> onCenterClosed;
    };

    ~NotificationCenterWindow();

    void Initialize(HINSTANCE hInst, GraphicsDevice& gfx, CompositionHost& comp, Callbacks cb);
    void Shutdown();

    void ShowCenter(HMONITOR monitor, const DockConfig& cfg, float dpiScale,
                    const std::vector<WindowsNotification>& items, bool dndEnabled);
    void UpdateNotifications(const std::vector<WindowsNotification>& items, bool dndEnabled);
    void HideCenter();

    void ShowBanners(const std::vector<WindowsNotification>& fresh, HMONITOR monitor, const DockConfig& cfg,
                     float dpiScale);
    void HideBanners();
    void HideAll();

    void ApplyTheme(const DockConfig& cfg, float dpiScale);
    void HandleDeviceLost(const DockConfig& cfg, float dpiScale);

    bool IsCenterVisible() const noexcept { return m_centerVisible; }
    HWND CenterHwnd() const noexcept { return m_centerHwnd; }

private:
    struct HitRegion {
        int id = 0;
        D2D1_RECT_F rect{};
        int index = -1;
    };

    struct ActiveBanner {
        WindowsNotification notif;
        ULONGLONG expireTick = 0;
    };

    static LRESULT CALLBACK CenterWndProc(HWND hwnd, UINT msg, WPARAM wParam, LPARAM lParam);
    static LRESULT CALLBACK BannerWndProc(HWND hwnd, UINT msg, WPARAM wParam, LPARAM lParam);
    LRESULT HandleCenterMessage(UINT msg, WPARAM wParam, LPARAM lParam);
    LRESULT HandleBannerMessage(UINT msg, WPARAM wParam, LPARAM lParam);

    void EnsureCenterCreated();
    void EnsureBannerCreated();
    void ComputeCenterDimensions();
    void PositionCenterWindow();
    void RedrawCenter();
    void PositionBannerWindow();
    void RedrawBanners();
    const HitRegion* HitTest(const std::vector<HitRegion>& regs, float x, float y) const noexcept;
    void DrawAppBadge(ID2D1DeviceContext* ctx, IDWriteFactory* dw, const WindowsNotification& n,
                      float xDip, float yDip, float sizeDip, bool dark);

    HINSTANCE m_hInst = nullptr;
    GraphicsDevice* m_gfx = nullptr;
    CompositionHost* m_comp = nullptr;
    Callbacks m_cb;

    HMONITOR m_monitor = nullptr;
    DockConfig m_cfg;
    float m_dpiScale = 1.0f;
    bool m_dndEnabled = false;
    bool m_shuttingDown = false;

    // Center window
    HWND m_centerHwnd = nullptr;
    wuc::Desktop::DesktopWindowTarget m_centerTarget{nullptr};
    wuc::ContainerVisual m_centerRoot{nullptr};
    FrostedGlassPlate m_centerGlass;
    wuc::SpriteVisual m_centerContent{nullptr};
    wuc::CompositionDrawingSurface m_centerSurface{nullptr};
    wuc::CompositionSurfaceBrush m_centerBrush{nullptr};
    int m_centerSurfW = 0;
    int m_centerSurfH = 0;

    bool m_centerVisible = false;
    bool m_centerTrackingLeave = false;
    ULONGLONG m_centerOpenedTick = 0;
    float m_centerW = 348.0f;
    float m_centerH = 260.0f;
    int m_scrollIdx = 0;
    int m_maxVisibleCards = 4;
    int m_centerHoveredId = 0;
    int m_centerHoveredIdx = -1;
    std::vector<WindowsNotification> m_items;
    std::vector<HitRegion> m_centerRegions;

    // Floating toast banners window
    HWND m_bannerHwnd = nullptr;
    wuc::Desktop::DesktopWindowTarget m_bannerTarget{nullptr};
    wuc::ContainerVisual m_bannerRoot{nullptr};
    FrostedGlassPlate m_bannerGlass;
    wuc::SpriteVisual m_bannerContent{nullptr};
    wuc::CompositionDrawingSurface m_bannerSurface{nullptr};
    wuc::CompositionSurfaceBrush m_bannerBrush{nullptr};
    int m_bannerSurfW = 0;
    int m_bannerSurfH = 0;

    bool m_bannerVisible = false;
    bool m_bannerTrackingLeave = false;
    bool m_bannerHoverPause = false;
    float m_bannerW = 336.0f;
    float m_bannerH = 84.0f;
    int m_bannerHoveredId = 0;
    int m_bannerHoveredIdx = -1;
    std::vector<ActiveBanner> m_banners;
    std::vector<HitRegion> m_bannerRegions;

    std::unordered_map<std::wstring, std::vector<uint8_t>> m_exeIconCache;

    static constexpr float kShadowPad = 14.0f;
    static constexpr float kTopBarHeightDip = 32.0f;
};

}  // namespace litedock

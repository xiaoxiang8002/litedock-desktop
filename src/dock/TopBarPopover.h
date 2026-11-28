#pragma once

#include "core/Config.h"
#include "render/CompositionHost.h"
#include "render/FrostedGlass.h"
#include "render/GraphicsDevice.h"
#include "shell/SystemStatus.h"
#include "shell/TrayMonitor.h"

#include <functional>
#include <string>
#include <unordered_map>
#include <vector>

namespace litedock {

enum class PopoverKind {
    None = 0,
    Volume = 1,
    Wifi = 2,
    Bluetooth = 3,
    Battery = 4,
    ControlCenter = 5,
    Calendar = 6,
    TrayOverflow = 7,
};

struct PopoverRegion {
    int id = 0;
    D2D1_RECT_F rect{};  // in panel DIP coordinates
    int dataIndex = -1;
};

class TopBarPopover {
public:
    struct Callbacks {
        std::function<void()> onStatusChanged;
        std::function<void(GlassTheme)> onChangeTheme;
        std::function<void()> onToggleTaskbar;
        std::function<void()> onOpenNotifications;
        std::function<void(const std::wstring&)> onToggleHideTrayApp;
        std::function<void()> onClosed;
        std::function<void(PopoverKind)> onSwitchPopover;
    };

    ~TopBarPopover();

    void Initialize(HINSTANCE hInst, GraphicsDevice& gfx, CompositionHost& comp, Callbacks cb);
    void Show(PopoverKind kind, HMONITOR monitor, POINT anchorRightTopPx, const DockConfig& cfg, float dpiScale);
    void Hide();
    void ApplyTheme(const DockConfig& cfg, float dpiScale);

    bool IsVisible() const noexcept { return m_visible; }
    PopoverKind ActiveKind() const noexcept { return m_kind; }
    HWND Hwnd() const noexcept { return m_hwnd; }

private:
    static LRESULT CALLBACK WndProc(HWND hwnd, UINT msg, WPARAM wParam, LPARAM lParam);
    LRESULT HandleMessage(UINT msg, WPARAM wParam, LPARAM lParam);

    void EnsureWindowCreated();
    void RefreshData(bool triggerWifiScan = false);
    void ComputeDimensions();
    void ResizeAndPositionWindow();
    void Redraw();
    void HandleRegionClick(const PopoverRegion& reg, float panelDipX);
    void HandleSliderDrag(float panelDipX);
    const PopoverRegion* HitTestRegion(float panelDipX, float panelDipY) const noexcept;

    HINSTANCE m_hInst = nullptr;
    GraphicsDevice* m_gfx = nullptr;
    CompositionHost* m_comp = nullptr;
    Callbacks m_cb;

    HWND m_hwnd = nullptr;
    wuc::Desktop::DesktopWindowTarget m_target{nullptr};
    wuc::ContainerVisual m_root{nullptr};
    FrostedGlassPlate m_glass;
    wuc::SpriteVisual m_contentVisual{nullptr};
    wuc::CompositionDrawingSurface m_contentSurface{nullptr};
    wuc::CompositionSurfaceBrush m_contentBrush{nullptr};
    int m_contentSurfW = 0;
    int m_contentSurfH = 0;

    PopoverKind m_kind = PopoverKind::None;
    HMONITOR m_monitor = nullptr;
    POINT m_anchorRightTopPx{};
    DockConfig m_cfg;
    float m_dpiScale = 1.0f;
    float m_panelW = 300.0f;
    float m_panelH = 220.0f;

    bool m_visible = false;
    bool m_inSubDialog = false;
    bool m_trackingLeave = false;
    ULONGLONG m_openedTick = 0;

    int m_hoveredId = 0;
    int m_hoveredDataIdx = -1;
    int m_draggingSlider = 0;  // 0 = none, 1 = volume, 2 = brightness
    ULONGLONG m_lastDdcWriteTick = 0;

    // Live per-kind state
    float m_volume = 0.5f;
    bool m_muted = false;
    bool m_audioAvailable = false;
    std::vector<AudioDeviceInfo> m_audioDevices;
    WifiStatusInfo m_wifi;
    int m_wifiScroll = 0;
    std::wstring m_statusHint;
    BluetoothStatusInfo m_bt;
    BrightnessInfo m_brightness;
    PowerPlanInfo m_powerPlan;
    HotspotStatusInfo m_hotspot;
    bool m_keepAwake = false;
    bool m_desktopIconsVisible = true;
    bool m_hotspotBusy = false;
    bool m_hotspotPendingTarget = false;
    int m_batteryPercent = 100;
    bool m_batteryCharging = false;
    int m_batteryLifeSec = -1;
    std::vector<TrayAppIcon> m_trayApps;
    std::unordered_map<std::wstring, std::vector<uint8_t>> m_trayIcons;
    std::unordered_map<std::wstring, std::vector<uint8_t>> m_trayMonoIcons;

    int m_calYear = 2026;
    int m_calMonth = 11;

    D2D1_RECT_F m_volSliderRect{};
    D2D1_RECT_F m_brightSliderRect{};
    std::vector<PopoverRegion> m_regions;

    static constexpr float kShadowPad = 14.0f;
};

}  // namespace litedock

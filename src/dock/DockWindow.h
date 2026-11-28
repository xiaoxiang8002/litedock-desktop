#pragma once

#include "core/Config.h"
#include "core/Spring.h"
#include "dock/AllAppsWindow.h"
#include "dock/DockLayout.h"
#include "dock/DockModel.h"
#include "dock/SettingsDialog.h"
#include "dock/TopBarWindow.h"
#include "render/CompositionHost.h"
#include "render/FrostedGlass.h"
#include "render/GraphicsDevice.h"
#include "shell/DropTarget.h"
#include "shell/IconLoader.h"
#include "shell/TaskbarManager.h"
#include "shell/WindowTracker.h"
#include "ui/MacMenuWindow.h"

#include <memory>
#include <unordered_map>
#include <vector>

namespace litedock {

class DockWindow {
public:
    ~DockWindow();

    bool Initialize(HINSTANCE hInst, bool keepTaskbarFlag);
    void Shutdown();

    bool IsAnimating() const noexcept;
    void StepAnimation(float dt);
    void OnAnimationSettled();

    // Benchmark hook: opens the all-apps grid `delayMs` after start-up so the first-open cost can be
    // measured without a mouse click. No-op when delayMs is 0.
    void ScheduleTestAllApps(UINT delayMs);

private:
    struct VisualSlot {
        uint64_t itemId = 0;
        wuc::ContainerVisual container{nullptr};
        wuc::SpriteVisual icon{nullptr};
        wuc::SpriteVisual dot{nullptr};
        wuc::SpriteVisual sep{nullptr};
        std::wstring boundIconKey;
        bool boundRecycleFull = false;
        // The icon was requested from the background loader; the key stays latched so the shell is not
        // asked again on every frame, and is released when the loader reports the pixels are ready.
        bool iconMissing = false;
    };

    static LRESULT CALLBACK VisualWndProc(HWND hwnd, UINT msg, WPARAM wParam, LPARAM lParam);
    static LRESULT CALLBACK InputWndProc(HWND hwnd, UINT msg, WPARAM wParam, LPARAM lParam);
    LRESULT HandleInputMessage(UINT msg, WPARAM wParam, LPARAM lParam);

    void UpdateMonitorMetrics();
    void RefreshWindowList();
    void SyncVisualSlots();
    // Re-maps the existing slot visuals onto the new model order without touching the composition tree:
    // RemoveAll + re-insert on every reorder made the whole row flash while dragging.
    void PermuteVisualSlots();
    // Brings the lifted icon in front of its neighbours (they overlap once magnified).
    void RaiseDraggedVisual();
    // Single source of truth for the layout inputs: the per-frame layout and the drag re-targeting have to
    // agree on geometry, otherwise the drop slot is computed against a different row than the drawn one.
    DockLayoutInput BuildLayoutInput() const;
    void UpdateLayoutAndVisuals();
    void UpdateTooltip(int hoveredIndex, const DockLayoutResult& layout);
    void HandleItemClick(int index);
    void ShowItemContextMenu(int index, POINT screenPt);
    void ToggleAllApps();
    void OpenSettings();
    void ApplyConfigChange(const DockConfig& nextCfg, bool persist = true);
    void ToggleSystemTaskbar();
    void CreateSharedSurfaces();
    bool ShouldHideDock() const noexcept;
    void UpdateDockAutoHideState();
    void SyncFullscreenTimer();
    void RequestFrame() noexcept;
    void ScheduleIdleTrim();
    void PerformIdleTrim();
    // Rebuilds the rendering stack after a lost device. Called from the frame loop and from the idle
    // timer: a device reset while nothing animates would otherwise leave the dock blank until the next
    // animation happened to run.
    bool RecoverDeviceIfLost();
    // Wallpaper luminance decides light/dark for GlassTheme::Auto. Decoding a 4K wallpaper on the UI
    // thread was one of the boot-time stalls; the last result is cached and re-sampled off-thread.
    void RefreshWallpaperLuminanceAsync();

    HINSTANCE m_hInst = nullptr;
    HWND m_visualHwnd = nullptr;
    HWND m_inputHwnd = nullptr;
    HMONITOR m_monitor = nullptr;
    UINT m_dpi = 96;
    float m_dpiScale = 1.0f;
    float m_canvasWidthDip = 1280.0f;
    float m_canvasHeightDip = 200.0f;
    int m_originXPx = 0;
    int m_originYPx = 0;

    std::wstring m_configPath;
    DockConfig m_config;
    DockModel m_model;
    DockLayoutResult m_lastLayout;

    GraphicsDevice m_gfx;
    CompositionHost m_comp;
    FrostedGlassPlate m_glass;
    IconLoader m_icons;
    WindowTracker m_tracker;
    TaskbarManager m_taskbar;
    MacMenuWindow m_menu;
    TopBarWindow m_topBar;
    AllAppsWindow m_allApps;
    SettingsDialog m_settingsDlg;
    DockDropTarget* m_dropTarget = nullptr;

    wuc::ContainerVisual m_itemsLayer{nullptr};
    wuc::ContainerVisual m_tooltipRoot{nullptr};
    wuc::SpriteVisual m_tooltipBg{nullptr};
    wuc::CompositionDrawingSurface m_tooltipSurface{nullptr};
    wuc::CompositionDrawingSurface m_dotSurface{nullptr};
    wuc::CompositionDrawingSurface m_dotActiveSurface{nullptr};
    wuc::CompositionDrawingSurface m_dotMinimizedSurface{nullptr};
    wuc::CompositionDrawingSurface m_sepSurface{nullptr};

    std::vector<VisualSlot> m_slots;
    std::unordered_map<uint64_t, LaunchBounce> m_bounces;

    // Hover & Drag state
    bool m_hoverActive = false;
    bool m_trackingLeave = false;
    float m_hoverX = 0.0f;
    SpringValue m_hoverStrength{0.0f, 0.0f, 0.0f, 420.0f, 28.0f};
    int m_hoveredIndex = -1;
    std::wstring m_tooltipText;
    float m_tooltipAlpha = 0.0f;
    bool m_animDirty = true;

    bool m_mouseDown = false;
    bool m_dragging = false;
    int m_pressIndex = -1;
    POINT m_pressScreenPt{};
    float m_dragOffsetX = 0.0f;
    float m_dragOffsetY = 0.0f;
    int m_dropGapSlot = -1;
    bool m_tearOffNotice = false;
    // Set when the dragged icon was moved to the front; the z-order is restored (model order) once the
    // gesture ends, so hovering after a drag still paints the magnified icon of the hovered slot on top.
    bool m_zReordered = false;

    UINT m_shellHookMsg = 0;
    UINT m_taskbarCreatedMsg = 0;
    RECT m_lastInputRect{};
    bool m_fgFullscreenOrMax = false;
    bool m_dockEdgeRevealed = false;
    bool m_inContextMenu = false;
    SpringValue m_dockHideProgress{0.0f, 0.0f, 0.0f, 320.0f, 26.0f};
    bool m_shuttingDown = false;
    // Retries used while explorer has not created Shell_TrayWnd yet (logon task can beat the shell).
    int m_taskbarHideTries = 0;
};

}  // namespace litedock

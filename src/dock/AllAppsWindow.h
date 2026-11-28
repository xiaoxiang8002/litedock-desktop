#pragma once

#include "core/Config.h"
#include "core/Spring.h"
#include "render/CompositionHost.h"
#include "render/FrostedGlass.h"
#include "shell/AppCatalog.h"
#include "shell/IconLoader.h"
#include "shell/PowerActions.h"
#include "ui/MacMenuWindow.h"

#include <array>
#include <atomic>
#include <functional>
#include <mutex>
#include <string>
#include <thread>
#include <unordered_map>
#include <unordered_set>
#include <vector>

namespace litedock {

class AllAppsWindow {
public:
    struct Callbacks {
        std::function<void(const InstalledApp&)> onPinApp;
        std::function<void(const InstalledApp&)> onHideApp;
        std::function<void(const InstalledApp&)> onUnhideApp;
        std::function<void()> onRestoreAllHidden;
        std::function<void()> onRequestFrame;
        std::function<void()> onHidden;
    };

    ~AllAppsWindow();

    void Initialize(HINSTANCE hInst, GraphicsDevice& gfx, CompositionHost& comp, IconLoader& icons,
                    MacMenuWindow& menu, Callbacks cb);
    void PrewarmAsync(HMONITOR monitor, const DockConfig& cfg, float dpiScale, float dockReserveDip);
    void Shutdown();
    void Toggle(HMONITOR monitor, const DockConfig& cfg, float dpiScale, float dockReserveDip);
    void Hide();
    void ApplyTheme(const DockConfig& cfg, float dpiScale);
    void HandleDeviceLost();
    bool SyncHiddenApps(const std::vector<std::wstring>& hiddenApps);
    // Called after an app was installed or uninstalled: drops the snapshot and rebuilds it in the
    // background, so the next open shows the change without paying the enumeration on the UI thread.
    void InvalidateCatalog();

    bool IsVisible() const noexcept { return m_visible; }
    bool IsAnimating() const noexcept;
    void StepAnimation(float dt);
    HWND Hwnd() const noexcept { return m_hwnd; }

private:
    struct TileSlot {
        wuc::ContainerVisual root{nullptr};
        wuc::SpriteVisual icon{nullptr};
        wuc::SpriteVisual label{nullptr};

        float restCenterX = 0.0f;  // relative to panel inner DIP
        float restCenterY = 0.0f;
        float baseIconDip = 52.0f;
        float cellLeft = 0.0f;
        float cellTop = 0.0f;
        float cellW = 100.0f;
        float cellH = 100.0f;

        float curScale = 1.0f;
        float curShiftX = 0.0f;
        float curShiftY = 0.0f;
        bool active = false;
        std::wstring boundAppKey;
    };

    struct LabelCacheEntry {
        wuc::CompositionDrawingSurface surface{nullptr};
        wuc::CompositionSurfaceBrush brush{nullptr};
    };

    static LRESULT CALLBACK WndProc(HWND hwnd, UINT msg, WPARAM wParam, LPARAM lParam);
    LRESULT HandleMessage(UINT msg, WPARAM wParam, LPARAM lParam);

    void EnsureWindowCreated();
    void BuildVisualTree();
    void AdoptPrewarmedCatalogIfReady();
    void FilterAndResetPage();
    void RebuildPageVisuals();
    void ApplyTileTransforms();
    void ApplyPageLayerTransform();
    void SwitchPage(int nextPage, int slideDir);
    void HandlePageWheel(int delta, bool horizontal);
    void InvalidateCachedVisuals();
    void RedrawChrome();
    void RedrawPageDots();
    void RedrawIndexBar();
    void UpdateHoverVisuals();
    void LaunchTile(int tileIdx);
    void ShowTileContextMenu(int tileIdx, POINT screenPt);
    void ShowPowerMenu();
    void UpdateImePosition();
    void ActivateAndFocus();
    void RefreshAllViews();
    void GetSearchBoxRect(float& x, float& y, float& w, float& h) const noexcept;
    void GetCategoryPillMetrics(float& startX, float& pillW) const noexcept;
    float EffectiveGlassOpacity() const noexcept;

    int HitTestTile(float panelDipX, float panelDipY) const noexcept;
    int HitTestCategoryPill(float panelDipX, float panelDipY) const noexcept;
    bool HitTestSearchBox(float panelDipX, float panelDipY) const noexcept;
    bool HitTestSearchClear(float panelDipX, float panelDipY) const noexcept;
    bool HitTestRestoreAllBtn(float panelDipX, float panelDipY) const noexcept;
    bool HitTestBackBtn(float panelDipX, float panelDipY) const noexcept;
    bool HitTestCloseBtn(float panelDipX, float panelDipY) const noexcept;
    int HitTestFooterBtn(float panelDipX, float panelDipY) const noexcept;
    bool HitTestPowerBtn(float panelDipX, float panelDipY) const noexcept;
    float PowerBtnCenterX() const noexcept;
    float PowerBtnCenterY() const noexcept;
    int HitTestPageArrow(float panelDipX, float panelDipY) const noexcept;
    int HitTestIndexRail(float panelDipX, float panelDipY) const noexcept;
    static wchar_t IndexSlotToChar(int slot) noexcept;

    HINSTANCE m_hInst = nullptr;
    GraphicsDevice* m_gfx = nullptr;
    CompositionHost* m_comp = nullptr;
    IconLoader* m_icons = nullptr;
    MacMenuWindow* m_menu = nullptr;
    Callbacks m_cb;

    HWND m_hwnd = nullptr;
    wuc::Desktop::DesktopWindowTarget m_target{nullptr};
    wuc::ContainerVisual m_root{nullptr};
    FrostedGlassPlate m_glass;
    wuc::SpriteVisual m_chromeVisual{nullptr};
    wuc::CompositionDrawingSurface m_chromeSurface{nullptr};
    wuc::CompositionSurfaceBrush m_chromeBrush{nullptr};
    int m_chromeSurfW = 0;
    int m_chromeSurfH = 0;
    wuc::SpriteVisual m_indexBarVisual{nullptr};
    wuc::CompositionDrawingSurface m_indexBarSurface{nullptr};
    wuc::CompositionSurfaceBrush m_indexBarBrush{nullptr};
    int m_indexBarSurfW = 0;
    int m_indexBarSurfH = 0;
    wuc::SpriteVisual m_pageDotsVisual{nullptr};
    wuc::CompositionDrawingSurface m_pageDotsSurface{nullptr};
    wuc::CompositionSurfaceBrush m_pageDotsBrush{nullptr};
    int m_pageDotsSurfW = 0;
    int m_pageDotsSurfH = 0;
    wuc::ContainerVisual m_tilesClip{nullptr};
    wuc::ContainerVisual m_tilesLayer{nullptr};
    wuc::SpriteVisual m_hoverHighlight{nullptr};
    wuc::CompositionDrawingSurface m_hoverSurface{nullptr};
    wuc::CompositionSurfaceBrush m_hoverBrush{nullptr};
    int m_hoverSurfW = 0;
    int m_hoverSurfH = 0;
    bool m_hoverDark = true;
    int m_topTileIdx = -1;
    std::vector<TileSlot> m_tiles;
    std::unordered_map<std::wstring, LabelCacheEntry> m_labelCache;
    int m_labelCacheW = 0;
    int m_labelCacheH = 0;
    bool m_labelCacheDark = true;

    bool m_visible = false;
    bool m_catalogLoaded = false;
    // The grid was opened before the prewarm snapshot landed: tiles stay empty until kTimerCatalogRetry
    // sees m_prewarmCatalogReady and adopts it.
    bool m_catalogPending = false;
    int m_catalogRetries = 0;
    bool m_inPopupMenu = false;
    ULONGLONG m_openedTick = 0;
    ULONGLONG m_lastHideTick = 0;

    std::vector<InstalledApp> m_allApps;
    std::vector<const InstalledApp*> m_filtered;
    std::unordered_set<std::wstring> m_hiddenKeys;

    std::wstring m_query;
    std::wstring m_imeComp;
    bool m_hasFocus = false;
    bool m_caretVisible = true;
    bool m_hoveredSearch = false;
    bool m_hoveredSearchClear = false;
    bool m_hoveredRestoreAll = false;
    AppCategory m_category = AppCategory::All;
    bool m_viewingHidden = false;
    wchar_t m_selectedInitial = 0;  // 0 = all, 'A'..'Z', or '#'
    int m_hoveredIndexSlot = -1;
    std::vector<wchar_t> m_visibleInitials;
    bool m_indexHoverActive = false;
    float m_indexHoverDipX = 0.0f;
    SpringValue m_indexHoverStrength{0.0f, 0.0f, 0.0f, 440.0f, 28.0f};
    std::vector<float> m_indexSlotScales;
    std::vector<float> m_indexSlotLifts;
    bool m_indexAnimMoving = false;
    int m_hoveredCat = -1;
    int m_page = 0;
    int m_totalPages = 1;
    int m_hoveredTile = -1;
    bool m_hoveredClose = false;
    bool m_hoveredBack = false;
    bool m_hoveredPower = false;
    int m_hoveredFooter = -1;

    const InstalledApp* m_openFolder = nullptr;
    int m_savedFolderPage = 0;

    // 2D Fisheye animation state
    bool m_gridHoverActive = false;
    float m_hoverDipX = 0.0f;
    float m_hoverDipY = 0.0f;
    SpringValue m_gridHoverStrength{0.0f, 0.0f, 0.0f, 420.0f, 28.0f};
    bool m_tileAnimMoving = false;
    bool m_magnifyEnabled = true;

    float m_dpiScale = 1.0f;
    float m_panelW = 760.0f;
    float m_panelH = 520.0f;
    float m_lastPanelW = 0.0f;
    float m_lastPanelH = 0.0f;
    GlassTheme m_theme = GlassTheme::Auto;
    float m_opacity = 0.62f;
    float m_allAppsTransparency = 0.25f;
    bool m_useMacIcons = true;

    bool m_glassApplied = false;
    GlassTheme m_glassAppliedTheme = GlassTheme::Auto;
    float m_glassAppliedAlpha = -1.0f;
    float m_glassAppliedDpi = 0.0f;
    bool m_pageVisualsValid = false;

    float m_pageSlideOffsetX = 0.0f;
    float m_pageSlideAlpha = 1.0f;
    bool m_pageSlideMoving = false;
    int m_wheelAccum = 0;
    ULONGLONG m_lastWheelTick = 0;
    ULONGLONG m_lastWheelFlipTick = 0;
    bool m_gridMouseDown = false;
    bool m_pageDragging = false;
    float m_dragStartDipX = 0.0f;
    float m_dragStartDipY = 0.0f;

    std::atomic<bool> m_stopPrewarm{false};
    std::atomic<bool> m_prewarmCatalogReady{false};
    // Set once the prewarm enumeration has finished (successfully or not), so Toggle can tell an
    // in-flight enumeration from a finished one whose snapshot was invalidated.
    std::atomic<bool> m_prewarmDone{false};
    std::mutex m_prewarmMutex;
    std::vector<InstalledApp> m_prewarmedApps;
    std::thread m_prewarmThread;
    std::thread m_catalogRefreshThread;

    void RefreshCatalogAsync();

    static constexpr float kShadowPad = 16.0f;
    static constexpr int kCols = 6;
    static constexpr int kRows = 4;
    static constexpr int kPerPage = kCols * kRows;
};

}  // namespace litedock

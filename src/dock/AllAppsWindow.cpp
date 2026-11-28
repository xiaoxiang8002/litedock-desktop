#include "pch.h"

#include "core/Log.h"
#include "dock/AllAppsWindow.h"
#include "render/MacIcons.h"
#include "shell/AppLauncher.h"

#include <filesystem>
#include <imm.h>

namespace litedock {

namespace {

constexpr wchar_t kAllAppsClass[] = L"LiteDockAllAppsWindow";

constexpr float kSearchY = 18.0f;
constexpr float kSearchH = 36.0f;
constexpr float kCatY = 62.0f;
constexpr float kCatH = 28.0f;
constexpr float kCatW = 64.0f;
constexpr float kCatGap = 7.0f;
constexpr int kCatCount = 8;
constexpr int kCatHiddenIdx = 7;
constexpr float kCloseW = 38.0f;
constexpr float kCloseH = 30.0f;

constexpr float kGridTop = 100.0f;
constexpr float kGridPadX = 28.0f;
constexpr float kIndexBarH = 26.0f;
constexpr float kIndexCanvasH = 54.0f;
constexpr float kIndexBarPadX = 24.0f;
constexpr float kIndexBarBottomGap = 8.0f;
constexpr float kIndexFisheyeMaxScale = 1.78f;
constexpr float kIndexFisheyeSigma = 42.0f;
constexpr float kIndexFisheyeMaxLift = 10.5f;
constexpr int kIndexSlotCount = 28;  // 0='全', 1..26='A'..'Z', 27='#'
constexpr float kFooterH = 52.0f;
constexpr float kPowerBtnD = 35.0f;

constexpr float kFisheyeMaxScale = 1.42f;
constexpr float kFisheyeSigma = 115.0f;

constexpr UINT_PTR kTimerCaretBlink = 1;
constexpr UINT_PTR kTimerCatalogRetry = 2;

// Posted by the prewarm thread once a newer catalog snapshot is available while the grid is open.
constexpr UINT WM_LITEDOCK_CATALOG_UPDATED = WM_APP + 71;
// Deferred foreground activation, so a blocking SetForegroundWindow never delays the first paint.
constexpr UINT WM_LITEDOCK_ACTIVATE_LATER = WM_APP + 72;

constexpr int kCmdTileOpen = 2001;
constexpr int kCmdTilePin = 2002;
constexpr int kCmdTileHide = 2003;
constexpr int kCmdTileUninstall = 2004;
constexpr int kCmdTileOpenPrimary = 2005;
constexpr int kCmdTileUnhide = 2006;
constexpr int kCmdTileUnhideAll = 2007;
constexpr int kCmdTileOpenLocation = 2008;

constexpr int kCmdPowerSleep = 2101;
constexpr int kCmdPowerLock = 2102;
constexpr int kCmdPowerRestart = 2103;
constexpr int kCmdPowerShutdown = 2104;

}  // namespace

AllAppsWindow::~AllAppsWindow() {
    Shutdown();
}

void AllAppsWindow::Shutdown() {
    m_stopPrewarm.store(true);
    if (m_prewarmThread.joinable()) {
        m_prewarmThread.join();
    }
    if (m_catalogRefreshThread.joinable()) {
        m_catalogRefreshThread.join();
    }
    Hide();
    InvalidateCachedVisuals();
    if (m_hwnd && IsWindow(m_hwnd)) {
        DestroyWindow(m_hwnd);
    }
    m_hwnd = nullptr;
}

void AllAppsWindow::Initialize(HINSTANCE hInst, GraphicsDevice& gfx, CompositionHost& comp, IconLoader& icons,
                               MacMenuWindow& menu, Callbacks cb) {
    m_hInst = hInst;
    m_gfx = &gfx;
    m_comp = &comp;
    m_icons = &icons;
    m_menu = &menu;
    m_cb = std::move(cb);
}

bool AllAppsWindow::SyncHiddenApps(const std::vector<std::wstring>& hiddenApps) {
    std::unordered_set<std::wstring> next;
    next.reserve(hiddenApps.size());
    for (const auto& k : hiddenApps) {
        if (!k.empty()) next.insert(NormalizeKey(k));
    }
    if (next == m_hiddenKeys) return false;
    m_hiddenKeys = std::move(next);
    m_pageVisualsValid = false;
    return true;
}

float AllAppsWindow::EffectiveGlassOpacity() const noexcept {
    return m_opacity;
}

void AllAppsWindow::EnsureWindowCreated() {
    if (m_hwnd && IsWindow(m_hwnd)) return;

    WNDCLASSEXW wc{};
    wc.cbSize = sizeof(wc);
    wc.hInstance = m_hInst;
    wc.hCursor = LoadCursorW(nullptr, IDC_ARROW);
    wc.lpfnWndProc = &AllAppsWindow::WndProc;
    wc.lpszClassName = kAllAppsClass;
    RegisterClassExW(&wc);

    m_hwnd = CreateWindowExW(
        WS_EX_NOREDIRECTIONBITMAP | WS_EX_TOOLWINDOW | WS_EX_TOPMOST,
        kAllAppsClass, L"全部应用", WS_POPUP,
        0, 0, 792, 552, nullptr, nullptr, m_hInst, this);

    if (m_hwnd && m_comp) {
        m_target = m_comp->CreateWindowTarget(m_hwnd, true);
        if (m_target) {
            BuildVisualTree();
        }
    }
}

void AllAppsWindow::BuildVisualTree() {
    if (!m_target || !m_comp) return;
    try {
        const auto& c = m_comp->GetCompositor();
        if (!c) return;

        m_root = c.CreateContainerVisual();
        m_root.RelativeSizeAdjustment({1.0f, 1.0f});
        m_target.Root(m_root);

        // Pure alpha transparency for All Apps overlay panel (independent from Dock glass opacity)
        m_glass.Initialize(*m_comp, 9.0f, GlassSurfaceKind::Panel);
        m_glass.ApplyThemeDirectAlpha(m_theme, 1.0f - m_allAppsTransparency, m_dpiScale);

        m_chromeVisual = c.CreateSpriteVisual();
        m_hoverHighlight = c.CreateSpriteVisual();
        m_hoverHighlight.IsVisible(false);

        m_tilesClip = c.CreateContainerVisual();
        m_tilesClip.Clip(c.CreateInsetClip(0.0f, 0.0f, 0.0f, 0.0f));
        m_tilesLayer = c.CreateContainerVisual();
        m_tilesClip.Children().InsertAtTop(m_tilesLayer);

        m_pageDotsVisual = c.CreateSpriteVisual();
        m_pageDotsVisual.IsVisible(false);

        m_indexBarVisual = c.CreateSpriteVisual();
        m_indexBarVisual.IsVisible(false);

        m_root.Children().InsertAtTop(m_glass.Visual());
        m_root.Children().InsertAtTop(m_chromeVisual);
        m_root.Children().InsertAtTop(m_hoverHighlight);
        m_root.Children().InsertAtTop(m_tilesClip);
        m_root.Children().InsertAtTop(m_pageDotsVisual);
        m_root.Children().InsertAtTop(m_indexBarVisual);

        m_tiles.clear();
        m_tiles.resize(kPerPage);
        for (int i = 0; i < kPerPage; ++i) {
            auto& t = m_tiles[i];
            t.root = c.CreateContainerVisual();
            t.icon = c.CreateSpriteVisual();
            t.label = c.CreateSpriteVisual();
            t.root.Children().InsertAtTop(t.icon);
            t.root.Children().InsertAtTop(t.label);
            t.root.IsVisible(false);
            m_tilesLayer.Children().InsertAtTop(t.root);
        }
    } catch (const winrt::hresult_error& e) {
        LD_LOG(L"AllAppsWindow::BuildVisualTree failed: 0x%08X", static_cast<unsigned>(e.code().value));
        m_tiles.clear();
    }
}

void AllAppsWindow::AdoptPrewarmedCatalogIfReady() {
    if (m_catalogLoaded || !m_prewarmCatalogReady.load()) return;
    std::lock_guard<std::mutex> lock(m_prewarmMutex);
    if (!m_prewarmedApps.empty() || m_prewarmCatalogReady.load()) {
        m_allApps = m_prewarmedApps;
        m_catalogLoaded = true;
    }
}

void AllAppsWindow::InvalidateCatalog() {
    m_catalogLoaded = false;
    m_pageVisualsValid = false;
    // The prewarmed snapshot was captured earlier; adopting it again would put the entry that just
    // changed (e.g. a freshly uninstalled app) straight back on screen.
    m_prewarmCatalogReady.store(false);
    {
        std::lock_guard<std::mutex> lock(m_prewarmMutex);
        m_prewarmedApps.clear();
    }
    RefreshCatalogAsync();
}

void AllAppsWindow::RefreshCatalogAsync() {
    if (m_catalogRefreshThread.joinable()) m_catalogRefreshThread.join();
    m_catalogRefreshThread = std::thread([this]() {
        CoInitializeEx(nullptr, COINIT_APARTMENTTHREADED);
        // The caller (uninstall) is still tearing the app down when this starts.
        Sleep(1500);
        auto apps = EnumerateInstalledApps();
        if (!apps.empty()) {
            SaveCachedInstalledApps(apps);
            {
                std::lock_guard<std::mutex> lock(m_prewarmMutex);
                m_prewarmedApps = apps;
            }
            m_prewarmCatalogReady.store(true);
            m_prewarmDone.store(true);
            if (m_hwnd && IsWindow(m_hwnd)) {
                PostMessageW(m_hwnd, WM_LITEDOCK_CATALOG_UPDATED, 0, 0);
            }
        }
        CoUninitialize();
    });
}

void AllAppsWindow::PrewarmAsync(HMONITOR monitor, const DockConfig& cfg, float dpiScale, float dockReserveDip) {
    if (m_catalogLoaded || m_prewarmThread.joinable()) return;

    const float scale = std::max(1.0f, dpiScale);
    HMONITOR mon = monitor ? monitor : MonitorFromPoint(POINT{0, 0}, MONITOR_DEFAULTTOPRIMARY);
    MONITORINFO mi{sizeof(mi)};
    float monW = 1280.0f;
    float monH = 800.0f;
    if (GetMonitorInfoW(mon, &mi)) {
        monW = static_cast<float>(mi.rcWork.right - mi.rcWork.left) / scale;
        monH = static_cast<float>(mi.rcWork.bottom - mi.rcWork.top) / scale;
    }
    const float panelW = std::max(360.0f, std::min(780.0f, monW - 64.0f));
    const float panelH = std::max(320.0f, std::min(572.0f, monH - dockReserveDip - 24.0f));
    const float indexBarTopDip = panelH - kFooterH - kIndexBarBottomGap - kIndexBarH;
    const float gridW = std::max(100.0f, panelW - kGridPadX * 2.0f);
    const float gridH = std::max(100.0f, indexBarTopDip - 22.0f - kGridTop);
    const float cellW = gridW / static_cast<float>(kCols);
    const float cellH = gridH / static_cast<float>(kRows);
    const float iconDip = std::max(28.0f, std::min(50.0f, std::min(cellW, cellH) * 0.54f));
    const int iconPx = std::clamp(static_cast<int>(std::round(iconDip * kFisheyeMaxScale * scale)), 48, 128);
    const bool useMacIcons = cfg.useMacIcons;

    std::unordered_set<std::wstring> hidden;
    for (const auto& h : cfg.hiddenApps) {
        if (!h.empty()) hidden.insert(NormalizeKey(h));
    }

    m_stopPrewarm.store(false);
    m_prewarmThread = std::thread([this, iconPx, useMacIcons, hidden = std::move(hidden)]() {
        const HRESULT hrCom = CoInitializeEx(nullptr, COINIT_APARTMENTTHREADED);
        // Background work for a window the user opens later. BELOW_NORMAL keeps it off the dock's own
        // frames / Explorer, but the shell namespace is still fast enough to finish while the user is
        // still moving the mouse. THREAD_MODE_BACKGROUND_BEGIN is deliberately NOT used: it drops the
        // thread's IO priority to very low and turned a 0.7 s enumeration into minutes.
        SetThreadPriority(GetCurrentThread(), THREAD_PRIORITY_BELOW_NORMAL);

        // Catalog first, sleep second. The grid must be able to adopt this snapshot the moment it is
        // opened; deferring the enumeration to protect the first frame is what made the first open block
        // on the shell namespace for ~0.7 s.
        // Snapshot from disk first: this is what makes the first click after logon instant even while the
        // shell namespace is still cold.
        if (!m_stopPrewarm.load()) {
            std::vector<InstalledApp> cached;
            if (LoadCachedInstalledApps(cached)) {
                {
                    std::lock_guard<std::mutex> lock(m_prewarmMutex);
                    m_prewarmedApps = cached;
                }
                m_prewarmCatalogReady.store(true);
                LD_LOG(L"AllApps prewarm: catalog from disk (%zu apps)", cached.size());
                if (m_hwnd && IsWindow(m_hwnd)) {
                    PostMessageW(m_hwnd, WM_LITEDOCK_CATALOG_UPDATED, 0, 0);
                }
            }
        }

        // Live enumeration replaces the snapshot when it lands. The grid is already usable by then.
        if (!m_stopPrewarm.load()) {
            auto apps = EnumerateInstalledApps();
            if (!apps.empty()) {
                SaveCachedInstalledApps(apps);
                {
                    std::lock_guard<std::mutex> lock(m_prewarmMutex);
                    m_prewarmedApps = apps;
                }
                m_prewarmCatalogReady.store(true);
                LD_LOG(L"AllApps prewarm: catalog ready (%zu apps)", apps.size());
                if (m_hwnd && IsWindow(m_hwnd)) {
                    PostMessageW(m_hwnd, WM_LITEDOCK_CATALOG_UPDATED, 0, 0);
                }
            }
        }

        // Give the first paint, the tray scan and the login-time shell activity a clear runway before
        // the icon decode pass starts touching disk.
        for (int s = 0; s < 16 && !m_stopPrewarm.load(); ++s) {
            Sleep(50);
        }
        if (!m_stopPrewarm.load()) {
            std::vector<InstalledApp> apps;
            {
                std::lock_guard<std::mutex> lock(m_prewarmMutex);
                apps = m_prewarmedApps;
            }
            winrt::com_ptr<IWICImagingFactory> wic;
            if (m_icons &&
                SUCCEEDED(CoCreateInstance(CLSID_WICImagingFactory, nullptr, CLSCTX_INPROC_SERVER,
                                           IID_PPV_ARGS(wic.put()))) &&
                wic) {
                int decoded = 0;
                for (const auto& app : apps) {
                    if (m_stopPrewarm.load() || decoded >= 160) break;
                    if (!app.isPrimary) continue;
                    if (hidden.count(NormalizeKey(app.parsingName)) > 0) continue;
                    if (useMacIcons) {
                        const std::wstring probe = !app.targetPath.empty() ? app.targetPath : app.parsingName;
                        if (IdentifyMacIcon(probe, app.name, DockItemKind::App) != MacIconKind::None) {
                            continue;
                        }
                    }
                    const std::wstring key =
                        IconLoader::MakeShellIconCacheKey(app.parsingName, app.targetPath, iconPx, useMacIcons);
                    const std::wstring source = !app.targetPath.empty() ? app.targetPath : app.parsingName;
                    if (m_icons->HasPredecodedShellIcon(key) ||
                        IconLoader::HasDiskCachedIcon(key, source)) {
                        continue;
                    }

                    IconLoader::RawIconPixels raw;
                    if (IconLoader::ExtractShellIconPixels(wic.get(), app.parsingName, app.targetPath, iconPx,
                                                           useMacIcons, raw)) {
                        m_icons->StorePredecodedShellIcon(key, source, std::move(raw));
                        ++decoded;
                    }
                    // Yield between shell calls: each one is a cross-process round-trip and the UI thread
                    // must stay responsive for hover/scroll while this runs.
                    Sleep(3);
                }
            }
        }
        m_prewarmDone.store(true);
        if (SUCCEEDED(hrCom)) {
            CoUninitialize();
        }
    });
}

void AllAppsWindow::Toggle(HMONITOR monitor, const DockConfig& cfg, float dpiScale, float dockReserveDip) {
    if (m_visible) {
        Hide();
        return;
    }
    if (GetTickCount64() - m_lastHideTick < 250) {
        return;
    }

    const ULONGLONG perfT0 = GetTickCount64();

    try {
        const bool iconModeChanged = (m_useMacIcons != cfg.useMacIcons);
        const bool hiddenChanged = SyncHiddenApps(cfg.hiddenApps);
        m_theme = cfg.theme;
        m_opacity = cfg.glassOpacity;
        m_allAppsTransparency = std::clamp(cfg.allAppsTransparency, 0.0f, 1.0f);
        m_useMacIcons = cfg.useMacIcons;
        m_magnifyEnabled = cfg.magnifyEnabled;
        m_dpiScale = std::max(1.0f, dpiScale);

        EnsureWindowCreated();
        if (!m_hwnd || !m_target || m_tiles.size() < static_cast<size_t>(kPerPage)) {
            LD_LOG(L"AllAppsWindow::Toggle aborted: window/visual tree not ready");
            return;
        }

        AdoptPrewarmedCatalogIfReady();
        const bool catalogFromPrewarm = m_catalogLoaded;
        if (!m_catalogLoaded) {
            // Never enumerate on the UI thread here: walking the Start Menu plus the AppsFolder property
            // store costs ~0.7 s on a cold shell, which is exactly the delay the user sees when the grid
            // is opened right after logon. The prewarm thread is already enumerating; the grid opens
            // empty and fills in as soon as that snapshot lands (kTimerCatalogRetry).
            m_catalogPending = true;
            m_catalogRetries = 0;
            m_allApps.clear();
            m_pageVisualsValid = false;
            if (m_prewarmDone.load()) {
                // The background enumeration already finished and its snapshot was invalidated (typically
                // right after an uninstall). Pay the cost once here instead of waiting on a retry loop.
                m_allApps = EnumerateInstalledApps();
                if (!m_allApps.empty()) SaveCachedInstalledApps(m_allApps);
                m_catalogLoaded = true;
                m_catalogPending = false;
                m_pageVisualsValid = false;
            }
        } else {
            m_catalogPending = false;
        }
        LD_LOG(L"AllApps perf: catalog ready +%llu ms (prewarm=%d, prewarmReady=%d, pending=%d, apps=%zu)",
               GetTickCount64() - perfT0, catalogFromPrewarm ? 1 : 0, m_prewarmCatalogReady.load() ? 1 : 0,
               m_catalogPending ? 1 : 0, m_allApps.size());

        HMONITOR mon = monitor ? monitor : MonitorFromPoint(POINT{0, 0}, MONITOR_DEFAULTTOPRIMARY);
        MONITORINFO mi{sizeof(mi)};
        if (!GetMonitorInfoW(mon, &mi)) return;

        const float monW = static_cast<float>(mi.rcWork.right - mi.rcWork.left) / m_dpiScale;
        const float monH = static_cast<float>(mi.rcWork.bottom - mi.rcWork.top) / m_dpiScale;

        m_panelW = std::max(360.0f, std::min(780.0f, monW - 64.0f));
        m_panelH = std::max(320.0f, std::min(572.0f, monH - dockReserveDip - 24.0f));
        const bool sizeChanged =
            (std::fabs(m_panelW - m_lastPanelW) > 0.5f || std::fabs(m_panelH - m_lastPanelH) > 0.5f);

        const float totalDipW = m_panelW + kShadowPad * 2.0f;
        const float totalDipH = m_panelH + kShadowPad * 2.0f;
        const int pxW = static_cast<int>(std::round(totalDipW * m_dpiScale));
        const int pxH = static_cast<int>(std::round(totalDipH * m_dpiScale));
        const int padPxTmp = static_cast<int>(std::round(kShadowPad * m_dpiScale));
        const int pxX = mi.rcWork.left + (mi.rcWork.right - mi.rcWork.left - pxW) / 2;
        const int desiredY = mi.rcMonitor.bottom -
                             static_cast<int>(std::round((dockReserveDip + 14.0f - kShadowPad) * m_dpiScale)) - pxH;
        const int minY = mi.rcWork.top + static_cast<int>(std::round(8.0f * m_dpiScale)) - padPxTmp;
        const int pxY = std::max(minY, desiredY);

        const bool filterWasNonDefault =
            (!m_query.empty() || !m_imeComp.empty() || m_category != AppCategory::All || m_viewingHidden ||
             m_selectedInitial != 0 || m_page != 0 || m_openFolder != nullptr);

        m_query.clear();
        m_imeComp.clear();
        m_category = AppCategory::All;
        m_viewingHidden = false;
        m_selectedInitial = 0;
        m_page = 0;
        m_openFolder = nullptr;
        m_savedFolderPage = 0;
        m_hoveredIndexSlot = -1;
        m_hoveredCat = -1;
        m_hoveredTile = -1;
        m_hoveredClose = false;
        m_hoveredBack = false;
        m_hoveredFooter = -1;
        m_hoveredSearch = false;
        m_hoveredSearchClear = false;
        m_hoveredRestoreAll = false;
        m_hoveredPower = false;
        m_caretVisible = true;
        m_gridHoverActive = false;
        m_gridHoverStrength.Snap(0.0f);
        m_tileAnimMoving = false;
        m_indexHoverActive = false;
        m_indexHoverStrength.Snap(0.0f);
        m_indexAnimMoving = false;
        m_pageSlideOffsetX = 0.0f;
        m_pageSlideAlpha = 1.0f;
        m_pageSlideMoving = false;
        m_wheelAccum = 0;
        m_gridMouseDown = false;
        m_pageDragging = false;
        std::fill(m_indexSlotScales.begin(), m_indexSlotScales.end(), 1.0f);
        std::fill(m_indexSlotLifts.begin(), m_indexSlotLifts.end(), 0.0f);

        const float padPx = kShadowPad * m_dpiScale;
        const float panelPxW = m_panelW * m_dpiScale;
        const float panelPxH = m_panelH * m_dpiScale;

        const float directAlpha = 1.0f - m_allAppsTransparency;
        const bool glassChanged = !m_glassApplied || (m_glassAppliedTheme != m_theme) ||
                                  (std::fabs(m_glassAppliedAlpha - directAlpha) > 0.005f) ||
                                  (std::fabs(m_glassAppliedDpi - m_dpiScale) > 0.01f);
        if (glassChanged) {
            m_glass.ApplyThemeDirectAlpha(m_theme, directAlpha, m_dpiScale);
            m_glassApplied = true;
            m_glassAppliedTheme = m_theme;
            m_glassAppliedAlpha = directAlpha;
            m_glassAppliedDpi = m_dpiScale;
        }
        m_glass.SetBounds(padPx, padPx, panelPxW, panelPxH, 20.0f * m_dpiScale);

        m_chromeVisual.Offset({padPx, padPx, 0.0f});
        m_chromeVisual.Size({panelPxW, panelPxH});
        if (m_tilesClip) {
            m_tilesClip.Offset({padPx, padPx, 0.0f});
            m_tilesClip.Size({panelPxW, panelPxH});
        }
        m_tilesLayer.Offset({0.0f, 0.0f, 0.0f});
        m_tilesLayer.Size({panelPxW, panelPxH});
        m_tilesLayer.Opacity(1.0f);

        const float indexBarTopDip = m_panelH - kFooterH - kIndexBarBottomGap - kIndexBarH;
        if (m_pageDotsVisual) {
            constexpr float kDotsSpanW = 260.0f;
            constexpr float kDotsSpanH = 18.0f;
            const float dotsX = padPx + (panelPxW - kDotsSpanW * m_dpiScale) * 0.5f;
            const float dotsY = padPx + (indexBarTopDip - 11.0f - kDotsSpanH * 0.5f) * m_dpiScale;
            m_pageDotsVisual.Offset({dotsX, dotsY, 0.0f});
            m_pageDotsVisual.Size({kDotsSpanW * m_dpiScale, kDotsSpanH * m_dpiScale});
        }
        if (m_indexBarVisual) {
            const float indexBarBotDip = m_panelH - kFooterH - kIndexBarBottomGap;
            const float indexCanvasTopDip = indexBarBotDip - kIndexCanvasH;
            m_indexBarVisual.Offset({padPx, padPx + indexCanvasTopDip * m_dpiScale, 0.0f});
            m_indexBarVisual.Size({panelPxW, kIndexCanvasH * m_dpiScale});
        }

        const bool needFullRebuild = !m_pageVisualsValid || sizeChanged || glassChanged || iconModeChanged ||
                                       hiddenChanged || filterWasNonDefault;
        if (needFullRebuild) {
            if (iconModeChanged) {
                for (auto& t : m_tiles) t.boundAppKey.clear();
            }
            FilterAndResetPage();
            RedrawChrome();
            RedrawPageDots();
            RedrawIndexBar();
            RebuildPageVisuals();
            m_lastPanelW = m_panelW;
            m_lastPanelH = m_panelH;
            m_pageVisualsValid = true;
        } else {
            ApplyTileTransforms();
        }
        UpdateHoverVisuals();

        m_visible = true;
        m_openedTick = GetTickCount64();

        SetWindowPos(m_hwnd, HWND_TOPMOST, pxX, pxY, pxW, pxH, SWP_NOACTIVATE);
        ShowWindow(m_hwnd, SW_SHOWNOACTIVATE);
        LD_LOG(L"AllApps perf: opened in %llu ms (%zu apps)", GetTickCount64() - perfT0, m_allApps.size());
        // Activation goes through the queue: SetForegroundWindow can block for ~190 ms when the caller did
        // not own the foreground. The window is already on screen by then, so that cost is invisible.
        PostMessageW(m_hwnd, WM_LITEDOCK_ACTIVATE_LATER, 0, 0);
        UpdateImePosition();
        if (m_catalogPending) {
            SetTimer(m_hwnd, kTimerCatalogRetry, 25, nullptr);
        }
    } catch (const winrt::hresult_error& e) {
        LD_LOG(L"AllAppsWindow::Toggle winrt error: 0x%08X", static_cast<unsigned>(e.code().value));
        Hide();
    } catch (const std::exception& e) {
        LD_LOG(L"AllAppsWindow::Toggle std::exception: %S", e.what());
        Hide();
    } catch (...) {
        LD_LOG(L"AllAppsWindow::Toggle unknown exception");
        Hide();
    }
}

void AllAppsWindow::Hide() {
    if (!m_visible) return;
    m_visible = false;
    m_lastHideTick = GetTickCount64();
    m_hasFocus = false;
    m_caretVisible = false;
    m_imeComp.clear();
    m_hoveredSearch = false;
    m_hoveredSearchClear = false;
    m_hoveredRestoreAll = false;
    m_hoveredPower = false;
    m_gridHoverActive = false;
    m_gridHoverStrength.Snap(0.0f);
    m_tileAnimMoving = false;
    m_indexHoverActive = false;
    m_indexHoverStrength.Snap(0.0f);
    m_indexAnimMoving = false;
    m_pageSlideOffsetX = 0.0f;
    m_pageSlideAlpha = 1.0f;
    m_pageSlideMoving = false;
    m_wheelAccum = 0;
    m_gridMouseDown = false;
    m_pageDragging = false;
    if (m_hwnd && IsWindow(m_hwnd)) {
        KillTimer(m_hwnd, kTimerCaretBlink);
        KillTimer(m_hwnd, kTimerCatalogRetry);
        if (GetCapture() == m_hwnd) {
            ReleaseCapture();
        }
        ShowWindow(m_hwnd, SW_HIDE);
    }
    try {
        if (m_tilesLayer) {
            m_tilesLayer.Offset({0.0f, 0.0f, 0.0f});
            m_tilesLayer.Opacity(1.0f);
        }
        if (m_hoverHighlight) {
            m_hoverHighlight.IsVisible(false);
        }
    } catch (const winrt::hresult_error&) {
    }

    if (m_cb.onHidden) m_cb.onHidden();
}

void AllAppsWindow::InvalidateCachedVisuals() {
    m_glassApplied = false;
    m_pageVisualsValid = false;
    m_labelCache.clear();
    m_labelCacheW = 0;
    m_labelCacheH = 0;
    try {
        for (auto& t : m_tiles) {
            t.active = false;
            t.boundAppKey.clear();
            if (t.root) t.root.IsVisible(false);
            if (t.icon) t.icon.Brush(nullptr);
            if (t.label) t.label.Brush(nullptr);
        }
        m_chromeSurface = nullptr;
        m_chromeBrush = nullptr;
        m_chromeSurfW = 0;
        m_chromeSurfH = 0;
        m_pageDotsSurface = nullptr;
        m_pageDotsBrush = nullptr;
        m_pageDotsSurfW = 0;
        m_pageDotsSurfH = 0;
        m_indexBarSurface = nullptr;
        m_indexBarBrush = nullptr;
        m_indexBarSurfW = 0;
        m_indexBarSurfH = 0;
        m_hoverSurface = nullptr;
        m_hoverBrush = nullptr;
        m_hoverSurfW = 0;
        m_hoverSurfH = 0;
        m_topTileIdx = -1;
        if (m_chromeVisual) m_chromeVisual.Brush(nullptr);
        if (m_pageDotsVisual) {
            m_pageDotsVisual.Brush(nullptr);
            m_pageDotsVisual.IsVisible(false);
        }
        if (m_indexBarVisual) {
            m_indexBarVisual.Brush(nullptr);
            m_indexBarVisual.IsVisible(false);
        }
        if (m_hoverHighlight) {
            m_hoverHighlight.Brush(nullptr);
            m_hoverHighlight.IsVisible(false);
        }
    } catch (const winrt::hresult_error&) {
    }
}

void AllAppsWindow::HandleDeviceLost() {
    InvalidateCachedVisuals();
    if (!m_visible) return;
    try {
        const float directAlpha = 1.0f - m_allAppsTransparency;
        m_glass.ApplyThemeDirectAlpha(m_theme, directAlpha, m_dpiScale);
        m_glassApplied = true;
        m_glassAppliedTheme = m_theme;
        m_glassAppliedAlpha = directAlpha;
        m_glassAppliedDpi = m_dpiScale;
        RedrawChrome();
        RedrawPageDots();
        RedrawIndexBar();
        RebuildPageVisuals();
        UpdateHoverVisuals();
        m_pageVisualsValid = true;
    } catch (const winrt::hresult_error& e) {
        LD_LOG(L"AllAppsWindow::HandleDeviceLost failed: 0x%08X", static_cast<unsigned>(e.code().value));
    }
}

void AllAppsWindow::ApplyTheme(const DockConfig& cfg, float dpiScale) {
    const float nextTrans = std::clamp(cfg.allAppsTransparency, 0.0f, 1.0f);
    const float nextDpi = std::max(1.0f, dpiScale);
    const bool iconModeChanged = (m_useMacIcons != cfg.useMacIcons);
    const bool glassChanged = (m_theme != cfg.theme) || (std::fabs(m_allAppsTransparency - nextTrans) > 0.005f) ||
                              (std::fabs(m_dpiScale - nextDpi) > 0.01f);
    const bool hiddenChanged = SyncHiddenApps(cfg.hiddenApps);

    m_theme = cfg.theme;
    m_opacity = cfg.glassOpacity;
    m_allAppsTransparency = nextTrans;
    m_magnifyEnabled = cfg.magnifyEnabled;
    m_useMacIcons = cfg.useMacIcons;
    m_dpiScale = nextDpi;

    if (glassChanged) {
        m_glassApplied = false;
        m_pageVisualsValid = false;
    }
    if (iconModeChanged) {
        m_pageVisualsValid = false;
        for (auto& t : m_tiles) t.boundAppKey.clear();
    }

    if (!m_visible) return;
    try {
        if (glassChanged || !m_glassApplied) {
            const float directAlpha = 1.0f - m_allAppsTransparency;
            m_glass.ApplyThemeDirectAlpha(m_theme, directAlpha, m_dpiScale);
            m_glassApplied = true;
            m_glassAppliedTheme = m_theme;
            m_glassAppliedAlpha = directAlpha;
            m_glassAppliedDpi = m_dpiScale;
        }
        if (hiddenChanged) FilterAndResetPage();
        RedrawChrome();
        RedrawPageDots();
        RedrawIndexBar();
        if (iconModeChanged || glassChanged || hiddenChanged) {
            RebuildPageVisuals();
        }
        m_pageVisualsValid = true;
    } catch (const winrt::hresult_error& e) {
        LD_LOG(L"AllAppsWindow::ApplyTheme failed: 0x%08X", static_cast<unsigned>(e.code().value));
    }
}

void AllAppsWindow::RefreshAllViews() {
    FilterAndResetPage();
    RedrawChrome();
    RedrawPageDots();
    RedrawIndexBar();
    RebuildPageVisuals();
    UpdateHoverVisuals();
}

void AllAppsWindow::FilterAndResetPage() {
    m_filtered.clear();
    std::array<bool, kIndexSlotCount> present{};
    present[0] = true;

    auto isHiddenApp = [&](const InstalledApp& app) -> bool {
        if (app.isFolder && m_hiddenKeys.count(L"folder:" + app.lowerName) > 0) return true;
        return m_hiddenKeys.count(NormalizeKey(app.parsingName)) > 0;
    };
    auto markInitial = [&](wchar_t initial) {
        const int initSlot = (initial >= L'A' && initial <= L'Z') ? (1 + (initial - L'A')) : 27;
        present[static_cast<size_t>(initSlot)] = true;
    };
    auto matchesQuery = [&](const InstalledApp& app, const std::wstring& q) -> bool {
        if (app.lowerName.find(q) != std::wstring::npos) return true;
        if (!app.targetPath.empty()) {
            const std::wstring stem = NormalizeKey(std::filesystem::path(app.targetPath).stem().wstring());
            if (!stem.empty() && stem.find(q) != std::wstring::npos) return true;
        }
        return false;
    };

    const std::wstring q = NormalizeKey(m_query);
    if (!q.empty()) {
        m_openFolder = nullptr;
    }

    if (m_openFolder != nullptr) {
        for (const auto& child : m_openFolder->children) {
            if (!m_viewingHidden && isHiddenApp(child)) continue;
            m_filtered.push_back(&child);
        }
        m_visibleInitials.clear();
        m_indexSlotScales.clear();
        m_indexSlotLifts.clear();
        m_totalPages = std::max(1, static_cast<int>((m_filtered.size() + kPerPage - 1) / kPerPage));
        m_page = std::clamp(m_page, 0, m_totalPages - 1);
        return;
    }

    if (m_viewingHidden) {
        std::vector<const InstalledApp*> preFiltered;
        std::unordered_set<std::wstring> seenHidden;
        for (const auto& app : m_allApps) {
            if (app.isFolder) {
                const bool folderHidden = isHiddenApp(app);
                if (folderHidden) {
                    if (q.empty() || matchesQuery(app, q)) {
                        const std::wstring key = L"folder:" + app.lowerName;
                        if (seenHidden.insert(key).second) {
                            markInitial(app.initial);
                            preFiltered.push_back(&app);
                        }
                    } else {
                        for (const auto& child : app.children) {
                            if (!matchesQuery(child, q)) continue;
                            const std::wstring ckey = NormalizeKey(child.parsingName);
                            if (seenHidden.insert(ckey).second) {
                                markInitial(child.initial);
                                preFiltered.push_back(&child);
                            }
                        }
                    }
                } else {
                    for (const auto& child : app.children) {
                        if (!isHiddenApp(child)) continue;
                        if (!q.empty() && !matchesQuery(child, q) && !matchesQuery(app, q)) continue;
                        const std::wstring ckey = NormalizeKey(child.parsingName);
                        if (seenHidden.insert(ckey).second) {
                            markInitial(child.initial);
                            preFiltered.push_back(&child);
                        }
                    }
                }
            } else {
                if (!isHiddenApp(app)) continue;
                if (!q.empty() && !matchesQuery(app, q)) continue;
                const std::wstring key = NormalizeKey(app.parsingName);
                if (seenHidden.insert(key).second) {
                    markInitial(app.initial);
                    preFiltered.push_back(&app);
                }
            }
        }

        m_visibleInitials.clear();
        bool selectedStillPresent = (m_selectedInitial == 0);
        for (int s = 0; s < kIndexSlotCount; ++s) {
            if (!present[static_cast<size_t>(s)]) continue;
            const wchar_t ch = IndexSlotToChar(s);
            m_visibleInitials.push_back(ch);
            if (ch == m_selectedInitial) selectedStillPresent = true;
        }
        if (!selectedStillPresent) {
            m_selectedInitial = 0;
        }

        for (const InstalledApp* app : preFiltered) {
            if (m_selectedInitial == 0 || app->initial == m_selectedInitial) {
                m_filtered.push_back(app);
            }
        }
        std::sort(m_filtered.begin(), m_filtered.end(), [](const InstalledApp* a, const InstalledApp* b) {
            return CompareStringEx(LOCALE_NAME_USER_DEFAULT, NORM_IGNORECASE,
                                   a->name.c_str(), -1, b->name.c_str(), -1, nullptr, nullptr, 0) == CSTR_LESS_THAN;
        });
    } else if (q.empty()) {
        for (const auto& app : m_allApps) {
            if (isHiddenApp(app)) continue;
            const bool folderCatMatch = (m_category == AppCategory::All || app.category == m_category);
            if (!app.isFolder) {
                if (!app.isPrimary || !folderCatMatch) continue;
                markInitial(app.initial);
            } else {
                if (folderCatMatch) {
                    markInitial(app.initial);
                }
                for (const auto& child : app.children) {
                    if (isHiddenApp(child)) continue;
                    if (m_category != AppCategory::All && child.category != m_category && app.category != m_category) {
                        continue;
                    }
                    markInitial(child.initial);
                }
            }
        }

        m_visibleInitials.clear();
        bool selectedStillPresent = (m_selectedInitial == 0);
        for (int s = 0; s < kIndexSlotCount; ++s) {
            if (!present[static_cast<size_t>(s)]) continue;
            const wchar_t ch = IndexSlotToChar(s);
            m_visibleInitials.push_back(ch);
            if (ch == m_selectedInitial) selectedStillPresent = true;
        }
        if (!selectedStillPresent) {
            m_selectedInitial = 0;
        }

        if (m_selectedInitial == 0) {
            for (const auto& app : m_allApps) {
                if (isHiddenApp(app)) continue;
                if (m_category != AppCategory::All && app.category != m_category) continue;
                if (!app.isFolder && !app.isPrimary) continue;
                m_filtered.push_back(&app);
            }
        } else {
            std::unordered_set<std::wstring> seenLetterKeys;
            for (const auto& app : m_allApps) {
                if (isHiddenApp(app)) continue;
                const bool folderCatMatch = (m_category == AppCategory::All || app.category == m_category);
                if (!app.isFolder) {
                    if (!app.isPrimary || !folderCatMatch) continue;
                    if (app.initial != m_selectedInitial) continue;
                    if (!seenLetterKeys.insert(NormalizeKey(app.parsingName)).second) continue;
                    m_filtered.push_back(&app);
                } else {
                    bool folderAdded = false;
                    if (folderCatMatch && app.initial == m_selectedInitial) {
                        if (seenLetterKeys.insert(NormalizeKey(app.parsingName)).second) {
                            m_filtered.push_back(&app);
                            folderAdded = true;
                        }
                    }
                    for (const auto& child : app.children) {
                        if (isHiddenApp(child)) continue;
                        if (m_category != AppCategory::All && child.category != m_category && app.category != m_category) {
                            continue;
                        }
                        if (child.initial != m_selectedInitial) continue;
                        if (folderAdded && child.lowerName == app.lowerName) continue;
                        if (!seenLetterKeys.insert(NormalizeKey(child.parsingName)).second) continue;
                        m_filtered.push_back(&child);
                    }
                }
            }
            std::sort(m_filtered.begin(), m_filtered.end(), [](const InstalledApp* a, const InstalledApp* b) {
                return CompareStringEx(LOCALE_NAME_USER_DEFAULT, NORM_IGNORECASE,
                                       a->name.c_str(), -1, b->name.c_str(), -1, nullptr, nullptr, 0) == CSTR_LESS_THAN;
            });
        }
    } else {
        std::vector<const InstalledApp*> preFiltered;
        preFiltered.reserve(m_allApps.size());
        std::unordered_set<std::wstring> searchSeen;

        for (const auto& app : m_allApps) {
            if (isHiddenApp(app)) continue;
            if (app.isFolder) {
                const bool folderQueryMatch = matchesQuery(app, q);
                for (const auto& child : app.children) {
                    if (isHiddenApp(child)) continue;
                    if (m_category != AppCategory::All && child.category != m_category && app.category != m_category) {
                        continue;
                    }
                    if (!folderQueryMatch && !matchesQuery(child, q)) continue;
                    if (!searchSeen.insert(NormalizeKey(child.parsingName)).second) continue;
                    markInitial(child.initial);
                    preFiltered.push_back(&child);
                }
            } else {
                if (m_category != AppCategory::All && app.category != m_category) continue;
                if (!matchesQuery(app, q)) continue;
                if (!searchSeen.insert(NormalizeKey(app.parsingName)).second) continue;
                markInitial(app.initial);
                preFiltered.push_back(&app);
            }
        }

        m_visibleInitials.clear();
        bool selectedStillPresent = (m_selectedInitial == 0);
        for (int s = 0; s < kIndexSlotCount; ++s) {
            if (!present[static_cast<size_t>(s)]) continue;
            const wchar_t ch = IndexSlotToChar(s);
            m_visibleInitials.push_back(ch);
            if (ch == m_selectedInitial) selectedStillPresent = true;
        }
        if (!selectedStillPresent) {
            m_selectedInitial = 0;
        }

        for (const InstalledApp* app : preFiltered) {
            if (m_selectedInitial == 0 || app->initial == m_selectedInitial) {
                m_filtered.push_back(app);
            }
        }
    }

    m_indexSlotScales.assign(m_visibleInitials.size(), 1.0f);
    m_indexSlotLifts.assign(m_visibleInitials.size(), 0.0f);

    m_totalPages = std::max(1, static_cast<int>((m_filtered.size() + kPerPage - 1) / kPerPage));
    m_page = std::clamp(m_page, 0, m_totalPages - 1);
}

bool AllAppsWindow::IsAnimating() const noexcept {
    if (!m_visible) return false;
    if (!m_gridHoverStrength.IsSettled()) return true;
    if (!m_indexHoverStrength.IsSettled()) return true;
    return m_tileAnimMoving || m_indexAnimMoving || m_pageSlideMoving;
}

void AllAppsWindow::ApplyPageLayerTransform() {
    if (!m_tilesLayer) return;
    m_tilesLayer.Offset({m_pageSlideOffsetX * m_dpiScale, 0.0f, 0.0f});
    m_tilesLayer.Opacity(std::clamp(m_pageSlideAlpha, 0.0f, 1.0f));
}

void AllAppsWindow::SwitchPage(int nextPage, int slideDir) {
    const int clamped = std::clamp(nextPage, 0, std::max(0, m_totalPages - 1));
    if (clamped == m_page) return;
    m_page = clamped;
    m_hoveredTile = -1;
    RedrawPageDots();
    RebuildPageVisuals();
    UpdateHoverVisuals();

    const int dir = (slideDir >= 0) ? 1 : -1;
    m_pageSlideOffsetX = static_cast<float>(dir) * 58.0f;
    m_pageSlideAlpha = 0.62f;
    m_pageSlideMoving = true;
    ApplyPageLayerTransform();
    if (m_cb.onRequestFrame) m_cb.onRequestFrame();
}

void AllAppsWindow::HandlePageWheel(int delta, bool horizontal) {
    if (m_totalPages <= 1 || delta == 0) return;
    const int stepVal = horizontal ? delta : -delta;
    const ULONGLONG now = GetTickCount64();
    if ((now - m_lastWheelTick) > 220 || (m_wheelAccum > 0 && stepVal < 0) || (m_wheelAccum < 0 && stepVal > 0)) {
        m_wheelAccum = 0;
    }
    m_lastWheelTick = now;
    m_wheelAccum += stepVal;

    const bool isPrecisionTouchpad = (std::abs(delta) < WHEEL_DELTA);
    while (std::abs(m_wheelAccum) >= WHEEL_DELTA) {
        if (isPrecisionTouchpad && (now - m_lastWheelFlipTick) < 150) {
            m_wheelAccum = std::clamp(m_wheelAccum, -(WHEEL_DELTA - 1), WHEEL_DELTA - 1);
            break;
        }
        const int dir = (m_wheelAccum > 0) ? 1 : -1;
        m_wheelAccum -= dir * WHEEL_DELTA;
        if (isPrecisionTouchpad) {
            m_wheelAccum = 0;
        }
        m_lastWheelFlipTick = now;
        const int nextPage = m_page + dir;
        if (nextPage >= 0 && nextPage < m_totalPages) {
            SwitchPage(nextPage, dir);
        }
    }
}

void AllAppsWindow::StepAnimation(float dt) {
    if (!m_visible || m_tiles.size() < static_cast<size_t>(kPerPage)) {
        m_tileAnimMoving = false;
        m_indexAnimMoving = false;
        m_pageSlideMoving = false;
        return;
    }

    if (m_pageSlideMoving && !m_pageDragging) {
        m_pageSlideOffsetX = ExpSmooth(m_pageSlideOffsetX, 0.0f, 24.0f, dt);
        m_pageSlideAlpha = ExpSmooth(m_pageSlideAlpha, 1.0f, 24.0f, dt);
        if (std::fabs(m_pageSlideOffsetX) < 0.25f && std::fabs(m_pageSlideAlpha - 1.0f) < 0.01f) {
            m_pageSlideOffsetX = 0.0f;
            m_pageSlideAlpha = 1.0f;
            m_pageSlideMoving = false;
        }
        ApplyPageLayerTransform();
    }

    const bool idxStrengthWasMoving = !m_indexHoverStrength.IsSettled();
    m_gridHoverStrength.Step(dt);
    m_indexHoverStrength.Step(dt);

    const float strength = m_magnifyEnabled ? std::clamp(m_gridHoverStrength.value, 0.0f, 1.0f) : 0.0f;
    const float twoSigmaSq = 2.0f * kFisheyeSigma * kFisheyeSigma;

    bool anyMoving = false;
    for (int i = 0; i < kPerPage; ++i) {
        auto& t = m_tiles[i];
        if (!t.active) continue;

        float targetScale = 1.0f;
        float targetShiftX = 0.0f;
        float targetShiftY = 0.0f;

        if (strength > 0.001f && m_gridHoverActive) {
            const float dx = t.restCenterX - m_hoverDipX;
            const float dy = t.restCenterY - m_hoverDipY;
            const float distSq = dx * dx + dy * dy;
            const float dist = std::sqrt(distSq);
            const float g = std::exp(-distSq / twoSigmaSq);
            targetScale = 1.0f + (kFisheyeMaxScale - 1.0f) * strength * g;

            // Gentle upward float for hovered icon + subtle radial yield for neighbors
            targetShiftY = -4.0f * strength * g;
            if (dist > 4.0f) {
                const float push = 6.5f * strength * (1.0f - g) * std::exp(-dist / 150.0f);
                targetShiftX = (dx / dist) * push;
                targetShiftY += (dy / dist) * push;
            }
        }

        t.curScale = ExpSmooth(t.curScale, targetScale, 20.0f, dt);
        t.curShiftX = ExpSmooth(t.curShiftX, targetShiftX, 20.0f, dt);
        t.curShiftY = ExpSmooth(t.curShiftY, targetShiftY, 20.0f, dt);

        if (std::fabs(t.curScale - targetScale) > 0.002f ||
            std::fabs(t.curShiftX - targetShiftX) > 0.02f ||
            std::fabs(t.curShiftY - targetShiftY) > 0.02f) {
            anyMoving = true;
        } else {
            t.curScale = targetScale;
            t.curShiftX = targetShiftX;
            t.curShiftY = targetShiftY;
        }
    }

    m_tileAnimMoving = anyMoving;
    ApplyTileTransforms();

    if (m_visibleInitials.size() > 1) {
        if (m_indexSlotScales.size() != m_visibleInitials.size()) {
            m_indexSlotScales.assign(m_visibleInitials.size(), 1.0f);
            m_indexSlotLifts.assign(m_visibleInitials.size(), 0.0f);
        }
        const int count = static_cast<int>(m_visibleInitials.size());
        const float maxBarW = std::max(160.0f, m_panelW - kIndexBarPadX * 2.0f);
        const float innerPad = 4.0f;
        const float slotWDip = std::min(28.0f, (maxBarW - innerPad * 2.0f) / static_cast<float>(count));
        const float barWDip = slotWDip * static_cast<float>(count) + innerPad * 2.0f;
        const float barXDip = (m_panelW - barWDip) * 0.5f;

        const float idxStrength = m_magnifyEnabled ? std::clamp(m_indexHoverStrength.value, 0.0f, 1.0f) : 0.0f;
        const float twoIdxSigmaSq = 2.0f * kIndexFisheyeSigma * kIndexFisheyeSigma;

        bool idxMoving = false;
        for (int s = 0; s < count; ++s) {
            float targetScale = 1.0f;
            float targetLift = 0.0f;
            if (idxStrength > 0.001f && m_indexHoverActive) {
                const float restX = barXDip + innerPad + (static_cast<float>(s) + 0.5f) * slotWDip;
                const float dx = restX - m_indexHoverDipX;
                const float g = std::exp(-(dx * dx) / twoIdxSigmaSq);
                targetScale = 1.0f + (kIndexFisheyeMaxScale - 1.0f) * idxStrength * g;
                targetLift = -kIndexFisheyeMaxLift * idxStrength * g;
            }
            const size_t us = static_cast<size_t>(s);
            m_indexSlotScales[us] = ExpSmooth(m_indexSlotScales[us], targetScale, 22.0f, dt);
            m_indexSlotLifts[us] = ExpSmooth(m_indexSlotLifts[us], targetLift, 22.0f, dt);

            if (std::fabs(m_indexSlotScales[us] - targetScale) > 0.002f ||
                std::fabs(m_indexSlotLifts[us] - targetLift) > 0.02f) {
                idxMoving = true;
            } else {
                m_indexSlotScales[us] = targetScale;
                m_indexSlotLifts[us] = targetLift;
            }
        }
        const bool needRedrawIdx = idxMoving || idxStrengthWasMoving || !m_indexHoverStrength.IsSettled() || m_indexAnimMoving;
        m_indexAnimMoving = idxMoving;
        if (needRedrawIdx) {
            RedrawIndexBar();
        }
    } else {
        m_indexAnimMoving = false;
    }
}

void AllAppsWindow::ApplyTileTransforms() {
    const auto px = [&](float dip) { return dip * m_dpiScale; };
    for (int i = 0; i < kPerPage; ++i) {
        auto& t = m_tiles[i];
        if (!t.active) continue;

        const float baseSz = t.baseIconDip;
        const float szDip = baseSz * t.curScale;
        const float growDip = szDip - baseSz;

        const float iconLeft = (t.cellW - szDip) * 0.5f + t.curShiftX;
        const float iconTop = 6.0f - growDip * 0.55f + t.curShiftY;

        t.icon.Size({px(szDip), px(szDip)});
        t.icon.Offset({px(iconLeft), px(iconTop), 0.0f});

        // Gently push label down slightly when icon magnifies so text stays readable
        const float labelTop = 6.0f + baseSz + 5.0f + growDip * 0.32f + t.curShiftY * 0.4f;
        t.label.Offset({px(4.0f + t.curShiftX * 0.35f), px(labelTop), 0.0f});
    }
}

void AllAppsWindow::RedrawChrome() {
    if (!m_comp || !m_gfx || !m_chromeVisual) return;
    try {
        const int pxW = static_cast<int>(std::round(m_panelW * m_dpiScale));
        const int pxH = static_cast<int>(std::round(m_panelH * m_dpiScale));
        if (pxW <= 0 || pxH <= 0) return;

        if (!m_chromeSurface || m_chromeSurfW != pxW || m_chromeSurfH != pxH) {
            m_chromeSurface = m_comp->CreateDrawingSurface(pxW, pxH);
            if (!m_chromeSurface) return;
            m_chromeSurfW = pxW;
            m_chromeSurfH = pxH;
            m_chromeBrush = m_comp->GetCompositor().CreateSurfaceBrush(m_chromeSurface);
            m_chromeBrush.Stretch(wuc::CompositionStretch::Fill);
            m_chromeVisual.Brush(m_chromeBrush);
        }

        const bool dark = m_glass.IsDarkEffective();
        IDWriteFactory* dw = m_gfx->DWriteFactory();
        if (!dw) return;
        const auto px = [&](float dip) { return dip * m_dpiScale; };

        m_comp->Draw(m_chromeSurface, pxW, pxH, [&](ID2D1DeviceContext* ctx) {
            ctx->SetTextAntialiasMode(D2D1_TEXT_ANTIALIAS_MODE_GRAYSCALE);

            const float fw = static_cast<float>(pxW);
            const float fh = static_cast<float>(pxH);

            winrt::com_ptr<ID2D1SolidColorBrush> textBr, subTextBr, boxBg, boxFocusBg, boxBorder, boxHoverBorder,
                sepBr, dotOn, dotOff, closeHoverBg, closeXBr, btnHoverBg, catActiveBg, catActiveHoverBg, whiteBr,
                clearHoverBg;
            ctx->CreateSolidColorBrush(
                dark ? D2D1::ColorF(0.97f, 0.98f, 1.0f, 0.98f) : D2D1::ColorF(0.06f, 0.08f, 0.12f, 0.98f),
                textBr.put());
            ctx->CreateSolidColorBrush(
                dark ? D2D1::ColorF(0.78f, 0.82f, 0.89f, 0.86f) : D2D1::ColorF(0.22f, 0.26f, 0.32f, 0.90f),
                subTextBr.put());
            ctx->CreateSolidColorBrush(
                dark ? D2D1::ColorF(1.0f, 1.0f, 1.0f, 0.14f) : D2D1::ColorF(1.0f, 1.0f, 1.0f, 0.62f),
                boxBg.put());
            ctx->CreateSolidColorBrush(
                dark ? D2D1::ColorF(1.0f, 1.0f, 1.0f, 0.19f) : D2D1::ColorF(1.0f, 1.0f, 1.0f, 0.78f),
                boxFocusBg.put());
            ctx->CreateSolidColorBrush(
                dark ? D2D1::ColorF(1.0f, 1.0f, 1.0f, 0.28f) : D2D1::ColorF(1.0f, 1.0f, 1.0f, 0.82f),
                boxBorder.put());
            ctx->CreateSolidColorBrush(
                dark ? D2D1::ColorF(1.0f, 1.0f, 1.0f, 0.44f) : D2D1::ColorF(0.04f, 0.52f, 1.0f, 0.48f),
                boxHoverBorder.put());
            ctx->CreateSolidColorBrush(
                dark ? D2D1::ColorF(1.0f, 1.0f, 1.0f, 0.16f) : D2D1::ColorF(0.0f, 0.0f, 0.0f, 0.10f),
                sepBr.put());
            ctx->CreateSolidColorBrush(
                dark ? D2D1::ColorF(1.0f, 1.0f, 1.0f, 0.96f) : D2D1::ColorF(0.10f, 0.45f, 0.96f, 0.96f),
                dotOn.put());
            ctx->CreateSolidColorBrush(
                dark ? D2D1::ColorF(1.0f, 1.0f, 1.0f, 0.32f) : D2D1::ColorF(0.0f, 0.0f, 0.0f, 0.26f),
                dotOff.put());
            ctx->CreateSolidColorBrush(D2D1::ColorF(0.91f, 0.07f, 0.14f, 0.94f), closeHoverBg.put());
            ctx->CreateSolidColorBrush(D2D1::ColorF(1.0f, 1.0f, 1.0f, 0.99f), closeXBr.put());
            ctx->CreateSolidColorBrush(
                dark ? D2D1::ColorF(1.0f, 1.0f, 1.0f, 0.22f) : D2D1::ColorF(1.0f, 1.0f, 1.0f, 0.88f),
                btnHoverBg.put());
            ctx->CreateSolidColorBrush(D2D1::ColorF(0.04f, 0.52f, 1.0f, 0.92f), catActiveBg.put());
            ctx->CreateSolidColorBrush(D2D1::ColorF(0.08f, 0.58f, 1.0f, 0.98f), catActiveHoverBg.put());
            ctx->CreateSolidColorBrush(D2D1::ColorF(1.0f, 1.0f, 1.0f, 0.98f), whiteBr.put());
            ctx->CreateSolidColorBrush(
                dark ? D2D1::ColorF(1.0f, 1.0f, 1.0f, 0.24f) : D2D1::ColorF(0.0f, 0.0f, 0.0f, 0.12f),
                clearHoverBg.put());

            float sbXDip = 0.0f, sbYDip = 0.0f, sbWDip = 0.0f, sbHDip = 0.0f;
            GetSearchBoxRect(sbXDip, sbYDip, sbWDip, sbHDip);
            const float searchX = px(sbXDip);
            const float searchY = px(sbYDip);
            const float searchW = px(sbWDip);
            const float searchH = px(sbHDip);
            const D2D1_ROUNDED_RECT sr = D2D1::RoundedRect(
                D2D1::RectF(searchX, searchY, searchX + searchW, searchY + searchH), searchH * 0.46f, searchH * 0.46f);
            ctx->FillRoundedRectangle(sr, m_hasFocus ? boxFocusBg.get() : boxBg.get());
            ctx->DrawRoundedRectangle(
                sr,
                m_hasFocus ? catActiveBg.get() : (m_hoveredSearch ? boxHoverBorder.get() : boxBorder.get()),
                m_hasFocus ? px(1.6f) : 1.0f);

            const float magCx = searchX + px(16.0f);
            const float magCy = searchY + searchH * 0.5f - px(1.0f);
            ctx->DrawEllipse(D2D1::Ellipse({magCx, magCy}, px(5.0f), px(5.0f)), subTextBr.get(), px(1.5f));
            ctx->DrawLine({magCx + px(3.5f), magCy + px(3.5f)}, {magCx + px(7.2f), magCy + px(7.2f)},
                          subTextBr.get(), px(1.5f));

            const std::wstring fullText = m_query + m_imeComp;
            const bool showClearBtn = !m_query.empty();
            const float textLeft = searchX + px(32.0f);
            const float textRight = searchX + searchW - (showClearBtn ? px(32.0f) : px(14.0f));
            const float textBoxW = std::max(px(20.0f), textRight - textLeft);

            winrt::com_ptr<IDWriteTextFormat> fmtSearch;
            if (SUCCEEDED(dw->CreateTextFormat(L"Microsoft YaHei UI", nullptr, DWRITE_FONT_WEIGHT_NORMAL,
                                               DWRITE_FONT_STYLE_NORMAL, DWRITE_FONT_STRETCH_NORMAL, px(13.5f),
                                               L"zh-CN", fmtSearch.put())) &&
                fmtSearch) {
                fmtSearch->SetParagraphAlignment(DWRITE_PARAGRAPH_ALIGNMENT_CENTER);
                fmtSearch->SetWordWrapping(DWRITE_WORD_WRAPPING_NO_WRAP);

                ctx->PushAxisAlignedClip(D2D1::RectF(textLeft - px(2.0f), searchY + px(2.0f),
                                                     textRight + px(2.0f), searchY + searchH - px(2.0f)),
                                         D2D1_ANTIALIAS_MODE_PER_PRIMITIVE);
                if (fullText.empty()) {
                    const std::wstring ph = L"搜索全部应用...";
                    ctx->DrawText(ph.c_str(), static_cast<UINT32>(ph.size()), fmtSearch.get(),
                                  D2D1::RectF(textLeft, searchY, textRight, searchY + searchH), subTextBr.get());
                    if (m_hasFocus && m_caretVisible) {
                        const float cxCaret = textLeft + px(1.0f);
                        ctx->DrawLine({cxCaret, searchY + searchH * 0.5f - px(8.5f)},
                                      {cxCaret, searchY + searchH * 0.5f + px(8.5f)}, catActiveBg.get(), px(1.6f));
                    }
                } else {
                    winrt::com_ptr<IDWriteTextLayout> tl;
                    if (SUCCEEDED(dw->CreateTextLayout(fullText.c_str(), static_cast<UINT32>(fullText.size()),
                                                       fmtSearch.get(), px(2000.0f), searchH, tl.put())) &&
                        tl) {
                        float queryEndX = 0.0f, totalEndX = 0.0f, dummyY = 0.0f;
                        DWRITE_HIT_TEST_METRICS htmQ{}, htmT{};
                        tl->HitTestTextPosition(static_cast<UINT32>(m_query.size()), FALSE, &queryEndX, &dummyY, &htmQ);
                        tl->HitTestTextPosition(static_cast<UINT32>(fullText.size()), FALSE, &totalEndX, &dummyY, &htmT);

                        const float scrollX = std::max(0.0f, totalEndX - textBoxW + px(4.0f));
                        const float drawX = textLeft - scrollX;
                        ctx->DrawTextLayout({drawX, searchY}, tl.get(), textBr.get());

                        if (!m_imeComp.empty() && totalEndX > queryEndX) {
                            const float uy = searchY + searchH * 0.5f + px(9.5f);
                            ctx->DrawLine({drawX + queryEndX, uy}, {drawX + totalEndX, uy}, catActiveBg.get(), px(1.4f));
                        }
                        if (m_hasFocus && m_caretVisible) {
                            const float cxCaret = drawX + totalEndX + px(0.8f);
                            ctx->DrawLine({cxCaret, searchY + searchH * 0.5f - px(8.5f)},
                                          {cxCaret, searchY + searchH * 0.5f + px(8.5f)}, catActiveBg.get(), px(1.6f));
                        }
                    }
                }
                ctx->PopAxisAlignedClip();
            }

            if (showClearBtn) {
                const float clearCx = searchX + searchW - px(17.0f);
                const float clearCy = searchY + searchH * 0.5f;
                const float clearR = px(8.5f);
                ctx->FillEllipse(D2D1::Ellipse({clearCx, clearCy}, clearR, clearR),
                                 m_hoveredSearchClear ? clearHoverBg.get() : boxBg.get());
                const float arm = px(3.2f);
                ID2D1SolidColorBrush* xBr = m_hoveredSearchClear ? textBr.get() : subTextBr.get();
                ctx->DrawLine({clearCx - arm, clearCy - arm}, {clearCx + arm, clearCy + arm}, xBr, px(1.4f));
                ctx->DrawLine({clearCx + arm, clearCy - arm}, {clearCx - arm, clearCy + arm}, xBr, px(1.4f));
            }

            // Category pills bar above app grid (or Folder Back + Title bar)
            winrt::com_ptr<IDWriteTextFormat> fmtCat;
            if (SUCCEEDED(dw->CreateTextFormat(L"Microsoft YaHei UI", nullptr, DWRITE_FONT_WEIGHT_SEMI_BOLD,
                                               DWRITE_FONT_STYLE_NORMAL, DWRITE_FONT_STRETCH_NORMAL, px(12.0f),
                                               L"zh-CN", fmtCat.put())) &&
                fmtCat) {
                fmtCat->SetTextAlignment(DWRITE_TEXT_ALIGNMENT_CENTER);
                fmtCat->SetParagraphAlignment(DWRITE_PARAGRAPH_ALIGNMENT_CENTER);

                if (m_openFolder != nullptr) {
                    const float bx = px(kGridPadX);
                    const float by = px(kCatY);
                    const float bw = px(76.0f);
                    const float bh = px(kCatH);
                    const D2D1_ROUNDED_RECT br =
                        D2D1::RoundedRect(D2D1::RectF(bx, by, bx + bw, by + bh), bh * 0.48f, bh * 0.48f);
                    ctx->FillRoundedRectangle(br, m_hoveredBack ? btnHoverBg.get() : boxBg.get());
                    ctx->DrawRoundedRectangle(br, boxBorder.get(), 0.8f);
                    ctx->DrawText(L"‹ 返回", 4, fmtCat.get(), D2D1::RectF(bx, by, bx + bw, by + bh), textBr.get());

                    const std::wstring fTitle =
                        m_openFolder->name + L"（" + std::to_wstring(m_filtered.size()) + L" 项）";
                    ctx->DrawText(fTitle.c_str(), static_cast<UINT32>(fTitle.size()), fmtCat.get(),
                                  D2D1::RectF(px(kGridPadX + 86.0f), by, fw - px(kGridPadX + 86.0f), by + bh),
                                  textBr.get());
                } else {
                    const wchar_t* catLabels[kCatCount] = {L"全部", L"办公", L"社交", L"媒体",
                                                           L"开发", L"游戏", L"其他", L"已隐藏"};
                    float startCatXDip = 0.0f, catPillWDip = kCatW;
                    GetCategoryPillMetrics(startCatXDip, catPillWDip);
                    for (int cIdx = 0; cIdx < kCatCount; ++cIdx) {
                        const float cx0 = px(startCatXDip + static_cast<float>(cIdx) * (catPillWDip + kCatGap));
                        const float cy0 = px(kCatY);
                        const float cw = px(catPillWDip);
                        const float ch = px(kCatH);
                        const bool isSelected =
                            m_viewingHidden ? (cIdx == kCatHiddenIdx) : (static_cast<int>(m_category) == cIdx);
                        const bool isHovered = (m_hoveredCat == cIdx);
                        const D2D1_ROUNDED_RECT cr = D2D1::RoundedRect(
                            D2D1::RectF(cx0, cy0, cx0 + cw, cy0 + ch), ch * 0.48f, ch * 0.48f);
                        if (isSelected) {
                            ctx->FillRoundedRectangle(cr, catActiveBg.get());
                        } else {
                            ctx->FillRoundedRectangle(cr, isHovered ? btnHoverBg.get() : boxBg.get());
                            ctx->DrawRoundedRectangle(cr, boxBorder.get(), 0.8f);
                        }
                        ctx->DrawText(catLabels[cIdx], static_cast<UINT32>(wcslen(catLabels[cIdx])), fmtCat.get(),
                                      D2D1::RectF(cx0, cy0, cx0 + cw, cy0 + ch),
                                      isSelected ? whiteBr.get() : textBr.get());
                    }
                }
            }

            // Windows-style Close button ('X') at top-right corner
            const float closeX = fw - px(kCloseW + 12.0f);
            const float closeY = px(12.0f);
            const float closeW = px(kCloseW);
            const float closeH = px(kCloseH);
            if (m_hoveredClose) {
                ctx->FillRoundedRectangle(
                    D2D1::RoundedRect(D2D1::RectF(closeX, closeY, closeX + closeW, closeY + closeH),
                                      px(8.0f), px(8.0f)),
                    closeHoverBg.get());
            }
            ID2D1SolidColorBrush* xBrush = m_hoveredClose ? closeXBr.get() : textBr.get();
            const float cx = closeX + closeW * 0.5f;
            const float cy = closeY + closeH * 0.5f;
            const float arm = px(5.5f);
            ctx->DrawLine({cx - arm, cy - arm}, {cx + arm, cy + arm}, xBrush, px(1.6f));
            ctx->DrawLine({cx + arm, cy - arm}, {cx - arm, cy + arm}, xBrush, px(1.6f));

            const float footerTop = fh - px(kFooterH);

            ctx->DrawLine({px(20.0f), footerTop}, {fw - px(20.0f), footerTop}, sepBr.get(), 1.0f);

            // Power button, centred in the footer: a ring with the usual top gap plus the stem.
            const float pCx = px(PowerBtnCenterX());
            const float pCy = px(PowerBtnCenterY());
            const float pD = px(kPowerBtnD);
            if (m_hoveredPower) {
                ctx->FillEllipse(D2D1::Ellipse({pCx, pCy}, pD * 0.5f, pD * 0.5f), btnHoverBg.get());
            }
            ID2D1SolidColorBrush* pBr = m_hoveredPower ? catActiveBg.get() : textBr.get();
            const float ringR = px(7.7f);
            ID2D1Factory1* d2d = m_gfx->D2DFactory();
            winrt::com_ptr<ID2D1PathGeometry> ringGeo;
            if (d2d && SUCCEEDED(d2d->CreatePathGeometry(ringGeo.put())) && ringGeo) {
                winrt::com_ptr<ID2D1GeometrySink> sink;
                if (SUCCEEDED(ringGeo->Open(sink.put())) && sink) {
                    // Sweep 300 degrees clockwise from -60 to -120 so the top stays open for the stem.
                    constexpr float kA0 = -1.0471976f;   // -60 deg
                    constexpr float kA1 = -2.0943951f;   // -120 deg
                    const D2D1_POINT_2F arcStart{pCx + ringR * std::cos(kA0), pCy + ringR * std::sin(kA0)};
                    const D2D1_POINT_2F arcEnd{pCx + ringR * std::cos(kA1), pCy + ringR * std::sin(kA1)};
                    sink->BeginFigure(arcStart, D2D1_FIGURE_BEGIN_HOLLOW);
                    sink->AddArc(D2D1::ArcSegment(arcEnd, D2D1::SizeF(ringR, ringR), 0.0f,
                                                  D2D1_SWEEP_DIRECTION_CLOCKWISE, D2D1_ARC_SIZE_LARGE));
                    sink->EndFigure(D2D1_FIGURE_END_OPEN);
                    sink->Close();
                    ctx->DrawGeometry(ringGeo.get(), pBr, px(2.1f));
                }
            }
            ctx->DrawLine({pCx, pCy - ringR - px(2.7f)}, {pCx, pCy + px(0.3f)}, pBr, px(2.1f));

            winrt::com_ptr<IDWriteTextFormat> fmtBtn;
            if (SUCCEEDED(dw->CreateTextFormat(L"Microsoft YaHei UI", nullptr, DWRITE_FONT_WEIGHT_SEMI_BOLD,
                                               DWRITE_FONT_STYLE_NORMAL, DWRITE_FONT_STRETCH_NORMAL, px(12.5f),
                                               L"zh-CN", fmtBtn.put())) &&
                fmtBtn) {
                fmtBtn->SetTextAlignment(DWRITE_TEXT_ALIGNMENT_CENTER);
                fmtBtn->SetParagraphAlignment(DWRITE_PARAGRAPH_ALIGNMENT_CENTER);

                const wchar_t* btnLabels[2] = {L"系统设置", L"任务管理器"};
                const float btnW = px(132.0f);
                const float btnH = px(32.0f);
                const float btnY = footerTop + (px(kFooterH) - btnH) * 0.5f;
                const float btnXs[2] = {px(24.0f), fw - px(24.0f) - btnW};

                for (int i = 0; i < 2; ++i) {
                    const D2D1_ROUNDED_RECT br = D2D1::RoundedRect(
                        D2D1::RectF(btnXs[i], btnY, btnXs[i] + btnW, btnY + btnH), px(8.0f), px(8.0f));
                    ctx->FillRoundedRectangle(br, (m_hoveredFooter == i) ? btnHoverBg.get() : boxBg.get());
                    ctx->DrawText(btnLabels[i], static_cast<UINT32>(wcslen(btnLabels[i])), fmtBtn.get(),
                                  D2D1::RectF(btnXs[i], btnY, btnXs[i] + btnW, btnY + btnH), textBr.get());
                }

                if (m_viewingHidden && m_openFolder == nullptr && !m_hiddenKeys.empty()) {
                    const float rW = px(116.0f);
                    // Sits to the right of the power button so the two never overlap.
                    const float rX = px(PowerBtnCenterX() + kPowerBtnD * 0.5f + 12.0f);
                    const D2D1_ROUNDED_RECT rr = D2D1::RoundedRect(
                        D2D1::RectF(rX, btnY, rX + rW, btnY + btnH), px(8.0f), px(8.0f));
                    ctx->FillRoundedRectangle(rr, m_hoveredRestoreAll ? catActiveHoverBg.get() : catActiveBg.get());
                    const wchar_t* rLbl = L"全部恢复";
                    ctx->DrawText(rLbl, 4, fmtBtn.get(), D2D1::RectF(rX, btnY, rX + rW, btnY + btnH), whiteBr.get());
                }

                if (m_filtered.empty()) {
                    const std::wstring emptyMsg =
                        m_viewingHidden
                            ? (m_query.empty() ? L"暂无已隐藏的应用" : L"未找到匹配的已隐藏应用")
                            : L"未找到匹配的应用";
                    ctx->DrawText(emptyMsg.c_str(), static_cast<UINT32>(emptyMsg.size()), fmtBtn.get(),
                                  D2D1::RectF(0.0f, px(kGridTop), fw, footerTop), subTextBr.get());
                }
            }
        });
    } catch (const winrt::hresult_error& e) {
        LD_LOG(L"AllAppsWindow::RedrawChrome winrt error: 0x%08X", static_cast<unsigned>(e.code().value));
    }
}

void AllAppsWindow::RedrawPageDots() {
    if (!m_comp || !m_pageDotsVisual) return;
    if (m_totalPages <= 1) {
        m_pageDotsVisual.IsVisible(false);
        return;
    }
    try {
        constexpr float kDotsSpanW = 260.0f;
        constexpr float kDotsSpanH = 18.0f;
        const int pxW = std::max(32, static_cast<int>(std::round(kDotsSpanW * m_dpiScale)));
        const int pxH = std::max(12, static_cast<int>(std::round(kDotsSpanH * m_dpiScale)));
        if (!m_pageDotsSurface || m_pageDotsSurfW != pxW || m_pageDotsSurfH != pxH) {
            m_pageDotsSurface = m_comp->CreateDrawingSurface(pxW, pxH);
            if (!m_pageDotsSurface) return;
            m_pageDotsSurfW = pxW;
            m_pageDotsSurfH = pxH;
            m_pageDotsBrush = m_comp->GetCompositor().CreateSurfaceBrush(m_pageDotsSurface);
            m_pageDotsBrush.Stretch(wuc::CompositionStretch::Fill);
            m_pageDotsVisual.Brush(m_pageDotsBrush);
        }
        m_pageDotsVisual.IsVisible(true);

        const bool dark = m_glass.IsDarkEffective();
        const auto px = [&](float dip) { return dip * m_dpiScale; };
        m_comp->Draw(m_pageDotsSurface, pxW, pxH, [&](ID2D1DeviceContext* ctx) {
            winrt::com_ptr<ID2D1SolidColorBrush> dotOn, dotOff;
            ctx->CreateSolidColorBrush(
                dark ? D2D1::ColorF(1.0f, 1.0f, 1.0f, 0.96f) : D2D1::ColorF(0.10f, 0.45f, 0.96f, 0.96f),
                dotOn.put());
            ctx->CreateSolidColorBrush(
                dark ? D2D1::ColorF(1.0f, 1.0f, 1.0f, 0.32f) : D2D1::ColorF(0.0f, 0.0f, 0.0f, 0.26f),
                dotOff.put());
            const float dotGap = px(14.0f);
            const float dotsW = static_cast<float>(m_totalPages - 1) * dotGap;
            const float startDotX = (static_cast<float>(pxW) - dotsW) * 0.5f;
            const float dotY = static_cast<float>(pxH) * 0.5f;
            for (int p = 0; p < m_totalPages; ++p) {
                const float r = (p == m_page) ? px(3.5f) : px(2.6f);
                ctx->FillEllipse(D2D1::Ellipse({startDotX + static_cast<float>(p) * dotGap, dotY}, r, r),
                                 (p == m_page) ? dotOn.get() : dotOff.get());
            }
        });
    } catch (const winrt::hresult_error& e) {
        LD_LOG(L"AllAppsWindow::RedrawPageDots winrt error: 0x%08X", static_cast<unsigned>(e.code().value));
    }
}

void AllAppsWindow::RedrawIndexBar() {
    if (!m_comp || !m_gfx || !m_indexBarVisual) return;
    if (m_visibleInitials.size() <= 1) {
        m_indexBarVisual.IsVisible(false);
        return;
    }

    try {
        m_indexBarVisual.IsVisible(true);
        const int pxW = std::max(64, static_cast<int>(std::round(m_panelW * m_dpiScale)));
        const int pxH = std::max(32, static_cast<int>(std::round(kIndexCanvasH * m_dpiScale)));
        if (!m_indexBarSurface || m_indexBarSurfW != pxW || m_indexBarSurfH != pxH) {
            m_indexBarSurface = m_comp->CreateDrawingSurface(pxW, pxH);
            if (!m_indexBarSurface) return;
            m_indexBarSurfW = pxW;
            m_indexBarSurfH = pxH;
            m_indexBarBrush = m_comp->GetCompositor().CreateSurfaceBrush(m_indexBarSurface);
            m_indexBarBrush.Stretch(wuc::CompositionStretch::Fill);
            m_indexBarVisual.Brush(m_indexBarBrush);
        }

        const bool dark = m_glass.IsDarkEffective();
        IDWriteFactory* dw = m_gfx->DWriteFactory();
        if (!dw) return;
        const auto px = [&](float dip) { return dip * m_dpiScale; };

        m_comp->Draw(m_indexBarSurface, pxW, pxH, [&](ID2D1DeviceContext* ctx) {
            ctx->SetTextAntialiasMode(D2D1_TEXT_ANTIALIAS_MODE_GRAYSCALE);
            D2D1_MATRIX_3X2_F baseTx{};
            ctx->GetTransform(&baseTx);

            winrt::com_ptr<ID2D1SolidColorBrush> boxBg, boxBorder, textBr, whiteBr, catActiveBg, bubbleBg,
                bubbleBorder, shadowBr;
            ctx->CreateSolidColorBrush(
                dark ? D2D1::ColorF(1.0f, 1.0f, 1.0f, 0.14f) : D2D1::ColorF(1.0f, 1.0f, 1.0f, 0.62f),
                boxBg.put());
            ctx->CreateSolidColorBrush(
                dark ? D2D1::ColorF(1.0f, 1.0f, 1.0f, 0.28f) : D2D1::ColorF(1.0f, 1.0f, 1.0f, 0.82f),
                boxBorder.put());
            ctx->CreateSolidColorBrush(
                dark ? D2D1::ColorF(0.97f, 0.98f, 1.0f, 0.98f) : D2D1::ColorF(0.06f, 0.08f, 0.12f, 0.98f),
                textBr.put());
            ctx->CreateSolidColorBrush(D2D1::ColorF(1.0f, 1.0f, 1.0f, 0.99f), whiteBr.put());
            ctx->CreateSolidColorBrush(D2D1::ColorF(0.04f, 0.52f, 1.0f, 0.95f), catActiveBg.put());
            ctx->CreateSolidColorBrush(
                dark ? D2D1::ColorF(0.18f, 0.21f, 0.28f, 0.94f) : D2D1::ColorF(1.0f, 1.0f, 1.0f, 0.95f),
                bubbleBg.put());
            ctx->CreateSolidColorBrush(
                dark ? D2D1::ColorF(1.0f, 1.0f, 1.0f, 0.34f) : D2D1::ColorF(0.0f, 0.0f, 0.0f, 0.12f),
                bubbleBorder.put());
            ctx->CreateSolidColorBrush(D2D1::ColorF(0.0f, 0.0f, 0.0f, dark ? 0.40f : 0.18f), shadowBr.put());

            const int count = static_cast<int>(m_visibleInitials.size());
            const float maxBarW = std::max(160.0f, m_panelW - kIndexBarPadX * 2.0f);
            const float innerPad = 4.0f;
            const float slotWDip = std::min(28.0f, (maxBarW - innerPad * 2.0f) / static_cast<float>(count));
            const float barWDip = slotWDip * static_cast<float>(count) + innerPad * 2.0f;
            const float barXDip = (m_panelW - barWDip) * 0.5f;
            const float localBarY = kIndexCanvasH - kIndexBarH;

            const float barX = px(barXDip);
            const float barW = px(barWDip);
            const float barY = px(localBarY);
            const float barH = px(kIndexBarH);
            const D2D1_ROUNDED_RECT barRr =
                D2D1::RoundedRect(D2D1::RectF(barX, barY, barX + barW, barY + barH), barH * 0.48f, barH * 0.48f);
            ctx->FillRoundedRectangle(barRr, boxBg.get());
            ctx->DrawRoundedRectangle(barRr, boxBorder.get(), 0.8f);

            winrt::com_ptr<IDWriteTextFormat> fmtIdx;
            if (FAILED(dw->CreateTextFormat(L"Microsoft YaHei UI", nullptr, DWRITE_FONT_WEIGHT_BOLD,
                                            DWRITE_FONT_STYLE_NORMAL, DWRITE_FONT_STRETCH_NORMAL, px(18.0f), L"zh-CN",
                                            fmtIdx.put())) ||
                !fmtIdx) {
                return;
            }
            fmtIdx->SetTextAlignment(DWRITE_TEXT_ALIGNMENT_CENTER);
            fmtIdx->SetParagraphAlignment(DWRITE_PARAGRAPH_ALIGNMENT_CENTER);

            std::vector<int> drawOrder(static_cast<size_t>(count));
            for (int s = 0; s < count; ++s) drawOrder[static_cast<size_t>(s)] = s;
            std::stable_sort(drawOrder.begin(), drawOrder.end(), [&](int a, int b) {
                const float sa = (a < static_cast<int>(m_indexSlotScales.size())) ? m_indexSlotScales[a] : 1.0f;
                const float sb = (b < static_cast<int>(m_indexSlotScales.size())) ? m_indexSlotScales[b] : 1.0f;
                if (std::fabs(sa - sb) > 0.005f) return sa < sb;
                return (a != m_hoveredIndexSlot) && (b == m_hoveredIndexSlot);
            });

            for (int s : drawOrder) {
                const wchar_t ch = m_visibleInitials[static_cast<size_t>(s)];
                const bool isSelected = (ch == m_selectedInitial);
                const bool isHov = (m_hoveredIndexSlot == s);
                const float scale =
                    (s < static_cast<int>(m_indexSlotScales.size())) ? m_indexSlotScales[static_cast<size_t>(s)] : 1.0f;
                const float lift =
                    (s < static_cast<int>(m_indexSlotLifts.size())) ? m_indexSlotLifts[static_cast<size_t>(s)] : 0.0f;

                const float cx = px(barXDip + innerPad + (static_cast<float>(s) + 0.5f) * slotWDip);
                const float cy = px(localBarY + kIndexBarH * 0.5f + lift);

                const float pillW = px(std::max(slotWDip - 3.0f, 19.0f * scale));
                const float pillH = px(std::max(kIndexBarH - 5.0f, 19.0f * scale));
                const float rx = std::min(pillW, pillH) * 0.38f;
                const D2D1_ROUNDED_RECT sr = D2D1::RoundedRect(
                    D2D1::RectF(cx - pillW * 0.5f, cy - pillH * 0.5f, cx + pillW * 0.5f, cy + pillH * 0.5f), rx, rx);

                if (isSelected) {
                    if (scale > 1.25f) {
                        const D2D1_ROUNDED_RECT sh = D2D1::RoundedRect(
                            D2D1::RectF(sr.rect.left, sr.rect.top + px(1.8f), sr.rect.right, sr.rect.bottom + px(1.8f)),
                            rx, rx);
                        ctx->FillRoundedRectangle(sh, shadowBr.get());
                    }
                    ctx->FillRoundedRectangle(sr, catActiveBg.get());
                } else if (isHov || scale > 1.18f) {
                    if (scale > 1.25f) {
                        const D2D1_ROUNDED_RECT sh = D2D1::RoundedRect(
                            D2D1::RectF(sr.rect.left, sr.rect.top + px(1.8f), sr.rect.right, sr.rect.bottom + px(1.8f)),
                            rx, rx);
                        ctx->FillRoundedRectangle(sh, shadowBr.get());
                    }
                    ctx->FillRoundedRectangle(sr, bubbleBg.get());
                    ctx->DrawRoundedRectangle(sr, bubbleBorder.get(), px(0.9f));
                }

                const float glyphScale = (11.0f * scale) / 18.0f;
                ctx->SetTransform(D2D1::Matrix3x2F::Scale(glyphScale, glyphScale, {cx, cy}) * baseTx);
                wchar_t lbl[2]{(ch == 0) ? L'全' : ch, 0};
                ID2D1SolidColorBrush* br = isSelected ? whiteBr.get() : textBr.get();
                ctx->DrawText(lbl, 1, fmtIdx.get(), D2D1::RectF(cx - px(16.0f), cy - px(14.0f), cx + px(16.0f), cy + px(14.0f)), br);
                ctx->SetTransform(baseTx);
            }
        });
    } catch (const winrt::hresult_error& e) {
        LD_LOG(L"AllAppsWindow::RedrawIndexBar winrt error: 0x%08X", static_cast<unsigned>(e.code().value));
    }
}

void AllAppsWindow::RebuildPageVisuals() {
    if (!m_comp || !m_gfx || !m_icons || m_tiles.size() < static_cast<size_t>(kPerPage)) return;
    const ULONGLONG rbT0 = GetTickCount64();
    ULONGLONG iconTotal = 0;
    int iconCalls = 0;
    int iconSlow = 0;
    int iconMiss = 0;
    try {
        m_topTileIdx = -1;
        const auto& c = m_comp->GetCompositor();
        const auto px = [&](float dip) { return dip * m_dpiScale; };

        const float indexBarTopDip = m_panelH - kFooterH - kIndexBarBottomGap - kIndexBarH;
        const float gridW = std::max(100.0f, m_panelW - kGridPadX * 2.0f);
        const float gridH = std::max(100.0f, indexBarTopDip - 22.0f - kGridTop);
        const float cellW = gridW / static_cast<float>(kCols);
        const float cellH = gridH / static_cast<float>(kRows);
        const float iconDip = std::max(28.0f, std::min(50.0f, std::min(cellW, cellH) * 0.54f));
        // Decode icons at fisheye peak pixel size so magnified icons stay razor sharp
        const int iconPx = std::clamp(
            static_cast<int>(std::round(iconDip * kFisheyeMaxScale * m_dpiScale)), 48, 128);

        const bool dark = m_glass.IsDarkEffective();
        IDWriteFactory* dw = m_gfx->DWriteFactory();
        if (!dw) return;

        const int lblW = std::max(8, static_cast<int>(std::ceil(px(cellW - 8.0f))));
        const int lblH = std::max(8, static_cast<int>(std::ceil(px(22.0f))));
        if (m_labelCacheW != lblW || m_labelCacheH != lblH || m_labelCacheDark != dark || m_labelCache.size() > 256) {
            m_labelCache.clear();
            m_labelCacheW = lblW;
            m_labelCacheH = lblH;
            m_labelCacheDark = dark;
        }

        winrt::com_ptr<IDWriteTextFormat> fmtLabel;
        auto ensureLabelFormat = [&]() -> bool {
            if (fmtLabel) return true;
            if (FAILED(dw->CreateTextFormat(L"Microsoft YaHei UI", nullptr, DWRITE_FONT_WEIGHT_MEDIUM,
                                            DWRITE_FONT_STYLE_NORMAL, DWRITE_FONT_STRETCH_NORMAL, px(12.0f),
                                            L"zh-CN", fmtLabel.put())) ||
                !fmtLabel) {
                return false;
            }
            fmtLabel->SetTextAlignment(DWRITE_TEXT_ALIGNMENT_CENTER);
            fmtLabel->SetWordWrapping(DWRITE_WORD_WRAPPING_NO_WRAP);
            DWRITE_TRIMMING trim{DWRITE_TRIMMING_GRANULARITY_CHARACTER, 0, 0};
            winrt::com_ptr<IDWriteInlineObject> ellipsis;
            if (SUCCEEDED(dw->CreateEllipsisTrimmingSign(fmtLabel.get(), ellipsis.put())) && ellipsis) {
                fmtLabel->SetTrimming(&trim, ellipsis.get());
            }
            return true;
        };

        const int startIdx = m_page * kPerPage;
        for (int i = 0; i < kPerPage; ++i) {
            auto& t = m_tiles[i];
            const int idx = startIdx + i;
            if (idx >= static_cast<int>(m_filtered.size())) {
                t.active = false;
                t.boundAppKey.clear();
                t.root.IsVisible(false);
                t.icon.Brush(nullptr);
                t.label.Brush(nullptr);
                continue;
            }

            const InstalledApp* app = m_filtered[idx];
            const int col = i % kCols;
            const int row = i / kCols;
            const float cellLeft = kGridPadX + cellW * static_cast<float>(col);
            const float cellTop = kGridTop + cellH * static_cast<float>(row);

            t.active = true;
            t.cellLeft = cellLeft;
            t.cellTop = cellTop;
            t.cellW = cellW;
            t.cellH = cellH;
            t.baseIconDip = iconDip;
            t.restCenterX = cellLeft + cellW * 0.5f;
            t.restCenterY = cellTop + 6.0f + iconDip * 0.5f;
            t.curScale = 1.0f;
            t.curShiftX = 0.0f;
            t.curShiftY = 0.0f;

            t.root.IsVisible(true);
            t.root.Offset({px(cellLeft), px(cellTop), 0.0f});
            t.root.Size({px(cellW), px(cellH)});

            const int badgeCount = app->isFolder ? static_cast<int>(app->children.size()) : 0;
            const std::wstring slotKey = app->parsingName + L"|" + std::to_wstring(iconPx) + L"|f" +
                                         std::to_wstring(badgeCount) + (m_useMacIcons ? L"#m" : L"#w") +
                                         (dark ? L"#d" : L"#l");
            if (t.boundAppKey != slotKey) {
                t.boundAppKey = slotKey;
                const ULONGLONG iconT0 = GetTickCount64();

                const auto iconSurf = m_icons->GetShellAppIcon(app->parsingName, app->name, app->targetPath, iconPx,
                                                               m_useMacIcons, badgeCount);
                if (iconSurf) {
                    auto sb = c.CreateSurfaceBrush(iconSurf);
                    sb.Stretch(wuc::CompositionStretch::Fill);
                    t.icon.Brush(sb);
                } else {
                    t.icon.Brush(nullptr);
                }
                const ULONGLONG icMs = GetTickCount64() - iconT0;
                iconTotal += icMs;
                ++iconCalls;
                if (!iconSurf || icMs >= 30) {
                    ++iconSlow;
                    if (!iconSurf) ++iconMiss;
                }

                auto lit = m_labelCache.find(app->name);
                if (lit == m_labelCache.end() && ensureLabelFormat()) {
                    auto lblSurf = m_comp->CreateDrawingSurface(lblW, lblH);
                    if (lblSurf) {
                        m_comp->Draw(lblSurf, lblW, lblH, [&](ID2D1DeviceContext* ctx) {
                            ctx->SetTextAntialiasMode(D2D1_TEXT_ANTIALIAS_MODE_GRAYSCALE);
                            winrt::com_ptr<ID2D1SolidColorBrush> haloBr, br;
                            ctx->CreateSolidColorBrush(
                                dark ? D2D1::ColorF(0.0f, 0.0f, 0.0f, 0.55f) : D2D1::ColorF(1.0f, 1.0f, 1.0f, 0.65f),
                                haloBr.put());
                            ctx->CreateSolidColorBrush(
                                dark ? D2D1::ColorF(0.97f, 0.98f, 1.0f, 0.98f) : D2D1::ColorF(0.06f, 0.08f, 0.12f, 0.98f),
                                br.put());
                            const float dy = 0.8f * m_dpiScale;
                            ctx->DrawText(app->name.c_str(), static_cast<UINT32>(app->name.size()), fmtLabel.get(),
                                          D2D1::RectF(0.0f, dy, static_cast<float>(lblW), static_cast<float>(lblH) + dy),
                                          haloBr.get());
                            ctx->DrawText(app->name.c_str(), static_cast<UINT32>(app->name.size()), fmtLabel.get(),
                                          D2D1::RectF(0.0f, 0.0f, static_cast<float>(lblW), static_cast<float>(lblH)),
                                          br.get());
                        });
                        auto lsb = c.CreateSurfaceBrush(lblSurf);
                        lit = m_labelCache.emplace(app->name, LabelCacheEntry{std::move(lblSurf), std::move(lsb)}).first;
                    }
                }
                if (lit != m_labelCache.end() && lit->second.brush) {
                    t.label.Brush(lit->second.brush);
                    t.label.Size({static_cast<float>(lblW), static_cast<float>(lblH)});
                } else {
                    t.label.Brush(nullptr);
                }
            }
        }
        ApplyTileTransforms();
        LD_LOG(L"AllApps perf: rebuild tiles done +%llu ms (px=%d, iconCalls=%d, iconMs=%llu, slow=%d, miss=%d)",
               GetTickCount64() - rbT0, iconPx, iconCalls, iconTotal, iconSlow, iconMiss);
    } catch (const winrt::hresult_error& e) {
        LD_LOG(L"AllAppsWindow::RebuildPageVisuals winrt error: 0x%08X", static_cast<unsigned>(e.code().value));
    }
}

void AllAppsWindow::UpdateHoverVisuals() {
    if (!m_comp || !m_hoverHighlight) return;
    const int idx = m_page * kPerPage + m_hoveredTile;
    if (m_hoveredTile < 0 || m_hoveredTile >= kPerPage || idx >= static_cast<int>(m_filtered.size())) {
        m_hoverHighlight.IsVisible(false);
        return;
    }

    try {
        const auto px = [&](float dip) { return dip * m_dpiScale; };
        const float indexBarTopDip = m_panelH - kFooterH - kIndexBarBottomGap - kIndexBarH;
        const float gridW = std::max(100.0f, m_panelW - kGridPadX * 2.0f);
        const float gridH = std::max(100.0f, indexBarTopDip - 22.0f - kGridTop);
        const float cellW = gridW / static_cast<float>(kCols);
        const float cellH = gridH / static_cast<float>(kRows);
        const int col = m_hoveredTile % kCols;
        const int row = m_hoveredTile / kCols;

        const int bw = std::max(8, static_cast<int>(std::round(px(cellW - 6.0f))));
        const int bh = std::max(8, static_cast<int>(std::round(px(cellH - 6.0f))));
        const bool dark = m_glass.IsDarkEffective();
        if (!m_hoverSurface || m_hoverSurfW != bw || m_hoverSurfH != bh || m_hoverDark != dark) {
            auto surf = m_comp->CreateDrawingSurface(bw, bh);
            if (!surf) return;
            m_comp->Draw(surf, bw, bh, [&](ID2D1DeviceContext* ctx) {
                winrt::com_ptr<ID2D1SolidColorBrush> bg;
                ctx->CreateSolidColorBrush(
                    dark ? D2D1::ColorF(1.0f, 1.0f, 1.0f, 0.13f) : D2D1::ColorF(0.0f, 0.0f, 0.0f, 0.08f),
                    bg.put());
                ctx->FillRoundedRectangle(
                    D2D1::RoundedRect(D2D1::RectF(0.0f, 0.0f, static_cast<float>(bw), static_cast<float>(bh)),
                                      px(12.0f), px(12.0f)),
                    bg.get());
            });
            m_hoverSurface = surf;
            m_hoverSurfW = bw;
            m_hoverSurfH = bh;
            m_hoverDark = dark;
            m_hoverBrush = m_comp->GetCompositor().CreateSurfaceBrush(m_hoverSurface);
            m_hoverHighlight.Brush(m_hoverBrush);
        }
        m_hoverHighlight.Size({static_cast<float>(bw), static_cast<float>(bh)});
        m_hoverHighlight.Offset({px(kShadowPad + kGridPadX + cellW * static_cast<float>(col) + 3.0f),
                                 px(kShadowPad + kGridTop + cellH * static_cast<float>(row) + 3.0f), 0.0f});
        m_hoverHighlight.IsVisible(true);

        // Float the hovered tile container above neighbors
        if (m_hoveredTile != m_topTileIdx && m_tilesLayer && m_tiles[m_hoveredTile].root) {
            m_tilesLayer.Children().Remove(m_tiles[m_hoveredTile].root);
            m_tilesLayer.Children().InsertAtTop(m_tiles[m_hoveredTile].root);
            m_topTileIdx = m_hoveredTile;
        }
    } catch (const winrt::hresult_error&) {
    }
}

int AllAppsWindow::HitTestTile(float panelDipX, float panelDipY) const noexcept {
    const float indexBarTopDip = m_panelH - kFooterH - kIndexBarBottomGap - kIndexBarH;
    const float gridW = m_panelW - kGridPadX * 2.0f;
    const float gridH = std::max(100.0f, indexBarTopDip - 22.0f - kGridTop);
    if (panelDipX < kGridPadX || panelDipX >= kGridPadX + gridW ||
        panelDipY < kGridTop || panelDipY >= kGridTop + gridH) {
        return -1;
    }
    const float cellW = gridW / static_cast<float>(kCols);
    const float cellH = gridH / static_cast<float>(kRows);
    const int col = static_cast<int>((panelDipX - kGridPadX) / cellW);
    const int row = static_cast<int>((panelDipY - kGridTop) / cellH);
    const int tile = row * kCols + col;
    const int idx = m_page * kPerPage + tile;
    if (tile >= 0 && tile < kPerPage && idx < static_cast<int>(m_filtered.size())) return tile;
    return -1;
}

void AllAppsWindow::GetSearchBoxRect(float& x, float& y, float& w, float& h) const noexcept {
    w = std::max(120.0f, std::min(400.0f, m_panelW - 160.0f));
    x = (m_panelW - w) * 0.5f;
    y = kSearchY;
    h = kSearchH;
}

bool AllAppsWindow::HitTestSearchBox(float panelDipX, float panelDipY) const noexcept {
    float x = 0.0f, y = 0.0f, w = 0.0f, h = 0.0f;
    GetSearchBoxRect(x, y, w, h);
    return panelDipX >= x && panelDipX <= x + w && panelDipY >= y && panelDipY <= y + h;
}

bool AllAppsWindow::HitTestSearchClear(float panelDipX, float panelDipY) const noexcept {
    if (m_query.empty()) return false;
    float x = 0.0f, y = 0.0f, w = 0.0f, h = 0.0f;
    GetSearchBoxRect(x, y, w, h);
    return panelDipX >= x + w - 30.0f && panelDipX <= x + w - 4.0f &&
           panelDipY >= y + 4.0f && panelDipY <= y + h - 4.0f;
}

void AllAppsWindow::GetCategoryPillMetrics(float& startX, float& pillW) const noexcept {
    const float maxW = std::max(160.0f, m_panelW - 36.0f);
    pillW = std::min(kCatW, (maxW - static_cast<float>(kCatCount - 1) * kCatGap) / static_cast<float>(kCatCount));
    const float totalW = static_cast<float>(kCatCount) * pillW + static_cast<float>(kCatCount - 1) * kCatGap;
    startX = (m_panelW - totalW) * 0.5f;
}

int AllAppsWindow::HitTestCategoryPill(float panelDipX, float panelDipY) const noexcept {
    if (m_openFolder != nullptr) return -1;
    if (panelDipY < kCatY || panelDipY > kCatY + kCatH) return -1;
    float startCatX = 0.0f, catPillW = kCatW;
    GetCategoryPillMetrics(startCatX, catPillW);
    for (int i = 0; i < kCatCount; ++i) {
        const float x0 = startCatX + static_cast<float>(i) * (catPillW + kCatGap);
        if (panelDipX >= x0 && panelDipX <= x0 + catPillW) return i;
    }
    return -1;
}

bool AllAppsWindow::HitTestRestoreAllBtn(float panelDipX, float panelDipY) const noexcept {
    if (!m_viewingHidden || m_openFolder != nullptr || m_hiddenKeys.empty()) return false;
    const float footerTop = m_panelH - kFooterH;
    const float btnW = 116.0f;
    const float btnH = 32.0f;
    const float btnX = PowerBtnCenterX() + kPowerBtnD * 0.5f + 12.0f;
    const float btnY = footerTop + (kFooterH - btnH) * 0.5f;
    return panelDipX >= btnX && panelDipX <= btnX + btnW && panelDipY >= btnY && panelDipY <= btnY + btnH;
}

float AllAppsWindow::PowerBtnCenterX() const noexcept {
    return m_panelW * 0.5f;
}

float AllAppsWindow::PowerBtnCenterY() const noexcept {
    return m_panelH - kFooterH * 0.5f;
}

bool AllAppsWindow::HitTestPowerBtn(float panelDipX, float panelDipY) const noexcept {
    if (m_openFolder != nullptr) return false;
    const float half = kPowerBtnD * 0.5f;
    const float cx = PowerBtnCenterX();
    const float cy = PowerBtnCenterY();
    return panelDipX >= cx - half && panelDipX <= cx + half && panelDipY >= cy - half && panelDipY <= cy + half;
}

bool AllAppsWindow::HitTestBackBtn(float panelDipX, float panelDipY) const noexcept {
    if (m_openFolder == nullptr) return false;
    return panelDipX >= kGridPadX && panelDipX <= kGridPadX + 76.0f &&
           panelDipY >= kCatY && panelDipY <= kCatY + kCatH;
}

bool AllAppsWindow::HitTestCloseBtn(float panelDipX, float panelDipY) const noexcept {
    const float x0 = m_panelW - kCloseW - 12.0f;
    const float y0 = 12.0f;
    return panelDipX >= x0 && panelDipX <= x0 + kCloseW && panelDipY >= y0 && panelDipY <= y0 + kCloseH;
}

int AllAppsWindow::HitTestFooterBtn(float panelDipX, float panelDipY) const noexcept {
    const float footerTop = m_panelH - kFooterH;
    const float btnW = 132.0f;
    const float btnH = 32.0f;
    const float btnY = footerTop + (kFooterH - btnH) * 0.5f;
    if (panelDipY < btnY || panelDipY > btnY + btnH) return -1;
    const float btnXs[2] = {24.0f, m_panelW - 24.0f - btnW};
    for (int i = 0; i < 2; ++i) {
        if (panelDipX >= btnXs[i] && panelDipX <= btnXs[i] + btnW) return i;
    }
    return -1;
}

int AllAppsWindow::HitTestPageArrow(float panelDipX, float panelDipY) const noexcept {
    if (m_totalPages <= 1) return -1;
    const float indexBarTopDip = m_panelH - kFooterH - kIndexBarBottomGap - kIndexBarH;
    const float dotY = indexBarTopDip - 11.0f;
    if (std::fabs(panelDipY - dotY) > 10.0f) return -1;
    const float dotGap = 14.0f;
    const float dotsW = static_cast<float>(m_totalPages - 1) * dotGap;
    const float startX = (m_panelW - dotsW) * 0.5f;
    for (int p = 0; p < m_totalPages; ++p) {
        if (std::fabs(panelDipX - (startX + static_cast<float>(p) * dotGap)) <= 7.0f) return p;
    }
    return -1;
}

wchar_t AllAppsWindow::IndexSlotToChar(int slot) noexcept {
    if (slot <= 0) return 0;
    if (slot <= 26) return static_cast<wchar_t>(L'A' + (slot - 1));
    return L'#';
}

int AllAppsWindow::HitTestIndexRail(float panelDipX, float panelDipY) const noexcept {
    if (m_visibleInitials.size() <= 1) return -1;
    const int count = static_cast<int>(m_visibleInitials.size());
    const float maxBarW = std::max(160.0f, m_panelW - kIndexBarPadX * 2.0f);
    const float innerPad = 4.0f;
    const float slotW = std::min(28.0f, (maxBarW - innerPad * 2.0f) / static_cast<float>(count));
    const float barW = slotW * static_cast<float>(count) + innerPad * 2.0f;
    const float barX = (m_panelW - barW) * 0.5f;
    const float barTop = m_panelH - kFooterH - kIndexBarBottomGap - kIndexBarH;

    if (panelDipX < barX + innerPad || panelDipX >= barX + barW - innerPad ||
        panelDipY < barTop - 2.0f || panelDipY > barTop + kIndexBarH + 2.0f) {
        return -1;
    }
    const int slot = static_cast<int>((panelDipX - (barX + innerPad)) / slotW);
    return std::clamp(slot, 0, count - 1);
}

void AllAppsWindow::LaunchTile(int tileIdx) {
    const int idx = m_page * kPerPage + tileIdx;
    if (idx < 0 || idx >= static_cast<int>(m_filtered.size())) return;
    const InstalledApp* appPtr = m_filtered[idx];
    if (appPtr->isFolder) {
        m_openFolder = appPtr;
        m_savedFolderPage = m_page;
        m_page = 0;
        m_hoveredTile = -1;
        m_hoveredBack = false;
        FilterAndResetPage();
        RedrawChrome();
        RedrawPageDots();
        RedrawIndexBar();
        RebuildPageVisuals();
        UpdateHoverVisuals();
        return;
    }
    // targetPath is the resolved executable (or shell:AppsFolder id); parsingName can be relative to a
    // known folder and is only a fallback.
    const std::wstring launchTarget =
        appPtr->targetPath.empty() ? appPtr->parsingName : appPtr->targetPath;
    Hide();
    LaunchShellApp(launchTarget);
}

void AllAppsWindow::ShowTileContextMenu(int tileIdx, POINT screenPt) {
    const int idx = m_page * kPerPage + tileIdx;
    if (idx < 0 || idx >= static_cast<int>(m_filtered.size()) || !m_menu) return;
    const InstalledApp app = *m_filtered[idx];
    const bool isFolderHidden = app.isFolder && m_hiddenKeys.count(L"folder:" + app.lowerName) > 0;
    const bool isItemHidden = isFolderHidden || (m_hiddenKeys.count(NormalizeKey(app.parsingName)) > 0);
    const bool inHiddenMode = m_viewingHidden && (m_openFolder == nullptr || isItemHidden);

    auto isExistingFsPath = [](const std::wstring& p) -> bool {
        if (p.empty()) return false;
        if (NormalizeKey(p).rfind(L"shell:", 0) == 0) return false;
        if (p.find(L'\\') == std::wstring::npos && !(p.size() >= 2 && p[1] == L':')) return false;
        return GetFileAttributesW(p.c_str()) != INVALID_FILE_ATTRIBUTES;
    };
    auto resolveLocationPath = [&](const InstalledApp& item) -> std::wstring {
        if (item.isFolder && !item.children.empty()) {
            if (isExistingFsPath(item.children[0].targetPath)) return item.children[0].targetPath;
            if (isExistingFsPath(item.children[0].parsingName)) return item.children[0].parsingName;
        }
        if (isExistingFsPath(item.targetPath)) return item.targetPath;
        if (isExistingFsPath(item.parsingName)) return item.parsingName;
        return {};
    };
    const std::wstring locationPath = resolveLocationPath(app);

    std::vector<MacMenuItem> items;
    if (inHiddenMode) {
        items.push_back({kCmdTileUnhide, L"取消隐藏"});
        if (m_hiddenKeys.size() > 1) {
            items.push_back({kCmdTileUnhideAll, L"恢复全部已隐藏"});
        }
        items.push_back({0, L"", true});
        if (app.isFolder && !app.children.empty()) {
            items.push_back({kCmdTileOpen, L"打开文件夹 (" + std::to_wstring(app.children.size()) + L" 项)"});
            items.push_back({kCmdTileOpenPrimary, L"直接打开「" + app.children[0].name + L"」"});
            items.push_back({kCmdTilePin, L"固定「" + app.children[0].name + L"」到程序坞"});
            items.push_back({kCmdTileOpenLocation, L"打开文件所在位置", false, locationPath.empty()});
        } else {
            items.push_back({kCmdTileOpen, L"打开"});
            items.push_back({kCmdTilePin, L"固定到程序坞"});
            items.push_back({kCmdTileOpenLocation, L"打开文件所在位置", false, locationPath.empty()});
            if (CanUninstallApp(app.name, app.targetPath, app.parsingName)) {
                items.push_back({0, L"", true});
                items.push_back({kCmdTileUninstall, L"卸载...", false, false, true});
            }
        }
    } else if (app.isFolder && !app.children.empty()) {
        items.push_back({kCmdTileOpen, L"打开文件夹 (" + std::to_wstring(app.children.size()) + L" 项)"});
        items.push_back({kCmdTileOpenPrimary, L"直接打开「" + app.children[0].name + L"」"});
        items.push_back({kCmdTilePin, L"固定「" + app.children[0].name + L"」到程序坞"});
        items.push_back({kCmdTileOpenLocation, L"打开文件所在位置", false, locationPath.empty()});
        items.push_back({0, L"", true});
        items.push_back({kCmdTileHide, L"隐藏"});
    } else {
        items.push_back({kCmdTileOpen, L"打开"});
        items.push_back({kCmdTilePin, L"固定到程序坞"});
        items.push_back({kCmdTileOpenLocation, L"打开文件所在位置", false, locationPath.empty()});
        items.push_back({0, L"", true});
        items.push_back({kCmdTileHide, L"隐藏"});
        if (CanUninstallApp(app.name, app.targetPath, app.parsingName)) {
            items.push_back({kCmdTileUninstall, L"卸载...", false, false, true});
        }
    }

    DockConfig menuCfg;
    menuCfg.theme = m_theme;
    menuCfg.glassOpacity = m_opacity;

    m_inPopupMenu = true;
    const int cmd = m_menu->ShowModal(m_hwnd, screenPt, items, menuCfg, m_dpiScale);
    m_inPopupMenu = false;

    if (cmd == 0) {
        POINT cur{};
        GetCursorPos(&cur);
        RECT wr{};
        if (GetWindowRect(m_hwnd, &wr) && !PtInRect(&wr, cur)) {
            Hide();
        } else if (m_visible && m_hwnd && IsWindow(m_hwnd)) {
            ActivateAndFocus();
        }
        return;
    }

    if (cmd == kCmdTileOpen) {
        LaunchTile(tileIdx);
    } else if (cmd == kCmdTileOpenPrimary && app.isFolder && !app.children.empty()) {
        Hide();
        const InstalledApp& primary = app.children[0];
        LaunchShellApp(primary.targetPath.empty() ? primary.parsingName : primary.targetPath);
    } else if (cmd == kCmdTilePin && m_cb.onPinApp) {
        const InstalledApp& pinTarget = (app.isFolder && !app.children.empty()) ? app.children[0] : app;
        m_cb.onPinApp(pinTarget);
        if (m_visible && m_hwnd) ActivateAndFocus();
    } else if (cmd == kCmdTileOpenLocation && !locationPath.empty()) {
        Hide();
        OpenFileLocation(locationPath);
    } else if (cmd == kCmdTileHide) {
        InstalledApp hideApp = app;
        if (app.isFolder) {
            hideApp.parsingName = L"folder:" + app.lowerName;
        }
        m_hiddenKeys.insert(NormalizeKey(hideApp.parsingName));
        if (m_cb.onHideApp) m_cb.onHideApp(hideApp);
        m_hoveredTile = -1;
        RefreshAllViews();
        if (m_visible && m_hwnd) ActivateAndFocus();
    } else if (cmd == kCmdTileUnhide) {
        m_hiddenKeys.erase(NormalizeKey(app.parsingName));
        if (app.isFolder) {
            m_hiddenKeys.erase(L"folder:" + app.lowerName);
        }
        if (m_cb.onUnhideApp) m_cb.onUnhideApp(app);
        m_hoveredTile = -1;
        RefreshAllViews();
        if (m_visible && m_hwnd) ActivateAndFocus();
    } else if (cmd == kCmdTileUnhideAll) {
        m_hiddenKeys.clear();
        if (m_cb.onRestoreAllHidden) m_cb.onRestoreAllHidden();
        m_hoveredTile = -1;
        RefreshAllViews();
        if (m_visible && m_hwnd) ActivateAndFocus();
    } else if (cmd == kCmdTileUninstall) {
        m_inPopupMenu = true;
        const std::wstring msg = L"确定要卸载「" + app.name + L"」吗？";
        const int res = MessageBoxW(m_hwnd, msg.c_str(), L"LiteDock 卸载确认", MB_YESNO | MB_ICONQUESTION);
        m_inPopupMenu = false;
        if (res == IDYES) {
            InvalidateCatalog();
            Hide();
            UninstallApp(nullptr, app.name, app.targetPath, app.parsingName);
        } else if (m_visible && m_hwnd) {
            ActivateAndFocus();
        }
    }
}

void AllAppsWindow::ShowPowerMenu() {
    if (!m_menu || !m_hwnd) return;

    const std::vector<MacMenuItem> items = {
        {kCmdPowerSleep, L"睡眠"},
        {kCmdPowerLock, L"锁屏"},
        {0, L"", true},
        {kCmdPowerRestart, L"重新启动..."},
        {kCmdPowerShutdown, L"关机...", false, false, true},
    };

    DockConfig menuCfg;
    menuCfg.theme = m_theme;
    menuCfg.glassOpacity = m_opacity;

    // Anchor at the button's bottom edge, shifted left so the menu reads as centred under it. MacMenuWindow
    // flips the menu up or left by itself when the monitor edge is close.
    constexpr float kMenuWidthGuess = 190.0f;
    POINT anchor{
        static_cast<LONG>(std::lround((kShadowPad + PowerBtnCenterX() - kMenuWidthGuess * 0.5f) * m_dpiScale)),
        static_cast<LONG>(std::lround(
            (kShadowPad + PowerBtnCenterY() + kPowerBtnD * 0.5f + 6.0f) * m_dpiScale)),
    };
    ClientToScreen(m_hwnd, &anchor);

    m_inPopupMenu = true;
    const int cmd = m_menu->ShowModal(m_hwnd, anchor, items, menuCfg, m_dpiScale);
    m_inPopupMenu = false;

    if (cmd == 0) {
        if (m_visible && IsWindow(m_hwnd)) ActivateAndFocus();
        return;
    }

    switch (cmd) {
        case kCmdPowerSleep:
            Hide();
            ExecutePowerAction(PowerAction::Sleep, nullptr);
            break;
        case kCmdPowerLock:
            Hide();
            ExecutePowerAction(PowerAction::Lock, nullptr);
            break;
        case kCmdPowerRestart:
        case kCmdPowerShutdown:
            // The confirmation box takes focus away from this window; keep it alive so the dialog does not
            // lose its owner halfway through.
            m_inPopupMenu = true;
            ExecutePowerAction(cmd == kCmdPowerRestart ? PowerAction::Restart : PowerAction::Shutdown, m_hwnd);
            m_inPopupMenu = false;
            if (m_visible && IsWindow(m_hwnd)) ActivateAndFocus();
            break;
        default:
            break;
    }
}

void AllAppsWindow::ActivateAndFocus() {
    if (!m_hwnd || !IsWindow(m_hwnd)) return;
    const ULONGLONG t0 = GetTickCount64();
    AllowSetForegroundWindow(ASFW_ANY);
    const BOOL fgOk = SetForegroundWindow(m_hwnd);
    const ULONGLONG t1 = GetTickCount64();
    if (!fgOk) {
        // Never block the open on AttachThreadInput: it waits on the foreground thread's message queue and
        // cost ~190 ms whenever the caller did not own the foreground (hotkey / programmatic open).
        // SwitchToThisWindow takes effect immediately; the window is already topmost, so a refused
        // activation only costs the first keystroke, which activates it anyway.
        SwitchToThisWindow(m_hwnd, TRUE);
    }
    const ULONGLONG t2 = GetTickCount64();
    SetFocus(m_hwnd);
    const ULONGLONG t3 = GetTickCount64();
    if (t3 - t0 >= 8) {
        LD_LOG(L"AllApps perf: activate fgOk=%d setfg=%llu switch=%llu focus=%llu", fgOk ? 1 : 0, t1 - t0,
               t2 - t1, t3 - t2);
    }
}

void AllAppsWindow::UpdateImePosition() {
    if (!m_hwnd) return;
    HIMC himc = ImmGetContext(m_hwnd);
    if (!himc) return;

    float sbX = 0.0f, sbY = 0.0f, sbW = 0.0f, sbH = 0.0f;
    GetSearchBoxRect(sbX, sbY, sbW, sbH);
    const LONG boxLeftPx = static_cast<LONG>((kShadowPad + sbX) * m_dpiScale);
    const LONG boxTopPx = static_cast<LONG>((kShadowPad + sbY) * m_dpiScale);
    const LONG boxRightPx = static_cast<LONG>((kShadowPad + sbX + sbW) * m_dpiScale);
    const LONG boxBotPx = static_cast<LONG>((kShadowPad + sbY + sbH) * m_dpiScale);

    float caretDipOffset = 34.0f;
    const std::wstring fullText = m_query + m_imeComp;
    if (!fullText.empty() && m_gfx && m_gfx->DWriteFactory()) {
        winrt::com_ptr<IDWriteTextFormat> fmt;
        winrt::com_ptr<IDWriteTextLayout> tl;
        if (SUCCEEDED(m_gfx->DWriteFactory()->CreateTextFormat(L"Microsoft YaHei UI", nullptr,
                                                               DWRITE_FONT_WEIGHT_NORMAL, DWRITE_FONT_STYLE_NORMAL,
                                                               DWRITE_FONT_STRETCH_NORMAL, 13.5f, L"zh-CN",
                                                               fmt.put())) &&
            fmt &&
            SUCCEEDED(m_gfx->DWriteFactory()->CreateTextLayout(fullText.c_str(), static_cast<UINT32>(fullText.size()),
                                                               fmt.get(), 2000.0f, sbH, tl.put())) &&
            tl) {
            float endX = 0.0f, dummyY = 0.0f;
            DWRITE_HIT_TEST_METRICS htm{};
            tl->HitTestTextPosition(static_cast<UINT32>(fullText.size()), FALSE, &endX, &dummyY, &htm);
            caretDipOffset = std::min(sbW - 34.0f, 32.0f + endX);
        }
    }
    const LONG caretPxX = static_cast<LONG>((kShadowPad + sbX + caretDipOffset) * m_dpiScale);

    COMPOSITIONFORM cf{};
    cf.dwStyle = CFS_POINT;
    cf.ptCurrentPos.x = caretPxX;
    cf.ptCurrentPos.y = boxBotPx + static_cast<LONG>(4.0f * m_dpiScale);
    ImmSetCompositionWindow(himc, &cf);

    CANDIDATEFORM cand{};
    cand.dwIndex = 0;
    cand.dwStyle = CFS_CANDIDATEPOS;
    cand.ptCurrentPos.x = caretPxX;
    cand.ptCurrentPos.y = boxBotPx + static_cast<LONG>(4.0f * m_dpiScale);
    cand.rcArea = RECT{boxLeftPx, boxTopPx, boxRightPx, boxBotPx};
    ImmSetCandidateWindow(himc, &cand);

    ImmReleaseContext(m_hwnd, himc);
}

LRESULT CALLBACK AllAppsWindow::WndProc(HWND hwnd, UINT msg, WPARAM wParam, LPARAM lParam) {
    AllAppsWindow* self = nullptr;
    if (msg == WM_NCCREATE) {
        auto* cs = reinterpret_cast<CREATESTRUCTW*>(lParam);
        self = static_cast<AllAppsWindow*>(cs->lpCreateParams);
        SetWindowLongPtrW(hwnd, GWLP_USERDATA, reinterpret_cast<LONG_PTR>(self));
        self->m_hwnd = hwnd;
    } else {
        self = reinterpret_cast<AllAppsWindow*>(GetWindowLongPtrW(hwnd, GWLP_USERDATA));
    }
    if (self) return self->HandleMessage(msg, wParam, lParam);
    return DefWindowProcW(hwnd, msg, wParam, lParam);
}

LRESULT AllAppsWindow::HandleMessage(UINT msg, WPARAM wParam, LPARAM lParam) {
    try {
        switch (msg) {
            case WM_ACTIVATE:
                if (LOWORD(wParam) == WA_INACTIVE) {
                    if (m_visible && !m_inPopupMenu && (GetTickCount64() - m_openedTick) >= 250) {
                        Hide();
                    }
                } else {
                    if (GetFocus() != m_hwnd) {
                        SetFocus(m_hwnd);
                    }
                }
                return 0;

            case WM_SETFOCUS:
                m_hasFocus = true;
                m_caretVisible = true;
                SetTimer(m_hwnd, kTimerCaretBlink, 530, nullptr);
                UpdateImePosition();
                RedrawChrome();
                return 0;

            case WM_KILLFOCUS:
                m_hasFocus = false;
                m_caretVisible = false;
                KillTimer(m_hwnd, kTimerCaretBlink);
                m_imeComp.clear();
                RedrawChrome();
                return 0;

            case WM_LITEDOCK_ACTIVATE_LATER:
                if (!m_visible) return 0;
                ActivateAndFocus();
                if (GetFocus() == m_hwnd) {
                    m_hasFocus = true;
                    m_caretVisible = true;
                    SetTimer(m_hwnd, kTimerCaretBlink, 530, nullptr);
                    RedrawChrome();
                }
                return 0;

            case WM_LITEDOCK_CATALOG_UPDATED: {
                if (!m_visible || !m_catalogLoaded) return 0;
                std::vector<InstalledApp> fresh;
                {
                    std::lock_guard<std::mutex> lock(m_prewarmMutex);
                    fresh = m_prewarmedApps;
                }
                if (fresh.empty()) return 0;
                bool same = fresh.size() == m_allApps.size();
                for (size_t i = 0; same && i < fresh.size(); ++i) {
                    same = fresh[i].parsingName == m_allApps[i].parsingName && fresh[i].name == m_allApps[i].name;
                }
                if (same) return 0;
                m_allApps = std::move(fresh);
                FilterAndResetPage();
                RedrawChrome();
                RedrawPageDots();
                RedrawIndexBar();
                RebuildPageVisuals();
                m_pageVisualsValid = true;
                UpdateHoverVisuals();
                if (m_cb.onRequestFrame) m_cb.onRequestFrame();
                return 0;
            }

            case WM_TIMER:
                if (wParam == kTimerCatalogRetry) {                    if (!m_catalogPending) {
                        KillTimer(m_hwnd, kTimerCatalogRetry);
                        return 0;
                    }
                    AdoptPrewarmedCatalogIfReady();
                    if (!m_catalogLoaded && ++m_catalogRetries > 240) {
                        // The prewarm thread never delivered (it failed or is wedged). Last resort: pay the
                        // enumeration cost on the UI thread instead of leaving an empty grid forever.
                        m_allApps = EnumerateInstalledApps();
                        m_catalogLoaded = true;
                        LD_LOG(L"AllApps catalog fallback enumeration: %zu apps", m_allApps.size());
                    }
                    if (m_catalogLoaded) {
                        m_catalogPending = false;
                        KillTimer(m_hwnd, kTimerCatalogRetry);
                        LD_LOG(L"AllApps catalog adopted after %d retries (%zu apps)", m_catalogRetries,
                               m_allApps.size());
                        FilterAndResetPage();
                        RedrawChrome();
                        RedrawPageDots();
                        RedrawIndexBar();
                        RebuildPageVisuals();
                        m_pageVisualsValid = true;
                        UpdateHoverVisuals();
                        if (m_cb.onRequestFrame) m_cb.onRequestFrame();
                    }
                    return 0;
                }
                if (wParam == kTimerCaretBlink) {
                    if (m_visible && m_hasFocus) {
                        m_caretVisible = !m_caretVisible;
                        RedrawChrome();
                    }
                    return 0;
                }
                break;

            case WM_SETCURSOR:
                if (LOWORD(lParam) == HTCLIENT) {
                    POINT cur{};
                    GetCursorPos(&cur);
                    ScreenToClient(m_hwnd, &cur);
                    const float pxDip = static_cast<float>(cur.x) / m_dpiScale - kShadowPad;
                    const float pyDip = static_cast<float>(cur.y) / m_dpiScale - kShadowPad;
                    const bool onText = HitTestSearchBox(pxDip, pyDip) && !HitTestSearchClear(pxDip, pyDip);
                    SetCursor(LoadCursorW(nullptr, onText ? IDC_IBEAM : IDC_ARROW));
                    return TRUE;
                }
                break;

            case WM_IME_SETCONTEXT:
                lParam &= ~static_cast<LPARAM>(ISC_SHOWUICOMPOSITIONWINDOW);
                break;

            case WM_IME_STARTCOMPOSITION:
                UpdateImePosition();
                m_imeComp.clear();
                return 0;

            case WM_IME_COMPOSITION: {
                HIMC himc = ImmGetContext(m_hwnd);
                bool queryChanged = false;
                bool compChanged = false;
                if (himc) {
                    if (lParam & GCS_RESULTSTR) {
                        const LONG bytes = ImmGetCompositionStringW(himc, GCS_RESULTSTR, nullptr, 0);
                        if (bytes > 0) {
                            std::wstring res(static_cast<size_t>(bytes) / sizeof(wchar_t), L'\0');
                            ImmGetCompositionStringW(himc, GCS_RESULTSTR, res.data(), bytes);
                            while (!res.empty() && res.back() == L'\0') res.pop_back();
                            for (wchar_t c : res) {
                                if (c >= 0x20 && c != 0x7F) {
                                    m_query.push_back(c);
                                    queryChanged = true;
                                }
                            }
                        }
                        if (!m_imeComp.empty()) {
                            m_imeComp.clear();
                            compChanged = true;
                        }
                    }
                    if (lParam & GCS_COMPSTR) {
                        const LONG bytes = ImmGetCompositionStringW(himc, GCS_COMPSTR, nullptr, 0);
                        std::wstring nextComp;
                        if (bytes > 0) {
                            nextComp.resize(static_cast<size_t>(bytes) / sizeof(wchar_t), L'\0');
                            ImmGetCompositionStringW(himc, GCS_COMPSTR, nextComp.data(), bytes);
                            while (!nextComp.empty() && nextComp.back() == L'\0') nextComp.pop_back();
                        }
                        if (nextComp != m_imeComp) {
                            m_imeComp = std::move(nextComp);
                            compChanged = true;
                        }
                    } else if (lParam == 0 && !m_imeComp.empty()) {
                        m_imeComp.clear();
                        compChanged = true;
                    }
                    ImmReleaseContext(m_hwnd, himc);
                }
                if (queryChanged) {
                    m_selectedInitial = 0;
                    m_page = 0;
                    m_caretVisible = true;
                    SetTimer(m_hwnd, kTimerCaretBlink, 530, nullptr);
                    RefreshAllViews();
                    UpdateImePosition();
                } else if (compChanged) {
                    m_caretVisible = true;
                    RedrawChrome();
                    UpdateImePosition();
                }
                return 0;
            }

            case WM_IME_ENDCOMPOSITION:
                if (!m_imeComp.empty()) {
                    m_imeComp.clear();
                    RedrawChrome();
                }
                return 0;

            case WM_CHAR: {
                const wchar_t ch = static_cast<wchar_t>(wParam);
                if (ch == VK_ESCAPE) {
                    return 0;
                }
                if (ch == VK_RETURN) {
                    if (!m_filtered.empty()) LaunchTile(0);
                    return 0;
                }
                if (ch == VK_BACK) {
                    if (!m_query.empty()) {
                        m_query.pop_back();
                        m_selectedInitial = 0;
                        m_page = 0;
                        m_caretVisible = true;
                        SetTimer(m_hwnd, kTimerCaretBlink, 530, nullptr);
                        RefreshAllViews();
                        UpdateImePosition();
                    } else if (m_openFolder != nullptr) {
                        m_openFolder = nullptr;
                        m_page = m_savedFolderPage;
                        m_hoveredTile = -1;
                        m_hoveredBack = false;
                        RefreshAllViews();
                    }
                    return 0;
                }
                if (ch >= 0x20 && ch != 0x7F) {
                    m_query.push_back(ch);
                    m_selectedInitial = 0;
                    m_page = 0;
                    m_caretVisible = true;
                    SetTimer(m_hwnd, kTimerCaretBlink, 530, nullptr);
                    RefreshAllViews();
                    UpdateImePosition();
                    return 0;
                }
                return 0;
            }

            case WM_KEYDOWN:
                if (wParam == VK_ESCAPE) {
                    if (!m_query.empty() || !m_imeComp.empty()) {
                        m_query.clear();
                        m_imeComp.clear();
                        m_selectedInitial = 0;
                        m_page = 0;
                        m_caretVisible = true;
                        SetTimer(m_hwnd, kTimerCaretBlink, 530, nullptr);
                        RefreshAllViews();
                        UpdateImePosition();
                    } else if (m_openFolder != nullptr) {
                        m_openFolder = nullptr;
                        m_page = m_savedFolderPage;
                        m_hoveredTile = -1;
                        m_hoveredBack = false;
                        RefreshAllViews();
                    } else {
                        Hide();
                    }
                    return 0;
                }
                if (wParam == 'V' && (GetKeyState(VK_CONTROL) & 0x8000)) {
                    if (OpenClipboard(m_hwnd)) {
                        HANDLE hData = GetClipboardData(CF_UNICODETEXT);
                        if (hData) {
                            const wchar_t* txt = static_cast<const wchar_t*>(GlobalLock(hData));
                            if (txt) {
                                bool added = false;
                                for (size_t i = 0; txt[i] != L'\0' && m_query.size() < 128; ++i) {
                                    if (txt[i] >= 0x20 && txt[i] != 0x7F) {
                                        m_query.push_back(txt[i]);
                                        added = true;
                                    }
                                }
                                GlobalUnlock(hData);
                                if (added) {
                                    m_selectedInitial = 0;
                                    m_page = 0;
                                    m_caretVisible = true;
                                    SetTimer(m_hwnd, kTimerCaretBlink, 530, nullptr);
                                    RefreshAllViews();
                                    UpdateImePosition();
                                }
                            }
                        }
                        CloseClipboard();
                    }
                    return 0;
                }
                if ((wParam == VK_DELETE || (wParam == VK_BACK && (GetKeyState(VK_CONTROL) & 0x8000))) &&
                    !m_query.empty()) {
                    m_query.clear();
                    m_imeComp.clear();
                    m_selectedInitial = 0;
                    m_page = 0;
                    m_caretVisible = true;
                    SetTimer(m_hwnd, kTimerCaretBlink, 530, nullptr);
                    RefreshAllViews();
                    UpdateImePosition();
                    return 0;
                }
                if (wParam == VK_LEFT && m_page > 0) {
                    SwitchPage(m_page - 1, -1);
                    return 0;
                }
                if (wParam == VK_RIGHT && m_page + 1 < m_totalPages) {
                    SwitchPage(m_page + 1, 1);
                    return 0;
                }
                break;

            case WM_MOUSEWHEEL:
                HandlePageWheel(GET_WHEEL_DELTA_WPARAM(wParam), false);
                return 0;

            case WM_MOUSEHWHEEL:
                HandlePageWheel(GET_WHEEL_DELTA_WPARAM(wParam), true);
                return 0;

            case WM_LBUTTONDOWN: {
                if (GetForegroundWindow() != m_hwnd || GetFocus() != m_hwnd) {
                    ActivateAndFocus();
                }
                const float panelX = static_cast<float>(GET_X_LPARAM(lParam)) / m_dpiScale - kShadowPad;
                const float panelY = static_cast<float>(GET_Y_LPARAM(lParam)) / m_dpiScale - kShadowPad;
                if (HitTestSearchBox(panelX, panelY)) {
                    m_caretVisible = true;
                    SetTimer(m_hwnd, kTimerCaretBlink, 530, nullptr);
                    UpdateImePosition();
                    RedrawChrome();
                    return 0;
                }
                const float indexBarTopDip = m_panelH - kFooterH - kIndexBarBottomGap - kIndexBarH;
                const float gridW = m_panelW - kGridPadX * 2.0f;
                const float gridH = std::max(100.0f, indexBarTopDip - 22.0f - kGridTop);
                if (m_totalPages > 1 && panelX >= kGridPadX && panelX < kGridPadX + gridW &&
                    panelY >= kGridTop && panelY < kGridTop + gridH) {
                    m_gridMouseDown = true;
                    m_pageDragging = false;
                    m_dragStartDipX = panelX;
                    m_dragStartDipY = panelY;
                }
                return 0;
            }

            case WM_MOUSEMOVE: {
                TRACKMOUSEEVENT tme{sizeof(tme), TME_LEAVE, m_hwnd, 0};
                TrackMouseEvent(&tme);
                const float panelX = static_cast<float>(GET_X_LPARAM(lParam)) / m_dpiScale - kShadowPad;
                const float panelY = static_cast<float>(GET_Y_LPARAM(lParam)) / m_dpiScale - kShadowPad;

                if (m_gridMouseDown) {
                    const float dx = panelX - m_dragStartDipX;
                    const float dy = panelY - m_dragStartDipY;
                    if (!m_pageDragging && std::fabs(dx) > 14.0f && std::fabs(dx) > std::fabs(dy) * 1.25f) {
                        m_pageDragging = true;
                        SetCapture(m_hwnd);
                        m_hoveredTile = -1;
                        UpdateHoverVisuals();
                    }
                    if (m_pageDragging) {
                        float clampedDx = dx;
                        if ((dx > 0.0f && m_page == 0) || (dx < 0.0f && m_page + 1 >= m_totalPages)) {
                            clampedDx = dx * 0.30f;
                        }
                        m_pageSlideOffsetX = clampedDx;
                        m_pageSlideAlpha = 1.0f - std::min(0.28f, std::fabs(clampedDx) / 360.0f);
                        ApplyPageLayerTransform();
                        return 0;
                    }
                }

                const int tile = HitTestTile(panelX, panelY);
                const int catH = HitTestCategoryPill(panelX, panelY);
                const bool backH = HitTestBackBtn(panelX, panelY);
                const bool closeH = HitTestCloseBtn(panelX, panelY);
                const int footH = HitTestFooterBtn(panelX, panelY);
                const int idxH = HitTestIndexRail(panelX, panelY);
                const bool searchH = HitTestSearchBox(panelX, panelY);
                const bool clearH = HitTestSearchClear(panelX, panelY);
                const bool restoreH = HitTestRestoreAllBtn(panelX, panelY);
                const bool powerH = HitTestPowerBtn(panelX, panelY);

                const float indexBarTopDip = m_panelH - kFooterH - kIndexBarBottomGap - kIndexBarH;
                const float gridW = m_panelW - kGridPadX * 2.0f;
                const float gridH = std::max(100.0f, indexBarTopDip - 22.0f - kGridTop);
                const bool inGrid = (panelX >= kGridPadX && panelX < kGridPadX + gridW &&
                                     panelY >= kGridTop && panelY < kGridTop + gridH);
                if (inGrid) {
                    m_gridHoverActive = true;
                    m_hoverDipX = panelX;
                    m_hoverDipY = panelY;
                    m_gridHoverStrength.target = 1.0f;
                    m_tileAnimMoving = true;
                    if (m_cb.onRequestFrame) m_cb.onRequestFrame();
                } else if (m_gridHoverActive) {
                    m_gridHoverActive = false;
                    m_gridHoverStrength.target = 0.0f;
                    m_tileAnimMoving = true;
                    if (m_cb.onRequestFrame) m_cb.onRequestFrame();
                }

                if (idxH >= 0) {
                    m_indexHoverActive = true;
                    m_indexHoverDipX = panelX;
                    m_indexHoverStrength.target = 1.0f;
                    m_indexAnimMoving = true;
                    if (m_cb.onRequestFrame) m_cb.onRequestFrame();
                } else if (m_indexHoverActive) {
                    m_indexHoverActive = false;
                    m_indexHoverStrength.target = 0.0f;
                    m_indexAnimMoving = true;
                    if (m_cb.onRequestFrame) m_cb.onRequestFrame();
                }

                if (tile != m_hoveredTile) {
                    m_hoveredTile = tile;
                    UpdateHoverVisuals();
                }
                if (idxH != m_hoveredIndexSlot) {
                    m_hoveredIndexSlot = idxH;
                    RedrawIndexBar();
                }
                if (catH != m_hoveredCat || backH != m_hoveredBack || closeH != m_hoveredClose ||
                    footH != m_hoveredFooter || searchH != m_hoveredSearch || clearH != m_hoveredSearchClear ||
                    restoreH != m_hoveredRestoreAll || powerH != m_hoveredPower) {
                    m_hoveredCat = catH;
                    m_hoveredBack = backH;
                    m_hoveredClose = closeH;
                    m_hoveredFooter = footH;
                    m_hoveredSearch = searchH;
                    m_hoveredSearchClear = clearH;
                    m_hoveredRestoreAll = restoreH;
                    m_hoveredPower = powerH;
                    RedrawChrome();
                }
                return 0;
            }

            case WM_MOUSELEAVE:
                if (m_gridHoverActive) {
                    m_gridHoverActive = false;
                    m_gridHoverStrength.target = 0.0f;
                    m_tileAnimMoving = true;
                    if (m_cb.onRequestFrame) m_cb.onRequestFrame();
                }
                if (m_indexHoverActive) {
                    m_indexHoverActive = false;
                    m_indexHoverStrength.target = 0.0f;
                    m_indexAnimMoving = true;
                    if (m_cb.onRequestFrame) m_cb.onRequestFrame();
                }
                if (m_hoveredTile != -1) {
                    m_hoveredTile = -1;
                    UpdateHoverVisuals();
                }
                if (m_hoveredIndexSlot != -1) {
                    m_hoveredIndexSlot = -1;
                    RedrawIndexBar();
                }
                if (m_hoveredCat != -1 || m_hoveredBack || m_hoveredClose || m_hoveredFooter != -1 ||
                    m_hoveredSearch || m_hoveredSearchClear || m_hoveredRestoreAll || m_hoveredPower) {
                    m_hoveredCat = -1;
                    m_hoveredBack = false;
                    m_hoveredClose = false;
                    m_hoveredFooter = -1;
                    m_hoveredSearch = false;
                    m_hoveredSearchClear = false;
                    m_hoveredRestoreAll = false;
                    m_hoveredPower = false;
                    RedrawChrome();
                }
                return 0;

            case WM_LBUTTONUP: {
                const float panelX = static_cast<float>(GET_X_LPARAM(lParam)) / m_dpiScale - kShadowPad;
                const float panelY = static_cast<float>(GET_Y_LPARAM(lParam)) / m_dpiScale - kShadowPad;

                const bool wasDragging = m_pageDragging;
                m_gridMouseDown = false;
                m_pageDragging = false;
                if (wasDragging) {
                    if (GetCapture() == m_hwnd) ReleaseCapture();
                    const float dx = panelX - m_dragStartDipX;
                    if (dx < -54.0f && m_page + 1 < m_totalPages) {
                        SwitchPage(m_page + 1, 1);
                    } else if (dx > 54.0f && m_page > 0) {
                        SwitchPage(m_page - 1, -1);
                    } else {
                        m_pageSlideMoving = true;
                        if (m_cb.onRequestFrame) m_cb.onRequestFrame();
                    }
                    return 0;
                }

                if (panelX < 0.0f || panelX > m_panelW || panelY < 0.0f || panelY > m_panelH) {
                    Hide();
                    return 0;
                }
                if (HitTestCloseBtn(panelX, panelY)) {
                    Hide();
                    return 0;
                }
                if (HitTestSearchClear(panelX, panelY)) {
                    m_query.clear();
                    m_imeComp.clear();
                    m_selectedInitial = 0;
                    m_page = 0;
                    m_hoveredSearchClear = false;
                    m_caretVisible = true;
                    SetTimer(m_hwnd, kTimerCaretBlink, 530, nullptr);
                    RefreshAllViews();
                    UpdateImePosition();
                    return 0;
                }
                if (HitTestSearchBox(panelX, panelY)) {
                    ActivateAndFocus();
                    m_caretVisible = true;
                    SetTimer(m_hwnd, kTimerCaretBlink, 530, nullptr);
                    UpdateImePosition();
                    RedrawChrome();
                    return 0;
                }
                if (HitTestRestoreAllBtn(panelX, panelY)) {
                    m_hiddenKeys.clear();
                    if (m_cb.onRestoreAllHidden) m_cb.onRestoreAllHidden();
                    m_hoveredTile = -1;
                    m_hoveredRestoreAll = false;
                    RefreshAllViews();
                    return 0;
                }
                if (HitTestBackBtn(panelX, panelY)) {
                    m_openFolder = nullptr;
                    m_page = m_savedFolderPage;
                    m_hoveredTile = -1;
                    m_hoveredBack = false;
                    RefreshAllViews();
                    return 0;
                }
                const int catHit = HitTestCategoryPill(panelX, panelY);
                if (catHit >= 0) {
                    if (catHit == kCatHiddenIdx) {
                        if (!m_viewingHidden) {
                            m_viewingHidden = true;
                            m_selectedInitial = 0;
                            m_page = 0;
                            m_hoveredTile = -1;
                            RefreshAllViews();
                        }
                    } else {
                        const AppCategory nextCat = static_cast<AppCategory>(catHit);
                        if (m_viewingHidden || nextCat != m_category) {
                            m_viewingHidden = false;
                            m_category = nextCat;
                            m_selectedInitial = 0;
                            m_page = 0;
                            m_hoveredTile = -1;
                            RefreshAllViews();
                        }
                    }
                    return 0;
                }
                const int idxHit = HitTestIndexRail(panelX, panelY);
                if (idxHit >= 0 && idxHit < static_cast<int>(m_visibleInitials.size())) {
                    const wchar_t tapped = m_visibleInitials[static_cast<size_t>(idxHit)];
                    const wchar_t nextInit = (tapped == m_selectedInitial) ? 0 : tapped;
                    if (nextInit != m_selectedInitial) {
                        m_selectedInitial = nextInit;
                        m_page = 0;
                        m_hoveredTile = -1;
                        RefreshAllViews();
                    }
                    return 0;
                }
                const int pageHit = HitTestPageArrow(panelX, panelY);
                if (pageHit >= 0 && pageHit != m_page) {
                    SwitchPage(pageHit, (pageHit > m_page) ? 1 : -1);
                    return 0;
                }
                if (HitTestPowerBtn(panelX, panelY)) {
                    ShowPowerMenu();
                    return 0;
                }
                const int footHit = HitTestFooterBtn(panelX, panelY);
                if (footHit == 0) {
                    Hide();
                    ShellExecuteW(nullptr, L"open", L"ms-settings:", nullptr, nullptr, SW_SHOWNORMAL);
                    return 0;
                }
                if (footHit == 1) {
                    Hide();
                    LaunchApp(L"taskmgr.exe");
                    return 0;
                }
                const int tile = HitTestTile(panelX, panelY);
                if (tile >= 0) {
                    LaunchTile(tile);
                    return 0;
                }
                return 0;
            }

            case WM_CAPTURECHANGED:
                if (m_pageDragging || m_gridMouseDown) {
                    m_gridMouseDown = false;
                    m_pageDragging = false;
                    m_pageSlideMoving = true;
                    if (m_cb.onRequestFrame) m_cb.onRequestFrame();
                }
                return 0;

            case WM_RBUTTONUP: {
                const float panelX = static_cast<float>(GET_X_LPARAM(lParam)) / m_dpiScale - kShadowPad;
                const float panelY = static_cast<float>(GET_Y_LPARAM(lParam)) / m_dpiScale - kShadowPad;
                const int tile = HitTestTile(panelX, panelY);
                if (tile >= 0) {
                    POINT sp{GET_X_LPARAM(lParam), GET_Y_LPARAM(lParam)};
                    ClientToScreen(m_hwnd, &sp);
                    ShowTileContextMenu(tile, sp);
                }
                return 0;
            }
        }
    } catch (const winrt::hresult_error& e) {
        LD_LOG(L"AllAppsWindow::HandleMessage winrt error: 0x%08X", static_cast<unsigned>(e.code().value));
    } catch (const std::exception& e) {
        LD_LOG(L"AllAppsWindow::HandleMessage std::exception: %S", e.what());
    } catch (...) {
        LD_LOG(L"AllAppsWindow::HandleMessage unknown exception");
    }
    return DefWindowProcW(m_hwnd, msg, wParam, lParam);
}

}  // namespace litedock

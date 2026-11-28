#include "pch.h"

#include "core/Config.h"
#include "core/Log.h"
#include "core/Prefetch.h"
#include "dock/DockWindow.h"
#include "resource.h"
#include "shell/AppLauncher.h"

#include <thread>

namespace litedock {

namespace {

constexpr wchar_t kVisualClass[] = L"LiteDockVisualWindow";
constexpr wchar_t kInputClass[] = L"LiteDockInputWindow";

constexpr UINT WM_LITEDOCK_WIN_EVENT = WM_APP + 42;
constexpr UINT WM_LITEDOCK_ICON_READY = WM_APP + 61;
constexpr UINT WM_LITEDOCK_LUMA_READY = WM_APP + 62;
constexpr UINT WM_LITEDOCK_DEFERRED_SCAN = WM_APP + 63;

// Startup phases are logged with their elapsed time: "the dock takes long after a reboot" is otherwise
// impossible to tell apart from "the icons take long after a reboot". Written to
// %LOCALAPPDATA%\LiteDock\cache\startup.log and truncated on every run, so a cold-boot complaint can be
// diagnosed later without asking for a special build or a --debug-log restart.
LARGE_INTEGER g_startupFreq{};
LARGE_INTEGER g_startupTick{};
HANDLE g_startupLog = INVALID_HANDLE_VALUE;
double g_startupPrevMs = 0.0;

void StartupBegin() {
    QueryPerformanceFrequency(&g_startupFreq);
    QueryPerformanceCounter(&g_startupTick);

    const std::wstring dir = ResolveCacheDir();
    if (dir.empty()) return;
    std::error_code ec;
    std::filesystem::create_directories(dir, ec);
    if (ec) return;
    const std::wstring path = (std::filesystem::path(dir) / L"startup.log").wstring();
    g_startupLog = CreateFileW(path.c_str(), GENERIC_WRITE, FILE_SHARE_READ, nullptr, CREATE_ALWAYS,
                               FILE_ATTRIBUTE_NORMAL, nullptr);
    if (g_startupLog != INVALID_HANDLE_VALUE) {
        // System uptime at process start: comparing it with the logon timestamp tells whether the logon
        // task really fired in parallel with explorer or was queued behind it.
        wchar_t head[160]{};
        const int n = swprintf_s(head, L"---- process started %llu ms into this boot ----\r\n",
                                 static_cast<unsigned long long>(GetTickCount64()));
        DWORD written = 0;
        WriteFile(g_startupLog, head, static_cast<DWORD>(n * sizeof(wchar_t)), &written, nullptr);
    }
}

void StartupEnd() {
    if (g_startupLog != INVALID_HANDLE_VALUE) {
        CloseHandle(g_startupLog);
        g_startupLog = INVALID_HANDLE_VALUE;
    }
}

void StartupMark(const wchar_t* phase) {
    if (!g_startupTick.QuadPart) return;
    LARGE_INTEGER now{};
    QueryPerformanceCounter(&now);
    const double ms = static_cast<double>(now.QuadPart - g_startupTick.QuadPart) * 1000.0 /
                      static_cast<double>(g_startupFreq.QuadPart);
    LD_LOG(L"startup %7.1f ms  %s", ms, phase);
    if (g_startupLog != INVALID_HANDLE_VALUE) {
        wchar_t line[320]{};
        const int n = swprintf_s(line, L"%8.1f ms  (+%6.1f)  %s\r\n", ms, ms - g_startupPrevMs, phase);
        g_startupPrevMs = ms;
        DWORD written = 0;
        WriteFile(g_startupLog, line, static_cast<DWORD>(n * sizeof(wchar_t)), &written, nullptr);
    }
}
constexpr UINT_PTR kTimerDebounceSync = 1;
constexpr UINT_PTR kTimerIdleTrim = 2;
constexpr UINT_PTR kTimerAutoHideDelay = 3;
constexpr UINT_PTR kTimerFullscreenCheck = 4;
constexpr UINT_PTR kTimerDeviceCheck = 5;
constexpr UINT_PTR kTimerWatchdog = 6;
constexpr UINT_PTR kTimerAutoStartSync = 7;
constexpr UINT_PTR kTimerPriorityRestore = 8;
constexpr UINT_PTR kTimerHideTaskbar = 9;
constexpr UINT_PTR kTimerTestAllApps = 10;
constexpr int kHotkeyToggleTaskbar = 1;
constexpr int kHotkeyOpenSettings = 2;
constexpr int kHotkeyAllApps = 3;

constexpr int kCmdOpen = 1001;
constexpr int kCmdNewWindow = 1002;
constexpr int kCmdPinToggle = 1003;
constexpr int kCmdOpenFolder = 1004;
constexpr int kCmdCloseWindow = 1005;
constexpr int kCmdOpenRecycle = 1006;
constexpr int kCmdEmptyRecycle = 1007;
constexpr int kCmdAllApps = 1008;
constexpr int kCmdSettings = 1009;
constexpr int kCmdToggleTaskbar = 1010;
constexpr int kCmdExit = 1011;

}  // namespace

DockWindow::~DockWindow() {
    Shutdown();
}

bool DockWindow::Initialize(HINSTANCE hInst, bool keepTaskbarFlag) {
    StartupBegin();
    m_hInst = hInst;
    // Queue the cache reads on a helper thread: the mapping walk costs a couple of hundred milliseconds on
    // a cold volume, and D3D device creation is about to occupy this thread anyway. Both finish well
    // before the first icon is bound.
    std::thread([]() { PrefetchStartupData(); }).detach();
    StartupMark(L"prefetch queued");

    m_configPath = ResolveConfigPath();
    m_config = LoadConfig(m_configPath);
    if (keepTaskbarFlag) {
        m_config.hideTaskbar = false;
    }
    StartupMark(L"config loaded");

    // Deferred: creating the Task Scheduler COM object loads taskschd.dll, a cold-start cost that has no
    // business sitting in front of the first frame.
    m_model.LoadFromConfig(m_config);

    WNDCLASSEXW wcVis{};
    wcVis.cbSize = sizeof(wcVis);
    wcVis.hInstance = hInst;
    wcVis.lpfnWndProc = &DockWindow::VisualWndProc;
    wcVis.lpszClassName = kVisualClass;
    RegisterClassExW(&wcVis);

    WNDCLASSEXW wcIn{};
    wcIn.cbSize = sizeof(wcIn);
    wcIn.hInstance = hInst;
    wcIn.hCursor = LoadCursorW(nullptr, IDC_ARROW);
    wcIn.hIcon = static_cast<HICON>(LoadImageW(hInst, MAKEINTRESOURCEW(IDI_LITEDOCK_APP), IMAGE_ICON,
                                               GetSystemMetrics(SM_CXICON), GetSystemMetrics(SM_CYICON), 0));
    wcIn.hIconSm = static_cast<HICON>(LoadImageW(hInst, MAKEINTRESOURCEW(IDI_LITEDOCK_APP), IMAGE_ICON,
                                                 GetSystemMetrics(SM_CXSMICON), GetSystemMetrics(SM_CYSMICON), 0));
    wcIn.lpfnWndProc = &DockWindow::InputWndProc;
    wcIn.lpszClassName = kInputClass;
    RegisterClassExW(&wcIn);

    m_monitor = MonitorFromPoint(POINT{0, 0}, MONITOR_DEFAULTTOPRIMARY);
    UpdateMonitorMetrics();

    const int canvasW = static_cast<int>(std::ceil(m_canvasWidthDip * m_dpiScale));
    const int canvasH = static_cast<int>(std::ceil(m_canvasHeightDip * m_dpiScale));

    m_visualHwnd = CreateWindowExW(
        WS_EX_NOREDIRECTIONBITMAP | WS_EX_LAYERED | WS_EX_TRANSPARENT | WS_EX_TOOLWINDOW |
            WS_EX_TOPMOST | WS_EX_NOACTIVATE,
        kVisualClass, L"LiteDockVisual", WS_POPUP,
        m_originXPx, m_originYPx, canvasW, canvasH, nullptr, nullptr, hInst, this);
    if (!m_visualHwnd) return false;

    m_inputHwnd = CreateWindowExW(
        WS_EX_NOREDIRECTIONBITMAP | WS_EX_TOOLWINDOW | WS_EX_TOPMOST | WS_EX_NOACTIVATE,
        kInputClass, L"LiteDock", WS_POPUP,
        m_originXPx, m_originYPx, 200, 64, nullptr, nullptr, hInst, this);
    if (!m_inputHwnd) return false;

    if (!m_gfx.Initialize()) return false;
    if (!m_comp.Initialize(m_visualHwnd, m_gfx)) return false;
    StartupMark(L"d3d/dcomp ready");

    m_icons.Initialize(m_gfx, m_comp);
    m_icons.SetNotifyTarget(m_inputHwnd, WM_LITEDOCK_ICON_READY);
    // Cached value only: a cold wallpaper decode used to sit between process start and first paint.
    const float cachedLuma = LoadCachedWallpaperLuminance();
    FrostedGlassPlate::UpdateWallpaperLuminance(cachedLuma);
    StartupMark(L"icon loader + luma cache");

    const auto& c = m_comp.GetCompositor();
    m_glass.Initialize(m_comp, 4.5f, GlassSurfaceKind::DockPill);
    m_glass.ApplyTheme(m_config.theme, m_config.glassOpacity, m_dpiScale);

    m_itemsLayer = c.CreateContainerVisual();
    m_tooltipRoot = c.CreateContainerVisual();
    m_tooltipBg = c.CreateSpriteVisual();
    m_tooltipRoot.Children().InsertAtTop(m_tooltipBg);
    m_tooltipRoot.Opacity(0.0f);

    m_comp.Root().Children().InsertAtTop(m_glass.Visual());
    m_comp.Root().Children().InsertAtTop(m_itemsLayer);
    m_comp.Root().Children().InsertAtTop(m_tooltipRoot);
    StartupMark(L"glass + layers ready");

    CreateSharedSurfaces();
    StartupMark(L"shared surfaces ready");

    m_tracker.Initialize(m_inputHwnd, {m_visualHwnd, m_inputHwnd});
    m_taskbar.Initialize(hInst);
    m_taskbar.SetMonitor(m_monitor);
    m_taskbar.SetEdgeGuardBelow(m_inputHwnd);
    StartupMark(L"taskbar manager ready");

    m_menu.Initialize(hInst, m_gfx, m_comp);
    m_topBar.Initialize(hInst, m_gfx, m_comp, m_menu, {
        [this]() { ToggleAllApps(); },
        [this]() { OpenSettings(); },
        [this]() { ToggleSystemTaskbar(); },
        [this](GlassTheme nextTheme) {
            DockConfig nextCfg = m_config;
            nextCfg.theme = nextTheme;
            ApplyConfigChange(nextCfg, true);
        },
        []() {
            LD_LOG(L"exit: top bar menu quit command");
            PostQuitMessage(0);
        },
        [this]() { ScheduleIdleTrim(); },
        [this](bool collapsed) {
            m_config.topBarTrayCollapsed = collapsed;
            SaveConfig(m_configPath, m_config);
        },
        [this](const std::vector<std::wstring>& hiddenTray) {
            m_config.hiddenTrayApps = hiddenTray;
            SaveConfig(m_configPath, m_config);
        },
        [this](bool dnd) {
            m_config.doNotDisturb = dnd;
            SaveConfig(m_configPath, m_config);
        },
        [this](uint64_t wm) {
            m_config.clearedNotifWatermark = wm;
            SaveConfig(m_configPath, m_config);
        },
    });
    m_topBar.ApplyConfig(m_monitor, m_config, m_dpiScale);
    StartupMark(L"top bar ready");
    m_allApps.Initialize(hInst, m_gfx, m_comp, m_icons, m_menu, {
        [this](const InstalledApp& app) {
            PinnedApp p;
            p.name = app.name;
            p.path = app.targetPath;
            p.appId = NormalizeKey(app.targetPath);
            if (m_model.PinApp(p, m_model.AppRangeEnd())) {
                m_config.pinned = m_model.ExportPinned();
                SaveConfig(m_configPath, m_config);
                SyncVisualSlots();
                RequestFrame();
            }
        },
        [this](const InstalledApp& app) {
            const std::wstring key = NormalizeKey(app.parsingName);
            if (!key.empty() &&
                std::find(m_config.hiddenApps.begin(), m_config.hiddenApps.end(), key) == m_config.hiddenApps.end()) {
                m_config.hiddenApps.push_back(key);
                SaveConfig(m_configPath, m_config);
            }
        },
        [this](const InstalledApp& app) {
            const std::wstring key = NormalizeKey(app.parsingName);
            const std::wstring folderKey = app.isFolder ? (L"folder:" + app.lowerName) : std::wstring{};
            auto& vec = m_config.hiddenApps;
            const size_t before = vec.size();
            vec.erase(std::remove_if(vec.begin(), vec.end(), [&](const std::wstring& k) {
                return (!key.empty() && k == key) || (!folderKey.empty() && k == folderKey);
            }), vec.end());
            if (vec.size() != before) {
                SaveConfig(m_configPath, m_config);
            }
        },
        [this]() {
            if (!m_config.hiddenApps.empty()) {
                m_config.hiddenApps.clear();
                SaveConfig(m_configPath, m_config);
            }
        },
        [this]() { RequestFrame(); },
        [this]() {
            UpdateDockAutoHideState();
            ScheduleIdleTrim();
        },
    });

    // Register OLE Drop Target on input window
    m_dropTarget = new DockDropTarget({
        [this](POINT screenPt) {
            POINT local = screenPt;
            ScreenToClient(m_visualHwnd, &local);
            const float lx = static_cast<float>(local.x) / m_dpiScale;
            m_hoverActive = true;
            m_hoverX = lx;
            m_hoverStrength.target = 0.65f;
            m_dropGapSlot = m_lastLayout.ComputeDropSlot(lx, m_model.FirstAppIndex(), m_model.AppCount());
            RequestFrame();
        },
        [this]() {
            m_dropGapSlot = -1;
            m_hoverActive = false;
            m_hoverStrength.target = 0.0f;
            RequestFrame();
        },
        [this](const std::vector<std::wstring>& paths, POINT screenPt) {
            POINT local = screenPt;
            ScreenToClient(m_visualHwnd, &local);
            const float lx = static_cast<float>(local.x) / m_dpiScale;
            int slot = m_lastLayout.ComputeDropSlot(lx, m_model.FirstAppIndex(), m_model.AppCount());
            bool changed = false;
            for (const auto& p : paths) {
                if (auto resolved = ResolveDroppedFile(p)) {
                    if (m_model.PinApp(*resolved, slot)) {
                        ++slot;
                        changed = true;
                    }
                }
            }
            m_dropGapSlot = -1;
            m_hoverActive = false;
            m_hoverStrength.target = 0.0f;
            if (changed) {
                m_config.pinned = m_model.ExportPinned();
                SaveConfig(m_configPath, m_config);
                SyncVisualSlots();
            }
            RequestFrame();
        },
    });
    RegisterDragDrop(m_inputHwnd, m_dropTarget);
    StartupMark(L"all apps + drop target ready");

    m_shellHookMsg = RegisterWindowMessageW(L"SHELLHOOK");
    m_taskbarCreatedMsg = RegisterWindowMessageW(L"TaskbarCreated");
    RegisterHotKey(m_inputHwnd, kHotkeyToggleTaskbar, MOD_CONTROL | MOD_ALT, 'T');
    RegisterHotKey(m_inputHwnd, kHotkeyOpenSettings, MOD_CONTROL | MOD_ALT, VK_OEM_COMMA);
    RegisterHotKey(m_inputHwnd, kHotkeyAllApps, MOD_ALT, VK_SPACE);

    SyncFullscreenTimer();
    // Independent of the fullscreen option: a lost rendering device has to be noticed while idle too.
    SetTimer(m_inputHwnd, kTimerDeviceCheck, 2000, nullptr);
    UpdateLayoutAndVisuals();
    StartupMark(L"layout + cached icons");

    ShowWindow(m_visualHwnd, SW_SHOWNOACTIVATE);
    ShowWindow(m_inputHwnd, SW_SHOWNOACTIVATE);
    StartupMark(L"first frame shown");

    // The window scan walks every top-level window and resolves each owner's image path; on a cold boot
    // that costs far more than the pinned icons the first frame needs. Deferring it by one message keeps
    // it out of the logon-to-visible-dock path.
    PostMessageW(m_inputHwnd, WM_LITEDOCK_DEFERRED_SCAN, 0, 0);
    // Hiding the taskbar goes through ABM_SETSTATE, a synchronous round-trip into explorer that can block
    // for over half a second while the shell is still starting. It has nothing to do with the first frame,
    // so it runs after the dock is already on screen.
    if (m_config.hideTaskbar) {
        SetTimer(m_inputHwnd, kTimerHideTaskbar, 300, nullptr);
    }
    SetTimer(m_inputHwnd, kTimerAutoStartSync, 8000, nullptr);
    SetTimer(m_inputHwnd, kTimerPriorityRestore, 5000, nullptr);

    if (cachedLuma < 0.0f) {
        RefreshWallpaperLuminanceAsync();
    }
    m_allApps.PrewarmAsync(
        m_monitor, m_config, m_dpiScale, m_config.iconSize + static_cast<float>(m_config.bottomMargin) + 22.0f);
    ScheduleIdleTrim();
    return true;
}

void DockWindow::RefreshWallpaperLuminanceAsync() {
    HWND target = m_inputHwnd;
    if (!target) return;
    std::thread([target]() {
        const HRESULT hrCom = CoInitializeEx(nullptr, COINIT_MULTITHREADED);
        float luma = -1.0f;
        winrt::com_ptr<IWICImagingFactory> wic;
        if (SUCCEEDED(CoCreateInstance(CLSID_WICImagingFactory, nullptr, CLSCTX_INPROC_SERVER,
                                       IID_PPV_ARGS(wic.put()))) &&
            wic) {
            luma = SampleTopBarWallpaperLuminance(wic.get());
        }
        if (luma >= 0.0f) {
            StoreWallpaperLuminance(luma);
            PostMessageW(target, WM_LITEDOCK_LUMA_READY,
                         static_cast<WPARAM>(std::lround(luma * 1000.0f)), 0);
        }
        if (SUCCEEDED(hrCom)) CoUninitialize();
    }).detach();
}

void DockWindow::CreateSharedSurfaces() {
    auto makePillSurface = [&](float coreDipW, float coreDipH, D2D1_COLOR_F outerColor, float outerExpandDip,
                               D2D1_COLOR_F coreColor) {
        const float padDip = 1.5f;
        const float totalDipW = coreDipW + padDip * 2.0f;
        const float totalDipH = coreDipH + padDip * 2.0f;
        const int surfW = std::max(16, static_cast<int>(std::round(totalDipW * m_dpiScale * 2.0f)));
        const int surfH = std::max(8, static_cast<int>(std::round(totalDipH * m_dpiScale * 2.0f)));
        auto surf = m_comp.CreateDrawingSurface(surfW, surfH);
        m_comp.Draw(surf, surfW, surfH, [&](ID2D1DeviceContext* ctx) {
            winrt::com_ptr<ID2D1SolidColorBrush> outerBr, coreBr;
            ctx->CreateSolidColorBrush(outerColor, outerBr.put());
            ctx->CreateSolidColorBrush(coreColor, coreBr.put());
            const float sx = static_cast<float>(surfW) / totalDipW;
            const float sy = static_cast<float>(surfH) / totalDipH;
            const D2D1_RECT_F outerR{
                (padDip - outerExpandDip) * sx,
                (padDip - outerExpandDip) * sy,
                (padDip + coreDipW + outerExpandDip) * sx,
                (padDip + coreDipH + outerExpandDip) * sy,
            };
            const float outerRad = (coreDipH * 0.5f + outerExpandDip) * sy;
            ctx->FillRoundedRectangle(D2D1::RoundedRect(outerR, outerRad, outerRad), outerBr.get());

            const D2D1_RECT_F coreR{
                padDip * sx,
                padDip * sy,
                (padDip + coreDipW) * sx,
                (padDip + coreDipH) * sy,
            };
            const float coreRad = (coreDipH * 0.5f) * sy;
            ctx->FillRoundedRectangle(D2D1::RoundedRect(coreR, coreRad, coreRad), coreBr.get());
        });
        return surf;
    };

    m_dotSurface = makePillSurface(
        9.5f, 3.0f, D2D1::ColorF(0.0f, 0.0f, 0.0f, 0.30f), 0.65f, D2D1::ColorF(0.95f, 0.97f, 1.0f, 0.90f));
    m_dotActiveSurface = makePillSurface(
        13.5f, 3.2f, D2D1::ColorF(0.42f, 0.78f, 1.0f, 0.48f), 1.0f, D2D1::ColorF(1.0f, 1.0f, 1.0f, 0.99f));
    m_dotMinimizedSurface = makePillSurface(
        10.5f, 3.2f, D2D1::ColorF(0.06f, 0.48f, 1.0f, 0.50f), 1.0f, D2D1::ColorF(0.14f, 0.62f, 1.0f, 1.0f));

    const int sepW = std::max(4, static_cast<int>(std::round(2.0f * m_dpiScale)));
    const int sepH = std::max(24, static_cast<int>(std::round(36.0f * m_dpiScale)));
    m_sepSurface = m_comp.CreateDrawingSurface(sepW, sepH);
    m_comp.Draw(m_sepSurface, sepW, sepH, [&](ID2D1DeviceContext* ctx) {
        winrt::com_ptr<ID2D1SolidColorBrush> br;
        ctx->CreateSolidColorBrush(D2D1::ColorF(1.0f, 1.0f, 1.0f, 0.38f), br.put());
        ctx->FillRoundedRectangle(
            D2D1::RoundedRect(D2D1::RectF(0.0f, 0.0f, static_cast<float>(sepW), static_cast<float>(sepH)),
                              sepW * 0.5f, sepW * 0.5f),
            br.get());
    });
}

bool DockWindow::ShouldHideDock() const noexcept {
    if (!m_config.hideDockOnFullscreen || !m_fgFullscreenOrMax) return false;
    if (m_dockEdgeRevealed || m_hoverActive || m_dragging || m_inContextMenu || m_allApps.IsVisible()) {
        return false;
    }
    return true;
}

void DockWindow::UpdateDockAutoHideState() {
    if (!m_config.hideDockOnFullscreen || !m_fgFullscreenOrMax) {
        m_dockEdgeRevealed = false;
        if (m_inputHwnd) KillTimer(m_inputHwnd, kTimerAutoHideDelay);
    }
    const float nextTarget = ShouldHideDock() ? 1.0f : 0.0f;
    if (std::fabs(m_dockHideProgress.target - nextTarget) > 0.01f) {
        m_dockHideProgress.target = nextTarget;
        if (nextTarget > 0.5f) {
            m_hoverActive = false;
            m_hoverStrength.target = 0.0f;
            m_hoveredIndex = -1;
        }
        RequestFrame();
    }
}

void DockWindow::SyncFullscreenTimer() {
    if (!m_inputHwnd) return;
    if (m_config.hideDockOnFullscreen) {
        SetTimer(m_inputHwnd, kTimerFullscreenCheck, 350, nullptr);
    } else {
        KillTimer(m_inputHwnd, kTimerFullscreenCheck);
        m_dockEdgeRevealed = false;
    }
}

void DockWindow::Shutdown() {
    if (m_shuttingDown) return;
    m_shuttingDown = true;

    SetKeepAwakeEnabled(false);
    // The prewarm thread writes into IconLoader, so it has to stop before the loader does.
    m_allApps.Shutdown();
    m_icons.Shutdown();
    m_topBar.Shutdown();
    m_settingsDlg.Close();

    if (m_inputHwnd) {
        KillTimer(m_inputHwnd, kTimerDebounceSync);
        KillTimer(m_inputHwnd, kTimerIdleTrim);
        KillTimer(m_inputHwnd, kTimerAutoHideDelay);
        KillTimer(m_inputHwnd, kTimerFullscreenCheck);
        KillTimer(m_inputHwnd, kTimerDeviceCheck);
        KillTimer(m_inputHwnd, kTimerWatchdog);
        KillTimer(m_inputHwnd, kTimerAutoStartSync);
        KillTimer(m_inputHwnd, kTimerPriorityRestore);
        KillTimer(m_inputHwnd, kTimerHideTaskbar);
        UnregisterHotKey(m_inputHwnd, kHotkeyToggleTaskbar);
        UnregisterHotKey(m_inputHwnd, kHotkeyOpenSettings);
        UnregisterHotKey(m_inputHwnd, kHotkeyAllApps);
        RevokeDragDrop(m_inputHwnd);
    }
    if (m_dropTarget) {
        m_dropTarget->Release();
        m_dropTarget = nullptr;
    }

    m_tracker.Shutdown();
    m_taskbar.RestoreSystemTaskbars();
    StartupEnd();

    if (m_inputHwnd) {
        DestroyWindow(m_inputHwnd);
        m_inputHwnd = nullptr;
    }
    if (m_visualHwnd) {
        DestroyWindow(m_visualHwnd);
        m_visualHwnd = nullptr;
    }
}

void DockWindow::UpdateMonitorMetrics() {
    if (!m_monitor) m_monitor = MonitorFromPoint(POINT{0, 0}, MONITOR_DEFAULTTOPRIMARY);
    MONITORINFO mi{sizeof(mi)};
    GetMonitorInfoW(m_monitor, &mi);

    UINT dx = 96, dy = 96;
    if (FAILED(GetDpiForMonitor(m_monitor, MDT_EFFECTIVE_DPI, &dx, &dy))) {
        dx = GetDpiForSystem();
    }
    m_dpi = dx;
    m_dpiScale = static_cast<float>(dx) / 96.0f;

    const int monW = mi.rcMonitor.right - mi.rcMonitor.left;
    const int monH = mi.rcMonitor.bottom - mi.rcMonitor.top;
    m_canvasWidthDip = static_cast<float>(monW) / m_dpiScale;
    m_canvasHeightDip = std::min(210.0f, static_cast<float>(monH) / m_dpiScale);

    const int canvasPxH = static_cast<int>(std::ceil(m_canvasHeightDip * m_dpiScale));
    m_originXPx = mi.rcMonitor.left;
    m_originYPx = mi.rcMonitor.bottom - canvasPxH;

    if (m_visualHwnd) {
        SetWindowPos(m_visualHwnd, HWND_TOPMOST, m_originXPx, m_originYPx, monW, canvasPxH,
                     SWP_NOACTIVATE);
    }
}

void DockWindow::RefreshWindowList() {
    auto groups = m_tracker.CollectGroups();
    if (m_model.SyncRunningWindows(groups)) {
        SyncVisualSlots();
        RequestFrame();
    }
    m_topBar.UpdateActiveApp();
    const bool exclusiveFs = WindowTracker::IsForegroundFullscreen(m_monitor);
    m_taskbar.SetFullscreenPaused(exclusiveFs);
    m_topBar.SetFullscreenPaused(exclusiveFs);
    m_fgFullscreenOrMax = exclusiveFs || WindowTracker::IsForegroundFullscreenOrMaximized(m_monitor);
    UpdateDockAutoHideState();
}

void DockWindow::SyncVisualSlots() {
    if (!m_itemsLayer) return;
    const auto& c = m_comp.GetCompositor();
    const auto& items = m_model.Items();
    const int iconPx = std::clamp(static_cast<int>(std::round(m_config.iconSize * m_config.magnifyScale * m_dpiScale)),
                                  48, 128);

    std::unordered_map<uint64_t, VisualSlot> existing;
    for (auto& s : m_slots) {
        existing[s.itemId] = std::move(s);
    }
    m_slots.clear();
    m_itemsLayer.Children().RemoveAll();

    for (const auto& item : items) {
        VisualSlot slot;
        auto it = existing.find(item.id);
        if (it != existing.end()) {
            slot = std::move(it->second);
        } else {
            slot.itemId = item.id;
            slot.container = c.CreateContainerVisual();
            if (item.kind == DockItemKind::Separator) {
                slot.sep = c.CreateSpriteVisual();
                auto sb = c.CreateSurfaceBrush(m_sepSurface);
                sb.Stretch(wuc::CompositionStretch::Fill);
                slot.sep.Brush(sb);
                slot.container.Children().InsertAtTop(slot.sep);
            } else {
                slot.icon = c.CreateSpriteVisual();
                slot.dot = c.CreateSpriteVisual();
                slot.container.Children().InsertAtTop(slot.icon);
                slot.container.Children().InsertAtTop(slot.dot);
            }
        }

        if (item.kind == DockItemKind::Launchpad) {
            const std::wstring wantKey = L"launchpad@" + std::to_wstring(iconPx) +
                                         (m_config.useMacIcons ? L"#mac" : L"#win");
            if (slot.boundIconKey != wantKey) {
                if (auto surf = m_icons.GetLaunchpadIcon(iconPx, m_config.useMacIcons)) {
                    auto sb = c.CreateSurfaceBrush(surf);
                    sb.Stretch(wuc::CompositionStretch::Fill);
                    slot.icon.Brush(sb);
                    slot.boundIconKey = wantKey;
                }
            }
            slot.dot.IsVisible(false);
        } else if (item.kind == DockItemKind::App) {
            HWND sample = item.windows.empty() ? nullptr : item.windows.front();
            const std::wstring wantKey = item.appKey + L"#" + std::to_wstring(iconPx) +
                                         (sample ? L"#w" : L"#p") +
                                         (m_config.useMacIcons ? L"#mac" : L"#win");
            if (slot.boundIconKey != wantKey) {
                if (auto surf = m_icons.GetAppIconCached(item.appKey, item.path, item.name, iconPx,
                                                         m_config.useMacIcons)) {
                    auto sb = c.CreateSurfaceBrush(surf);
                    sb.Stretch(wuc::CompositionStretch::Fill);
                    slot.icon.Brush(sb);
                    slot.boundIconKey = wantKey;
                    slot.iconMissing = false;
                } else {
                    // Never block the first frame on the shell namespace: latch the key and let the
                    // background loader post the pixels back (WM_LITEDOCK_ICON_READY).
                    slot.boundIconKey = wantKey;
                    slot.iconMissing = true;
                    m_icons.RequestAppIcon(item.appKey, item.path, item.name, iconPx, m_config.useMacIcons);
                }
            }
            if (item.running) {
                wuc::CompositionDrawingSurface dotSurf =
                    item.minimized ? m_dotMinimizedSurface : (item.active ? m_dotActiveSurface : m_dotSurface);
                auto sb = c.CreateSurfaceBrush(dotSurf);
                sb.Stretch(wuc::CompositionStretch::Fill);
                slot.dot.Brush(sb);
                slot.dot.IsVisible(true);
            } else {
                slot.dot.IsVisible(false);
            }
        } else if (item.kind == DockItemKind::RecycleBin) {
            bool full = false;
            if (auto surf = m_icons.GetRecycleBinIcon(iconPx, m_config.useMacIcons, &full)) {
                const std::wstring wantKey = std::wstring(full ? L"bin_full@" : L"bin_empty@") +
                                             std::to_wstring(iconPx) + (m_config.useMacIcons ? L"#mac" : L"#win");
                if (slot.boundIconKey != wantKey || slot.boundRecycleFull != full) {
                    auto sb = c.CreateSurfaceBrush(surf);
                    sb.Stretch(wuc::CompositionStretch::Fill);
                    slot.icon.Brush(sb);
                    slot.boundRecycleFull = full;
                    slot.boundIconKey = wantKey;
                }
            }
            slot.dot.IsVisible(false);
        } else if (item.kind == DockItemKind::Settings) {
            const std::wstring wantKey = L"settings@" + std::to_wstring(iconPx) +
                                         (m_config.useMacIcons ? L"#mac" : L"#win");
            if (slot.boundIconKey != wantKey) {
                if (auto surf = m_icons.GetSettingsIcon(iconPx, m_config.useMacIcons)) {
                    auto sb = c.CreateSurfaceBrush(surf);
                    sb.Stretch(wuc::CompositionStretch::Fill);
                    slot.icon.Brush(sb);
                    slot.boundIconKey = wantKey;
                }
            }
            slot.dot.IsVisible(false);
        }

        m_itemsLayer.Children().InsertAtTop(slot.container);
        m_slots.push_back(std::move(slot));
    }
}

void DockWindow::PermuteVisualSlots() {
    if (!m_itemsLayer) return;
    const auto& items = m_model.Items();
    if (items.size() != m_slots.size()) {
        SyncVisualSlots();
        return;
    }
    std::unordered_map<uint64_t, VisualSlot> existing;
    existing.reserve(m_slots.size());
    for (auto& s : m_slots) existing[s.itemId] = std::move(s);

    std::vector<VisualSlot> next;
    next.reserve(items.size());
    for (const auto& item : items) {
        auto it = existing.find(item.id);
        if (it == existing.end()) {
            // An item appeared or vanished (pin/unpin while dragging): the tree really has to change.
            existing.clear();
            SyncVisualSlots();
            return;
        }
        next.push_back(std::move(it->second));
    }
    m_slots = std::move(next);
}

void DockWindow::RaiseDraggedVisual() {
    if (!m_itemsLayer || m_pressIndex < 0 || m_pressIndex >= static_cast<int>(m_slots.size())) return;
    auto container = m_slots[m_pressIndex].container;
    if (!container) return;
    auto children = m_itemsLayer.Children();
    try {
        children.Remove(container);
        children.InsertAtTop(container);
        m_zReordered = true;
    } catch (const winrt::hresult_error&) {
        // Not a child (slot was just rebuilt): nothing to raise, the caller reinserted it at the top anyway.
    }
}

bool DockWindow::IsAnimating() const noexcept {
    if (m_animDirty) return true;
    if (!m_hoverStrength.IsSettled()) return true;
    if (!m_dockHideProgress.IsSettled()) return true;
    if (m_dragging) return true;
    if (m_allApps.IsAnimating()) return true;
    for (const auto& [id, b] : m_bounces) {
        if (b.IsActive()) return true;
    }
    if (m_hoveredIndex >= 0 && m_tooltipAlpha < 0.99f) return true;
    if (m_hoveredIndex < 0 && m_tooltipAlpha > 0.01f) return true;
    return false;
}

void DockWindow::StepAnimation(float dt) {
    m_animDirty = false;
    m_hoverStrength.Step(dt);
    m_dockHideProgress.Step(dt);

    if (m_allApps.IsAnimating()) {
        m_allApps.StepAnimation(dt);
    }

    for (auto it = m_bounces.begin(); it != m_bounces.end();) {
        if (!it->second.Step(dt)) {
            it = m_bounces.erase(it);
        } else {
            ++it;
        }
    }

    const float targetTipAlpha = (m_hoveredIndex >= 0 && !m_dragging) ? 1.0f : (m_tearOffNotice ? 1.0f : 0.0f);
    m_tooltipAlpha = ExpSmooth(m_tooltipAlpha, targetTipAlpha, 18.0f, dt);

    if (RecoverDeviceIfLost()) {
        SyncVisualSlots();
    }

    UpdateLayoutAndVisuals();
}

bool DockWindow::RecoverDeviceIfLost() {
    if (!m_comp.ConsumeDeviceLost()) return false;
    if (!m_gfx.Recreate()) return false;
    m_comp.SetRenderingDevice(m_gfx);
    m_icons.Clear();
    CreateSharedSurfaces();
    m_glass.ApplyTheme(m_config.theme, m_config.glassOpacity, m_dpiScale);
    m_topBar.HandleDeviceLost();
    m_allApps.HandleDeviceLost();
    for (auto& s : m_slots) s.boundIconKey.clear();
    LD_LOG(L"Rendering device recreated");
    return true;
}

DockLayoutInput DockWindow::BuildLayoutInput() const {
    const auto& items = m_model.Items();
    DockLayoutInput in;
    in.kinds.reserve(items.size());
    for (const auto& it : items) in.kinds.push_back(it.kind);

    in.canvasWidth = m_canvasWidthDip;
    in.canvasHeight = m_canvasHeightDip;
    in.baseIconSize = m_config.iconSize;
    in.bottomMargin = static_cast<float>(m_config.bottomMargin);
    in.maxDockWidth = std::max(280.0f, m_canvasWidthDip - 64.0f);
    in.magnifyEnabled = m_config.magnifyEnabled;
    in.magnifyScale = m_config.magnifyScale;
    in.magnifySigma = m_config.magnifySigma;
    in.hoverActive = m_hoverActive || (m_hoverStrength.value > 0.005f);
    in.hoverX = m_hoverX;
    in.hoverStrength = m_hoverStrength.value;
    in.draggingIndex = m_dragging ? m_pressIndex : -1;
    in.dragOffsetX = m_dragOffsetX;
    in.dragOffsetY = m_dragOffsetY;
    in.dropGapSlot = m_dropGapSlot;
    if (in.draggingIndex >= 0 && m_visualHwnd) {
        POINT cursor{};
        if (GetCursorPos(&cursor)) {
            ScreenToClient(m_visualHwnd, &cursor);
            in.dragCursorX = static_cast<float>(cursor.x) / m_dpiScale;
        }
    }
    return in;
}

void DockWindow::UpdateLayoutAndVisuals() {
    const auto& items = m_model.Items();

    m_lastLayout = ComputeDockLayout(BuildLayoutInput());

    // Position frosted glass plate (DIP -> physical pixels for Composition visuals)
    const auto px = [&](float dip) { return dip * m_dpiScale; };
    const float hideT = std::clamp(m_dockHideProgress.value, 0.0f, 1.0f);
    const float slideDownDip = hideT * (m_lastLayout.pillHeight + static_cast<float>(m_config.bottomMargin) + 28.0f);
    const float dockOpacity = std::clamp(1.0f - hideT * 1.15f, 0.0f, 1.0f);

    m_glass.SetBounds(px(m_lastLayout.pillX), px(m_lastLayout.pillY + slideDownDip),
                      px(m_lastLayout.pillWidth), px(m_lastLayout.pillHeight),
                      px(m_lastLayout.pillRadius));
    m_glass.Visual().Opacity(dockOpacity);
    m_itemsLayer.Offset({0.0f, px(slideDownDip), 0.0f});
    m_itemsLayer.Opacity(dockOpacity);

    for (size_t i = 0; i < m_slots.size() && i < m_lastLayout.items.size(); ++i) {
        const auto& lay = m_lastLayout.items[i];
        auto& slot = m_slots[i];

        float bounceDip = 0.0f;
        if (auto bit = m_bounces.find(slot.itemId); bit != m_bounces.end()) {
            bounceDip = bit->second.offsetY;
        }

        if (items[i].kind == DockItemKind::Separator) {
            const float w = px(2.0f);
            const float h = px(m_lastLayout.effectiveIconSize * 0.68f);
            slot.container.Offset({px(lay.centerX - 1.0f), px(m_lastLayout.baseCenterY) - h * 0.5f, 0.0f});
            slot.container.Size({w, h});
            if (slot.sep) slot.sep.Size({w, h});
        } else {
            const float sz = px(lay.size);
            const float x = px(lay.centerX) - sz * 0.5f;
            const float y = px(lay.centerY + bounceDip) - sz * 0.5f;
            slot.container.Offset({x, y, 0.0f});
            slot.container.Size({sz, sz});
            slot.container.Opacity(lay.alpha);
            if (slot.icon) {
                slot.icon.Size({sz, sz});
            }
            if (slot.dot && slot.dot.IsVisible()) {
                const float dipW = items[i].active ? 16.5f : (items[i].minimized ? 13.5f : 12.5f);
                const float dipH = (items[i].active || items[i].minimized) ? 6.2f : 6.0f;
                const float barW = px(dipW);
                const float barH = px(dipH);
                const float barCenterY = px(m_lastLayout.pillY + m_lastLayout.pillHeight - 3.6f) - y;
                slot.dot.Size({barW, barH});
                slot.dot.Offset({(sz - barW) * 0.5f, barCenterY - barH * 0.5f, 0.0f});
            }
        }
    }

    UpdateTooltip(m_hoveredIndex, m_lastLayout);
    if (hideT > 0.25f && m_tooltipRoot) {
        m_tooltipRoot.Opacity(0.0f);
    }

    // Keep tight input HWND covering the pill + headroom, or a flush bottom-edge trigger strip while hidden
    if (m_inputHwnd) {
        RECT nextRect{};
        if (m_dockHideProgress.target > 0.5f && hideT > 0.65f) {
            MONITORINFO mi{sizeof(mi)};
            HMONITOR mon = m_monitor ? m_monitor : MonitorFromPoint(POINT{0, 0}, MONITOR_DEFAULTTOPRIMARY);
            GetMonitorInfoW(mon, &mi);
            const int ih = std::max(6, static_cast<int>(std::round(6.0f * m_dpiScale)));
            const int ix = std::max<int>(
                mi.rcMonitor.left,
                m_originXPx + static_cast<int>(std::floor(px(m_lastLayout.pillX - 24.0f))));
            const int maxRight = mi.rcMonitor.right;
            const int iw = std::max(80, std::min<int>(maxRight - ix,
                                                      static_cast<int>(std::ceil(px(m_lastLayout.pillWidth + 48.0f)))));
            const int iy = mi.rcMonitor.bottom - ih;
            nextRect = {ix, iy, ix + iw, iy + ih};
        } else {
            const float topDip = (m_hoverActive || m_dragging)
                                     ? std::max(0.0f, m_lastLayout.pillY - m_config.iconSize * 0.9f)
                                     : m_lastLayout.pillY;
            const int ix = m_originXPx + static_cast<int>(std::floor(px(m_lastLayout.pillX) - px(10.0f)));
            const int iy = m_originYPx + static_cast<int>(std::floor(px(topDip)));
            const int iw = std::max(40, static_cast<int>(std::ceil(px(m_lastLayout.pillWidth) + px(20.0f))));
            const int ih = std::max(
                24, static_cast<int>(std::ceil(px(m_lastLayout.pillY + m_lastLayout.pillHeight - topDip + 6.0f))));
            nextRect = {ix, iy, ix + iw, iy + ih};
        }
        if (std::abs(nextRect.left - m_lastInputRect.left) >= 2 ||
            std::abs(nextRect.top - m_lastInputRect.top) >= 2 ||
            std::abs(nextRect.right - m_lastInputRect.right) >= 2 ||
            std::abs(nextRect.bottom - m_lastInputRect.bottom) >= 2) {
            m_lastInputRect = nextRect;
            SetWindowPos(m_inputHwnd, HWND_TOPMOST, nextRect.left, nextRect.top,
                         nextRect.right - nextRect.left, nextRect.bottom - nextRect.top, SWP_NOACTIVATE);
            m_taskbar.SetEdgeGuardBelow(m_inputHwnd);
        }
    }
}

void DockWindow::UpdateTooltip(int hoveredIndex, const DockLayoutResult& layout) {
    if (!m_tooltipRoot) return;

    std::wstring text;
    float anchorX = m_canvasWidthDip * 0.5f;
    float anchorTopY = layout.pillY;

    if (m_tearOffNotice && m_pressIndex >= 0 && m_pressIndex < static_cast<int>(layout.items.size())) {
        text = L"松开即可取消固定";
        anchorX = layout.items[m_pressIndex].centerX;
        anchorTopY = layout.items[m_pressIndex].centerY - layout.items[m_pressIndex].size * 0.5f;
    } else if (hoveredIndex >= 0 && hoveredIndex < static_cast<int>(m_model.Items().size()) && !m_dragging) {
        const auto& item = m_model.Items()[hoveredIndex];
        if (item.kind != DockItemKind::Separator) {
            text = item.name;
            anchorX = layout.items[hoveredIndex].centerX;
            anchorTopY = layout.items[hoveredIndex].centerY - layout.items[hoveredIndex].size * 0.5f;
        }
    }

    if (text.empty()) {
        m_tooltipRoot.Opacity(m_tooltipAlpha);
        return;
    }

    if (text != m_tooltipText || !m_tooltipSurface) {
        m_tooltipText = text;
        IDWriteFactory* dw = m_gfx.DWriteFactory();
        winrt::com_ptr<IDWriteTextFormat> fmt;
        dw->CreateTextFormat(L"Microsoft YaHei UI", nullptr, DWRITE_FONT_WEIGHT_SEMI_BOLD,
                             DWRITE_FONT_STYLE_NORMAL, DWRITE_FONT_STRETCH_NORMAL, 12.5f * m_dpiScale, L"zh-CN",
                             fmt.put());
        winrt::com_ptr<IDWriteTextLayout> tl;
        dw->CreateTextLayout(text.c_str(), static_cast<UINT32>(text.size()), fmt.get(), 400.0f * m_dpiScale,
                             40.0f * m_dpiScale, tl.put());
        DWRITE_TEXT_METRICS tm{};
        tl->GetMetrics(&tm);

        const float padX = 12.0f * m_dpiScale;
        const float padY = 6.0f * m_dpiScale;
        const int bw = static_cast<int>(std::ceil(tm.width + padX * 2.0f));
        const int bh = static_cast<int>(std::ceil(tm.height + padY * 2.0f));
        m_tooltipSurface = m_comp.CreateDrawingSurface(bw, bh);

        const bool dark = m_glass.IsDarkEffective();
        m_comp.Draw(m_tooltipSurface, bw, bh, [&](ID2D1DeviceContext* ctx) {
            ctx->SetTextAntialiasMode(D2D1_TEXT_ANTIALIAS_MODE_GRAYSCALE);
            const float fw = static_cast<float>(bw);
            const float fh = static_cast<float>(bh);
            const float r = fh * 0.42f;
            winrt::com_ptr<ID2D1SolidColorBrush> bgBrush, borderBrush, outerBorderBrush, haloBrush, textBrush;
            ctx->CreateSolidColorBrush(
                dark ? D2D1::ColorF(0.10f, 0.12f, 0.18f, 0.78f) : D2D1::ColorF(0.98f, 0.99f, 1.0f, 0.86f),
                bgBrush.put());
            ctx->CreateSolidColorBrush(
                dark ? D2D1::ColorF(1.0f, 1.0f, 1.0f, 0.34f) : D2D1::ColorF(1.0f, 1.0f, 1.0f, 0.90f),
                borderBrush.put());
            ctx->CreateSolidColorBrush(
                dark ? D2D1::ColorF(0.0f, 0.0f, 0.0f, 0.38f) : D2D1::ColorF(0.0f, 0.0f, 0.0f, 0.14f),
                outerBorderBrush.put());
            ctx->CreateSolidColorBrush(
                dark ? D2D1::ColorF(0.0f, 0.0f, 0.0f, 0.45f) : D2D1::ColorF(1.0f, 1.0f, 1.0f, 0.55f),
                haloBrush.put());
            ctx->CreateSolidColorBrush(
                dark ? D2D1::ColorF(0.97f, 0.98f, 1.0f, 1.0f) : D2D1::ColorF(0.06f, 0.08f, 0.12f, 1.0f),
                textBrush.put());

            const D2D1_ROUNDED_RECT rr = D2D1::RoundedRect(D2D1::RectF(0.5f, 0.5f, fw - 0.5f, fh - 0.5f), r, r);
            const D2D1_ROUNDED_RECT rrIn =
                D2D1::RoundedRect(D2D1::RectF(1.4f, 1.4f, fw - 1.4f, fh - 1.4f), std::max(2.0f, r - 0.9f),
                                  std::max(2.0f, r - 0.9f));
            ctx->FillRoundedRectangle(rr, bgBrush.get());
            ctx->DrawRoundedRectangle(rr, outerBorderBrush.get(), 1.0f);
            ctx->DrawRoundedRectangle(rrIn, borderBrush.get(), 1.2f);
            ctx->DrawTextLayout({padX, padY + 0.7f * m_dpiScale}, tl.get(), haloBrush.get());
            ctx->DrawTextLayout({padX, padY}, tl.get(), textBrush.get());
        });

        auto sb = m_comp.GetCompositor().CreateSurfaceBrush(m_tooltipSurface);
        m_tooltipBg.Brush(sb);
        m_tooltipBg.Size({static_cast<float>(bw), static_cast<float>(bh)});
        m_tooltipRoot.Size({static_cast<float>(bw), static_cast<float>(bh)});
    }

    const auto tipSz = m_tooltipRoot.Size();
    const float pxX = std::clamp(anchorX * m_dpiScale - tipSz.x * 0.5f, 8.0f * m_dpiScale,
                                 m_canvasWidthDip * m_dpiScale - tipSz.x - 8.0f * m_dpiScale);
    const float pxY = std::max(4.0f * m_dpiScale, anchorTopY * m_dpiScale - tipSz.y - 10.0f * m_dpiScale);
    m_tooltipRoot.Offset({pxX, pxY, 0.0f});
    m_tooltipRoot.Opacity(m_tooltipAlpha);
}

void DockWindow::HandleItemClick(int index) {
    if (index < 0 || index >= static_cast<int>(m_model.Items().size())) return;
    const auto& item = m_model.Items()[index];

    if (item.kind == DockItemKind::Launchpad) {
        ToggleAllApps();
        return;
    }
    if (item.kind == DockItemKind::Settings) {
        OpenSettings();
        return;
    }
    if (item.kind == DockItemKind::RecycleBin) {
        ShellExecuteW(nullptr, L"open", L"shell:RecycleBinFolder", nullptr, nullptr, SW_SHOWNORMAL);
        return;
    }
    if (item.kind == DockItemKind::App) {
        if (item.running && !item.windows.empty()) {
            WindowTracker::ActivateOrToggleGroup(item.windows);
        } else if (!item.path.empty()) {
            m_bounces[item.id].Trigger(2);
            RequestFrame();
            LaunchApp(item.path, item.args);
        }
    }
}

void DockWindow::ScheduleTestAllApps(UINT delayMs) {
    if (delayMs == 0 || !m_inputHwnd) return;
    SetTimer(m_inputHwnd, kTimerTestAllApps, delayMs, nullptr);
}

void DockWindow::ToggleAllApps() {
    const float reserveDip = m_config.iconSize + static_cast<float>(m_config.bottomMargin) + 22.0f;
    m_allApps.Toggle(m_monitor, m_config, m_dpiScale, reserveDip);
}

void DockWindow::ShowItemContextMenu(int index, POINT screenPt) {
    const auto& items = m_model.Items();
    const bool isLaunchpad = (index >= 0 && index < static_cast<int>(items.size()) && items[index].kind == DockItemKind::Launchpad);
    if (isLaunchpad) {
        return;
    }
    const bool validApp = (index >= 0 && index < static_cast<int>(items.size()) && items[index].kind == DockItemKind::App);
    const bool isBin = (index >= 0 && index < static_cast<int>(items.size()) && items[index].kind == DockItemKind::RecycleBin);

    if (validApp) {
        const auto& app = items[index];
        const uint64_t targetId = app.id;
        std::vector<MacMenuItem> menuItems = {
            {kCmdOpen, app.running ? L"激活 / 切换窗口" : L"打开"},
            {kCmdPinToggle, app.pinned ? L"从程序坞取消固定" : L"固定到程序坞"},
            {kCmdOpenFolder, L"打开文件所在位置", false, app.path.empty()},
        };
        if (app.running && !app.windows.empty()) {
            menuItems.push_back({0, L"", true});
            menuItems.push_back({kCmdCloseWindow, L"关闭", false, false, true});
        }
        m_inContextMenu = true;
        const int cmd = m_menu.ShowModal(m_inputHwnd, screenPt, menuItems, m_config, m_dpiScale);
        m_inContextMenu = false;
        if (m_config.hideDockOnFullscreen && m_fgFullscreenOrMax) {
            SetTimer(m_inputHwnd, kTimerAutoHideDelay, 420, nullptr);
        }
        const int curIdx = m_model.FindIndexById(targetId);
        if (cmd != 0 && curIdx >= 0) {
            const auto appCopy = m_model.Items()[curIdx];
            switch (cmd) {
                case kCmdOpen:
                    HandleItemClick(curIdx);
                    break;
                case kCmdPinToggle:
                    if (appCopy.pinned) m_model.UnpinById(appCopy.id);
                    else m_model.PinById(appCopy.id);
                    m_config.pinned = m_model.ExportPinned();
                    SaveConfig(m_configPath, m_config);
                    SyncVisualSlots();
                    RequestFrame();
                    break;
                case kCmdOpenFolder:
                    OpenFileLocation(appCopy.path);
                    break;
                case kCmdCloseWindow:
                    WindowTracker::CloseWindows(appCopy.windows);
                    SetTimer(m_inputHwnd, kTimerDebounceSync, 150, nullptr);
                    break;
            }
        }
        return;
    }

    if (isBin) {
        std::vector<MacMenuItem> binItems = {
            {kCmdOpenRecycle, L"打开回收站"},
            {kCmdEmptyRecycle, L"清空回收站..."},
        };
        m_inContextMenu = true;
        const int cmd = m_menu.ShowModal(m_inputHwnd, screenPt, binItems, m_config, m_dpiScale);
        m_inContextMenu = false;
        if (m_config.hideDockOnFullscreen && m_fgFullscreenOrMax) {
            SetTimer(m_inputHwnd, kTimerAutoHideDelay, 420, nullptr);
        }
        if (cmd == kCmdOpenRecycle) {
            ShellExecuteW(nullptr, L"open", L"shell:RecycleBinFolder", nullptr, nullptr, SW_SHOWNORMAL);
        } else if (cmd == kCmdEmptyRecycle) {
            SHEmptyRecycleBinW(m_inputHwnd, nullptr, 0);
            SyncVisualSlots();
            RequestFrame();
        }
        return;
    }

    std::vector<MacMenuItem> menuItems;
    menuItems.push_back({kCmdAllApps, L"全部应用 (Alt+Space)"});
    menuItems.push_back({kCmdSettings, L"程序坞设置..."});
    menuItems.push_back({kCmdToggleTaskbar,
                         m_taskbar.IsHiddenByUs() ? L"显示 Windows 原生任务栏 (Ctrl+Alt+T)"
                                                  : L"隐藏 Windows 原生任务栏 (Ctrl+Alt+T)"});
    menuItems.push_back({0, L"", true});
    menuItems.push_back({kCmdExit, L"退出 LiteDock", false, false, true});

    m_inContextMenu = true;
    const int cmd = m_menu.ShowModal(m_inputHwnd, screenPt, menuItems, m_config, m_dpiScale);
    m_inContextMenu = false;
    if (m_config.hideDockOnFullscreen && m_fgFullscreenOrMax) {
        SetTimer(m_inputHwnd, kTimerAutoHideDelay, 420, nullptr);
    }
    if (cmd == 0) return;
    if (cmd == kCmdAllApps) {
        ToggleAllApps();
    } else if (cmd == kCmdSettings) {
        OpenSettings();
    } else if (cmd == kCmdToggleTaskbar) {
        ToggleSystemTaskbar();
    } else if (cmd == kCmdExit) {
        LD_LOG(L"exit: dock context menu quit command");
        PostQuitMessage(0);
    }
}

void DockWindow::OpenSettings() {
    m_settingsDlg.Show(m_hInst, nullptr, m_gfx, m_config, {
        [this](const DockConfig& next) { ApplyConfigChange(next, true); },
        [this]() { ToggleSystemTaskbar(); },
        [this]() {
            DockConfig def = MakeDefaultConfig();
            ApplyConfigChange(def, true);
            m_model.LoadFromConfig(m_config);
            RefreshWindowList();
        },
    });
}

void DockWindow::ApplyConfigChange(const DockConfig& nextCfg, bool persist) {
    const bool taskbarChanged = (nextCfg.hideTaskbar != m_config.hideTaskbar);
    const bool themeChanged = (nextCfg.theme != m_config.theme ||
                               std::fabs(nextCfg.glassOpacity - m_config.glassOpacity) > 0.005f);
    const bool allAppsAlphaChanged =
        (std::fabs(nextCfg.allAppsTransparency - m_config.allAppsTransparency) > 0.005f);
    const bool iconModeChanged = (nextCfg.useMacIcons != m_config.useMacIcons);
    const bool topBarChanged = (nextCfg.showTopBar != m_config.showTopBar ||
                                nextCfg.topBarReserveSpace != m_config.topBarReserveSpace ||
                                nextCfg.topBarOriginalTrayIcons != m_config.topBarOriginalTrayIcons ||
                                nextCfg.showLunarCalendar != m_config.showLunarCalendar ||
                                nextCfg.doNotDisturb != m_config.doNotDisturb ||
                                nextCfg.hiddenTrayApps != m_config.hiddenTrayApps ||
                                nextCfg.controlCenterTiles != m_config.controlCenterTiles ||
                                nextCfg.ccShowBrightness != m_config.ccShowBrightness ||
                                nextCfg.ccShowVolume != m_config.ccShowVolume);
    m_config = nextCfg;
    m_config.Clamp();

    if (themeChanged) {
        m_glass.ApplyTheme(m_config.theme, m_config.glassOpacity, m_dpiScale);
        m_tooltipText.clear();
    }
    if (iconModeChanged) {
        m_icons.Clear();
        for (auto& s : m_slots) s.boundIconKey.clear();
    }
    if (themeChanged || iconModeChanged || allAppsAlphaChanged) {
        m_allApps.ApplyTheme(m_config, m_dpiScale);
    }
    if (themeChanged || topBarChanged) {
        m_topBar.ApplyConfig(m_monitor, m_config, m_dpiScale);
    }
    if (taskbarChanged) {
        if (m_config.hideTaskbar) m_taskbar.HideSystemTaskbars();
        else m_taskbar.RestoreSystemTaskbars();
    }
    if (m_config.hideDockOnFullscreen) {
        m_fgFullscreenOrMax = WindowTracker::IsForegroundFullscreenOrMaximized(m_monitor);
    } else {
        m_fgFullscreenOrMax = false;
    }
    SyncFullscreenTimer();
    UpdateDockAutoHideState();
    if (persist) {
        m_config.pinned = m_model.ExportPinned();
        SaveConfig(m_configPath, m_config);
    }
    SyncVisualSlots();
    RequestFrame();
}

void DockWindow::ToggleSystemTaskbar() {
    if (m_taskbar.IsHiddenByUs()) {
        m_taskbar.RestoreSystemTaskbars();
        m_config.hideTaskbar = false;
    } else {
        m_taskbar.HideSystemTaskbars();
        m_config.hideTaskbar = true;
    }
    SaveConfig(m_configPath, m_config);
}

void DockWindow::RequestFrame() noexcept {
    m_animDirty = true;
    if (m_inputHwnd) {
        KillTimer(m_inputHwnd, kTimerIdleTrim);
    }
}

void DockWindow::OnAnimationSettled() {
    ScheduleIdleTrim();
}

void DockWindow::ScheduleIdleTrim() {
    if (m_inputHwnd && !m_shuttingDown) {
        SetTimer(m_inputHwnd, kTimerIdleTrim, 3000, nullptr);
    }
}

void DockWindow::PerformIdleTrim() {
    if (m_shuttingDown || IsAnimating()) return;
    m_gfx.Trim();
    SetProcessWorkingSetSize(GetCurrentProcess(), static_cast<SIZE_T>(-1), static_cast<SIZE_T>(-1));
}

LRESULT CALLBACK DockWindow::VisualWndProc(HWND hwnd, UINT msg, WPARAM wParam, LPARAM lParam) {
    return DefWindowProcW(hwnd, msg, wParam, lParam);
}

LRESULT CALLBACK DockWindow::InputWndProc(HWND hwnd, UINT msg, WPARAM wParam, LPARAM lParam) {
    DockWindow* self = nullptr;
    if (msg == WM_NCCREATE) {
        auto* cs = reinterpret_cast<CREATESTRUCTW*>(lParam);
        self = static_cast<DockWindow*>(cs->lpCreateParams);
        SetWindowLongPtrW(hwnd, GWLP_USERDATA, reinterpret_cast<LONG_PTR>(self));
        self->m_inputHwnd = hwnd;
    } else {
        self = reinterpret_cast<DockWindow*>(GetWindowLongPtrW(hwnd, GWLP_USERDATA));
    }
    if (self) return self->HandleInputMessage(msg, wParam, lParam);
    return DefWindowProcW(hwnd, msg, wParam, lParam);
}

LRESULT DockWindow::HandleInputMessage(UINT msg, WPARAM wParam, LPARAM lParam) {
    try {
        if (m_shellHookMsg != 0 && msg == m_shellHookMsg) {
            SetTimer(m_inputHwnd, kTimerDebounceSync, 60, nullptr);
            return 0;
        }
        if (m_taskbarCreatedMsg != 0 && msg == m_taskbarCreatedMsg) {
            m_taskbar.HandleTaskbarCreated();
            return 0;
        }

        auto clientToCanvasDip = [&](POINT pt) -> POINTF {
            ClientToScreen(m_inputHwnd, &pt);
            ScreenToClient(m_visualHwnd, &pt);
            return {static_cast<float>(pt.x) / m_dpiScale, static_cast<float>(pt.y) / m_dpiScale};
        };

        switch (msg) {
        case WM_MOUSEACTIVATE:
            return MA_NOACTIVATE;

        case WM_CLOSE: {
            // Nothing inside the app closes this window, so an exit here comes from outside (installer,
            // shell, external tool). Log who owned the active window to make that traceable.
            HWND active = GetActiveWindow();
            DWORD activePid = 0;
            if (active) GetWindowThreadProcessId(active, &activePid);
            LD_LOG(L"exit: WM_CLOSE on input window (active=%p pid=%lu)", active, activePid);
            PostQuitMessage(0);
            return 0;
        }

        case WM_QUERYENDSESSION:
            return TRUE;

        case WM_ENDSESSION:
            if (wParam) {
                m_topBar.HandleEndSession();
                m_taskbar.RestoreSystemTaskbars();
            }
            return 0;

        case WM_LITEDOCK_WIN_EVENT:
            SetTimer(m_inputHwnd, kTimerDebounceSync, 60, nullptr);
            return 0;

        case WM_LITEDOCK_ICON_READY: {
            bool any = false;
            for (auto& s : m_slots) {
                if (s.iconMissing) {
                    s.boundIconKey.clear();
                    any = true;
                }
            }
            if (any) {
                SyncVisualSlots();
                RequestFrame();
                size_t pending = 0;
                for (const auto& s : m_slots) {
                    if (s.iconMissing) ++pending;
                }
                if (pending == 0) StartupMark(L"all dock icons ready");
            }
            return 0;
        }

        case WM_LITEDOCK_DEFERRED_SCAN:
            RefreshWindowList();
            StartupMark(L"window list scanned");
            return 0;

        case WM_LITEDOCK_LUMA_READY: {
            const float luma = static_cast<float>(wParam) / 1000.0f;
            FrostedGlassPlate::UpdateWallpaperLuminance(luma);
            if (m_config.theme == GlassTheme::Auto) {
                m_glass.ApplyTheme(m_config.theme, m_config.glassOpacity, m_dpiScale);
                m_topBar.ApplyConfig(m_monitor, m_config, m_dpiScale);
                m_allApps.ApplyTheme(m_config, m_dpiScale);
                m_tooltipText.clear();
                SyncVisualSlots();
                RequestFrame();
            }
            return 0;
        }

        case WM_TIMER:
            if (wParam == kTimerDebounceSync) {
                KillTimer(m_inputHwnd, kTimerDebounceSync);
                RefreshWindowList();
            } else if (wParam == kTimerIdleTrim) {
                KillTimer(m_inputHwnd, kTimerIdleTrim);
                PerformIdleTrim();
            } else if (wParam == kTimerAutoHideDelay) {
                KillTimer(m_inputHwnd, kTimerAutoHideDelay);
                POINT cur{};
                GetCursorPos(&cur);
                if (!PtInRect(&m_lastInputRect, cur) || !m_hoverActive) {
                    m_dockEdgeRevealed = false;
                    UpdateDockAutoHideState();
                }
            } else if (wParam == kTimerFullscreenCheck) {
                const bool exclusiveFs = WindowTracker::IsForegroundFullscreen(m_monitor);
                m_taskbar.SetFullscreenPaused(exclusiveFs);
                m_topBar.SetFullscreenPaused(exclusiveFs);
                const bool nextFs = exclusiveFs || WindowTracker::IsForegroundFullscreenOrMaximized(m_monitor);
                if (nextFs != m_fgFullscreenOrMax) {
                    m_fgFullscreenOrMax = nextFs;
                    UpdateDockAutoHideState();
                }
            } else if (wParam == kTimerTestAllApps) {
                KillTimer(m_inputHwnd, kTimerTestAllApps);
                ToggleAllApps();
            } else if (wParam == kTimerHideTaskbar) {
                KillTimer(m_inputHwnd, kTimerHideTaskbar);
                if (!FindWindowW(L"Shell_TrayWnd", nullptr) && ++m_taskbarHideTries < 40) {
                    // Started before explorer finished: its taskbar does not exist yet, so retry instead of
                    // leaving the system bar on screen until the next TaskbarCreated broadcast.
                    SetTimer(m_inputHwnd, kTimerHideTaskbar, 250, nullptr);
                    return 0;
                }
                m_taskbar.HideSystemTaskbars(true);
                StartupMark(L"taskbar hidden");
                // Spawned last: CreateProcessW of a fresh image is one of the slowest things a start-at-logon
                // app can do and the dock no longer needs to wait for it.
                SetTimer(m_inputHwnd, kTimerWatchdog, 500, nullptr);
            } else if (wParam == kTimerPriorityRestore) {
                KillTimer(m_inputHwnd, kTimerPriorityRestore);
                // The dock is up; stop competing with the rest of the logon burst.
                SetPriorityClass(GetCurrentProcess(), ABOVE_NORMAL_PRIORITY_CLASS);
            } else if (wParam == kTimerAutoStartSync) {
                KillTimer(m_inputHwnd, kTimerAutoStartSync);
                SyncAutoStartPathIfEnabled();
            } else if (wParam == kTimerWatchdog) {
                KillTimer(m_inputHwnd, kTimerWatchdog);
                m_taskbar.EnsureExternalWatchdog();
            } else if (wParam == kTimerDeviceCheck) {
                // A GPU reset usually happens while nothing animates (driver update, sleep/resume, RDP
                // switch). Without this the dock stays blank until something else starts a frame.
                if (RecoverDeviceIfLost()) {
                    SyncVisualSlots();
                    RequestFrame();
                }
            }
            return 0;

        case WM_HOTKEY:
            if (wParam == kHotkeyToggleTaskbar) ToggleSystemTaskbar();
            else if (wParam == kHotkeyOpenSettings) OpenSettings();
            else if (wParam == kHotkeyAllApps) ToggleAllApps();
            return 0;

        case WM_SETTINGCHANGE:
            RefreshWallpaperLuminanceAsync();
            m_glass.ApplyTheme(m_config.theme, m_config.glassOpacity, m_dpiScale);
            m_topBar.ApplyConfig(m_monitor, m_config, m_dpiScale);
            m_allApps.ApplyTheme(m_config, m_dpiScale);
            m_tooltipText.clear();
            RequestFrame();
            return 0;

        case WM_DISPLAYCHANGE:
        case WM_DPICHANGED:
            UpdateMonitorMetrics();
            m_icons.Clear();
            m_allApps.HandleDeviceLost();
            m_allApps.ApplyTheme(m_config, m_dpiScale);
            for (auto& s : m_slots) s.boundIconKey.clear();
            m_glass.ApplyTheme(m_config.theme, m_config.glassOpacity, m_dpiScale);
            m_topBar.ApplyConfig(m_monitor, m_config, m_dpiScale);
            m_tooltipText.clear();
            SyncVisualSlots();
            RequestFrame();
            return 0;

        case WM_MOUSEMOVE: {
            KillTimer(m_inputHwnd, kTimerAutoHideDelay);
            if (!m_trackingLeave) {
                TRACKMOUSEEVENT tme{sizeof(tme), TME_LEAVE, m_inputHwnd, 0};
                TrackMouseEvent(&tme);
                m_trackingLeave = true;
            }
            if (m_config.hideDockOnFullscreen && m_fgFullscreenOrMax && !m_dockEdgeRevealed) {
                m_dockEdgeRevealed = true;
                m_dockHideProgress.target = 0.0f;
            }
            const POINTF dipPt = clientToCanvasDip(POINT{GET_X_LPARAM(lParam), GET_Y_LPARAM(lParam)});
            m_hoverActive = true;
            m_hoverX = dipPt.x;
            m_hoverStrength.target = 1.0f;

            if (m_mouseDown && m_model.IsAppIndex(m_pressIndex)) {
                POINT cur{};
                GetCursorPos(&cur);
                const int dx = cur.x - m_pressScreenPt.x;
                const int dy = cur.y - m_pressScreenPt.y;
                const int dragThresh = static_cast<int>(std::round(8.0f * m_dpiScale));
                if (!m_dragging && (dx * dx + dy * dy) > (dragThresh * dragThresh)) {
                    m_dragging = true;
                    RaiseDraggedVisual();
                }
                if (m_dragging) {
                    m_dragOffsetX = static_cast<float>(dx) / m_dpiScale;
                    m_dragOffsetY = static_cast<float>(dy) / m_dpiScale;

                    const bool isPinned = m_model.Items()[m_pressIndex].pinned;
                    m_tearOffNotice = isPinned && (m_dragOffsetY < -85.0f);

                    if (!m_tearOffNotice && std::fabs(m_dragOffsetY) < 60.0f) {
                        POINT curCanvas = cur;
                        ScreenToClient(m_visualHwnd, &curCanvas);
                        DockLayoutInput lin = BuildLayoutInput();
                        const int minApp = m_model.FirstAppIndex();
                        const int targetSlot = ComputeDragTargetSlot(
                            lin, static_cast<float>(curCanvas.x) / m_dpiScale, minApp, m_model.AppCount());
                        if (targetSlot != m_pressIndex &&
                            m_pressIndex >= 0 && m_pressIndex < static_cast<int>(m_lastLayout.items.size())) {
                            LD_LOG(L"drag reorder: %d -> %d (cursor=%.1f dip)", m_pressIndex, targetSlot,
                                   static_cast<float>(curCanvas.x) / m_dpiScale);
                            m_model.MoveApp(m_pressIndex, targetSlot);
                            m_pressIndex = targetSlot;
                            PermuteVisualSlots();
                            UpdateLayoutAndVisuals();
                        }
                    }
                    RequestFrame();
                    return 0;
                }
            }

            const int hit = m_lastLayout.HitTest(dipPt.x, dipPt.y);
            if (hit != m_hoveredIndex) {
                m_hoveredIndex = hit;
            }
            RequestFrame();
            return 0;
        }

        case WM_MOUSELEAVE:
            m_trackingLeave = false;
            if (!m_dragging) {
                m_hoverActive = false;
                m_hoverStrength.target = 0.0f;
                m_hoveredIndex = -1;
                if (m_config.hideDockOnFullscreen && m_fgFullscreenOrMax && !m_inContextMenu) {
                    SetTimer(m_inputHwnd, kTimerAutoHideDelay, 420, nullptr);
                }
                RequestFrame();
            }
            return 0;

        case WM_LBUTTONDOWN: {
            if (m_dockHideProgress.value > 0.45f) return 0;
            const POINTF dipPt = clientToCanvasDip(POINT{GET_X_LPARAM(lParam), GET_Y_LPARAM(lParam)});
            m_pressIndex = m_lastLayout.HitTest(dipPt.x, dipPt.y);
            if (m_pressIndex >= 0) {
                m_mouseDown = true;
                m_dragging = false;
                m_tearOffNotice = false;
                m_dragOffsetX = 0.0f;
                m_dragOffsetY = 0.0f;
                GetCursorPos(&m_pressScreenPt);
                SetCapture(m_inputHwnd);
            }
            return 0;
        }

        case WM_LBUTTONUP: {
            if (m_mouseDown) {
                // Snapshot & clear state BEFORE ReleaseCapture(), because ReleaseCapture() synchronously sends
                // WM_CAPTURECHANGED which otherwise resets m_pressIndex to -1 before HandleItemClick runs!
                const bool wasDragging = m_dragging;
                const bool wasTearOff = m_tearOffNotice;
                const int pressedIdx = m_pressIndex;

                m_mouseDown = false;
                m_dragging = false;
                m_tearOffNotice = false;
                m_dragOffsetX = 0.0f;
                m_dragOffsetY = 0.0f;
                m_pressIndex = -1;

                ReleaseCapture();

                if (wasDragging) {
                    if (m_zReordered) {
                        m_zReordered = false;
                        SyncVisualSlots();
                    }
                    if (wasTearOff && m_model.IsAppIndex(pressedIdx)) {
                        m_model.UnpinById(m_model.Items()[pressedIdx].id);
                        SyncVisualSlots();
                    }
                    m_config.pinned = m_model.ExportPinned();
                    SaveConfig(m_configPath, m_config);
                    RequestFrame();
                } else if (pressedIdx >= 0) {
                    HandleItemClick(pressedIdx);
                }
            }
            return 0;
        }

        case WM_MBUTTONUP: {
            const POINTF dipPt = clientToCanvasDip(POINT{GET_X_LPARAM(lParam), GET_Y_LPARAM(lParam)});
            const int hit = m_lastLayout.HitTest(dipPt.x, dipPt.y);
            if (hit >= 0 && hit < static_cast<int>(m_model.Items().size())) {
                const auto& app = m_model.Items()[hit];
                if (app.kind == DockItemKind::App && !app.path.empty()) {
                    m_bounces[app.id].Trigger(2);
                    RequestFrame();
                    LaunchApp(app.path, app.args);
                }
            }
            return 0;
        }

        case WM_RBUTTONUP: {
            if (m_dockHideProgress.value > 0.45f) return 0;
            const POINTF dipPt = clientToCanvasDip(POINT{GET_X_LPARAM(lParam), GET_Y_LPARAM(lParam)});
            const int hit = m_lastLayout.HitTest(dipPt.x, dipPt.y);
            POINT screenPt{GET_X_LPARAM(lParam), GET_Y_LPARAM(lParam)};
            ClientToScreen(m_inputHwnd, &screenPt);
            ShowItemContextMenu(hit, screenPt);
            return 0;
        }

        case WM_CAPTURECHANGED:
            if (m_zReordered) {
                m_zReordered = false;
                SyncVisualSlots();
            }
            m_mouseDown = false;
            m_dragging = false;
            m_tearOffNotice = false;
            m_dragOffsetX = 0.0f;
            m_dragOffsetY = 0.0f;
            m_pressIndex = -1;
            RequestFrame();
            return 0;
        }
    } catch (const winrt::hresult_error& e) {
        LD_LOG(L"DockWindow::HandleInputMessage winrt error: 0x%08X", static_cast<unsigned>(e.code().value));
    } catch (const std::exception& e) {
        LD_LOG(L"DockWindow::HandleInputMessage std::exception: %S", e.what());
    } catch (...) {
        LD_LOG(L"DockWindow::HandleInputMessage unknown exception");
    }
    return DefWindowProcW(m_inputHwnd, msg, wParam, lParam);
}

}  // namespace litedock

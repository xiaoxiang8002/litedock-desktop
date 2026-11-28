#include "pch.h"

#include "core/Log.h"
#include "dock/TopBarWindow.h"
#include "shell/AppLauncher.h"

#include <shlobj.h>

#include <thread>

namespace litedock {

namespace {

constexpr wchar_t kTopBarClass[] = L"LiteDockTopBarWindow";
constexpr UINT WM_LITEDOCK_APPBAR = WM_APP + 55;
constexpr UINT WM_LITEDOCK_STATUS_READY = WM_APP + 63;
constexpr UINT_PTR kTimerStatus = 1;
constexpr size_t kMaxInlineTrayIcons = 6;

enum TopBarItemId {
    kItemLogo = 1,
    kItemActiveApp = 2,
    kItemMenuWindow = 3,
    kItemMenuGo = 4,
    kItemIme = 5,
    kItemVolume = 7,
    kItemNetwork = 8,
    kItemBluetooth = 9,
    kItemBattery = 10,
    kItemControlCenter = 11,
    kItemClock = 12,
    kItemNotifications = 13,
    kItemTrayToggle = 14,
    kItemTrayOverflow = 15,
    kItemTrayBase = 100,
};

enum TopBarMenuCmd {
    // Logo
    kCmdAbout = 3001,
    kCmdDockSettings = 3003,
    kCmdExit = 3011,

    // Active app
    kCmdAppMinimize = 3101,
    kCmdAppMaxRestore = 3102,
    kCmdAppTopMost = 3103,
    kCmdAppOpenFolder = 3104,
    kCmdAppClose = 3105,

    // Window
    kCmdWinLeft = 3301,
    kCmdWinRight = 3302,
    kCmdWinCenter = 3303,
    kCmdWinDesktop = 3304,
    kCmdWinTaskView = 3305,

    // Go
    kCmdGoDesktop = 3401,
    kCmdGoDownloads = 3402,
    kCmdGoDocuments = 3403,
    kCmdGoComputer = 3404,
    kCmdGoControl = 3405,

    // IME
    kCmdImeToggleCnEn = 3701,
    kCmdImeNext = 3702,
    kCmdImeEmoji = 3703,
    kCmdImeLangSettings = 3704,
    kCmdImeTypingSettings = 3705,
    kCmdImeProfileBase = 3720,

    // Tray & Notifications
    kCmdTrayOpen = 3801,
    kCmdTrayFolder = 3802,
    kCmdTrayToggleVis = 3803,
    kCmdTrayClose = 3804,
    kCmdTrayOverflow = 3805,
    kCmdTrayHideApp = 3806,
    kCmdTrayRestoreAll = 3807,
    kCmdNotifOpen = 3901,
    kCmdNotifSettings = 3902,
    kCmdFocusSettings = 3903,
    kCmdNotifToggleDnd = 3904,
    kCmdNotifClearAll = 3905,
    kCmdNotifCenter = 3906,
};

void OpenKnownFolder(REFKNOWNFOLDERID id) {
    PWSTR raw = nullptr;
    if (SUCCEEDED(SHGetKnownFolderPath(id, 0, nullptr, &raw)) && raw) {
        ShellExecuteW(nullptr, L"open", raw, nullptr, nullptr, SW_SHOWNORMAL);
        CoTaskMemFree(raw);
    }
}

void OpenWindowsDefaultDownloads() {
    PWSTR raw = nullptr;
    if (SUCCEEDED(SHGetKnownFolderPath(FOLDERID_Downloads, KF_FLAG_DEFAULT_PATH, nullptr, &raw)) && raw) {
        const DWORD attr = GetFileAttributesW(raw);
        if (attr != INVALID_FILE_ATTRIBUTES && (attr & FILE_ATTRIBUTE_DIRECTORY)) {
            ShellExecuteW(nullptr, L"open", raw, nullptr, nullptr, SW_SHOWNORMAL);
            CoTaskMemFree(raw);
            return;
        }
        CoTaskMemFree(raw);
    }
    OpenKnownFolder(FOLDERID_Downloads);
}

void DrawAppleEmblem(ID2D1DeviceContext* ctx, ID2D1Factory1* factory, float cx, float cy, float sz,
                     ID2D1Brush* brush) {
    if (!ctx || !factory || !brush) return;
    winrt::com_ptr<ID2D1PathGeometry> geo;
    if (FAILED(factory->CreatePathGeometry(geo.put())) || !geo) return;
    winrt::com_ptr<ID2D1GeometrySink> sink;
    if (FAILED(geo->Open(sink.put())) || !sink) return;

    const float s = sz;
    sink->BeginFigure({cx, cy - s * 0.24f}, D2D1_FIGURE_BEGIN_FILLED);
    sink->AddBezier({{cx + s * 0.14f, cy - s * 0.34f}, {cx + s * 0.44f, cy - s * 0.31f}, {cx + s * 0.44f, cy - s * 0.02f}});
    sink->AddBezier({{cx + s * 0.44f, cy + s * 0.28f}, {cx + s * 0.26f, cy + s * 0.48f}, {cx + s * 0.11f, cy + s * 0.48f}});
    sink->AddBezier({{cx + s * 0.05f, cy + s * 0.48f}, {cx + s * 0.03f, cy + s * 0.43f}, {cx, cy + s * 0.43f}});
    sink->AddBezier({{cx - s * 0.03f, cy + s * 0.43f}, {cx - s * 0.05f, cy + s * 0.48f}, {cx - s * 0.11f, cy + s * 0.48f}});
    sink->AddBezier({{cx - s * 0.26f, cy + s * 0.48f}, {cx - s * 0.44f, cy + s * 0.28f}, {cx - s * 0.44f, cy - s * 0.02f}});
    sink->AddBezier({{cx - s * 0.44f, cy - s * 0.31f}, {cx - s * 0.14f, cy - s * 0.34f}, {cx, cy - s * 0.24f}});
    sink->EndFigure(D2D1_FIGURE_END_CLOSED);

    sink->BeginFigure({cx - s * 0.01f, cy - s * 0.31f}, D2D1_FIGURE_BEGIN_FILLED);
    sink->AddBezier({{cx - s * 0.02f, cy - s * 0.47f}, {cx + s * 0.10f, cy - s * 0.56f}, {cx + s * 0.22f, cy - s * 0.55f}});
    sink->AddBezier({{cx + s * 0.23f, cy - s * 0.42f}, {cx + s * 0.12f, cy - s * 0.31f}, {cx - s * 0.01f, cy - s * 0.31f}});
    sink->EndFigure(D2D1_FIGURE_END_CLOSED);

    sink->Close();
    ctx->FillGeometry(geo.get(), brush);
}

void DrawArcStroke(ID2D1DeviceContext* ctx, ID2D1Factory1* factory, D2D1_POINT_2F start, D2D1_POINT_2F end,
                   float r, ID2D1Brush* brush, float strokeWidth) {
    if (!ctx || !factory || !brush) return;
    winrt::com_ptr<ID2D1PathGeometry> geo;
    if (FAILED(factory->CreatePathGeometry(geo.put())) || !geo) return;
    winrt::com_ptr<ID2D1GeometrySink> sink;
    if (FAILED(geo->Open(sink.put())) || !sink) return;
    sink->BeginFigure(start, D2D1_FIGURE_BEGIN_HOLLOW);
    sink->AddArc(D2D1::ArcSegment(end, D2D1::SizeF(r, r), 0.0f, D2D1_SWEEP_DIRECTION_CLOCKWISE,
                                  D2D1_ARC_SIZE_SMALL));
    sink->EndFigure(D2D1_FIGURE_END_OPEN);
    sink->Close();
    ctx->DrawGeometry(geo.get(), brush, strokeWidth);
}

void DrawSpeakerIcon(ID2D1DeviceContext* ctx, ID2D1Factory1* factory, float cx, float cy, float pxScale,
                     float volume, bool muted, ID2D1Brush* brush) {
    const auto px = [&](float v) { return v * pxScale; };
    winrt::com_ptr<ID2D1PathGeometry> body;
    if (SUCCEEDED(factory->CreatePathGeometry(body.put())) && body) {
        winrt::com_ptr<ID2D1GeometrySink> sink;
        if (SUCCEEDED(body->Open(sink.put())) && sink) {
            const float x0 = cx - px(7.2f);
            sink->BeginFigure({x0, cy - px(2.4f)}, D2D1_FIGURE_BEGIN_FILLED);
            sink->AddLine({x0 + px(2.8f), cy - px(2.4f)});
            sink->AddLine({x0 + px(6.4f), cy - px(5.4f)});
            sink->AddLine({x0 + px(6.4f), cy + px(5.4f)});
            sink->AddLine({x0 + px(2.8f), cy + px(2.4f)});
            sink->AddLine({x0, cy + px(2.4f)});
            sink->EndFigure(D2D1_FIGURE_END_CLOSED);
            sink->Close();
            ctx->FillGeometry(body.get(), brush);
        }
    }

    const float waveOriginX = cx - px(0.4f);
    if (muted || volume < 0.01f) {
        const float mx = cx + px(3.8f);
        ctx->DrawLine({mx - px(2.5f), cy - px(2.5f)}, {mx + px(2.5f), cy + px(2.5f)}, brush, px(1.65f));
        ctx->DrawLine({mx + px(2.5f), cy - px(2.5f)}, {mx - px(2.5f), cy + px(2.5f)}, brush, px(1.65f));
        return;
    }

    const float sw = px(1.65f);
    if (volume > 0.01f) {
        DrawArcStroke(ctx, factory, {waveOriginX + px(1.8f), cy - px(2.7f)},
                      {waveOriginX + px(1.8f), cy + px(2.7f)}, px(3.4f), brush, sw);
    }
    if (volume > 0.35f) {
        DrawArcStroke(ctx, factory, {waveOriginX + px(3.9f), cy - px(4.4f)},
                      {waveOriginX + px(3.9f), cy + px(4.4f)}, px(5.8f), brush, sw);
    }
    if (volume > 0.70f) {
        DrawArcStroke(ctx, factory, {waveOriginX + px(6.0f), cy - px(6.1f)},
                      {waveOriginX + px(6.0f), cy + px(6.1f)}, px(8.2f), brush, sw);
    }
}

void DrawWifiIcon(ID2D1DeviceContext* ctx, ID2D1Factory1* factory, float cx, float cy, float pxScale,
                  bool connected, ID2D1Brush* brush, ID2D1Brush* dimBrush) {
    const auto px = [&](float v) { return v * pxScale; };
    const float baseY = cy + px(4.8f);
    ID2D1Brush* arcBrush = connected ? brush : dimBrush;

    ctx->FillEllipse(D2D1::Ellipse({cx, baseY - px(1.0f)}, px(1.4f), px(1.4f)), arcBrush);

    const float sw = px(1.65f);
    DrawArcStroke(ctx, factory, {cx - px(2.6f), baseY - px(3.7f)}, {cx + px(2.6f), baseY - px(3.7f)},
                  px(3.6f), arcBrush, sw);
    DrawArcStroke(ctx, factory, {cx - px(5.0f), baseY - px(6.1f)}, {cx + px(5.0f), baseY - px(6.1f)},
                  px(7.0f), arcBrush, sw);
    DrawArcStroke(ctx, factory, {cx - px(7.4f), baseY - px(8.5f)}, {cx + px(7.4f), baseY - px(8.5f)},
                  px(10.4f), arcBrush, sw);

    if (!connected) {
        ctx->DrawLine({cx - px(6.5f), cy - px(5.2f)}, {cx + px(6.5f), cy + px(5.4f)}, brush, px(1.65f));
    }
}

void DrawEthernetIcon(ID2D1DeviceContext* ctx, float cx, float cy, float pxScale, ID2D1Brush* brush) {
    const auto px = [&](float v) { return v * pxScale; };
    const float sw = px(1.55f);
    const D2D1_ROUNDED_RECT port = D2D1::RoundedRect(
        D2D1::RectF(cx - px(6.5f), cy - px(5.2f), cx + px(6.5f), cy + px(4.2f)), px(2.0f), px(2.0f));
    ctx->DrawRoundedRectangle(port, brush, sw);
    ctx->FillRectangle(D2D1::RectF(cx - px(2.8f), cy + px(4.2f), cx + px(2.8f), cy + px(6.0f)), brush);
    for (int i = -1; i <= 1; ++i) {
        const float pxLine = cx + static_cast<float>(i) * px(2.6f);
        ctx->DrawLine({pxLine, cy - px(5.0f)}, {pxLine, cy - px(1.8f)}, brush, px(1.3f));
    }
}

void DrawBluetoothIcon(ID2D1DeviceContext* ctx, float cx, float cy, float pxScale, ID2D1Brush* brush) {
    const auto px = [&](float v) { return v * pxScale; };
    const float sw = px(1.55f);
    ctx->DrawLine({cx, cy - px(6.0f)}, {cx, cy + px(6.0f)}, brush, sw);
    ctx->DrawLine({cx, cy - px(6.0f)}, {cx + px(3.6f), cy - px(2.8f)}, brush, sw);
    ctx->DrawLine({cx + px(3.6f), cy - px(2.8f)}, {cx - px(3.2f), cy + px(2.8f)}, brush, sw);
    ctx->DrawLine({cx, cy + px(6.0f)}, {cx + px(3.6f), cy + px(2.8f)}, brush, sw);
    ctx->DrawLine({cx + px(3.6f), cy + px(2.8f)}, {cx - px(3.2f), cy - px(2.8f)}, brush, sw);
}

void DrawBellIcon(ID2D1DeviceContext* ctx, ID2D1Factory1* factory, float cx, float cy, float pxScale, ID2D1Brush* brush) {
    const auto px = [&](float v) { return v * pxScale; };
    if (!ctx || !factory || !brush) return;

    // Top crown nub
    ctx->FillEllipse(D2D1::Ellipse({cx, cy - px(5.6f)}, px(1.35f), px(1.35f)), brush);

    // Smooth filled macOS-style bell silhouette
    winrt::com_ptr<ID2D1PathGeometry> bell;
    if (SUCCEEDED(factory->CreatePathGeometry(bell.put())) && bell) {
        winrt::com_ptr<ID2D1GeometrySink> sink;
        if (SUCCEEDED(bell->Open(sink.put())) && sink) {
            sink->BeginFigure({cx, cy - px(5.2f)}, D2D1_FIGURE_BEGIN_FILLED);
            sink->AddBezier({{cx + px(2.9f), cy - px(5.15f)}, {cx + px(4.2f), cy - px(3.0f)}, {cx + px(4.2f), cy - px(0.4f)}});
            sink->AddBezier({{cx + px(4.2f), cy + px(1.4f)}, {cx + px(5.0f), cy + px(2.15f)}, {cx + px(5.7f), cy + px(2.7f)}});
            sink->AddBezier({{cx + px(5.9f), cy + px(3.15f)}, {cx + px(5.55f), cy + px(3.4f)}, {cx + px(5.1f), cy + px(3.4f)}});
            sink->AddLine({cx - px(5.1f), cy + px(3.4f)});
            sink->AddBezier({{cx - px(5.55f), cy + px(3.4f)}, {cx - px(5.9f), cy + px(3.15f)}, {cx - px(5.7f), cy + px(2.7f)}});
            sink->AddBezier({{cx - px(5.0f), cy + px(2.15f)}, {cx - px(4.2f), cy + px(1.4f)}, {cx - px(4.2f), cy - px(0.4f)}});
            sink->AddBezier({{cx - px(4.2f), cy - px(3.0f)}, {cx - px(2.9f), cy - px(5.15f)}, {cx, cy - px(5.2f)}});
            sink->EndFigure(D2D1_FIGURE_END_CLOSED);
            sink->Close();
            ctx->FillGeometry(bell.get(), brush);
        }
    }

    // Crisp separated clapper underneath
    winrt::com_ptr<ID2D1PathGeometry> clapper;
    if (SUCCEEDED(factory->CreatePathGeometry(clapper.put())) && clapper) {
        winrt::com_ptr<ID2D1GeometrySink> sink;
        if (SUCCEEDED(clapper->Open(sink.put())) && sink) {
            sink->BeginFigure({cx - px(1.85f), cy + px(4.35f)}, D2D1_FIGURE_BEGIN_FILLED);
            sink->AddBezier({{cx - px(1.55f), cy + px(6.45f)}, {cx + px(1.55f), cy + px(6.45f)}, {cx + px(1.85f), cy + px(4.35f)}});
            sink->EndFigure(D2D1_FIGURE_END_CLOSED);
            sink->Close();
            ctx->FillGeometry(clapper.get(), brush);
        }
    }
}

PopoverKind ItemIdToPopoverKind(int itemId) noexcept {
    switch (itemId) {
        case kItemVolume: return PopoverKind::Volume;
        case kItemNetwork: return PopoverKind::Wifi;
        case kItemBluetooth: return PopoverKind::Bluetooth;
        case kItemBattery: return PopoverKind::Battery;
        case kItemControlCenter: return PopoverKind::ControlCenter;
        case kItemClock: return PopoverKind::Calendar;
        case kItemTrayOverflow: return PopoverKind::TrayOverflow;
        default: return PopoverKind::None;
    }
}

int PopoverKindToItemId(PopoverKind kind) noexcept {
    switch (kind) {
        case PopoverKind::Volume: return kItemVolume;
        case PopoverKind::Wifi: return kItemNetwork;
        case PopoverKind::Bluetooth: return kItemBluetooth;
        case PopoverKind::Battery: return kItemBattery;
        case PopoverKind::ControlCenter: return kItemControlCenter;
        case PopoverKind::Calendar: return kItemClock;
        case PopoverKind::TrayOverflow: return kItemTrayOverflow;
        default: return 0;
    }
}

}  // namespace

int ComputeTopBarHitIndex(const std::vector<TopBarItem>& items, float dipX, float dipY,
                          float barHeightDip) noexcept {
    if (dipY < 0.0f || dipY > barHeightDip) return -1;
    for (size_t i = 0; i < items.size(); ++i) {
        if (dipX >= items[i].left && dipX <= items[i].right) {
            return static_cast<int>(i);
        }
    }
    return -1;
}

TopBarWindow::~TopBarWindow() {
    Shutdown();
}

void TopBarWindow::Initialize(HINSTANCE hInst, GraphicsDevice& gfx, CompositionHost& comp, MacMenuWindow& menu,
                              Callbacks cb) {
    m_hInst = hInst;
    m_gfx = &gfx;
    m_comp = &comp;
    m_menu = &menu;
    m_cb = std::move(cb);

    m_popover.Initialize(hInst, gfx, comp, {
        [this]() {
            m_status = QuerySystemStatus(true, &m_status, m_activeApp.hwnd);
            m_allTrayApps = EnumerateRunningTrayApps();
            RebuildVisibleTrayApps();
            LayoutItems();
            Redraw();
        },
        [this](GlassTheme nextTheme) {
            if (m_cb.onChangeTheme) m_cb.onChangeTheme(nextTheme);
        },
        [this]() {
            if (m_cb.onToggleTaskbar) m_cb.onToggleTaskbar();
        },
        [this]() {
            OpenNotificationCenter();
        },
        [this](const std::wstring& key) {
            const std::wstring norm = NormalizeKey(key);
            auto it = std::find(m_cfg.hiddenTrayApps.begin(), m_cfg.hiddenTrayApps.end(), norm);
            if (it != m_cfg.hiddenTrayApps.end()) {
                m_cfg.hiddenTrayApps.erase(it);
            } else {
                m_cfg.hiddenTrayApps.push_back(norm);
            }
            if (m_cb.onHiddenTrayAppsChanged) m_cb.onHiddenTrayAppsChanged(m_cfg.hiddenTrayApps);
            RebuildVisibleTrayApps();
            LayoutItems();
            Redraw();
        },
        [this]() {
            m_activeId = 0;
            Redraw();
            if (m_cb.onIdleHint) m_cb.onIdleHint();
        },
        [this](PopoverKind targetKind) {
            const int itemId = PopoverKindToItemId(targetKind);
            float anchorRightDip = m_barWidthDip - 10.0f;
            for (const auto& it : m_items) {
                if (it.id == itemId) {
                    anchorRightDip = it.right;
                    break;
                }
            }
            m_activeId = itemId;
            Redraw();
            POINT anchor{
                m_monitorRect.left + static_cast<int>(std::round(anchorRightDip * m_dpiScale)),
                m_monitorRect.top + static_cast<int>(std::round((kBarHeightDip + 4.0f) * m_dpiScale)),
            };
            m_popover.Show(targetKind, m_monitor, anchor, m_cfg, m_dpiScale);
        },
    });

    m_notifCenter.Initialize(hInst, gfx, comp, {
        [this](int64_t id) {
            m_notifMonitor.Dismiss(id);
            m_notifCenter.UpdateNotifications(m_notifMonitor.Items(), m_cfg.doNotDisturb);
            Redraw();
        },
        [this]() {
            const uint64_t wm = m_notifMonitor.ClearAll();
            m_cfg.clearedNotifWatermark = wm;
            if (m_cb.onClearedNotifWatermarkChanged) m_cb.onClearedNotifWatermarkChanged(wm);
            m_notifCenter.UpdateNotifications(m_notifMonitor.Items(), m_cfg.doNotDisturb);
            Redraw();
        },
        [this](bool dnd) {
            m_cfg.doNotDisturb = dnd;
            if (m_cb.onDoNotDisturbChanged) m_cb.onDoNotDisturbChanged(dnd);
            if (dnd) m_notifCenter.HideBanners();
            m_notifCenter.UpdateNotifications(m_notifMonitor.Items(), m_cfg.doNotDisturb);
            Redraw();
        },
        [this]() {
            if (m_activeId == kItemNotifications) {
                m_activeId = 0;
                Redraw();
            }
            if (m_cb.onIdleHint) m_cb.onIdleHint();
        },
    });

    m_activeApp = QueryActiveAppInfo();
    // Cheap fields only (clock, IME). The device/network/radio query runs on a worker: at logon the WLAN
    // and Bluetooth services are often still starting and answering in seconds, not milliseconds.
    m_status = QuerySystemStatus(false, &m_status, m_activeApp.hwnd);
    RequestSlowStatusRefresh();
    // Start the tray scan but do not read it: at logon the notification area is still being populated by
    // the other launch items, and the UIAutomation walk costs hundreds of milliseconds. The bar picks the
    // result up on its first status tick, well after the first frame is on screen.
    StartTrayEnumerationAsync();
}

void TopBarWindow::RequestSlowStatusRefresh() {
    if (m_statusQueryInFlight->exchange(true)) return;
    const HWND target = m_hwnd;
    const HWND activeHwnd = m_activeApp.hwnd;
    const SystemStatusSnapshot previous = m_status;
    const std::shared_ptr<AsyncStatusSlot> slot = m_statusSlot;
    const std::shared_ptr<std::atomic<bool>> inFlight = m_statusQueryInFlight;
    std::thread([slot, inFlight, target, activeHwnd, previous]() {
        const HRESULT hrCom = CoInitializeEx(nullptr, COINIT_MULTITHREADED);
        SetThreadPriority(GetCurrentThread(), THREAD_PRIORITY_BELOW_NORMAL);
        SystemStatusSnapshot next;
        try {
            next = QuerySystemStatus(true, &previous, activeHwnd);
        } catch (...) {
            next = previous;
        }
        {
            std::lock_guard<std::mutex> lock(slot->mutex);
            slot->value = std::make_shared<SystemStatusSnapshot>(std::move(next));
        }
        inFlight->store(false);
        if (target) PostMessageW(target, WM_LITEDOCK_STATUS_READY, 0, 0);
        if (SUCCEEDED(hrCom)) CoUninitialize();
    }).detach();
}

void TopBarWindow::ConsumeAsyncStatus() {
    std::shared_ptr<SystemStatusSnapshot> next;
    {
        std::lock_guard<std::mutex> lock(m_statusSlot->mutex);
        next.swap(m_statusSlot->value);
    }
    if (!next) return;

    SystemStatusSnapshot merged = *next;
    // The worker sampled the clock up to a second ago; keep the live clock text.
    merged.clockText = m_status.clockText;
    if (merged == m_status) return;

    const bool relayout = (merged.hasBattery != m_status.hasBattery) ||
                          (merged.hasBluetooth != m_status.hasBluetooth) ||
                          (merged.imeLabel != m_status.imeLabel) ||
                          (merged.clockText.size() != m_status.clockText.size());
    m_status = std::move(merged);
    if (relayout) LayoutItems();
    Redraw();
}

void TopBarWindow::RefreshWallpaperLuminance() {
    if (!m_gfx) return;
    FrostedGlassPlate::UpdateWallpaperLuminance(SampleTopBarWallpaperLuminance(m_gfx->WicFactory()));
}

void TopBarWindow::Shutdown() {
    if (m_shuttingDown) return;
    m_shuttingDown = true;

    m_popover.Hide();
    m_notifCenter.Shutdown();
    UnregisterAppBar();
    if (m_hwnd) {
        KillTimer(m_hwnd, kTimerStatus);
        DestroyWindow(m_hwnd);
        m_hwnd = nullptr;
    }
    m_target = nullptr;
    m_root = nullptr;
    m_contentVisual = nullptr;
    m_contentSurface = nullptr;
    m_contentBrush = nullptr;
    m_contentSurfW = 0;
    m_contentSurfH = 0;
}

void TopBarWindow::HandleEndSession() {
    m_popover.Hide();
    m_notifCenter.HideAll();
    UnregisterAppBar();
}

void TopBarWindow::EnsureWindowCreated() {
    if (m_hwnd && IsWindow(m_hwnd)) return;

    WNDCLASSEXW wc{};
    wc.cbSize = sizeof(wc);
    wc.hInstance = m_hInst;
    wc.hCursor = LoadCursorW(nullptr, IDC_ARROW);
    wc.lpfnWndProc = &TopBarWindow::WndProc;
    wc.lpszClassName = kTopBarClass;
    RegisterClassExW(&wc);

    m_hwnd = CreateWindowExW(
        WS_EX_NOREDIRECTIONBITMAP | WS_EX_TOOLWINDOW | WS_EX_TOPMOST | WS_EX_NOACTIVATE,
        kTopBarClass, L"LiteDockTopBar", WS_POPUP,
        0, 0, 1280, 32, nullptr, nullptr, m_hInst, this);

    if (m_hwnd && m_comp) {
        m_target = m_comp->CreateWindowTarget(m_hwnd, true);
        if (m_target) {
            const auto& c = m_comp->GetCompositor();
            m_root = c.CreateContainerVisual();
            m_root.RelativeSizeAdjustment({1.0f, 1.0f});
            m_target.Root(m_root);

            m_glass.Initialize(*m_comp, 4.5f, GlassSurfaceKind::TopBar);
            m_contentVisual = c.CreateSpriteVisual();

            m_root.Children().InsertAtTop(m_glass.Visual());
            m_root.Children().InsertAtTop(m_contentVisual);
        }
        SetTimer(m_hwnd, kTimerStatus, 1000, nullptr);
    }
}

void TopBarWindow::RegisterAppBar() {
    if (m_appBarRegistered || !m_hwnd) return;
    APPBARDATA abd{};
    abd.cbSize = sizeof(abd);
    abd.hWnd = m_hwnd;
    abd.uCallbackMessage = WM_LITEDOCK_APPBAR;
    if (SHAppBarMessage(ABM_NEW, &abd)) {
        m_appBarRegistered = true;
    }
}

void TopBarWindow::UnregisterAppBar() {
    if (!m_appBarRegistered || !m_hwnd) return;
    APPBARDATA abd{};
    abd.cbSize = sizeof(abd);
    abd.hWnd = m_hwnd;
    SHAppBarMessage(ABM_REMOVE, &abd);
    m_appBarRegistered = false;
}

void TopBarWindow::UpdateAppBarPosition() {
    if (!m_hwnd) return;
    HMONITOR mon = m_monitor ? m_monitor : MonitorFromPoint(POINT{0, 0}, MONITOR_DEFAULTTOPRIMARY);
    MONITORINFO mi{sizeof(mi)};
    if (!GetMonitorInfoW(mon, &mi)) return;
    m_monitorRect = mi.rcMonitor;

    const int monW = mi.rcMonitor.right - mi.rcMonitor.left;
    const int barPxH = std::max(24, static_cast<int>(std::round(kBarHeightDip * m_dpiScale)));
    m_barWidthDip = static_cast<float>(monW) / m_dpiScale;

    if (!m_enabled) {
        m_popover.Hide();
        UnregisterAppBar();
        ShowWindow(m_hwnd, SW_HIDE);
        return;
    }

    if (m_reserveSpace) {
        RegisterAppBar();
        if (m_appBarRegistered) {
            APPBARDATA abd{};
            abd.cbSize = sizeof(abd);
            abd.hWnd = m_hwnd;
            abd.uEdge = ABE_TOP;
            abd.rc = {mi.rcMonitor.left, mi.rcMonitor.top, mi.rcMonitor.right, mi.rcMonitor.top + barPxH};
            SHAppBarMessage(ABM_QUERYPOS, &abd);
            abd.rc.top = mi.rcMonitor.top;
            abd.rc.bottom = abd.rc.top + barPxH;
            SHAppBarMessage(ABM_SETPOS, &abd);
        }
    } else {
        UnregisterAppBar();
    }

    m_glass.ApplyTheme(m_cfg.theme, m_cfg.glassOpacity, m_dpiScale);
    m_glass.SetBounds(0.0f, 0.0f, static_cast<float>(monW), static_cast<float>(barPxH), 0.0f);
    LayoutItems();
    Redraw();

    const UINT swpFlags = SWP_NOACTIVATE | (m_fullscreenPaused ? SWP_HIDEWINDOW : SWP_SHOWWINDOW);
    SetWindowPos(m_hwnd, HWND_TOPMOST, mi.rcMonitor.left, mi.rcMonitor.top, monW, barPxH, swpFlags);
}

void TopBarWindow::ApplyConfig(HMONITOR monitor, const DockConfig& cfg, float dpiScale) {
    m_monitor = monitor;
    m_cfg = cfg;
    m_dpiScale = std::max(1.0f, dpiScale);
    m_enabled = cfg.showTopBar;
    m_reserveSpace = cfg.topBarReserveSpace;
    m_trayCollapsed = cfg.topBarTrayCollapsed;

    if (!m_enabled && (!m_hwnd || !IsWindow(m_hwnd))) {
        return;
    }

    EnsureWindowCreated();
    m_notifMonitor.SetClearedWatermark(m_cfg.clearedNotifWatermark);
    std::vector<WindowsNotification> initialUnused;
    m_notifMonitor.Poll(initialUnused, true);
    m_activeApp = QueryActiveAppInfo(&m_activeApp);
    m_status = QuerySystemStatus(false, &m_status, m_activeApp.hwnd);
    RequestSlowStatusRefresh();
    m_allTrayApps = EnumerateRunningTrayApps();
    RebuildVisibleTrayApps();
    UpdateAppBarPosition();
    m_popover.ApplyTheme(m_cfg, m_dpiScale);
    m_notifCenter.ApplyTheme(m_cfg, m_dpiScale);
}

void TopBarWindow::UpdateActiveApp() {
    if (!m_enabled || !m_hwnd) return;
    ActiveAppInfo next = QueryActiveAppInfo(&m_activeApp);
    const std::wstring nextIme = QueryInputMethodLabel(next.hwnd);
    if (next.hwnd != m_activeApp.hwnd || next.appName != m_activeApp.appName ||
        next.isTopMost != m_activeApp.isTopMost || next.isMaximized != m_activeApp.isMaximized ||
        nextIme != m_status.imeLabel) {
        const bool layoutChanged = (next.appName != m_activeApp.appName) || (nextIme != m_status.imeLabel);
        m_activeApp = std::move(next);
        m_status.imeLabel = nextIme;
        if (layoutChanged) {
            LayoutItems();
            Redraw();
        }
    }
}

void TopBarWindow::SetFullscreenPaused(bool paused) {
    if (m_fullscreenPaused == paused) return;
    m_fullscreenPaused = paused;
    if (!m_hwnd || !m_enabled) return;
    if (m_fullscreenPaused) {
        m_popover.Hide();
        m_notifCenter.HideAll();
        ShowWindow(m_hwnd, SW_HIDE);
    } else {
        SetWindowPos(m_hwnd, HWND_TOPMOST, m_monitorRect.left, m_monitorRect.top,
                     m_monitorRect.right - m_monitorRect.left,
                     std::max(24, static_cast<int>(std::round(kBarHeightDip * m_dpiScale))),
                     SWP_NOACTIVATE | SWP_SHOWWINDOW);
    }
}

void TopBarWindow::HandleDeviceLost() {
    if (!m_enabled || !m_hwnd) return;
    m_contentSurface = nullptr;
    m_contentBrush = nullptr;
    m_contentSurfW = 0;
    m_contentSurfH = 0;
    m_glass.ApplyTheme(m_cfg.theme, m_cfg.glassOpacity, m_dpiScale);
    m_popover.ApplyTheme(m_cfg, m_dpiScale);
    m_notifCenter.HandleDeviceLost(m_cfg, m_dpiScale);
    Redraw();
}

void TopBarWindow::RebuildVisibleTrayApps() {
    m_visibleTrayApps.clear();
    for (const auto& app : m_allTrayApps) {
        const std::wstring norm = NormalizeKey(app.key);
        if (std::find(m_cfg.hiddenTrayApps.begin(), m_cfg.hiddenTrayApps.end(), norm) ==
            m_cfg.hiddenTrayApps.end()) {
            m_visibleTrayApps.push_back(app);
        }
    }
}

size_t TopBarWindow::CountCurrentlyHiddenTrayApps() const {
    return CountHiddenTrayIcons(m_allTrayApps, m_cfg.hiddenTrayApps);
}

void TopBarWindow::OpenNotificationCenter() {
    m_popover.Hide();
    std::vector<WindowsNotification> unused;
    m_notifMonitor.Poll(unused, true);
    m_notifMonitor.MarkAllRead();
    m_activeId = kItemNotifications;
    Redraw();
    m_notifCenter.ShowCenter(m_monitor, m_cfg, m_dpiScale, m_notifMonitor.Items(), m_cfg.doNotDisturb);
}

void TopBarWindow::LayoutItems() {
    m_items.clear();

    auto measureText = [&](const std::wstring& txt, DWRITE_FONT_WEIGHT weight, float sizeDip, float maxW) -> float {
        if (!m_gfx || !m_gfx->DWriteFactory() || txt.empty()) return 60.0f;
        winrt::com_ptr<IDWriteTextFormat> fmt;
        if (FAILED(m_gfx->DWriteFactory()->CreateTextFormat(L"Microsoft YaHei UI", nullptr, weight,
                                                            DWRITE_FONT_STYLE_NORMAL, DWRITE_FONT_STRETCH_NORMAL,
                                                            sizeDip, L"zh-CN", fmt.put())) ||
            !fmt) {
            return 60.0f;
        }
        winrt::com_ptr<IDWriteTextLayout> tl;
        if (FAILED(m_gfx->DWriteFactory()->CreateTextLayout(txt.c_str(), static_cast<UINT32>(txt.size()), fmt.get(),
                                                            maxW, kBarHeightDip, tl.put())) ||
            !tl) {
            return 60.0f;
        }
        DWRITE_TEXT_METRICS tm{};
        if (SUCCEEDED(tl->GetMetrics(&tm))) {
            return tm.width;
        }
        return 60.0f;
    };

    const std::wstring appLabel = m_activeApp.appName.empty() ? L"桌面" : m_activeApp.appName;
    const float appW = std::clamp(std::ceil(measureText(appLabel, DWRITE_FONT_WEIGHT_SEMI_BOLD, 13.2f, 200.0f)) + 18.0f,
                                  52.0f, 210.0f);

    float lx = 8.0f;
    constexpr float kGap = 2.0f;
    auto pushLeft = [&](int id, float w, std::wstring lbl) {
        m_items.push_back({id, lx, lx + w, std::move(lbl), false});
        lx += w + kGap;
    };

    pushLeft(kItemLogo, 36.0f, L"");
    pushLeft(kItemActiveApp, appW, appLabel);
    pushLeft(kItemMenuWindow, 44.0f, L"窗口");
    pushLeft(kItemMenuGo, 44.0f, L"前往");

    const float clockW = std::clamp(
        std::ceil(measureText(m_status.clockText, DWRITE_FONT_WEIGHT_MEDIUM, 13.0f, 220.0f)) + 14.0f, 114.0f, 230.0f);
    float rx = m_barWidthDip - 8.0f;
    auto pushRight = [&](int id, float w, std::wstring lbl) {
        const float left = rx - w;
        if (left > lx + 8.0f) {
            m_items.push_back({id, left, rx, std::move(lbl), true});
        }
        rx = left - kGap;
    };

    pushRight(kItemClock, clockW, m_status.clockText);
    pushRight(kItemNotifications, 28.0f, L"");
    pushRight(kItemControlCenter, 30.0f, L"");
    if (m_status.hasBattery) {
        pushRight(kItemBattery, 58.0f, L"");
    }
    if (m_status.hasBluetooth) {
        pushRight(kItemBluetooth, 28.0f, L"");
    }
    pushRight(kItemNetwork, 28.0f, L"");
    pushRight(kItemVolume, 28.0f, L"");
    pushRight(kItemIme, 30.0f, m_status.imeLabel);

    rx -= 6.0f;  // clean spacing before Tray cluster

    if (!m_trayCollapsed && !m_visibleTrayApps.empty()) {
        const size_t inlineCount = std::min(m_visibleTrayApps.size(), kMaxInlineTrayIcons);
        for (size_t i = inlineCount; i > 0; --i) {
            const size_t idx = i - 1;
            pushRight(kItemTrayBase + static_cast<int>(idx), 26.0f, m_visibleTrayApps[idx].name);
        }
        if (m_visibleTrayApps.size() > kMaxInlineTrayIcons) {
            pushRight(kItemTrayOverflow, 24.0f, L"");
        }
    }
    pushRight(kItemTrayToggle, 22.0f, L"");

    // Debug-only geometry dump: the bar is a self-drawn composition surface, so a hit-test bug can only
    // be told apart from a rendering bug by knowing where the items were laid out.
    {
        std::wstring dump;
        dump.reserve(m_items.size() * 14);
        for (const auto& it : m_items) {
            dump += std::to_wstring(it.id);
            dump += L':';
            dump += std::to_wstring(static_cast<int>(it.left));
            dump += L'-';
            dump += std::to_wstring(static_cast<int>(it.right));
            dump += L' ';
        }
        LD_LOG(L"TopBar layout: scale=%.2f barW=%.0f items=%zu [%s]", m_dpiScale, m_barWidthDip, m_items.size(),
               dump.c_str());
    }
}

void TopBarWindow::Redraw() {
    if (!m_comp || !m_gfx || !m_contentVisual || !m_enabled) return;
    try {
        const auto px = [&](float dip) { return dip * m_dpiScale; };
        const int pxW = std::max(64, static_cast<int>(std::round(px(m_barWidthDip))));
        const int pxH = std::max(24, static_cast<int>(std::round(px(kBarHeightDip))));

        if (!m_contentSurface || m_contentSurfW != pxW || m_contentSurfH != pxH) {
            m_contentSurface = m_comp->CreateDrawingSurface(pxW, pxH);
            if (!m_contentSurface) return;
            m_contentSurfW = pxW;
            m_contentSurfH = pxH;
            m_contentBrush = m_comp->GetCompositor().CreateSurfaceBrush(m_contentSurface);
            m_contentBrush.Stretch(wuc::CompositionStretch::Fill);
            m_contentVisual.Brush(m_contentBrush);
        }

        const bool dark = m_glass.IsDarkEffective();
        IDWriteFactory* dw = m_gfx->DWriteFactory();
        ID2D1Factory1* d2d = m_gfx->D2DFactory();
        if (!dw || !d2d) return;

        m_comp->Draw(m_contentSurface, pxW, pxH, [&](ID2D1DeviceContext* ctx) {
            ctx->SetTextAntialiasMode(D2D1_TEXT_ANTIALIAS_MODE_GRAYSCALE);

            winrt::com_ptr<ID2D1SolidColorBrush> inkBr, shadowNearBr, shadowFarBr, dimBr, pillBg, pillRim, greenBr,
                warnBr, imeBg, imeBorder, sepBr;
            ctx->CreateSolidColorBrush(
                dark ? D2D1::ColorF(1.0f, 1.0f, 1.0f, 1.0f) : D2D1::ColorF(0.03f, 0.04f, 0.07f, 0.99f),
                inkBr.put());
            ctx->CreateSolidColorBrush(
                dark ? D2D1::ColorF(0.0f, 0.0f, 0.0f, 0.62f) : D2D1::ColorF(1.0f, 1.0f, 1.0f, 0.42f),
                shadowNearBr.put());
            ctx->CreateSolidColorBrush(
                dark ? D2D1::ColorF(0.0f, 0.0f, 0.0f, 0.28f) : D2D1::ColorF(1.0f, 1.0f, 1.0f, 0.22f),
                shadowFarBr.put());
            ctx->CreateSolidColorBrush(
                dark ? D2D1::ColorF(1.0f, 1.0f, 1.0f, 0.36f) : D2D1::ColorF(0.03f, 0.04f, 0.07f, 0.32f),
                dimBr.put());
            ctx->CreateSolidColorBrush(
                dark ? D2D1::ColorF(1.0f, 1.0f, 1.0f, 0.20f) : D2D1::ColorF(1.0f, 1.0f, 1.0f, 0.60f),
                pillBg.put());
            ctx->CreateSolidColorBrush(
                dark ? D2D1::ColorF(1.0f, 1.0f, 1.0f, 0.36f) : D2D1::ColorF(1.0f, 1.0f, 1.0f, 0.88f),
                pillRim.put());
            ctx->CreateSolidColorBrush(D2D1::ColorF(0.18f, 0.84f, 0.46f, 0.96f), greenBr.put());
            ctx->CreateSolidColorBrush(D2D1::ColorF(0.95f, 0.30f, 0.25f, 0.96f), warnBr.put());
            ctx->CreateSolidColorBrush(
                dark ? D2D1::ColorF(1.0f, 1.0f, 1.0f, 0.14f) : D2D1::ColorF(1.0f, 1.0f, 1.0f, 0.44f),
                imeBg.put());
            ctx->CreateSolidColorBrush(
                dark ? D2D1::ColorF(1.0f, 1.0f, 1.0f, 0.38f) : D2D1::ColorF(0.03f, 0.04f, 0.07f, 0.28f),
                imeBorder.put());
            ctx->CreateSolidColorBrush(
                dark ? D2D1::ColorF(1.0f, 1.0f, 1.0f, 0.24f) : D2D1::ColorF(0.03f, 0.04f, 0.07f, 0.18f),
                sepBr.put());

            winrt::com_ptr<IDWriteTextFormat> fmtSemiBold, fmtMedium, fmtBattery, fmtIme;
            dw->CreateTextFormat(L"Microsoft YaHei UI", nullptr, DWRITE_FONT_WEIGHT_SEMI_BOLD,
                                 DWRITE_FONT_STYLE_NORMAL, DWRITE_FONT_STRETCH_NORMAL, px(13.2f), L"zh-CN",
                                 fmtSemiBold.put());
            dw->CreateTextFormat(L"Microsoft YaHei UI", nullptr, DWRITE_FONT_WEIGHT_MEDIUM,
                                 DWRITE_FONT_STYLE_NORMAL, DWRITE_FONT_STRETCH_NORMAL, px(13.0f), L"zh-CN",
                                 fmtMedium.put());
            dw->CreateTextFormat(L"Microsoft YaHei UI", nullptr, DWRITE_FONT_WEIGHT_SEMI_BOLD,
                                 DWRITE_FONT_STYLE_NORMAL, DWRITE_FONT_STRETCH_NORMAL, px(11.2f), L"zh-CN",
                                 fmtBattery.put());
            dw->CreateTextFormat(L"Microsoft YaHei UI", nullptr, DWRITE_FONT_WEIGHT_SEMI_BOLD,
                                 DWRITE_FONT_STYLE_NORMAL, DWRITE_FONT_STRETCH_NORMAL, px(11.0f), L"zh-CN",
                                 fmtIme.put());

            auto prepFmt = [](IDWriteTextFormat* f, DWRITE_TEXT_ALIGNMENT align) {
                if (!f) return;
                f->SetTextAlignment(align);
                f->SetParagraphAlignment(DWRITE_PARAGRAPH_ALIGNMENT_CENTER);
                f->SetWordWrapping(DWRITE_WORD_WRAPPING_NO_WRAP);
            };
            prepFmt(fmtSemiBold.get(), DWRITE_TEXT_ALIGNMENT_CENTER);
            prepFmt(fmtMedium.get(), DWRITE_TEXT_ALIGNMENT_CENTER);
            prepFmt(fmtBattery.get(), DWRITE_TEXT_ALIGNMENT_LEADING);
            prepFmt(fmtIme.get(), DWRITE_TEXT_ALIGNMENT_CENTER);

            if (fmtSemiBold) {
                DWRITE_TRIMMING trim{DWRITE_TRIMMING_GRANULARITY_CHARACTER, 0, 0};
                winrt::com_ptr<IDWriteInlineObject> ell;
                if (SUCCEEDED(dw->CreateEllipsisTrimmingSign(fmtSemiBold.get(), ell.put())) && ell) {
                    fmtSemiBold->SetTrimming(&trim, ell.get());
                }
            }

            const float fh = static_cast<float>(pxH);
            const float cy = fh * 0.5f;
            const float dy1 = px(dark ? 1.0f : 0.9f);
            const float dy2 = px(1.8f);

            auto drawLabelWithShadow = [&](const std::wstring& text, IDWriteTextFormat* tf, float rLeft, float rRight) {
                if (!tf || text.empty()) return;
                if (dark) {
                    ctx->DrawText(text.c_str(), static_cast<UINT32>(text.size()), tf,
                                  D2D1::RectF(rLeft, dy2, rRight, fh + dy2), shadowFarBr.get());
                }
                ctx->DrawText(text.c_str(), static_cast<UINT32>(text.size()), tf,
                              D2D1::RectF(rLeft, dy1, rRight, fh + dy1), shadowNearBr.get());
                ctx->DrawText(text.c_str(), static_cast<UINT32>(text.size()), tf,
                              D2D1::RectF(rLeft, 0.0f, rRight, fh), inkBr.get());
            };

            for (const auto& item : m_items) {
                const float x0 = px(item.left);
                const float x1 = px(item.right);
                const float cx = (x0 + x1) * 0.5f;

                if (item.id == m_hoveredId || item.id == m_activeId) {
                    const D2D1_ROUNDED_RECT rr = D2D1::RoundedRect(
                        D2D1::RectF(x0 + px(1.0f), px(3.0f), x1 - px(1.0f), px(kBarHeightDip - 3.0f)),
                        px(7.0f), px(7.0f));
                    ctx->FillRoundedRectangle(rr, pillBg.get());
                    ctx->DrawRoundedRectangle(rr, pillRim.get(), px(1.0f));
                }

                if (item.id >= kItemTrayBase) {
                    const size_t trayIdx = static_cast<size_t>(item.id - kItemTrayBase);
                    if (trayIdx < m_visibleTrayApps.size()) {
                        constexpr int kTrayIconPx = 48;
                        const size_t expectedBytes = static_cast<size_t>(kTrayIconPx) * kTrayIconPx * 4u;
                        const auto& app = m_visibleTrayApps[trayIdx];
                        auto itIcon = m_trayIconCache.find(app.key);
                        if (itIcon == m_trayIconCache.end() && m_gfx->WicFactory()) {
                            itIcon = m_trayIconCache
                                         .emplace(app.key, ExtractExeIconBgra(app.exePath, m_gfx->WicFactory(), kTrayIconPx))
                                         .first;
                        }
                        const std::vector<uint8_t>* drawPixels = nullptr;
                        if (itIcon != m_trayIconCache.end() && itIcon->second.size() == expectedBytes) {
                            if (m_cfg.topBarOriginalTrayIcons) {
                                drawPixels = &itIcon->second;
                            } else {
                                const std::wstring monoKey = NormalizeKey(app.key) + (dark ? L"#d" : L"#l");
                                auto itMono = m_trayMonoCache.find(monoKey);
                                if (itMono == m_trayMonoCache.end()) {
                                    itMono = m_trayMonoCache
                                                 .emplace(monoKey,
                                                          ConvertBgraToMonochrome(itIcon->second, kTrayIconPx, dark))
                                                 .first;
                                }
                                if (itMono != m_trayMonoCache.end() && itMono->second.size() == expectedBytes) {
                                    drawPixels = &itMono->second;
                                }
                            }
                        }
                        if (drawPixels) {
                            winrt::com_ptr<ID2D1Bitmap1> bmp;
                            const auto props = D2D1::BitmapProperties1(
                                D2D1_BITMAP_OPTIONS_NONE,
                                D2D1::PixelFormat(DXGI_FORMAT_B8G8R8A8_UNORM, D2D1_ALPHA_MODE_PREMULTIPLIED));
                            if (SUCCEEDED(ctx->CreateBitmap(D2D1::SizeU(kTrayIconPx, kTrayIconPx), drawPixels->data(),
                                                            kTrayIconPx * 4, props, bmp.put())) &&
                                bmp) {
                                const float half = px(8.5f);
                                ctx->DrawBitmap(bmp.get(), D2D1::RectF(cx - half, cy - half, cx + half, cy + half),
                                                1.0f, D2D1_BITMAP_INTERPOLATION_MODE_LINEAR);
                            }
                        }
                    }
                    continue;
                }

                switch (item.id) {
                    case kItemLogo: {
                        if (dark) {
                            DrawAppleEmblem(ctx, d2d, cx, cy + px(0.5f) + dy2, px(16.0f), shadowFarBr.get());
                        }
                        DrawAppleEmblem(ctx, d2d, cx, cy + px(0.5f) + dy1, px(16.0f), shadowNearBr.get());
                        DrawAppleEmblem(ctx, d2d, cx, cy + px(0.5f), px(16.0f), inkBr.get());
                        break;
                    }
                    case kItemActiveApp:
                    case kItemMenuWindow:
                    case kItemMenuGo:
                    case kItemClock: {
                        IDWriteTextFormat* tf = (item.id == kItemActiveApp) ? fmtSemiBold.get() : fmtMedium.get();
                        drawLabelWithShadow(item.label, tf, x0 + px(4.0f), x1 - px(4.0f));
                        break;
                    }
                    case kItemTrayToggle: {
                        // '>' when expanded (click hides tray), '<' when collapsed (click expands tray)
                        const float dir = m_trayCollapsed ? -1.0f : 1.0f;
                        const float aw = px(3.2f) * dir;
                        const float ah = px(4.2f);
                        ctx->DrawLine({cx - aw * 0.5f, cy - ah + dy1}, {cx + aw * 0.5f, cy + dy1},
                                      shadowNearBr.get(), px(1.65f));
                        ctx->DrawLine({cx + aw * 0.5f, cy + dy1}, {cx - aw * 0.5f, cy + ah + dy1},
                                      shadowNearBr.get(), px(1.65f));
                        ctx->DrawLine({cx - aw * 0.5f, cy - ah}, {cx + aw * 0.5f, cy}, inkBr.get(), px(1.65f));
                        ctx->DrawLine({cx + aw * 0.5f, cy}, {cx - aw * 0.5f, cy + ah}, inkBr.get(), px(1.65f));
                        break;
                    }
                    case kItemTrayOverflow: {
                        for (int k = -1; k <= 1; ++k) {
                            const float dx = static_cast<float>(k) * px(4.4f);
                            ctx->FillEllipse(D2D1::Ellipse({cx + dx, cy + dy1}, px(1.4f), px(1.4f)),
                                             shadowNearBr.get());
                            ctx->FillEllipse(D2D1::Ellipse({cx + dx, cy}, px(1.4f), px(1.4f)), inkBr.get());
                        }
                        break;
                    }
                    case kItemIme: {
                        // Subtle separator between Tray cluster and System cluster
                        ctx->DrawLine({x0 - px(4.0f), px(7.0f)}, {x0 - px(4.0f), px(kBarHeightDip - 7.0f)}, sepBr.get(),
                                      px(1.0f));
                        const D2D1_ROUNDED_RECT ir = D2D1::RoundedRect(
                            D2D1::RectF(cx - px(10.5f), cy - px(9.0f), cx + px(10.5f), cy + px(9.0f)),
                            px(5.0f), px(5.0f));
                        ctx->FillRoundedRectangle(ir, imeBg.get());
                        ctx->DrawRoundedRectangle(ir, imeBorder.get(), px(1.0f));
                        drawLabelWithShadow(item.label, fmtIme.get(), cx - px(10.5f), cx + px(10.5f));
                        break;
                    }
                    case kItemVolume: {
                        DrawSpeakerIcon(ctx, d2d, cx, cy + dy1, m_dpiScale, m_status.volume, m_status.muted,
                                        shadowNearBr.get());
                        DrawSpeakerIcon(ctx, d2d, cx, cy, m_dpiScale, m_status.volume, m_status.muted,
                                        inkBr.get());
                        break;
                    }
                    case kItemNetwork: {
                        if (m_status.ethernetConnected && !m_status.wifiConnected) {
                            DrawEthernetIcon(ctx, cx, cy + dy1, m_dpiScale, shadowNearBr.get());
                            DrawEthernetIcon(ctx, cx, cy, m_dpiScale, inkBr.get());
                        } else {
                            DrawWifiIcon(ctx, d2d, cx, cy + dy1, m_dpiScale, m_status.wifiConnected,
                                         shadowNearBr.get(), shadowNearBr.get());
                            DrawWifiIcon(ctx, d2d, cx, cy, m_dpiScale, m_status.wifiConnected, inkBr.get(),
                                         dimBr.get());
                        }
                        break;
                    }
                    case kItemBluetooth: {
                        ID2D1SolidColorBrush* btBr = m_status.bluetoothOn ? inkBr.get() : dimBr.get();
                        DrawBluetoothIcon(ctx, cx, cy + dy1, m_dpiScale, shadowNearBr.get());
                        DrawBluetoothIcon(ctx, cx, cy, m_dpiScale, btBr);
                        break;
                    }
                    case kItemBattery: {
                        const float bw = px(18.0f);
                        const float bh = px(10.0f);
                        const float bx = x0 + px(6.0f);
                        const float by = cy - bh * 0.5f;
                        const D2D1_ROUNDED_RECT shell =
                            D2D1::RoundedRect(D2D1::RectF(bx, by, bx + bw, by + bh), px(2.5f), px(2.5f));
                        ctx->DrawRoundedRectangle(shell, inkBr.get(), px(1.4f));
                        ctx->FillRectangle(D2D1::RectF(bx + bw + px(1.0f), cy - px(2.0f), bx + bw + px(2.6f),
                                                       cy + px(2.0f)),
                                           inkBr.get());
                        const float fillFrac = std::clamp(static_cast<float>(m_status.batteryPercent) / 100.0f,
                                                          0.05f, 1.0f);
                        ID2D1SolidColorBrush* fillBr = m_status.batteryCharging
                                                           ? greenBr.get()
                                                           : (m_status.batteryPercent <= 20 ? warnBr.get() : inkBr.get());
                        ctx->FillRoundedRectangle(
                            D2D1::RoundedRect(D2D1::RectF(bx + px(2.0f), by + px(2.0f),
                                                          bx + px(2.0f) + (bw - px(4.0f)) * fillFrac,
                                                          by + bh - px(2.0f)),
                                              px(1.2f), px(1.2f)),
                            fillBr);
                        wchar_t pctBuf[16]{};
                        swprintf_s(pctBuf, L"%d%%", m_status.batteryPercent);
                        drawLabelWithShadow(pctBuf, fmtBattery.get(), bx + bw + px(5.0f), x1 - px(2.0f));
                        break;
                    }
                    case kItemControlCenter: {
                        const float pw = px(14.0f);
                        const float ph = px(5.8f);
                        const float px0 = cx - pw * 0.5f;
                        const float py1 = cy - ph - px(1.2f);
                        const float py2 = cy + px(1.2f);
                        ctx->DrawRoundedRectangle(D2D1::RoundedRect({px0, py1 + dy1, px0 + pw, py1 + ph + dy1}, ph * 0.5f, ph * 0.5f),
                                                  shadowNearBr.get(), px(1.4f));
                        ctx->DrawRoundedRectangle(D2D1::RoundedRect({px0, py2 + dy1, px0 + pw, py2 + ph + dy1}, ph * 0.5f, ph * 0.5f),
                                                  shadowNearBr.get(), px(1.4f));
                        ctx->DrawRoundedRectangle(D2D1::RoundedRect({px0, py1, px0 + pw, py1 + ph}, ph * 0.5f, ph * 0.5f),
                                                  inkBr.get(), px(1.4f));
                        ctx->FillEllipse(D2D1::Ellipse({px0 + pw - ph * 0.5f, py1 + ph * 0.5f}, px(2.0f), px(2.0f)),
                                         inkBr.get());
                        ctx->DrawRoundedRectangle(D2D1::RoundedRect({px0, py2, px0 + pw, py2 + ph}, ph * 0.5f, ph * 0.5f),
                                                  inkBr.get(), px(1.4f));
                        ctx->FillEllipse(D2D1::Ellipse({px0 + ph * 0.5f, py2 + ph * 0.5f}, px(2.0f), px(2.0f)),
                                         inkBr.get());
                        break;
                    }
                    case kItemNotifications: {
                        ID2D1SolidColorBrush* bellBr = m_cfg.doNotDisturb ? dimBr.get() : inkBr.get();
                        DrawBellIcon(ctx, d2d, cx, cy + dy1, m_dpiScale, shadowNearBr.get());
                        DrawBellIcon(ctx, d2d, cx, cy, m_dpiScale, bellBr);
                        if (m_cfg.doNotDisturb) {
                            ctx->DrawLine({cx - px(6.2f), cy - px(5.2f)}, {cx + px(6.2f), cy + px(5.2f)}, inkBr.get(),
                                          px(1.6f));
                        } else if (m_notifMonitor.UnreadCount() > 0) {
                            winrt::com_ptr<ID2D1SolidColorBrush> ringBr;
                            ctx->CreateSolidColorBrush(
                                dark ? D2D1::ColorF(0.10f, 0.12f, 0.16f, 0.92f)
                                     : D2D1::ColorF(0.98f, 0.99f, 1.0f, 0.96f),
                                ringBr.put());
                            const D2D1_POINT_2F dotPt{cx + px(4.6f), cy - px(4.4f)};
                            ctx->FillEllipse(D2D1::Ellipse(dotPt, px(3.3f), px(3.3f)), ringBr.get());
                            ctx->FillEllipse(D2D1::Ellipse(dotPt, px(2.6f), px(2.6f)), warnBr.get());
                        }
                        break;
                    }
                }
            }
        });

        m_contentVisual.Size({static_cast<float>(pxW), static_cast<float>(pxH)});
    } catch (const winrt::hresult_error& e) {
        LD_LOG(L"TopBarWindow::Redraw winrt error: 0x%08X", static_cast<unsigned>(e.code().value));
    }
}

int TopBarWindow::HitTestItem(float dipX, float dipY) const noexcept {
    return ComputeTopBarHitIndex(m_items, dipX, dipY, kBarHeightDip);
}

void TopBarWindow::HandleItemClick(const TopBarItem& item) {
    if (item.id == kItemNotifications) {
        m_popover.Hide();
        if (m_notifCenter.IsCenterVisible()) {
            m_notifCenter.HideCenter();
        } else {
            OpenNotificationCenter();
        }
        return;
    }

    if (item.id == kItemTrayToggle) {
        m_popover.Hide();
        m_notifCenter.HideCenter();
        m_trayCollapsed = !m_trayCollapsed;
        m_cfg.topBarTrayCollapsed = m_trayCollapsed;
        if (m_cb.onToggleTrayCollapsed) m_cb.onToggleTrayCollapsed(m_trayCollapsed);
        LayoutItems();
        Redraw();
        return;
    }

    if (item.id >= kItemTrayBase) {
        m_popover.Hide();
        m_notifCenter.HideCenter();
        const size_t trayIdx = static_cast<size_t>(item.id - kItemTrayBase);
        if (trayIdx < m_visibleTrayApps.size()) {
            ActivateTrayApp(m_visibleTrayApps[trayIdx]);
        }
        return;
    }

    if (item.id == kItemIme) {
        m_popover.Hide();
        ToggleInputMethod(m_activeApp.hwnd);
        m_status.imeLabel = QueryInputMethodLabel(m_activeApp.hwnd);
        Redraw();
        return;
    }

    const PopoverKind popKind = ItemIdToPopoverKind(item.id);
    if (popKind != PopoverKind::None) {
        if (m_popover.IsVisible() && m_popover.ActiveKind() == popKind) {
            m_popover.Hide();
            return;
        }
        m_activeId = item.id;
        Redraw();
        POINT anchor{
            m_monitorRect.left + static_cast<int>(std::round(item.right * m_dpiScale)),
            m_monitorRect.top + static_cast<int>(std::round((kBarHeightDip + 4.0f) * m_dpiScale)),
        };
        m_popover.Show(popKind, m_monitor, anchor, m_cfg, m_dpiScale);
        return;
    }

    m_popover.Hide();
    if (!m_menu) return;

    const ActiveAppInfo appSnap = m_activeApp;
    std::vector<MacMenuItem> menuItems;
    switch (item.id) {
        case kItemLogo:
            menuItems = {
                {kCmdAbout, L"关于本机"},
                {0, L"", true},
                {kCmdDockSettings, L"LiteDock 设置..."},
                {0, L"", true},
                {kCmdExit, L"退出 LiteDock", false, false, true},
            };
            break;

        case kItemActiveApp: {
            const bool hasWin = (appSnap.hwnd != nullptr && IsWindow(appSnap.hwnd));
            menuItems = {
                {kCmdAppMinimize, L"最小化当前窗口", false, !hasWin},
                {kCmdAppMaxRestore, appSnap.isMaximized ? L"还原窗口大小" : L"最大化窗口", false, !hasWin},
                {kCmdAppTopMost, appSnap.isTopMost ? L"取消窗口置顶" : L"置顶当前窗口", false, !hasWin},
                {kCmdAppOpenFolder, L"打开程序所在位置", false, appSnap.exePath.empty()},
                {0, L"", true},
                {kCmdAppClose, L"关闭当前窗口", false, !hasWin, true},
            };
            break;
        }

        case kItemMenuWindow: {
            const bool hasWin = (appSnap.hwnd != nullptr && IsWindow(appSnap.hwnd));
            menuItems = {
                {kCmdWinLeft, L"左半屏贴靠", false, !hasWin},
                {kCmdWinRight, L"右半屏贴靠", false, !hasWin},
                {kCmdWinCenter, L"居中大窗展示", false, !hasWin},
                {0, L"", true},
                {kCmdWinDesktop, L"显示桌面 (Win+D)"},
                {kCmdWinTaskView, L"任务视图 (Win+Tab)"},
            };
            break;
        }

        case kItemMenuGo:
            menuItems = {
                {kCmdGoDesktop, L"显示桌面"},
                {kCmdGoDownloads, L"下载"},
                {kCmdGoDocuments, L"文档"},
                {kCmdGoComputer, L"此电脑"},
                {kCmdGoControl, L"控制面板"},
            };
            break;
    }

    if (menuItems.empty()) return;

    m_activeId = item.id;
    Redraw();

    POINT anchor{
        m_monitorRect.left + static_cast<int>(std::round(item.left * m_dpiScale)),
        m_monitorRect.top + static_cast<int>(std::round((kBarHeightDip + 4.0f) * m_dpiScale)),
    };

    const int cmd = m_menu->ShowModal(m_hwnd, anchor, menuItems, m_cfg, m_dpiScale);
    m_activeId = 0;

    switch (cmd) {
        case kCmdAbout:
            ShellExecuteW(nullptr, L"open", L"ms-settings:about", nullptr, nullptr, SW_SHOWNORMAL);
            break;
        case kCmdDockSettings:
            if (m_cb.onOpenSettings) m_cb.onOpenSettings();
            break;
        case kCmdExit:
            if (m_cb.onExit) m_cb.onExit();
            break;

        case kCmdAppMinimize:
            if (appSnap.hwnd && IsWindow(appSnap.hwnd)) ShowWindowAsync(appSnap.hwnd, SW_MINIMIZE);
            break;
        case kCmdAppMaxRestore:
            if (appSnap.hwnd && IsWindow(appSnap.hwnd)) {
                ShowWindowAsync(appSnap.hwnd, appSnap.isMaximized ? SW_RESTORE : SW_MAXIMIZE);
            }
            break;
        case kCmdAppTopMost:
            ToggleWindowTopMost(appSnap.hwnd);
            break;
        case kCmdAppOpenFolder:
            OpenFileLocation(appSnap.exePath);
            break;
        case kCmdAppClose:
            if (appSnap.hwnd && IsWindow(appSnap.hwnd)) PostMessageW(appSnap.hwnd, WM_CLOSE, 0, 0);
            break;

        case kCmdWinLeft:
            SnapWindowLeft(appSnap.hwnd, m_monitor);
            break;
        case kCmdWinRight:
            SnapWindowRight(appSnap.hwnd, m_monitor);
            break;
        case kCmdWinCenter:
            CenterWindowLarge(appSnap.hwnd, m_monitor);
            break;
        case kCmdWinDesktop:
            SendWinKeyCombo('D');
            break;
        case kCmdWinTaskView:
            SendWinKeyCombo(VK_TAB);
            break;

        case kCmdGoDesktop:
            // Show the desktop, not a File Explorer window on the Desktop folder.
            SendWinKeyCombo('D');
            break;
        case kCmdGoDownloads:
            OpenWindowsDefaultDownloads();
            break;
        case kCmdGoDocuments:
            OpenKnownFolder(FOLDERID_Documents);
            break;
        case kCmdGoComputer:
            ShellExecuteW(nullptr, L"open", L"explorer.exe", L"::{20D04FE0-3AEA-1069-A2D8-08002B30309D}", nullptr,
                          SW_SHOWNORMAL);
            break;
        case kCmdGoControl:
            LaunchApp(L"control.exe");
            break;
    }

    LayoutItems();
    Redraw();
    if (m_cb.onIdleHint) m_cb.onIdleHint();
}

LRESULT CALLBACK TopBarWindow::WndProc(HWND hwnd, UINT msg, WPARAM wParam, LPARAM lParam) {
    TopBarWindow* self = nullptr;
    if (msg == WM_NCCREATE) {
        auto* cs = reinterpret_cast<CREATESTRUCTW*>(lParam);
        self = static_cast<TopBarWindow*>(cs->lpCreateParams);
        SetWindowLongPtrW(hwnd, GWLP_USERDATA, reinterpret_cast<LONG_PTR>(self));
        self->m_hwnd = hwnd;
    } else {
        self = reinterpret_cast<TopBarWindow*>(GetWindowLongPtrW(hwnd, GWLP_USERDATA));
    }
    if (self) return self->HandleMessage(msg, wParam, lParam);
    return DefWindowProcW(hwnd, msg, wParam, lParam);
}

LRESULT TopBarWindow::HandleMessage(UINT msg, WPARAM wParam, LPARAM lParam) {
    try {
        if (msg == WM_LITEDOCK_STATUS_READY) {
            ConsumeAsyncStatus();
            return 0;
        }
        if (msg == WM_LITEDOCK_APPBAR) {
            if (wParam == ABN_POSCHANGED) {
                UpdateAppBarPosition();
            } else if (wParam == ABN_FULLSCREENAPP) {
                SetFullscreenPaused(lParam != 0);
            }
            return 0;
        }

        switch (msg) {
            case WM_MOUSEACTIVATE:
                return MA_NOACTIVATE;

            case WM_TIMER:
                if (wParam == kTimerStatus && m_enabled) {
                    const bool slowQuery = (++m_slowTickCount % 3 == 0);
                    bool needRelayout = false;
                    bool needRedraw = false;

                    ConsumeAsyncStatus();
                    SystemStatusSnapshot next = QuerySystemStatus(false, &m_status, m_activeApp.hwnd);
                    if (!(next == m_status)) {
                        needRelayout = (next.clockText.size() != m_status.clockText.size()) ||
                                       (next.hasBattery != m_status.hasBattery) ||
                                       (next.hasBluetooth != m_status.hasBluetooth) ||
                                       (next.imeLabel != m_status.imeLabel);
                        m_status = std::move(next);
                        needRedraw = true;
                    }
                    if (slowQuery) RequestSlowStatusRefresh();

                    // Snapshot compare only: the tray list itself is refreshed on a background thread.
                    {
                        auto nextTray = EnumerateRunningTrayApps();
                        if (nextTray != m_allTrayApps) {
                            m_allTrayApps = std::move(nextTray);
                            RebuildVisibleTrayApps();
                            needRelayout = true;
                            needRedraw = true;
                        }
                    }

                    std::vector<WindowsNotification> freshNotifs;
                    if (m_notifMonitor.Poll(freshNotifs)) {
                        needRedraw = true;
                        if (m_notifCenter.IsCenterVisible()) {
                            m_notifMonitor.MarkAllRead();
                            m_notifCenter.UpdateNotifications(m_notifMonitor.Items(), m_cfg.doNotDisturb);
                        } else if (!freshNotifs.empty() && !m_cfg.doNotDisturb && !m_fullscreenPaused) {
                            m_notifCenter.ShowBanners(freshNotifs, m_monitor, m_cfg, m_dpiScale);
                        }
                    }

                    if (needRelayout) LayoutItems();
                    if (needRedraw) Redraw();
                    UpdateActiveApp();
                }
                return 0;

            case WM_MOUSEMOVE: {
                if (!m_trackingLeave) {
                    TRACKMOUSEEVENT tme{sizeof(tme), TME_LEAVE, m_hwnd, 0};
                    TrackMouseEvent(&tme);
                    m_trackingLeave = true;
                }
                const float dipX = static_cast<float>(GET_X_LPARAM(lParam)) / m_dpiScale;
                const float dipY = static_cast<float>(GET_Y_LPARAM(lParam)) / m_dpiScale;
                const int idx = HitTestItem(dipX, dipY);
                const int hitId = (idx >= 0) ? m_items[idx].id : 0;
                if (hitId != m_hoveredId) {
                    m_hoveredId = hitId;
                    Redraw();
                }
                return 0;
            }

            case WM_MOUSELEAVE:
                m_trackingLeave = false;
                if (m_hoveredId != 0) {
                    m_hoveredId = 0;
                    Redraw();
                }
                return 0;

            case WM_MOUSEWHEEL: {
                POINT pt{GET_X_LPARAM(lParam), GET_Y_LPARAM(lParam)};
                ScreenToClient(m_hwnd, &pt);
                const float dipX = static_cast<float>(pt.x) / m_dpiScale;
                const float dipY = static_cast<float>(pt.y) / m_dpiScale;
                const int idx = HitTestItem(dipX, dipY);
            if (idx >= 0 && m_items[idx].id == kItemVolume) {
                const short delta = GET_WHEEL_DELTA_WPARAM(wParam);
                AdjustSystemVolume(delta > 0 ? 0.04f : -0.04f);
                m_status.volume = std::clamp(m_status.volume + (delta > 0 ? 0.04f : -0.04f), 0.0f, 1.0f);
                RequestSlowStatusRefresh();
                Redraw();
                return 0;
            }
                break;
            }

            case WM_LBUTTONUP: {
                const float dipX = static_cast<float>(GET_X_LPARAM(lParam)) / m_dpiScale;
                const float dipY = static_cast<float>(GET_Y_LPARAM(lParam)) / m_dpiScale;
                const int idx = HitTestItem(dipX, dipY);
                if (idx >= 0) {
                    const TopBarItem itemCopy = m_items[idx];
                    HandleItemClick(itemCopy);
                }
                return 0;
            }

            case WM_RBUTTONUP: {
                if (!m_menu) break;
                const float dipX = static_cast<float>(GET_X_LPARAM(lParam)) / m_dpiScale;
                const float dipY = static_cast<float>(GET_Y_LPARAM(lParam)) / m_dpiScale;
                const int idx = HitTestItem(dipX, dipY);
                LD_LOG(L"TopBar rbutton dip=(%.1f,%.1f) idx=%d id=%d", dipX, dipY, idx,
                       idx >= 0 && idx < static_cast<int>(m_items.size()) ? m_items[idx].id : -1);
                if (idx < 0) break;

                const TopBarItem itemCopy = m_items[idx];
                m_popover.Hide();

                POINT anchor{
                    m_monitorRect.left + static_cast<int>(std::round(std::max(8.0f, itemCopy.right - 140.0f) * m_dpiScale)),
                    m_monitorRect.top + static_cast<int>(std::round((kBarHeightDip + 4.0f) * m_dpiScale)),
                };

                if (itemCopy.id >= kItemTrayBase) {
                    const size_t trayIdx = static_cast<size_t>(itemCopy.id - kItemTrayBase);
                    if (trayIdx >= m_visibleTrayApps.size()) break;
                    const TrayAppIcon app = m_visibleTrayApps[trayIdx];
                    std::vector<MacMenuItem> items = {
                        {kCmdTrayOpen, L"打开「" + app.name + L"」"},
                        {kCmdTrayFolder, L"打开文件所在位置"},
                        {kCmdTrayHideApp, L"隐藏此托盘图标"},
                        {0, L"", true},
                        {kCmdTrayClose, L"关闭程序", false, false, true},
                    };
                    const int cmd = m_menu->ShowModal(m_hwnd, anchor, items, m_cfg, m_dpiScale);
                    if (cmd == kCmdTrayOpen) ActivateTrayApp(app);
                    else if (cmd == kCmdTrayFolder) OpenFileLocation(app.exePath);
                    else if (cmd == kCmdTrayHideApp) {
                        const std::wstring norm = NormalizeKey(app.key);
                        if (std::find(m_cfg.hiddenTrayApps.begin(), m_cfg.hiddenTrayApps.end(), norm) ==
                            m_cfg.hiddenTrayApps.end()) {
                            m_cfg.hiddenTrayApps.push_back(norm);
                            if (m_cb.onHiddenTrayAppsChanged) m_cb.onHiddenTrayAppsChanged(m_cfg.hiddenTrayApps);
                        }
                        RebuildVisibleTrayApps();
                        LayoutItems();
                        Redraw();
                    } else if (cmd == kCmdTrayClose) {
                        // Out of the bar this frame: the process takes a moment to die, the UI must not.
                        const std::wstring closedKey = NormalizeKey(app.key);
                        SuppressTrayApp(closedKey);
                        CloseTrayApp(app);
                        m_allTrayApps.erase(
                            std::remove_if(m_allTrayApps.begin(), m_allTrayApps.end(),
                                           [&](const TrayAppIcon& t) { return NormalizeKey(t.key) == closedKey; }),
                            m_allTrayApps.end());
                        RebuildVisibleTrayApps();
                        LayoutItems();
                        Redraw();
                    }
                    return 0;
                }

                if (itemCopy.id == kItemIme) {
                    const HWND targetHwnd = m_activeApp.hwnd;
                    const auto profiles = EnumerateInputMethods(targetHwnd);
                    std::vector<MacMenuItem> items;
                    const size_t maxProfiles = std::min<size_t>(profiles.size(), 12);
                    for (size_t i = 0; i < maxProfiles; ++i) {
                        const std::wstring prefix = profiles[i].active ? L"✓ " : L"   ";
                        items.push_back({kCmdImeProfileBase + static_cast<int>(i), prefix + profiles[i].displayName});
                    }
                    if (maxProfiles > 0) {
                        items.push_back({0, L"", true});
                    }
                    items.push_back({kCmdImeToggleCnEn, L"切换中 / 英模式"});
                    items.push_back({kCmdImeNext, L"切换下一个输入法 (Win+Space)"});
                    items.push_back({kCmdImeEmoji, L"表情符号面板 (Win+.)"});
                    items.push_back({0, L"", true});
                    items.push_back({kCmdImeLangSettings, L"输入法与语言设置..."});
                    items.push_back({kCmdImeTypingSettings, L"键盘与输入设置..."});

                    const int cmd = m_menu->ShowModal(m_hwnd, anchor, items, m_cfg, m_dpiScale);
                    if (cmd >= kCmdImeProfileBase &&
                        cmd < kCmdImeProfileBase + static_cast<int>(maxProfiles)) {
                        const size_t pIdx = static_cast<size_t>(cmd - kCmdImeProfileBase);
                        ActivateInputMethodProfile(profiles[pIdx], targetHwnd);
                        m_status.imeLabel = QueryInputMethodLabel(targetHwnd);
                        Redraw();
                    } else if (cmd == kCmdImeToggleCnEn) {
                        if (targetHwnd && IsWindow(targetHwnd) && IsWindowVisible(targetHwnd)) {
                            SetForegroundWindow(targetHwnd);
                        }
                        ToggleInputMethod(targetHwnd);
                        m_status.imeLabel = QueryInputMethodLabel(targetHwnd);
                        Redraw();
                    } else if (cmd == kCmdImeNext) {
                        if (targetHwnd && IsWindow(targetHwnd) && IsWindowVisible(targetHwnd)) {
                            SetForegroundWindow(targetHwnd);
                        }
                        SendWinKeyCombo(VK_SPACE);
                        m_status.imeLabel = QueryInputMethodLabel(targetHwnd);
                        Redraw();
                    } else if (cmd == kCmdImeEmoji) {
                        if (targetHwnd && IsWindow(targetHwnd) && IsWindowVisible(targetHwnd)) {
                            SetForegroundWindow(targetHwnd);
                        }
                        SendWinKeyCombo(VK_OEM_PERIOD);
                    } else if (cmd == kCmdImeLangSettings) {
                        ShellExecuteW(nullptr, L"open", L"ms-settings:regionlanguage", nullptr, nullptr, SW_SHOWNORMAL);
                    } else if (cmd == kCmdImeTypingSettings) {
                        ShellExecuteW(nullptr, L"open", L"ms-settings:typing", nullptr, nullptr, SW_SHOWNORMAL);
                    }
                    return 0;
                }

                if (itemCopy.id == kItemNotifications) {
                    std::vector<MacMenuItem> items = {
                        {kCmdNotifCenter, m_notifCenter.IsCenterVisible() ? L"关闭通知中心" : L"打开通知中心"},
                        {kCmdNotifToggleDnd, m_cfg.doNotDisturb ? L"关闭勿扰模式" : L"开启勿扰模式"},
                        {kCmdNotifClearAll, L"清除全部通知", false, m_notifMonitor.Items().empty()},
                        {0, L"", true},
                        {kCmdNotifSettings, L"系统通知设置..."},
                        {kCmdFocusSettings, L"专注时段设置..."},
                        {kCmdNotifOpen, L"打开 Windows 原生通知栏 (Win+N)"},
                    };
                    const int cmd = m_menu->ShowModal(m_hwnd, anchor, items, m_cfg, m_dpiScale);
                    if (cmd == kCmdNotifCenter) {
                        if (m_notifCenter.IsCenterVisible()) m_notifCenter.HideCenter();
                        else OpenNotificationCenter();
                    } else if (cmd == kCmdNotifToggleDnd) {
                        m_cfg.doNotDisturb = !m_cfg.doNotDisturb;
                        if (m_cb.onDoNotDisturbChanged) m_cb.onDoNotDisturbChanged(m_cfg.doNotDisturb);
                        if (m_cfg.doNotDisturb) m_notifCenter.HideBanners();
                        m_notifCenter.UpdateNotifications(m_notifMonitor.Items(), m_cfg.doNotDisturb);
                        Redraw();
                    } else if (cmd == kCmdNotifClearAll) {
                        const uint64_t wm = m_notifMonitor.ClearAll();
                        m_cfg.clearedNotifWatermark = wm;
                        if (m_cb.onClearedNotifWatermarkChanged) m_cb.onClearedNotifWatermarkChanged(wm);
                        m_notifCenter.UpdateNotifications(m_notifMonitor.Items(), m_cfg.doNotDisturb);
                        Redraw();
                    } else if (cmd == kCmdNotifOpen) {
                        SendWinKeyCombo('N');
                    } else if (cmd == kCmdNotifSettings) {
                        ShellExecuteW(nullptr, L"open", L"ms-settings:notifications", nullptr, nullptr, SW_SHOWNORMAL);
                    } else if (cmd == kCmdFocusSettings) {
                        ShellExecuteW(nullptr, L"open", L"ms-settings:quiethours", nullptr, nullptr, SW_SHOWNORMAL);
                    }
                    return 0;
                }

                if (itemCopy.id == kItemTrayToggle) {
                    std::vector<MacMenuItem> items = {
                        {kCmdTrayToggleVis, m_trayCollapsed ? L"展开托盘图标栏" : L"折叠托盘图标栏"},
                        {kCmdTrayOverflow, L"管理全部托盘图标..."},
                    };
                    if (!m_cfg.hiddenTrayApps.empty()) {
                        // Live count of icons currently suppressed. Zero means the preference list only
                        // holds keys of apps that are gone right now; the item stays so it can be cleared.
                        const size_t hiddenNow = CountCurrentlyHiddenTrayApps();
                        LD_LOG(L"Tray menu: %zu icons hidden now, %zu keys in preference list", hiddenNow,
                               m_cfg.hiddenTrayApps.size());
                        items.push_back({0, L"", true});
                        items.push_back({kCmdTrayRestoreAll,
                                         hiddenNow > 0
                                             ? L"恢复所有已隐藏图标 (" + std::to_wstring(hiddenNow) + L")"
                                             : std::wstring(L"恢复所有已隐藏图标")});
                    }
                    const int cmd = m_menu->ShowModal(m_hwnd, anchor, items, m_cfg, m_dpiScale);
                    if (cmd == kCmdTrayToggleVis) {
                        m_trayCollapsed = !m_trayCollapsed;
                        m_cfg.topBarTrayCollapsed = m_trayCollapsed;
                        if (m_cb.onToggleTrayCollapsed) m_cb.onToggleTrayCollapsed(m_trayCollapsed);
                        LayoutItems();
                        Redraw();
                    } else if (cmd == kCmdTrayOverflow) {
                        m_popover.Show(PopoverKind::TrayOverflow, m_monitor, anchor, m_cfg, m_dpiScale);
                    } else if (cmd == kCmdTrayRestoreAll) {
                        m_cfg.hiddenTrayApps.clear();
                        if (m_cb.onHiddenTrayAppsChanged) m_cb.onHiddenTrayAppsChanged(m_cfg.hiddenTrayApps);
                        RebuildVisibleTrayApps();
                        LayoutItems();
                        Redraw();
                    }
                    return 0;
                }
                break;
            }
        }
    } catch (const winrt::hresult_error& e) {
        LD_LOG(L"TopBarWindow::HandleMessage winrt error: 0x%08X", static_cast<unsigned>(e.code().value));
    } catch (const std::exception& e) {
        LD_LOG(L"TopBarWindow::HandleMessage std::exception: %S", e.what());
    } catch (...) {
        LD_LOG(L"TopBarWindow::HandleMessage unknown exception");
    }
    return DefWindowProcW(m_hwnd, msg, wParam, lParam);
}

}  // namespace litedock

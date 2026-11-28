#include "pch.h"

#include "core/Log.h"
#include "dock/NotificationCenterWindow.h"
#include "shell/SystemStatus.h"
#include "shell/TrayMonitor.h"

namespace litedock {

namespace {

constexpr wchar_t kNotifCenterClass[] = L"LiteDockNotifCenterWindow";
constexpr wchar_t kNotifBannerClass[] = L"LiteDockNotifBannerWindow";
constexpr UINT_PTR kTimerBannerExpire = 1;
constexpr UINT_PTR kTimerCenterRelTime = 2;
constexpr ULONGLONG kBannerDurationMs = 5500;
constexpr size_t kMaxBanners = 3;

enum CenterRegionId {
    kRegDndToggle = 101,
    kRegClearAll = 102,
    kRegCardBody = 103,
    kRegCardDismiss = 104,
    kRegSysNotifSettings = 105,
    kRegNativeWinNotif = 106,
};

enum BannerRegionId {
    kRegBannerBody = 201,
    kRegBannerClose = 202,
};

D2D1_COLOR_F SquircleColorForName(const std::wstring& name) {
    uint32_t h = 2166136261u;
    for (wchar_t ch : name) {
        h ^= static_cast<uint32_t>(ch);
        h *= 16777619u;
    }
    static constexpr D2D1_COLOR_F kPalette[6] = {
        {0.08f, 0.50f, 0.98f, 0.96f},
        {0.35f, 0.34f, 0.92f, 0.96f},
        {0.15f, 0.72f, 0.45f, 0.96f},
        {0.92f, 0.45f, 0.16f, 0.96f},
        {0.84f, 0.25f, 0.46f, 0.96f},
        {0.10f, 0.65f, 0.78f, 0.96f},
    };
    return kPalette[h % 6];
}

void DrawMoonBadgeIcon(ID2D1DeviceContext* ctx, ID2D1Factory1* factory, float cx, float cy, float pxScale,
                       ID2D1Brush* brush, ID2D1Brush* starBrush) {
    if (!ctx || !factory || !brush) return;
    const auto px = [&](float v) { return v * pxScale; };

    winrt::com_ptr<ID2D1EllipseGeometry> outer, cutout;
    if (SUCCEEDED(factory->CreateEllipseGeometry(D2D1::Ellipse({cx - px(0.8f), cy + px(0.4f)}, px(9.6f), px(9.6f)),
                                                 outer.put())) &&
        SUCCEEDED(factory->CreateEllipseGeometry(D2D1::Ellipse({cx + px(4.8f), cy - px(3.6f)}, px(8.5f), px(8.5f)),
                                                 cutout.put()))) {
        winrt::com_ptr<ID2D1PathGeometry> crescent;
        winrt::com_ptr<ID2D1GeometrySink> sink;
        if (SUCCEEDED(factory->CreatePathGeometry(crescent.put())) && SUCCEEDED(crescent->Open(sink.put()))) {
            if (SUCCEEDED(outer->CombineWithGeometry(cutout.get(), D2D1_COMBINE_MODE_EXCLUDE, nullptr, sink.get())) &&
                SUCCEEDED(sink->Close())) {
                ctx->FillGeometry(crescent.get(), brush);
            }
        }
    }

    if (starBrush) {
        ctx->FillEllipse(D2D1::Ellipse({cx + px(5.8f), cy - px(5.8f)}, px(1.45f), px(1.45f)), starBrush);
        ctx->FillEllipse(D2D1::Ellipse({cx + px(8.8f), cy - px(1.6f)}, px(0.95f), px(0.95f)), starBrush);
    }
}

void DrawCenterBellIcon(ID2D1DeviceContext* ctx, ID2D1Factory1* factory, float cx, float cy, float pxScale,
                        ID2D1Brush* brush) {
    if (!ctx || !factory || !brush) return;
    const auto px = [&](float v) { return v * pxScale; };

    ctx->FillEllipse(D2D1::Ellipse({cx, cy - px(8.4f)}, px(1.85f), px(1.85f)), brush);

    winrt::com_ptr<ID2D1PathGeometry> bell;
    if (SUCCEEDED(factory->CreatePathGeometry(bell.put())) && bell) {
        winrt::com_ptr<ID2D1GeometrySink> sink;
        if (SUCCEEDED(bell->Open(sink.put())) && sink) {
            sink->BeginFigure({cx, cy - px(7.8f)}, D2D1_FIGURE_BEGIN_FILLED);
            sink->AddBezier({{cx + px(4.4f), cy - px(7.7f)}, {cx + px(6.3f), cy - px(4.4f)}, {cx + px(6.3f), cy - px(0.4f)}});
            sink->AddBezier({{cx + px(6.3f), cy + px(2.1f)}, {cx + px(7.5f), cy + px(3.2f)}, {cx + px(8.4f), cy + px(4.0f)}});
            sink->AddBezier({{cx + px(8.7f), cy + px(4.65f)}, {cx + px(8.2f), cy + px(5.0f)}, {cx + px(7.6f), cy + px(5.0f)}});
            sink->AddLine({cx - px(7.6f), cy + px(5.0f)});
            sink->AddBezier({{cx - px(8.2f), cy + px(5.0f)}, {cx - px(8.7f), cy + px(4.65f)}, {cx - px(8.4f), cy + px(4.0f)}});
            sink->AddBezier({{cx - px(7.5f), cy + px(3.2f)}, {cx - px(6.3f), cy + px(2.1f)}, {cx - px(6.3f), cy - px(0.4f)}});
            sink->AddBezier({{cx - px(6.3f), cy - px(4.4f)}, {cx - px(4.4f), cy - px(7.7f)}, {cx, cy - px(7.8f)}});
            sink->EndFigure(D2D1_FIGURE_END_CLOSED);
            sink->Close();
            ctx->FillGeometry(bell.get(), brush);
        }
    }

    winrt::com_ptr<ID2D1PathGeometry> clapper;
    if (SUCCEEDED(factory->CreatePathGeometry(clapper.put())) && clapper) {
        winrt::com_ptr<ID2D1GeometrySink> sink;
        if (SUCCEEDED(clapper->Open(sink.put())) && sink) {
            sink->BeginFigure({cx - px(2.7f), cy + px(6.4f)}, D2D1_FIGURE_BEGIN_FILLED);
            sink->AddBezier({{cx - px(2.2f), cy + px(9.5f)}, {cx + px(2.2f), cy + px(9.5f)}, {cx + px(2.7f), cy + px(6.4f)}});
            sink->EndFigure(D2D1_FIGURE_END_CLOSED);
            sink->Close();
            ctx->FillGeometry(clapper.get(), brush);
        }
    }
}

}  // namespace

NotificationCenterWindow::~NotificationCenterWindow() {
    Shutdown();
}

void NotificationCenterWindow::Initialize(HINSTANCE hInst, GraphicsDevice& gfx, CompositionHost& comp, Callbacks cb) {
    m_hInst = hInst;
    m_gfx = &gfx;
    m_comp = &comp;
    m_cb = std::move(cb);
}

void NotificationCenterWindow::Shutdown() {
    if (m_shuttingDown) return;
    m_shuttingDown = true;

    HideAll();
    if (m_centerHwnd && IsWindow(m_centerHwnd)) {
        KillTimer(m_centerHwnd, kTimerCenterRelTime);
        DestroyWindow(m_centerHwnd);
    }
    if (m_bannerHwnd && IsWindow(m_bannerHwnd)) {
        KillTimer(m_bannerHwnd, kTimerBannerExpire);
        DestroyWindow(m_bannerHwnd);
    }
    m_centerHwnd = nullptr;
    m_bannerHwnd = nullptr;
    m_centerTarget = nullptr;
    m_bannerTarget = nullptr;
    m_centerRoot = nullptr;
    m_bannerRoot = nullptr;
    m_centerSurface = nullptr;
    m_centerBrush = nullptr;
    m_bannerSurface = nullptr;
    m_bannerBrush = nullptr;
}

void NotificationCenterWindow::EnsureCenterCreated() {
    if (m_centerHwnd && IsWindow(m_centerHwnd)) return;

    WNDCLASSEXW wc{};
    wc.cbSize = sizeof(wc);
    wc.hInstance = m_hInst;
    wc.hCursor = LoadCursorW(nullptr, IDC_ARROW);
    wc.lpfnWndProc = &NotificationCenterWindow::CenterWndProc;
    wc.lpszClassName = kNotifCenterClass;
    RegisterClassExW(&wc);

    m_centerHwnd = CreateWindowExW(
        WS_EX_NOREDIRECTIONBITMAP | WS_EX_TOOLWINDOW | WS_EX_TOPMOST,
        kNotifCenterClass, L"LiteDockNotificationCenter", WS_POPUP,
        0, 0, 380, 320, nullptr, nullptr, m_hInst, this);

    if (m_centerHwnd && m_comp) {
        m_centerTarget = m_comp->CreateWindowTarget(m_centerHwnd, true);
        if (m_centerTarget) {
            const auto& c = m_comp->GetCompositor();
            m_centerRoot = c.CreateContainerVisual();
            m_centerRoot.RelativeSizeAdjustment({1.0f, 1.0f});
            m_centerTarget.Root(m_centerRoot);

            m_centerGlass.Initialize(*m_comp, 9.0f, GlassSurfaceKind::Panel);
            m_centerContent = c.CreateSpriteVisual();
            m_centerRoot.Children().InsertAtTop(m_centerGlass.Visual());
            m_centerRoot.Children().InsertAtTop(m_centerContent);
        }
    }
}

void NotificationCenterWindow::EnsureBannerCreated() {
    if (m_bannerHwnd && IsWindow(m_bannerHwnd)) return;

    WNDCLASSEXW wc{};
    wc.cbSize = sizeof(wc);
    wc.hInstance = m_hInst;
    wc.hCursor = LoadCursorW(nullptr, IDC_ARROW);
    wc.lpfnWndProc = &NotificationCenterWindow::BannerWndProc;
    wc.lpszClassName = kNotifBannerClass;
    RegisterClassExW(&wc);

    m_bannerHwnd = CreateWindowExW(
        WS_EX_NOREDIRECTIONBITMAP | WS_EX_TOOLWINDOW | WS_EX_TOPMOST | WS_EX_NOACTIVATE,
        kNotifBannerClass, L"LiteDockNotificationBanner", WS_POPUP,
        0, 0, 360, 120, nullptr, nullptr, m_hInst, this);

    if (m_bannerHwnd && m_comp) {
        m_bannerTarget = m_comp->CreateWindowTarget(m_bannerHwnd, true);
        if (m_bannerTarget) {
            const auto& c = m_comp->GetCompositor();
            m_bannerRoot = c.CreateContainerVisual();
            m_bannerRoot.RelativeSizeAdjustment({1.0f, 1.0f});
            m_bannerTarget.Root(m_bannerRoot);

            m_bannerGlass.Initialize(*m_comp, 9.0f, GlassSurfaceKind::Menu);
            m_bannerContent = c.CreateSpriteVisual();
            m_bannerRoot.Children().InsertAtTop(m_bannerGlass.Visual());
            m_bannerRoot.Children().InsertAtTop(m_bannerContent);
        }
    }
}

void NotificationCenterWindow::ComputeCenterDimensions() {
    HMONITOR mon = m_monitor ? m_monitor : MonitorFromPoint(POINT{0, 0}, MONITOR_DEFAULTTOPRIMARY);
    MONITORINFO mi{sizeof(mi)};
    float maxAvailH = 560.0f;
    if (GetMonitorInfoW(mon, &mi)) {
        const float waH = static_cast<float>(mi.rcWork.bottom - mi.rcWork.top) / m_dpiScale;
        maxAvailH = std::max(240.0f, std::min(620.0f, waH - 24.0f));
    }

    m_centerW = 348.0f;
    constexpr float kHeaderH = 50.0f;
    constexpr float kFooterH = 44.0f;
    constexpr float kCardH = 84.0f;
    constexpr float kCardGap = 8.0f;

    const float listAvail = std::max(120.0f, maxAvailH - kHeaderH - kFooterH - 12.0f);
    m_maxVisibleCards = std::max(1, static_cast<int>((listAvail + kCardGap) / (kCardH + kCardGap)));

    if (m_items.empty()) {
        m_centerH = 232.0f;
        m_scrollIdx = 0;
    } else {
        const int visCount = std::min(static_cast<int>(m_items.size()), m_maxVisibleCards);
        const int maxScroll = std::max(0, static_cast<int>(m_items.size()) - visCount);
        m_scrollIdx = std::clamp(m_scrollIdx, 0, maxScroll);
        m_centerH = kHeaderH + static_cast<float>(visCount) * (kCardH + kCardGap) + 8.0f + kFooterH;
    }
}

void NotificationCenterWindow::PositionCenterWindow() {
    if (!m_centerHwnd) return;
    HMONITOR mon = m_monitor ? m_monitor : MonitorFromPoint(POINT{0, 0}, MONITOR_DEFAULTTOPRIMARY);
    MONITORINFO mi{sizeof(mi)};
    GetMonitorInfoW(mon, &mi);

    const float totalW = m_centerW + kShadowPad * 2.0f;
    const float totalH = m_centerH + kShadowPad * 2.0f;
    const int pxW = static_cast<int>(std::round(totalW * m_dpiScale));
    const int pxH = static_cast<int>(std::round(totalH * m_dpiScale));
    const int padPx = static_cast<int>(std::round(kShadowPad * m_dpiScale));
    const int panelPxW = static_cast<int>(std::round(m_centerW * m_dpiScale));
    const int panelPxH = static_cast<int>(std::round(m_centerH * m_dpiScale));

    const int left = std::max<int>(mi.rcMonitor.left + 8,
                                   mi.rcMonitor.right - panelPxW - static_cast<int>(std::round(12.0f * m_dpiScale)));
    const int top = mi.rcMonitor.top + static_cast<int>(std::round((kTopBarHeightDip + 8.0f) * m_dpiScale));

    m_centerGlass.ApplyTheme(m_cfg.theme, m_cfg.glassOpacity, m_dpiScale);
    m_centerGlass.SetBounds(static_cast<float>(padPx), static_cast<float>(padPx),
                            static_cast<float>(panelPxW), static_cast<float>(panelPxH), 18.0f * m_dpiScale);
    SetWindowPos(m_centerHwnd, HWND_TOPMOST, left - padPx, top - padPx, pxW, pxH, SWP_SHOWWINDOW);
}

void NotificationCenterWindow::ShowCenter(HMONITOR monitor, const DockConfig& cfg, float dpiScale,
                                          const std::vector<WindowsNotification>& items, bool dndEnabled) {
    try {
        HideBanners();
        m_monitor = monitor;
        m_cfg = cfg;
        m_dpiScale = std::max(1.0f, dpiScale);
        m_items = items;
        m_dndEnabled = dndEnabled;
        m_centerHoveredId = 0;
        m_centerHoveredIdx = -1;
        m_scrollIdx = 0;

        EnsureCenterCreated();
        if (!m_centerHwnd || !m_centerTarget) return;

        ComputeCenterDimensions();
        PositionCenterWindow();
        RedrawCenter();

        m_centerVisible = true;
        m_centerOpenedTick = GetTickCount64();
        SetTimer(m_centerHwnd, kTimerCenterRelTime, 30000, nullptr);
        AllowSetForegroundWindow(ASFW_ANY);
        SetForegroundWindow(m_centerHwnd);
        SetFocus(m_centerHwnd);
    } catch (const winrt::hresult_error& e) {
        LD_LOG(L"NotificationCenterWindow::ShowCenter winrt error: 0x%08X", static_cast<unsigned>(e.code().value));
    }
}

void NotificationCenterWindow::UpdateNotifications(const std::vector<WindowsNotification>& items, bool dndEnabled) {
    m_items = items;
    m_dndEnabled = dndEnabled;
    if (!m_centerVisible || !m_centerHwnd) return;
    ComputeCenterDimensions();
    PositionCenterWindow();
    RedrawCenter();
}

void NotificationCenterWindow::HideCenter() {
    if (!m_centerVisible) return;
    m_centerVisible = false;
    m_centerHoveredId = 0;
    m_centerHoveredIdx = -1;
    if (m_centerHwnd && IsWindow(m_centerHwnd)) {
        KillTimer(m_centerHwnd, kTimerCenterRelTime);
        ShowWindow(m_centerHwnd, SW_HIDE);
    }
    m_centerSurface = nullptr;
    m_centerBrush = nullptr;
    m_centerSurfW = 0;
    m_centerSurfH = 0;
    if (m_centerContent) m_centerContent.Brush(nullptr);
    if (m_cb.onCenterClosed) m_cb.onCenterClosed();
}

void NotificationCenterWindow::ShowBanners(const std::vector<WindowsNotification>& fresh, HMONITOR monitor,
                                           const DockConfig& cfg, float dpiScale) {
    if (fresh.empty() || m_centerVisible || m_shuttingDown) return;
    try {
        m_monitor = monitor;
        m_cfg = cfg;
        m_dpiScale = std::max(1.0f, dpiScale);

        const ULONGLONG now = GetTickCount64();
        for (const auto& item : fresh) {
            bool dup = false;
            for (const auto& b : m_banners) {
                if (b.notif.id == item.id) {
                    dup = true;
                    break;
                }
            }
            if (dup) continue;
            m_banners.insert(m_banners.begin(), ActiveBanner{item, now + kBannerDurationMs});
            if (m_banners.size() > kMaxBanners) m_banners.resize(kMaxBanners);
        }
        if (m_banners.empty()) return;

        EnsureBannerCreated();
        if (!m_bannerHwnd || !m_bannerTarget) return;

        PositionBannerWindow();
        RedrawBanners();
        m_bannerVisible = true;
        SetTimer(m_bannerHwnd, kTimerBannerExpire, 250, nullptr);
    } catch (const winrt::hresult_error& e) {
        LD_LOG(L"NotificationCenterWindow::ShowBanners winrt error: 0x%08X", static_cast<unsigned>(e.code().value));
    }
}

void NotificationCenterWindow::HideBanners() {
    m_banners.clear();
    m_bannerHoveredId = 0;
    m_bannerHoveredIdx = -1;
    m_bannerHoverPause = false;
    if (!m_bannerVisible) return;
    m_bannerVisible = false;
    if (m_bannerHwnd && IsWindow(m_bannerHwnd)) {
        KillTimer(m_bannerHwnd, kTimerBannerExpire);
        ShowWindow(m_bannerHwnd, SW_HIDE);
    }
    m_bannerSurface = nullptr;
    m_bannerBrush = nullptr;
    m_bannerSurfW = 0;
    m_bannerSurfH = 0;
    if (m_bannerContent) m_bannerContent.Brush(nullptr);
}

void NotificationCenterWindow::HideAll() {
    HideCenter();
    HideBanners();
}

void NotificationCenterWindow::ApplyTheme(const DockConfig& cfg, float dpiScale) {
    m_cfg = cfg;
    m_dpiScale = std::max(1.0f, dpiScale);
    if (m_centerVisible && m_centerHwnd) {
        m_centerGlass.ApplyTheme(m_cfg.theme, m_cfg.glassOpacity, m_dpiScale);
        RedrawCenter();
    }
    if (m_bannerVisible && m_bannerHwnd) {
        m_bannerGlass.ApplyTheme(m_cfg.theme, m_cfg.glassOpacity, m_dpiScale);
        RedrawBanners();
    }
}

void NotificationCenterWindow::HandleDeviceLost(const DockConfig& cfg, float dpiScale) {
    m_cfg = cfg;
    m_dpiScale = std::max(1.0f, dpiScale);
    m_centerSurface = nullptr;
    m_centerBrush = nullptr;
    m_centerSurfW = 0;
    m_centerSurfH = 0;
    m_bannerSurface = nullptr;
    m_bannerBrush = nullptr;
    m_bannerSurfW = 0;
    m_bannerSurfH = 0;
    ApplyTheme(cfg, dpiScale);
}

void NotificationCenterWindow::PositionBannerWindow() {
    if (!m_bannerHwnd || m_banners.empty()) return;
    HMONITOR mon = m_monitor ? m_monitor : MonitorFromPoint(POINT{0, 0}, MONITOR_DEFAULTTOPRIMARY);
    MONITORINFO mi{sizeof(mi)};
    GetMonitorInfoW(mon, &mi);

    constexpr float kCardH = 82.0f;
    constexpr float kGap = 8.0f;
    m_bannerW = 336.0f;
    m_bannerH = static_cast<float>(m_banners.size()) * kCardH +
                static_cast<float>(std::max(0, static_cast<int>(m_banners.size()) - 1)) * kGap;

    const float totalW = m_bannerW + kShadowPad * 2.0f;
    const float totalH = m_bannerH + kShadowPad * 2.0f;
    const int pxW = static_cast<int>(std::round(totalW * m_dpiScale));
    const int pxH = static_cast<int>(std::round(totalH * m_dpiScale));
    const int padPx = static_cast<int>(std::round(kShadowPad * m_dpiScale));
    const int panelPxW = static_cast<int>(std::round(m_bannerW * m_dpiScale));
    const int panelPxH = static_cast<int>(std::round(m_bannerH * m_dpiScale));

    const int left = std::max<int>(mi.rcMonitor.left + 8,
                                   mi.rcMonitor.right - panelPxW - static_cast<int>(std::round(12.0f * m_dpiScale)));
    const int top = mi.rcMonitor.top + static_cast<int>(std::round((kTopBarHeightDip + 10.0f) * m_dpiScale));

    m_bannerGlass.ApplyTheme(m_cfg.theme, m_cfg.glassOpacity, m_dpiScale);
    m_bannerGlass.SetBounds(static_cast<float>(padPx), static_cast<float>(padPx),
                            static_cast<float>(panelPxW), static_cast<float>(panelPxH), 16.0f * m_dpiScale);
    SetWindowPos(m_bannerHwnd, HWND_TOPMOST, left - padPx, top - padPx, pxW, pxH,
                 SWP_NOACTIVATE | SWP_SHOWWINDOW);
}

void NotificationCenterWindow::DrawAppBadge(ID2D1DeviceContext* ctx, IDWriteFactory* dw,
                                            const WindowsNotification& n, float xDip, float yDip, float sizeDip,
                                            bool dark) {
    const auto px = [&](float dip) { return dip * m_dpiScale; };
    const float x = px(xDip);
    const float y = px(yDip);
    const float sz = px(sizeDip);

    if (!n.exePath.empty() && m_gfx && m_gfx->WicFactory()) {
        const std::wstring key = NormalizeKey(n.exePath);
        auto it = m_exeIconCache.find(key);
        if (it == m_exeIconCache.end()) {
            it = m_exeIconCache.emplace(key, ExtractExeIconBgra(n.exePath, m_gfx->WicFactory(), 32)).first;
        }
        if (it != m_exeIconCache.end() && it->second.size() == 32u * 32u * 4u) {
            winrt::com_ptr<ID2D1Bitmap1> bmp;
            const auto props = D2D1::BitmapProperties1(
                D2D1_BITMAP_OPTIONS_NONE, D2D1::PixelFormat(DXGI_FORMAT_B8G8R8A8_UNORM, D2D1_ALPHA_MODE_PREMULTIPLIED));
            if (SUCCEEDED(ctx->CreateBitmap(D2D1::SizeU(32, 32), it->second.data(), 32 * 4, props, bmp.put())) &&
                bmp) {
                ctx->DrawBitmap(bmp.get(), D2D1::RectF(x, y, x + sz, y + sz), 1.0f,
                                D2D1_BITMAP_INTERPOLATION_MODE_LINEAR);
                return;
            }
        }
    }

    (void)dark;
    winrt::com_ptr<ID2D1SolidColorBrush> bgBr, fgBr;
    ctx->CreateSolidColorBrush(SquircleColorForName(n.appName), bgBr.put());
    ctx->CreateSolidColorBrush(D2D1::ColorF(1.0f, 1.0f, 1.0f, 0.98f), fgBr.put());
    ctx->FillRoundedRectangle(D2D1::RoundedRect(D2D1::RectF(x, y, x + sz, y + sz), px(7.0f), px(7.0f)), bgBr.get());

    const std::wstring initial = n.appName.empty() ? L"通" : n.appName.substr(0, 1);
    winrt::com_ptr<IDWriteTextFormat> fmtInit;
    if (dw && SUCCEEDED(dw->CreateTextFormat(L"Microsoft YaHei UI", nullptr, DWRITE_FONT_WEIGHT_BOLD,
                                             DWRITE_FONT_STYLE_NORMAL, DWRITE_FONT_STRETCH_NORMAL, px(13.0f), L"zh-CN",
                                             fmtInit.put())) &&
        fmtInit) {
        fmtInit->SetTextAlignment(DWRITE_TEXT_ALIGNMENT_CENTER);
        fmtInit->SetParagraphAlignment(DWRITE_PARAGRAPH_ALIGNMENT_CENTER);
        ctx->DrawText(initial.c_str(), static_cast<UINT32>(initial.size()), fmtInit.get(),
                      D2D1::RectF(x, y, x + sz, y + sz), fgBr.get());
    }
}

void NotificationCenterWindow::RedrawCenter() {
    if (!m_comp || !m_gfx || !m_centerContent) return;
    try {
        m_centerRegions.clear();
        const auto px = [&](float dip) { return dip * m_dpiScale; };
        const auto rectPx = [&](float l, float t, float r, float b) {
            return D2D1::RectF(px(l), px(t), px(r), px(b));
        };
        const auto addReg = [&](int id, float l, float t, float r, float b, int idx = -1) {
            m_centerRegions.push_back({id, D2D1::RectF(l, t, r, b), idx});
        };

        const int pxW = std::max(32, static_cast<int>(std::round(px(m_centerW))));
        const int pxH = std::max(32, static_cast<int>(std::round(px(m_centerH))));
        if (!m_centerSurface || m_centerSurfW != pxW || m_centerSurfH != pxH) {
            m_centerSurface = m_comp->CreateDrawingSurface(pxW, pxH);
            if (!m_centerSurface) return;
            m_centerSurfW = pxW;
            m_centerSurfH = pxH;
            m_centerBrush = m_comp->GetCompositor().CreateSurfaceBrush(m_centerSurface);
            m_centerBrush.Stretch(wuc::CompositionStretch::Fill);
            m_centerContent.Brush(m_centerBrush);
        }

        const bool dark = m_centerGlass.IsDarkEffective();
        IDWriteFactory* dw = m_gfx->DWriteFactory();
        ID2D1Factory1* d2d = m_gfx->D2DFactory();
        if (!dw || !d2d) return;

        const uint64_t nowFt = CurrentUtcFileTime();

        m_comp->Draw(m_centerSurface, pxW, pxH, [&](ID2D1DeviceContext* ctx) {
            ctx->SetTextAntialiasMode(D2D1_TEXT_ANTIALIAS_MODE_GRAYSCALE);

            winrt::com_ptr<ID2D1SolidColorBrush> textBr, subBr, cardBg, cardHoverBg, cardBorder, sepBr, pillBg,
                pillHoverBg, dndOnBg, whiteBr, indigoBr, countBg, closeBg;
            ctx->CreateSolidColorBrush(
                dark ? D2D1::ColorF(0.98f, 0.99f, 1.0f, 0.98f) : D2D1::ColorF(0.05f, 0.07f, 0.11f, 0.98f),
                textBr.put());
            ctx->CreateSolidColorBrush(
                dark ? D2D1::ColorF(0.76f, 0.80f, 0.88f, 0.82f) : D2D1::ColorF(0.24f, 0.28f, 0.35f, 0.86f),
                subBr.put());
            ctx->CreateSolidColorBrush(
                dark ? D2D1::ColorF(1.0f, 1.0f, 1.0f, 0.10f) : D2D1::ColorF(1.0f, 1.0f, 1.0f, 0.42f),
                cardBg.put());
            ctx->CreateSolidColorBrush(
                dark ? D2D1::ColorF(1.0f, 1.0f, 1.0f, 0.19f) : D2D1::ColorF(1.0f, 1.0f, 1.0f, 0.68f),
                cardHoverBg.put());
            ctx->CreateSolidColorBrush(
                dark ? D2D1::ColorF(1.0f, 1.0f, 1.0f, 0.20f) : D2D1::ColorF(1.0f, 1.0f, 1.0f, 0.72f),
                cardBorder.put());
            ctx->CreateSolidColorBrush(
                dark ? D2D1::ColorF(1.0f, 1.0f, 1.0f, 0.14f) : D2D1::ColorF(0.0f, 0.0f, 0.0f, 0.09f),
                sepBr.put());
            ctx->CreateSolidColorBrush(
                dark ? D2D1::ColorF(1.0f, 1.0f, 1.0f, 0.12f) : D2D1::ColorF(0.0f, 0.0f, 0.0f, 0.06f),
                pillBg.put());
            ctx->CreateSolidColorBrush(
                dark ? D2D1::ColorF(1.0f, 1.0f, 1.0f, 0.22f) : D2D1::ColorF(0.0f, 0.0f, 0.0f, 0.12f),
                pillHoverBg.put());
            ctx->CreateSolidColorBrush(D2D1::ColorF(0.38f, 0.36f, 0.94f, 0.94f), dndOnBg.put());
            ctx->CreateSolidColorBrush(D2D1::ColorF(1.0f, 1.0f, 1.0f, 0.99f), whiteBr.put());
            ctx->CreateSolidColorBrush(D2D1::ColorF(0.04f, 0.52f, 1.0f, 0.92f), indigoBr.put());
            ctx->CreateSolidColorBrush(
                dark ? D2D1::ColorF(1.0f, 1.0f, 1.0f, 0.18f) : D2D1::ColorF(0.0f, 0.0f, 0.0f, 0.10f),
                countBg.put());
            ctx->CreateSolidColorBrush(
                dark ? D2D1::ColorF(1.0f, 1.0f, 1.0f, 0.24f) : D2D1::ColorF(0.0f, 0.0f, 0.0f, 0.16f),
                closeBg.put());

            winrt::com_ptr<IDWriteTextFormat> fmtHeader, fmtApp, fmtTitle, fmtBody, fmtSmall;
            dw->CreateTextFormat(L"Microsoft YaHei UI", nullptr, DWRITE_FONT_WEIGHT_SEMI_BOLD,
                                 DWRITE_FONT_STYLE_NORMAL, DWRITE_FONT_STRETCH_NORMAL, px(15.0f), L"zh-CN",
                                 fmtHeader.put());
            dw->CreateTextFormat(L"Microsoft YaHei UI", nullptr, DWRITE_FONT_WEIGHT_SEMI_BOLD,
                                 DWRITE_FONT_STYLE_NORMAL, DWRITE_FONT_STRETCH_NORMAL, px(11.4f), L"zh-CN",
                                 fmtApp.put());
            dw->CreateTextFormat(L"Microsoft YaHei UI", nullptr, DWRITE_FONT_WEIGHT_SEMI_BOLD,
                                 DWRITE_FONT_STYLE_NORMAL, DWRITE_FONT_STRETCH_NORMAL, px(13.0f), L"zh-CN",
                                 fmtTitle.put());
            dw->CreateTextFormat(L"Microsoft YaHei UI", nullptr, DWRITE_FONT_WEIGHT_NORMAL, DWRITE_FONT_STYLE_NORMAL,
                                 DWRITE_FONT_STRETCH_NORMAL, px(11.6f), L"zh-CN", fmtBody.put());
            dw->CreateTextFormat(L"Microsoft YaHei UI", nullptr, DWRITE_FONT_WEIGHT_MEDIUM, DWRITE_FONT_STYLE_NORMAL,
                                 DWRITE_FONT_STRETCH_NORMAL, px(11.0f), L"zh-CN", fmtSmall.put());

            auto prepSingle = [&](IDWriteTextFormat* f, DWRITE_TEXT_ALIGNMENT ha) {
                if (!f) return;
                f->SetTextAlignment(ha);
                f->SetParagraphAlignment(DWRITE_PARAGRAPH_ALIGNMENT_CENTER);
                f->SetWordWrapping(DWRITE_WORD_WRAPPING_NO_WRAP);
                DWRITE_TRIMMING trim{DWRITE_TRIMMING_GRANULARITY_CHARACTER, 0, 0};
                winrt::com_ptr<IDWriteInlineObject> ell;
                if (SUCCEEDED(dw->CreateEllipsisTrimmingSign(f, ell.put())) && ell) {
                    f->SetTrimming(&trim, ell.get());
                }
            };
            prepSingle(fmtHeader.get(), DWRITE_TEXT_ALIGNMENT_LEADING);
            prepSingle(fmtApp.get(), DWRITE_TEXT_ALIGNMENT_LEADING);
            prepSingle(fmtTitle.get(), DWRITE_TEXT_ALIGNMENT_LEADING);
            prepSingle(fmtSmall.get(), DWRITE_TEXT_ALIGNMENT_CENTER);

            if (fmtBody) {
                fmtBody->SetTextAlignment(DWRITE_TEXT_ALIGNMENT_LEADING);
                fmtBody->SetParagraphAlignment(DWRITE_PARAGRAPH_ALIGNMENT_NEAR);
                fmtBody->SetWordWrapping(DWRITE_WORD_WRAPPING_WRAP);
                DWRITE_TRIMMING trim{DWRITE_TRIMMING_GRANULARITY_CHARACTER, 0, 0};
                winrt::com_ptr<IDWriteInlineObject> ell;
                if (SUCCEEDED(dw->CreateEllipsisTrimmingSign(fmtBody.get(), ell.put())) && ell) {
                    fmtBody->SetTrimming(&trim, ell.get());
                }
            }

            auto isHov = [&](int id, int idx = -1) {
                return id != 0 && m_centerHoveredId == id && m_centerHoveredIdx == idx;
            };

            const float pad = 14.0f;
            // Header
            ctx->DrawText(L"通知中心", 4, fmtHeader.get(), rectPx(pad, 12.0f, pad + 82.0f, 38.0f), textBr.get());
            if (!m_items.empty()) {
                wchar_t cbuf[16]{};
                swprintf_s(cbuf, L"%zu", m_items.size());
                const D2D1_RECT_F cntR = rectPx(pad + 76.0f, 16.0f, pad + 102.0f, 34.0f);
                ctx->FillRoundedRectangle(D2D1::RoundedRect(cntR, px(9.0f), px(9.0f)), countBg.get());
                ctx->DrawText(cbuf, static_cast<UINT32>(wcslen(cbuf)), fmtSmall.get(), cntR, textBr.get());
            }

            // Right header buttons: Clear All (if items) + DND toggle
            float btnRight = m_centerW - pad;
            if (!m_items.empty()) {
                const float cw = 64.0f;
                addReg(kRegClearAll, btnRight - cw, 13.0f, btnRight, 37.0f);
                ctx->FillRoundedRectangle(
                    D2D1::RoundedRect(rectPx(btnRight - cw, 13.0f, btnRight, 37.0f), px(12.0f), px(12.0f)),
                    isHov(kRegClearAll) ? pillHoverBg.get() : pillBg.get());
                ctx->DrawText(L"全部清除", 4, fmtSmall.get(), rectPx(btnRight - cw, 13.0f, btnRight, 37.0f),
                              textBr.get());
                btnRight -= cw + 6.0f;
            }
            const float dndW = 50.0f;
            addReg(kRegDndToggle, btnRight - dndW, 13.0f, btnRight, 37.0f);
            ctx->FillRoundedRectangle(
                D2D1::RoundedRect(rectPx(btnRight - dndW, 13.0f, btnRight, 37.0f), px(12.0f), px(12.0f)),
                m_dndEnabled ? dndOnBg.get() : (isHov(kRegDndToggle) ? pillHoverBg.get() : pillBg.get()));
            ctx->DrawText(L"勿扰", 2, fmtSmall.get(), rectPx(btnRight - dndW, 13.0f, btnRight, 37.0f),
                          m_dndEnabled ? whiteBr.get() : textBr.get());

            ctx->DrawLine({px(pad), px(46.0f)}, {px(m_centerW - pad), px(46.0f)}, sepBr.get(), 1.0f);

            const float footerY = m_centerH - 42.0f;
            if (m_items.empty()) {
                const float midY = (46.0f + footerY) * 0.5f;
                const float iconCx = px(m_centerW * 0.5f);
                const float iconCy = px(midY - 24.0f);

                winrt::com_ptr<ID2D1SolidColorBrush> ringGlowBr, starBr;
                ctx->CreateSolidColorBrush(
                    m_dndEnabled ? D2D1::ColorF(0.38f, 0.36f, 0.94f, 0.18f)
                                 : (dark ? D2D1::ColorF(1.0f, 1.0f, 1.0f, 0.08f)
                                         : D2D1::ColorF(0.0f, 0.0f, 0.0f, 0.05f)),
                    ringGlowBr.put());
                ctx->CreateSolidColorBrush(D2D1::ColorF(1.0f, 1.0f, 1.0f, 0.82f), starBr.put());

                ctx->FillEllipse(D2D1::Ellipse({iconCx, iconCy}, px(25.0f), px(25.0f)), ringGlowBr.get());
                if (m_dndEnabled) {
                    ctx->FillEllipse(D2D1::Ellipse({iconCx, iconCy}, px(20.5f), px(20.5f)), dndOnBg.get());
                    DrawMoonBadgeIcon(ctx, d2d, iconCx, iconCy, m_dpiScale, whiteBr.get(), starBr.get());
                } else {
                    ctx->FillEllipse(D2D1::Ellipse({iconCx, iconCy}, px(20.5f), px(20.5f)), cardBg.get());
                    ctx->DrawEllipse(D2D1::Ellipse({iconCx, iconCy}, px(20.5f), px(20.5f)), cardBorder.get(), px(1.0f));
                    DrawCenterBellIcon(ctx, d2d, iconCx, iconCy, m_dpiScale, subBr.get());
                }

                if (fmtHeader) fmtHeader->SetTextAlignment(DWRITE_TEXT_ALIGNMENT_CENTER);
                const std::wstring emptyTitle = m_dndEnabled ? L"勿扰模式已开启" : L"没有新通知";
                ctx->DrawText(emptyTitle.c_str(), static_cast<UINT32>(emptyTitle.size()), fmtHeader.get(),
                              rectPx(pad, midY + 4.0f, m_centerW - pad, midY + 28.0f), textBr.get());
                const wchar_t* emptySub = L"来自 Windows 应用的通知将显示在此处";
                ctx->DrawText(emptySub, static_cast<UINT32>(wcslen(emptySub)), fmtSmall.get(),
                              rectPx(pad, midY + 28.0f, m_centerW - pad, midY + 48.0f), subBr.get());
            } else {
                float y = 54.0f;
                const int endIdx = std::min(static_cast<int>(m_items.size()), m_scrollIdx + m_maxVisibleCards);
                for (int i = m_scrollIdx; i < endIdx; ++i) {
                    const auto& n = m_items[i];
                    constexpr float cardH = 84.0f;
                    const float cardL = pad;
                    const float cardR = m_centerW - pad;
                    const bool cardHov = isHov(kRegCardBody, i) || isHov(kRegCardDismiss, i);

                    addReg(kRegCardDismiss, cardR - 28.0f, y + 6.0f, cardR - 6.0f, y + 28.0f, i);
                    addReg(kRegCardBody, cardL, y, cardR, y + cardH, i);

                    const D2D1_ROUNDED_RECT cr = D2D1::RoundedRect(rectPx(cardL, y, cardR, y + cardH), px(13.0f),
                                                                   px(13.0f));
                    ctx->FillRoundedRectangle(cr, cardHov ? cardHoverBg.get() : cardBg.get());
                    ctx->DrawRoundedRectangle(cr, cardBorder.get(), 1.0f);

                    DrawAppBadge(ctx, dw, n, cardL + 10.0f, y + 10.0f, 26.0f, dark);

                    ctx->DrawText(n.appName.c_str(), static_cast<UINT32>(n.appName.size()), fmtApp.get(),
                                  rectPx(cardL + 44.0f, y + 8.0f, cardR - 66.0f, y + 26.0f), subBr.get());

                    if (cardHov) {
                        const float xcx = px(cardR - 17.0f);
                        const float xcy = px(y + 17.0f);
                        ctx->FillEllipse(D2D1::Ellipse({xcx, xcy}, px(9.0f), px(9.0f)),
                                         isHov(kRegCardDismiss, i) ? pillHoverBg.get() : closeBg.get());
                        ctx->DrawLine({xcx - px(3.2f), xcy - px(3.2f)}, {xcx + px(3.2f), xcy + px(3.2f)},
                                      textBr.get(), px(1.4f));
                        ctx->DrawLine({xcx + px(3.2f), xcy - px(3.2f)}, {xcx - px(3.2f), xcy + px(3.2f)},
                                      textBr.get(), px(1.4f));
                    } else {
                        const std::wstring rel = FormatNotificationRelativeTime(n.arrivalFileTime, nowFt);
                        if (fmtSmall) fmtSmall->SetTextAlignment(DWRITE_TEXT_ALIGNMENT_TRAILING);
                        ctx->DrawText(rel.c_str(), static_cast<UINT32>(rel.size()), fmtSmall.get(),
                                      rectPx(cardR - 74.0f, y + 8.0f, cardR - 10.0f, y + 26.0f), subBr.get());
                        if (fmtSmall) fmtSmall->SetTextAlignment(DWRITE_TEXT_ALIGNMENT_CENTER);
                    }

                    const std::wstring& titleStr = n.title.empty() ? n.appName : n.title;
                    ctx->DrawText(titleStr.c_str(), static_cast<UINT32>(titleStr.size()), fmtTitle.get(),
                                  rectPx(cardL + 44.0f, y + 27.0f, cardR - 12.0f, y + 46.0f), textBr.get());

                    if (!n.body.empty()) {
                        ctx->DrawText(n.body.c_str(), static_cast<UINT32>(n.body.size()), fmtBody.get(),
                                      rectPx(cardL + 44.0f, y + 46.0f, cardR - 12.0f, y + cardH - 6.0f),
                                      subBr.get());
                    }

                    y += cardH + 8.0f;
                }
            }

            // Footer pills
            ctx->DrawLine({px(pad), px(footerY - 4.0f)}, {px(m_centerW - pad), px(footerY - 4.0f)}, sepBr.get(), 1.0f);
            const float halfW = (m_centerW - pad * 2.0f - 8.0f) * 0.5f;
            addReg(kRegSysNotifSettings, pad, footerY, pad + halfW, footerY + 30.0f);
            ctx->FillRoundedRectangle(
                D2D1::RoundedRect(rectPx(pad, footerY, pad + halfW, footerY + 30.0f), px(8.0f), px(8.0f)),
                isHov(kRegSysNotifSettings) ? pillHoverBg.get() : pillBg.get());
            ctx->DrawText(L"系统通知设置", 6, fmtSmall.get(), rectPx(pad, footerY, pad + halfW, footerY + 30.0f),
                          textBr.get());

            addReg(kRegNativeWinNotif, pad + halfW + 8.0f, footerY, m_centerW - pad, footerY + 30.0f);
            ctx->FillRoundedRectangle(
                D2D1::RoundedRect(rectPx(pad + halfW + 8.0f, footerY, m_centerW - pad, footerY + 30.0f), px(8.0f),
                                  px(8.0f)),
                isHov(kRegNativeWinNotif) ? pillHoverBg.get() : pillBg.get());
            ctx->DrawText(L"Windows 原生通知", 12, fmtSmall.get(),
                          rectPx(pad + halfW + 8.0f, footerY, m_centerW - pad, footerY + 30.0f), textBr.get());
        });

        m_centerContent.Offset({px(kShadowPad), px(kShadowPad), 0.0f});
        m_centerContent.Size({static_cast<float>(pxW), static_cast<float>(pxH)});
    } catch (const winrt::hresult_error& e) {
        LD_LOG(L"NotificationCenterWindow::RedrawCenter winrt error: 0x%08X", static_cast<unsigned>(e.code().value));
    }
}

void NotificationCenterWindow::RedrawBanners() {
    if (!m_comp || !m_gfx || !m_bannerContent || m_banners.empty()) return;
    try {
        m_bannerRegions.clear();
        const auto px = [&](float dip) { return dip * m_dpiScale; };
        const auto rectPx = [&](float l, float t, float r, float b) {
            return D2D1::RectF(px(l), px(t), px(r), px(b));
        };
        const auto addReg = [&](int id, float l, float t, float r, float b, int idx) {
            m_bannerRegions.push_back({id, D2D1::RectF(l, t, r, b), idx});
        };

        const int pxW = std::max(32, static_cast<int>(std::round(px(m_bannerW))));
        const int pxH = std::max(32, static_cast<int>(std::round(px(m_bannerH))));
        if (!m_bannerSurface || m_bannerSurfW != pxW || m_bannerSurfH != pxH) {
            m_bannerSurface = m_comp->CreateDrawingSurface(pxW, pxH);
            if (!m_bannerSurface) return;
            m_bannerSurfW = pxW;
            m_bannerSurfH = pxH;
            m_bannerBrush = m_comp->GetCompositor().CreateSurfaceBrush(m_bannerSurface);
            m_bannerBrush.Stretch(wuc::CompositionStretch::Fill);
            m_bannerContent.Brush(m_bannerBrush);
        }

        const bool dark = m_bannerGlass.IsDarkEffective();
        IDWriteFactory* dw = m_gfx->DWriteFactory();
        if (!dw) return;

        m_comp->Draw(m_bannerSurface, pxW, pxH, [&](ID2D1DeviceContext* ctx) {
            ctx->SetTextAntialiasMode(D2D1_TEXT_ANTIALIAS_MODE_GRAYSCALE);

            winrt::com_ptr<ID2D1SolidColorBrush> textBr, subBr, cardHoverBg, sepBr, closeBg, closeHoverBg;
            ctx->CreateSolidColorBrush(
                dark ? D2D1::ColorF(0.98f, 0.99f, 1.0f, 0.98f) : D2D1::ColorF(0.05f, 0.07f, 0.11f, 0.98f),
                textBr.put());
            ctx->CreateSolidColorBrush(
                dark ? D2D1::ColorF(0.76f, 0.80f, 0.88f, 0.84f) : D2D1::ColorF(0.24f, 0.28f, 0.35f, 0.86f),
                subBr.put());
            ctx->CreateSolidColorBrush(
                dark ? D2D1::ColorF(1.0f, 1.0f, 1.0f, 0.12f) : D2D1::ColorF(1.0f, 1.0f, 1.0f, 0.36f),
                cardHoverBg.put());
            ctx->CreateSolidColorBrush(
                dark ? D2D1::ColorF(1.0f, 1.0f, 1.0f, 0.16f) : D2D1::ColorF(0.0f, 0.0f, 0.0f, 0.10f),
                sepBr.put());
            ctx->CreateSolidColorBrush(
                dark ? D2D1::ColorF(1.0f, 1.0f, 1.0f, 0.18f) : D2D1::ColorF(0.0f, 0.0f, 0.0f, 0.12f),
                closeBg.put());
            ctx->CreateSolidColorBrush(
                dark ? D2D1::ColorF(1.0f, 1.0f, 1.0f, 0.32f) : D2D1::ColorF(0.0f, 0.0f, 0.0f, 0.22f),
                closeHoverBg.put());

            winrt::com_ptr<IDWriteTextFormat> fmtApp, fmtTitle, fmtBody, fmtSmall;
            dw->CreateTextFormat(L"Microsoft YaHei UI", nullptr, DWRITE_FONT_WEIGHT_SEMI_BOLD,
                                 DWRITE_FONT_STYLE_NORMAL, DWRITE_FONT_STRETCH_NORMAL, px(11.4f), L"zh-CN",
                                 fmtApp.put());
            dw->CreateTextFormat(L"Microsoft YaHei UI", nullptr, DWRITE_FONT_WEIGHT_SEMI_BOLD,
                                 DWRITE_FONT_STYLE_NORMAL, DWRITE_FONT_STRETCH_NORMAL, px(13.0f), L"zh-CN",
                                 fmtTitle.put());
            dw->CreateTextFormat(L"Microsoft YaHei UI", nullptr, DWRITE_FONT_WEIGHT_NORMAL, DWRITE_FONT_STYLE_NORMAL,
                                 DWRITE_FONT_STRETCH_NORMAL, px(11.6f), L"zh-CN", fmtBody.put());
            dw->CreateTextFormat(L"Microsoft YaHei UI", nullptr, DWRITE_FONT_WEIGHT_MEDIUM, DWRITE_FONT_STYLE_NORMAL,
                                 DWRITE_FONT_STRETCH_NORMAL, px(10.8f), L"zh-CN", fmtSmall.put());

            auto prepSingle = [&](IDWriteTextFormat* f, DWRITE_TEXT_ALIGNMENT ha) {
                if (!f) return;
                f->SetTextAlignment(ha);
                f->SetParagraphAlignment(DWRITE_PARAGRAPH_ALIGNMENT_CENTER);
                f->SetWordWrapping(DWRITE_WORD_WRAPPING_NO_WRAP);
                DWRITE_TRIMMING trim{DWRITE_TRIMMING_GRANULARITY_CHARACTER, 0, 0};
                winrt::com_ptr<IDWriteInlineObject> ell;
                if (SUCCEEDED(dw->CreateEllipsisTrimmingSign(f, ell.put())) && ell) {
                    f->SetTrimming(&trim, ell.get());
                }
            };
            prepSingle(fmtApp.get(), DWRITE_TEXT_ALIGNMENT_LEADING);
            prepSingle(fmtTitle.get(), DWRITE_TEXT_ALIGNMENT_LEADING);
            prepSingle(fmtSmall.get(), DWRITE_TEXT_ALIGNMENT_TRAILING);

            if (fmtBody) {
                fmtBody->SetTextAlignment(DWRITE_TEXT_ALIGNMENT_LEADING);
                fmtBody->SetParagraphAlignment(DWRITE_PARAGRAPH_ALIGNMENT_NEAR);
                fmtBody->SetWordWrapping(DWRITE_WORD_WRAPPING_WRAP);
                DWRITE_TRIMMING trim{DWRITE_TRIMMING_GRANULARITY_CHARACTER, 0, 0};
                winrt::com_ptr<IDWriteInlineObject> ell;
                if (SUCCEEDED(dw->CreateEllipsisTrimmingSign(fmtBody.get(), ell.put())) && ell) {
                    fmtBody->SetTrimming(&trim, ell.get());
                }
            }

            float y = 0.0f;
            for (int i = 0; i < static_cast<int>(m_banners.size()); ++i) {
                const auto& n = m_banners[i].notif;
                constexpr float cardH = 82.0f;
                const bool hov = (m_bannerHoveredId == kRegBannerBody && m_bannerHoveredIdx == i) ||
                                 (m_bannerHoveredId == kRegBannerClose && m_bannerHoveredIdx == i);
                const bool xHov = (m_bannerHoveredId == kRegBannerClose && m_bannerHoveredIdx == i);

                addReg(kRegBannerClose, m_bannerW - 30.0f, y + 6.0f, m_bannerW - 6.0f, y + 28.0f, i);
                addReg(kRegBannerBody, 0.0f, y, m_bannerW, y + cardH, i);

                if (hov) {
                    ctx->FillRoundedRectangle(
                        D2D1::RoundedRect(rectPx(2.0f, y + 2.0f, m_bannerW - 2.0f, y + cardH - 2.0f), px(14.0f),
                                          px(14.0f)),
                        cardHoverBg.get());
                }
                if (i > 0) {
                    ctx->DrawLine({px(12.0f), px(y - 4.0f)}, {px(m_bannerW - 12.0f), px(y - 4.0f)}, sepBr.get(), 1.0f);
                }

                DrawAppBadge(ctx, dw, n, 12.0f, y + 11.0f, 28.0f, dark);
                ctx->DrawText(n.appName.c_str(), static_cast<UINT32>(n.appName.size()), fmtApp.get(),
                              rectPx(48.0f, y + 8.0f, m_bannerW - 64.0f, y + 25.0f), subBr.get());

                if (hov) {
                    const float xcx = px(m_bannerW - 18.0f);
                    const float xcy = px(y + 17.0f);
                    ctx->FillEllipse(D2D1::Ellipse({xcx, xcy}, px(9.0f), px(9.0f)),
                                     xHov ? closeHoverBg.get() : closeBg.get());
                    ctx->DrawLine({xcx - px(3.2f), xcy - px(3.2f)}, {xcx + px(3.2f), xcy + px(3.2f)}, textBr.get(),
                                  px(1.4f));
                    ctx->DrawLine({xcx + px(3.2f), xcy - px(3.2f)}, {xcx - px(3.2f), xcy + px(3.2f)}, textBr.get(),
                                  px(1.4f));
                } else {
                    ctx->DrawText(L"刚刚", 2, fmtSmall.get(), rectPx(m_bannerW - 58.0f, y + 8.0f, m_bannerW - 12.0f, y + 25.0f),
                                  subBr.get());
                }

                const std::wstring& titleStr = n.title.empty() ? n.appName : n.title;
                ctx->DrawText(titleStr.c_str(), static_cast<UINT32>(titleStr.size()), fmtTitle.get(),
                              rectPx(48.0f, y + 26.0f, m_bannerW - 12.0f, y + 45.0f), textBr.get());
                if (!n.body.empty()) {
                    ctx->DrawText(n.body.c_str(), static_cast<UINT32>(n.body.size()), fmtBody.get(),
                                  rectPx(48.0f, y + 45.0f, m_bannerW - 12.0f, y + cardH - 6.0f), subBr.get());
                }

                y += cardH + 8.0f;
            }
        });

        m_bannerContent.Offset({px(kShadowPad), px(kShadowPad), 0.0f});
        m_bannerContent.Size({static_cast<float>(pxW), static_cast<float>(pxH)});
    } catch (const winrt::hresult_error& e) {
        LD_LOG(L"NotificationCenterWindow::RedrawBanners winrt error: 0x%08X", static_cast<unsigned>(e.code().value));
    }
}

const NotificationCenterWindow::HitRegion* NotificationCenterWindow::HitTest(
    const std::vector<HitRegion>& regs, float x, float y) const noexcept {
    for (const auto& r : regs) {
        if (x >= r.rect.left && x <= r.rect.right && y >= r.rect.top && y <= r.rect.bottom) {
            return &r;
        }
    }
    return nullptr;
}

LRESULT CALLBACK NotificationCenterWindow::CenterWndProc(HWND hwnd, UINT msg, WPARAM wParam, LPARAM lParam) {
    NotificationCenterWindow* self = nullptr;
    if (msg == WM_NCCREATE) {
        auto* cs = reinterpret_cast<CREATESTRUCTW*>(lParam);
        self = static_cast<NotificationCenterWindow*>(cs->lpCreateParams);
        SetWindowLongPtrW(hwnd, GWLP_USERDATA, reinterpret_cast<LONG_PTR>(self));
        self->m_centerHwnd = hwnd;
    } else {
        self = reinterpret_cast<NotificationCenterWindow*>(GetWindowLongPtrW(hwnd, GWLP_USERDATA));
    }
    if (self) return self->HandleCenterMessage(msg, wParam, lParam);
    return DefWindowProcW(hwnd, msg, wParam, lParam);
}

LRESULT CALLBACK NotificationCenterWindow::BannerWndProc(HWND hwnd, UINT msg, WPARAM wParam, LPARAM lParam) {
    NotificationCenterWindow* self = nullptr;
    if (msg == WM_NCCREATE) {
        auto* cs = reinterpret_cast<CREATESTRUCTW*>(lParam);
        self = static_cast<NotificationCenterWindow*>(cs->lpCreateParams);
        SetWindowLongPtrW(hwnd, GWLP_USERDATA, reinterpret_cast<LONG_PTR>(self));
        self->m_bannerHwnd = hwnd;
    } else {
        self = reinterpret_cast<NotificationCenterWindow*>(GetWindowLongPtrW(hwnd, GWLP_USERDATA));
    }
    if (self) return self->HandleBannerMessage(msg, wParam, lParam);
    return DefWindowProcW(hwnd, msg, wParam, lParam);
}

LRESULT NotificationCenterWindow::HandleCenterMessage(UINT msg, WPARAM wParam, LPARAM lParam) {
    try {
        switch (msg) {
            case WM_ACTIVATE:
                if (LOWORD(wParam) == WA_INACTIVE && m_centerVisible &&
                    (GetTickCount64() - m_centerOpenedTick) >= 120) {
                    HideCenter();
                }
                return 0;

            case WM_KEYDOWN:
                if (wParam == VK_ESCAPE) {
                    HideCenter();
                    return 0;
                }
                break;

            case WM_TIMER:
                if (wParam == kTimerCenterRelTime && m_centerVisible) {
                    RedrawCenter();
                }
                return 0;

            case WM_MOUSEMOVE: {
                if (!m_centerTrackingLeave) {
                    TRACKMOUSEEVENT tme{sizeof(tme), TME_LEAVE, m_centerHwnd, 0};
                    TrackMouseEvent(&tme);
                    m_centerTrackingLeave = true;
                }
                const float x = static_cast<float>(GET_X_LPARAM(lParam)) / m_dpiScale - kShadowPad;
                const float y = static_cast<float>(GET_Y_LPARAM(lParam)) / m_dpiScale - kShadowPad;
                const HitRegion* reg = HitTest(m_centerRegions, x, y);
                const int hid = reg ? reg->id : 0;
                const int hidx = reg ? reg->index : -1;
                if (hid != m_centerHoveredId || hidx != m_centerHoveredIdx) {
                    m_centerHoveredId = hid;
                    m_centerHoveredIdx = hidx;
                    RedrawCenter();
                }
                return 0;
            }

            case WM_MOUSELEAVE:
                m_centerTrackingLeave = false;
                if (m_centerHoveredId != 0 || m_centerHoveredIdx != -1) {
                    m_centerHoveredId = 0;
                    m_centerHoveredIdx = -1;
                    RedrawCenter();
                }
                return 0;

            case WM_MOUSEWHEEL: {
                const short delta = GET_WHEEL_DELTA_WPARAM(wParam);
                const int maxScroll = std::max(0, static_cast<int>(m_items.size()) - m_maxVisibleCards);
                if (maxScroll > 0) {
                    const int nextScroll = std::clamp(m_scrollIdx + (delta < 0 ? 1 : -1), 0, maxScroll);
                    if (nextScroll != m_scrollIdx) {
                        m_scrollIdx = nextScroll;
                        RedrawCenter();
                    }
                }
                return 0;
            }

            case WM_LBUTTONUP: {
                const float x = static_cast<float>(GET_X_LPARAM(lParam)) / m_dpiScale - kShadowPad;
                const float y = static_cast<float>(GET_Y_LPARAM(lParam)) / m_dpiScale - kShadowPad;
                if (x < 0.0f || x > m_centerW || y < 0.0f || y > m_centerH) {
                    HideCenter();
                    return 0;
                }
                const HitRegion* reg = HitTest(m_centerRegions, x, y);
                if (!reg) return 0;
                const HitRegion copy = *reg;

                if (copy.id == kRegDndToggle) {
                    if (m_cb.onToggleDnd) m_cb.onToggleDnd(!m_dndEnabled);
                } else if (copy.id == kRegClearAll) {
                    if (m_cb.onClearAll) m_cb.onClearAll();
                } else if (copy.id == kRegCardDismiss) {
                    if (copy.index >= 0 && copy.index < static_cast<int>(m_items.size()) && m_cb.onDismiss) {
                        m_cb.onDismiss(m_items[copy.index].id);
                    }
                } else if (copy.id == kRegCardBody) {
                    if (copy.index >= 0 && copy.index < static_cast<int>(m_items.size())) {
                        const WindowsNotification n = m_items[copy.index];
                        if (m_cb.onDismiss) m_cb.onDismiss(n.id);
                        HideCenter();
                        ActivateWindowsNotification(n);
                    }
                } else if (copy.id == kRegSysNotifSettings) {
                    HideCenter();
                    ShellExecuteW(nullptr, L"open", L"ms-settings:notifications", nullptr, nullptr, SW_SHOWNORMAL);
                } else if (copy.id == kRegNativeWinNotif) {
                    HideCenter();
                    SendWinKeyCombo('N');
                }
                return 0;
            }
        }
    } catch (const winrt::hresult_error& e) {
        LD_LOG(L"NotificationCenterWindow::HandleCenterMessage error: 0x%08X", static_cast<unsigned>(e.code().value));
    } catch (...) {
    }
    return DefWindowProcW(m_centerHwnd, msg, wParam, lParam);
}

LRESULT NotificationCenterWindow::HandleBannerMessage(UINT msg, WPARAM wParam, LPARAM lParam) {
    try {
        switch (msg) {
            case WM_MOUSEACTIVATE:
                return MA_NOACTIVATE;

            case WM_TIMER:
                if (wParam == kTimerBannerExpire && m_bannerVisible) {
                    if (m_bannerHoverPause) return 0;
                    const ULONGLONG now = GetTickCount64();
                    const size_t before = m_banners.size();
                    m_banners.erase(std::remove_if(m_banners.begin(), m_banners.end(),
                                                   [now](const ActiveBanner& b) { return now >= b.expireTick; }),
                                    m_banners.end());
                    if (m_banners.empty()) {
                        HideBanners();
                    } else if (m_banners.size() != before) {
                        PositionBannerWindow();
                        RedrawBanners();
                    }
                }
                return 0;

            case WM_MOUSEMOVE: {
                if (!m_bannerTrackingLeave) {
                    TRACKMOUSEEVENT tme{sizeof(tme), TME_LEAVE, m_bannerHwnd, 0};
                    TrackMouseEvent(&tme);
                    m_bannerTrackingLeave = true;
                }
                m_bannerHoverPause = true;
                const float x = static_cast<float>(GET_X_LPARAM(lParam)) / m_dpiScale - kShadowPad;
                const float y = static_cast<float>(GET_Y_LPARAM(lParam)) / m_dpiScale - kShadowPad;
                const HitRegion* reg = HitTest(m_bannerRegions, x, y);
                const int hid = reg ? reg->id : 0;
                const int hidx = reg ? reg->index : -1;
                if (hid != m_bannerHoveredId || hidx != m_bannerHoveredIdx) {
                    m_bannerHoveredId = hid;
                    m_bannerHoveredIdx = hidx;
                    RedrawBanners();
                }
                return 0;
            }

            case WM_MOUSELEAVE:
                m_bannerTrackingLeave = false;
                m_bannerHoverPause = false;
                if (m_bannerHoveredId != 0 || m_bannerHoveredIdx != -1) {
                    m_bannerHoveredId = 0;
                    m_bannerHoveredIdx = -1;
                    RedrawBanners();
                }
                return 0;

            case WM_LBUTTONUP: {
                const float x = static_cast<float>(GET_X_LPARAM(lParam)) / m_dpiScale - kShadowPad;
                const float y = static_cast<float>(GET_Y_LPARAM(lParam)) / m_dpiScale - kShadowPad;
                const HitRegion* reg = HitTest(m_bannerRegions, x, y);
                if (!reg || reg->index < 0 || reg->index >= static_cast<int>(m_banners.size())) return 0;

                const HitRegion copy = *reg;
                const WindowsNotification n = m_banners[copy.index].notif;
                m_banners.erase(m_banners.begin() + copy.index);
                if (m_banners.empty()) {
                    HideBanners();
                } else {
                    PositionBannerWindow();
                    RedrawBanners();
                }
                if (copy.id == kRegBannerBody) {
                    ActivateWindowsNotification(n);
                }
                return 0;
            }

            case WM_RBUTTONUP: {
                const float x = static_cast<float>(GET_X_LPARAM(lParam)) / m_dpiScale - kShadowPad;
                const float y = static_cast<float>(GET_Y_LPARAM(lParam)) / m_dpiScale - kShadowPad;
                const HitRegion* reg = HitTest(m_bannerRegions, x, y);
                if (reg && reg->index >= 0 && reg->index < static_cast<int>(m_banners.size())) {
                    m_banners.erase(m_banners.begin() + reg->index);
                    if (m_banners.empty()) HideBanners();
                    else {
                        PositionBannerWindow();
                        RedrawBanners();
                    }
                }
                return 0;
            }
        }
    } catch (const winrt::hresult_error& e) {
        LD_LOG(L"NotificationCenterWindow::HandleBannerMessage error: 0x%08X", static_cast<unsigned>(e.code().value));
    } catch (...) {
    }
    return DefWindowProcW(m_bannerHwnd, msg, wParam, lParam);
}

}  // namespace litedock

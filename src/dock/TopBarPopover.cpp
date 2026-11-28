#include "pch.h"

#include "core/Log.h"
#include "core/LunarCalendar.h"
#include "dock/TopBarPopover.h"
#include "shell/AppLauncher.h"

#include <optional>
#include <thread>

namespace litedock {

namespace {

constexpr wchar_t kPopoverClass[] = L"LiteDockTopBarPopover";
constexpr UINT_PTR kTimerPopoverRefresh = 1;
constexpr UINT_PTR kTimerWifiRecheck = 2;
constexpr UINT_PTR kTimerScreenOff = 3;
constexpr UINT_PTR kTimerHotspotRecheck = 4;

enum PopoverRegionId {
    kRegVolSlider = 101,
    kRegVolMute = 102,
    kRegAudioDevice = 103,
    kRegSoundSettings = 104,

    kRegWifiToggle = 201,
    kRegWifiRefresh = 202,
    kRegWifiNetwork = 203,
    kRegWifiTurnOn = 204,
    kRegNetSettings = 205,

    kRegBtToggle = 301,
    kRegBtSettings = 302,

    kRegPowerSettings = 401,

    kRegCcTile = 501,
    kRegBrightSlider = 507,

    kRegCalPrev = 601,
    kRegCalToday = 602,
    kRegCalNext = 603,
    kRegCalNotif = 604,
    kRegCalDateSettings = 605,

    kRegTrayOverflowItem = 701,
    kRegTrayOverflowClose = 702,
    kRegTrayOverflowToggleHide = 703,
};

struct WifiPwdDlgState {
    HWND hwnd = nullptr;
    HWND edit = nullptr;
    HFONT font = nullptr;
    bool accepted = false;
    bool done = false;
    std::wstring ssid;
    std::wstring password;
};

LRESULT CALLBACK WifiPwdProc(HWND hwnd, UINT msg, WPARAM wParam, LPARAM lParam) {
    auto* st = reinterpret_cast<WifiPwdDlgState*>(GetWindowLongPtrW(hwnd, GWLP_USERDATA));
    if (msg == WM_NCCREATE) {
        auto* cs = reinterpret_cast<CREATESTRUCTW*>(lParam);
        st = static_cast<WifiPwdDlgState*>(cs->lpCreateParams);
        SetWindowLongPtrW(hwnd, GWLP_USERDATA, reinterpret_cast<LONG_PTR>(st));
        st->hwnd = hwnd;
    }
    if (!st) return DefWindowProcW(hwnd, msg, wParam, lParam);

    switch (msg) {
        case WM_COMMAND: {
            const int id = LOWORD(wParam);
            if (id == IDOK) {
                wchar_t buf[128]{};
                GetWindowTextW(st->edit, buf, ARRAYSIZE(buf));
                st->password = buf;
                st->accepted = true;
                st->done = true;
                PostMessageW(hwnd, WM_NULL, 0, 0);
                return 0;
            }
            if (id == IDCANCEL) {
                st->accepted = false;
                st->done = true;
                PostMessageW(hwnd, WM_NULL, 0, 0);
                return 0;
            }
            break;
        }
        case WM_CLOSE:
            st->accepted = false;
            st->done = true;
            PostMessageW(hwnd, WM_NULL, 0, 0);
            return 0;
    }
    return DefWindowProcW(hwnd, msg, wParam, lParam);
}

std::optional<std::wstring> PromptWifiPassword(HINSTANCE hInst, HWND owner, const std::wstring& ssid, float dpiScale) {
    static bool s_reg = false;
    constexpr wchar_t kCls[] = L"LiteDockWifiPwdDlg";
    if (!s_reg) {
        WNDCLASSEXW wc{};
        wc.cbSize = sizeof(wc);
        wc.hInstance = hInst;
        wc.hCursor = LoadCursorW(nullptr, IDC_ARROW);
        wc.hbrBackground = reinterpret_cast<HBRUSH>(COLOR_WINDOW + 1);
        wc.lpfnWndProc = &WifiPwdProc;
        wc.lpszClassName = kCls;
        RegisterClassExW(&wc);
        s_reg = true;
    }

    const auto px = [&](int v) { return static_cast<int>(std::round(v * dpiScale)); };
    const int w = px(350);
    const int h = px(155);

    RECT wa{};
    SystemParametersInfoW(SPI_GETWORKAREA, 0, &wa, 0);
    const int x = wa.left + (wa.right - wa.left - w) / 2;
    const int y = wa.top + (wa.bottom - wa.top - h) / 2;

    WifiPwdDlgState st;
    st.ssid = ssid;
    st.font = CreateFontW(-px(13), 0, 0, 0, FW_NORMAL, FALSE, FALSE, FALSE, DEFAULT_CHARSET, OUT_DEFAULT_PRECIS,
                          CLIP_DEFAULT_PRECIS, CLEARTYPE_QUALITY, DEFAULT_PITCH | FF_SWISS, L"Microsoft YaHei UI");

    const std::wstring title = L"连接无线网络";
    HWND dlg = CreateWindowExW(WS_EX_TOPMOST, kCls, title.c_str(),
                               WS_OVERLAPPED | WS_CAPTION | WS_SYSMENU, x, y, w, h, owner, nullptr, hInst, &st);
    if (!dlg) {
        if (st.font) DeleteObject(st.font);
        return std::nullopt;
    }

    const std::wstring prompt = L"请输入「" + ssid + L"」的安全密钥 (Wi-Fi 密码)：";
    HWND lbl = CreateWindowExW(0, L"STATIC", prompt.c_str(), WS_CHILD | WS_VISIBLE, px(16), px(14), px(312), px(22),
                               dlg, nullptr, hInst, nullptr);
    st.edit = CreateWindowExW(WS_EX_CLIENTEDGE, L"EDIT", L"", WS_CHILD | WS_VISIBLE | ES_PASSWORD | ES_AUTOHSCROLL,
                              px(16), px(42), px(304), px(26), dlg, nullptr, hInst, nullptr);
    HWND okBtn = CreateWindowExW(0, L"BUTTON", L"连接", WS_CHILD | WS_VISIBLE | BS_DEFPUSHBUTTON, px(152), px(82),
                                 px(80), px(28), dlg, reinterpret_cast<HMENU>(static_cast<INT_PTR>(IDOK)), hInst,
                                 nullptr);
    HWND cancelBtn = CreateWindowExW(0, L"BUTTON", L"取消", WS_CHILD | WS_VISIBLE | BS_PUSHBUTTON, px(240), px(82),
                                     px(80), px(28), dlg, reinterpret_cast<HMENU>(static_cast<INT_PTR>(IDCANCEL)), hInst,
                                     nullptr);

    for (HWND hw : {lbl, st.edit, okBtn, cancelBtn}) {
        if (hw && st.font) SendMessageW(hw, WM_SETFONT, reinterpret_cast<WPARAM>(st.font), TRUE);
    }

    ShowWindow(dlg, SW_SHOWNORMAL);
    SetForegroundWindow(dlg);
    SetFocus(st.edit);

    MSG msg{};
    while (!st.done && GetMessageW(&msg, nullptr, 0, 0) > 0) {
        if (msg.message == WM_QUIT) {
            PostQuitMessage(static_cast<int>(msg.wParam));
            break;
        }
        if (msg.message == WM_KEYDOWN && msg.hwnd == st.edit) {
            if (msg.wParam == VK_RETURN) {
                SendMessageW(dlg, WM_COMMAND, IDOK, 0);
                continue;
            }
            if (msg.wParam == VK_ESCAPE) {
                SendMessageW(dlg, WM_COMMAND, IDCANCEL, 0);
                continue;
            }
        }
        TranslateMessage(&msg);
        DispatchMessageW(&msg);
    }

    DestroyWindow(dlg);
    if (st.font) DeleteObject(st.font);
    if (st.accepted) return st.password;
    return std::nullopt;
}

void DrawArc(ID2D1DeviceContext* ctx, ID2D1Factory1* factory, D2D1_POINT_2F s, D2D1_POINT_2F e, float r,
             ID2D1Brush* br, float sw) {
    winrt::com_ptr<ID2D1PathGeometry> geo;
    if (FAILED(factory->CreatePathGeometry(geo.put())) || !geo) return;
    winrt::com_ptr<ID2D1GeometrySink> sink;
    if (FAILED(geo->Open(sink.put())) || !sink) return;
    sink->BeginFigure(s, D2D1_FIGURE_BEGIN_HOLLOW);
    sink->AddArc(D2D1::ArcSegment(e, D2D1::SizeF(r, r), 0.0f, D2D1_SWEEP_DIRECTION_CLOCKWISE, D2D1_ARC_SIZE_SMALL));
    sink->EndFigure(D2D1_FIGURE_END_OPEN);
    sink->Close();
    ctx->DrawGeometry(geo.get(), br, sw);
}

void DrawSmallWifi(ID2D1DeviceContext* ctx, ID2D1Factory1* factory, float cx, float cy, float pxScale, int sig,
                   ID2D1Brush* onBr, ID2D1Brush* dimBr) {
    const auto px = [&](float v) { return v * pxScale; };
    const float baseY = cy + px(4.5f);
    ctx->FillEllipse(D2D1::Ellipse({cx, baseY - px(1.0f)}, px(1.2f), px(1.2f)), onBr);
    const float sw = px(1.4f);
    DrawArc(ctx, factory, {cx - px(2.3f), baseY - px(3.4f)}, {cx + px(2.3f), baseY - px(3.4f)}, px(3.2f),
            sig >= 20 ? onBr : dimBr, sw);
    DrawArc(ctx, factory, {cx - px(4.4f), baseY - px(5.5f)}, {cx + px(4.4f), baseY - px(5.5f)}, px(6.2f),
            sig >= 50 ? onBr : dimBr, sw);
    DrawArc(ctx, factory, {cx - px(6.5f), baseY - px(7.6f)}, {cx + px(6.5f), baseY - px(7.6f)}, px(9.2f),
            sig >= 75 ? onBr : dimBr, sw);
}

void DrawSwitchPill(ID2D1DeviceContext* ctx, D2D1_RECT_F r, bool on, bool dark, float pxScale, ID2D1Brush* onBr,
                    ID2D1Brush* offBr, ID2D1Brush* knobBr) {
    const float h = r.bottom - r.top;
    const float rad = h * 0.5f;
    ctx->FillRoundedRectangle(D2D1::RoundedRect(r, rad, rad), on ? onBr : offBr);
    const float pad = 2.0f * pxScale;
    const float kr = rad - pad;
    const float kx = on ? (r.right - pad - kr) : (r.left + pad + kr);
    const float ky = (r.top + r.bottom) * 0.5f;
    (void)dark;
    ctx->FillEllipse(D2D1::Ellipse({kx, ky}, kr, kr), knobBr);
}

void DrawMacSlider(ID2D1DeviceContext* ctx, D2D1_RECT_F r, float frac, bool dark, float pxScale, ID2D1Brush* trackBr,
                   ID2D1Brush* fillBr, ID2D1Brush* borderBr, ID2D1Brush* knobBr, ID2D1Brush* shadowBr) {
    const float h = r.bottom - r.top;
    const float rad = h * 0.5f;
    const float clamped = std::clamp(frac, 0.0f, 1.0f);
    const float knobR = rad - 1.5f * pxScale;
    const float span = std::max(1.0f, (r.right - r.left) - knobR * 2.0f);
    const float kx = r.left + knobR + span * clamped;
    const float ky = (r.top + r.bottom) * 0.5f;

    ctx->FillRoundedRectangle(D2D1::RoundedRect(r, rad, rad), trackBr);
    const D2D1_RECT_F fillR{r.left, r.top, std::min(r.right, kx + knobR * 0.7f), r.bottom};
    ctx->FillRoundedRectangle(D2D1::RoundedRect(fillR, rad, rad), fillBr);
    ctx->DrawRoundedRectangle(D2D1::RoundedRect(r, rad, rad), borderBr, 1.0f * pxScale);
    (void)dark;
    ctx->FillEllipse(D2D1::Ellipse({kx, ky + 1.0f * pxScale}, knobR + 0.5f * pxScale, knobR + 0.5f * pxScale), shadowBr);
    ctx->FillEllipse(D2D1::Ellipse({kx, ky}, knobR, knobR), knobBr);
}

int DaysInMonth(int year, int month) {
    static constexpr int kDays[12] = {31, 28, 31, 30, 31, 30, 31, 31, 30, 31, 30, 31};
    if (month == 2) {
        const bool leap = ((year % 4 == 0 && year % 100 != 0) || (year % 400 == 0));
        return leap ? 29 : 28;
    }
    return kDays[std::clamp(month - 1, 0, 11)];
}

// Returns 0 = Monday .. 6 = Sunday for first day of month
int FirstWeekdayMon0(int year, int month) {
    int y = year;
    int m = month;
    if (m < 3) {
        m += 12;
        --y;
    }
    const int k = y % 100;
    const int j = y / 100;
    // Zeller: 0=Sat, 1=Sun, 2=Mon .. 6=Fri
    const int h = (1 + (13 * (m + 1)) / 5 + k + k / 4 + j / 4 + 5 * j) % 7;
    return (h + 5) % 7;
}

}  // namespace

TopBarPopover::~TopBarPopover() {
    if (m_hwnd && IsWindow(m_hwnd)) {
        KillTimer(m_hwnd, kTimerScreenOff);
        DestroyWindow(m_hwnd);
    }
    m_hwnd = nullptr;
}

void TopBarPopover::Initialize(HINSTANCE hInst, GraphicsDevice& gfx, CompositionHost& comp, Callbacks cb) {
    m_hInst = hInst;
    m_gfx = &gfx;
    m_comp = &comp;
    m_cb = std::move(cb);
}

void TopBarPopover::EnsureWindowCreated() {
    if (m_hwnd && IsWindow(m_hwnd)) return;

    WNDCLASSEXW wc{};
    wc.cbSize = sizeof(wc);
    wc.hInstance = m_hInst;
    wc.hCursor = LoadCursorW(nullptr, IDC_ARROW);
    wc.lpfnWndProc = &TopBarPopover::WndProc;
    wc.lpszClassName = kPopoverClass;
    RegisterClassExW(&wc);

    m_hwnd = CreateWindowExW(
        WS_EX_NOREDIRECTIONBITMAP | WS_EX_TOOLWINDOW | WS_EX_TOPMOST,
        kPopoverClass, L"", WS_POPUP,
        0, 0, 320, 260, nullptr, nullptr, m_hInst, this);

    if (m_hwnd && m_comp) {
        m_target = m_comp->CreateWindowTarget(m_hwnd, true);
        if (m_target) {
            const auto& c = m_comp->GetCompositor();
            m_root = c.CreateContainerVisual();
            m_root.RelativeSizeAdjustment({1.0f, 1.0f});
            m_target.Root(m_root);

            m_glass.Initialize(*m_comp, 9.0f, GlassSurfaceKind::Menu);
            m_contentVisual = c.CreateSpriteVisual();

            m_root.Children().InsertAtTop(m_glass.Visual());
            m_root.Children().InsertAtTop(m_contentVisual);
        }
    }
}

void TopBarPopover::RefreshData(bool triggerWifiScan) {
    const auto st = QuerySystemStatus(true);
    m_volume = st.volume;
    m_muted = st.muted;
    m_audioAvailable = st.audioAvailable;
    m_batteryPercent = st.batteryPercent;
    m_batteryCharging = st.batteryCharging;
    m_batteryLifeSec = st.batteryLifeSeconds;

    if (m_kind == PopoverKind::Volume) {
        m_audioDevices = EnumerateAudioOutputDevices();
    } else if (m_kind == PopoverKind::Wifi) {
        m_wifi = QueryWifiStatus(triggerWifiScan);
    } else if (m_kind == PopoverKind::Bluetooth) {
        m_bt = QueryBluetoothStatus();
    } else if (m_kind == PopoverKind::ControlCenter) {
        auto hasTile = [&](const wchar_t* id) {
            return std::find(m_cfg.controlCenterTiles.begin(), m_cfg.controlCenterTiles.end(), id) !=
                   m_cfg.controlCenterTiles.end();
        };
        if (hasTile(L"wifi")) m_wifi = QueryWifiStatus(false);
        if (hasTile(L"bluetooth")) m_bt = QueryBluetoothStatus();
        if (hasTile(L"power_mode")) m_powerPlan = QueryPowerPlanStatus();
        if (hasTile(L"hotspot") && !m_hotspotBusy) m_hotspot = QueryHotspotStatus();
        m_keepAwake = IsKeepAwakeEnabled();
        m_desktopIconsVisible = AreDesktopIconsVisible();
        if (m_cfg.ccShowBrightness) m_brightness = QueryMonitorBrightness(m_monitor);
    } else if (m_kind == PopoverKind::TrayOverflow) {
        m_trayApps = EnumerateRunningTrayApps();
    }
}

void TopBarPopover::ComputeDimensions() {
    switch (m_kind) {
        case PopoverKind::TrayOverflow: {
            m_panelW = 300.0f;
            const int rows = std::clamp(static_cast<int>(m_trayApps.size()), 1, 8);
            m_panelH = 54.0f + static_cast<float>(rows) * 36.0f + 14.0f;
            break;
        }
        case PopoverKind::Volume: {
            m_panelW = 304.0f;
            const int devs = std::clamp(static_cast<int>(m_audioDevices.size()), 1, 6);
            m_panelH = 128.0f + static_cast<float>(devs) * 34.0f + 42.0f;
            break;
        }
        case PopoverKind::Wifi: {
            m_panelW = 324.0f;
            float h = 58.0f;
            if (m_wifi.ethernetConnected) h += 52.0f;
            if (!m_statusHint.empty()) h += 24.0f;
            if (m_wifi.radioOn) {
                const int rows = std::min(7, static_cast<int>(m_wifi.networks.size()));
                h += std::max(1, rows) * 36.0f + 10.0f;
            } else {
                h += 88.0f;
            }
            m_panelH = h + 42.0f;
            break;
        }
        case PopoverKind::Bluetooth: {
            m_panelW = 300.0f;
            const int devs = std::clamp(static_cast<int>(m_bt.devices.size()), 1, 7);
            m_panelH = 66.0f + static_cast<float>(devs) * 34.0f + 42.0f;
            break;
        }
        case PopoverKind::Battery:
            m_panelW = 276.0f;
            m_panelH = 152.0f;
            break;
        case PopoverKind::ControlCenter: {
            m_panelW = 332.0f;
            const int tileCount = static_cast<int>(m_cfg.controlCenterTiles.size());
            const int rows = (tileCount + 1) / 2;
            float h = 14.0f;
            if (rows > 0) h += static_cast<float>(rows) * 56.0f + static_cast<float>(rows - 1) * 8.0f;
            const bool hasSliders = m_cfg.ccShowBrightness || m_cfg.ccShowVolume;
            if (rows > 0 && hasSliders) h += 10.0f;
            if (m_cfg.ccShowBrightness) h += 62.0f;
            if (m_cfg.ccShowBrightness && m_cfg.ccShowVolume) h += 8.0f;
            if (m_cfg.ccShowVolume) h += 62.0f;
            if (rows == 0 && !hasSliders) h += 48.0f;
            m_panelH = h + 14.0f;
            break;
        }
        case PopoverKind::Calendar:
            if (m_cfg.showLunarCalendar) {
                m_panelW = 316.0f;
                m_panelH = 412.0f;
            } else {
                m_panelW = 298.0f;
                m_panelH = 338.0f;
            }
            break;
        default:
            m_panelW = 280.0f;
            m_panelH = 180.0f;
            break;
    }
}

void TopBarPopover::ResizeAndPositionWindow() {
    if (!m_hwnd) return;
    const float totalDipW = m_panelW + kShadowPad * 2.0f;
    const float totalDipH = m_panelH + kShadowPad * 2.0f;
    const int pxW = static_cast<int>(std::round(totalDipW * m_dpiScale));
    const int pxH = static_cast<int>(std::round(totalDipH * m_dpiScale));
    const int padPx = static_cast<int>(std::round(kShadowPad * m_dpiScale));
    const int panelPxW = static_cast<int>(std::round(m_panelW * m_dpiScale));
    const int panelPxH = static_cast<int>(std::round(m_panelH * m_dpiScale));

    HMONITOR mon = m_monitor ? m_monitor : MonitorFromPoint(m_anchorRightTopPx, MONITOR_DEFAULTTONEAREST);
    MONITORINFO mi{sizeof(mi)};
    GetMonitorInfoW(mon, &mi);

    const int left = std::clamp<int>(m_anchorRightTopPx.x - panelPxW, mi.rcMonitor.left + 8,
                                     mi.rcMonitor.right - panelPxW - 8);
    const int top = std::max<int>(mi.rcMonitor.top + 8, m_anchorRightTopPx.y);

    m_glass.ApplyTheme(m_cfg.theme, m_cfg.glassOpacity, m_dpiScale);
    m_glass.SetBounds(static_cast<float>(padPx), static_cast<float>(padPx),
                      static_cast<float>(panelPxW), static_cast<float>(panelPxH), 16.0f * m_dpiScale);

    SetWindowPos(m_hwnd, HWND_TOPMOST, left - padPx, top - padPx, pxW, pxH, SWP_SHOWWINDOW);
}

void TopBarPopover::Show(PopoverKind kind, HMONITOR monitor, POINT anchorRightTopPx, const DockConfig& cfg,
                         float dpiScale) {
    if (kind == PopoverKind::None) {
        Hide();
        return;
    }

    try {
        m_kind = kind;
        m_monitor = monitor;
        m_anchorRightTopPx = anchorRightTopPx;
        m_cfg = cfg;
        m_dpiScale = std::max(1.0f, dpiScale);
        m_hoveredId = 0;
        m_hoveredDataIdx = -1;
        m_draggingSlider = 0;
        m_wifiScroll = 0;
        m_statusHint.clear();

        if (kind == PopoverKind::Calendar) {
            SYSTEMTIME st{};
            GetLocalTime(&st);
            m_calYear = st.wYear;
            m_calMonth = st.wMonth;
        }

        EnsureWindowCreated();
        if (!m_hwnd || !m_target) return;

        RefreshData(kind == PopoverKind::Wifi);
        ComputeDimensions();
        ResizeAndPositionWindow();
        Redraw();

        m_visible = true;
        m_openedTick = GetTickCount64();
        SetTimer(m_hwnd, kTimerPopoverRefresh, 1000, nullptr);
        AllowSetForegroundWindow(ASFW_ANY);
        SetForegroundWindow(m_hwnd);
        SetFocus(m_hwnd);
    } catch (const winrt::hresult_error& e) {
        LD_LOG(L"TopBarPopover::Show winrt error: 0x%08X", static_cast<unsigned>(e.code().value));
    }
}

void TopBarPopover::Hide() {
    if (!m_visible) return;
    m_visible = false;
    m_kind = PopoverKind::None;
    m_draggingSlider = 0;
    // The hotspot toggle's "pending" flag is cleared by a timer that Hide() just killed. Leaving it set
    // would block every later hotspot query and leave the switch stuck on the pending state.
    m_hotspotBusy = false;
    if (GetCapture() == m_hwnd) ReleaseCapture();
    if (m_hwnd && IsWindow(m_hwnd)) {
        KillTimer(m_hwnd, kTimerPopoverRefresh);
        KillTimer(m_hwnd, kTimerWifiRecheck);
        KillTimer(m_hwnd, kTimerHotspotRecheck);
        ShowWindow(m_hwnd, SW_HIDE);
    }
    m_contentSurface = nullptr;
    m_contentBrush = nullptr;
    m_contentSurfW = 0;
    m_contentSurfH = 0;
    if (m_contentVisual) m_contentVisual.Brush(nullptr);
    if (m_cb.onClosed) m_cb.onClosed();
}

void TopBarPopover::ApplyTheme(const DockConfig& cfg, float dpiScale) {
    const bool resizeCal =
        (m_kind == PopoverKind::Calendar && m_cfg.showLunarCalendar != cfg.showLunarCalendar);
    const bool resizeCc =
        (m_kind == PopoverKind::ControlCenter &&
         (m_cfg.controlCenterTiles != cfg.controlCenterTiles || m_cfg.ccShowBrightness != cfg.ccShowBrightness ||
          m_cfg.ccShowVolume != cfg.ccShowVolume));
    m_cfg = cfg;
    m_dpiScale = std::max(1.0f, dpiScale);
    if (!m_visible || !m_hwnd) return;
    if (resizeCal || resizeCc) {
        if (resizeCc) RefreshData(false);
        ComputeDimensions();
        ResizeAndPositionWindow();
    } else {
        m_glass.ApplyTheme(m_cfg.theme, m_cfg.glassOpacity, m_dpiScale);
    }
    Redraw();
}

void TopBarPopover::Redraw() {
    if (!m_comp || !m_gfx || !m_contentVisual || m_kind == PopoverKind::None) return;
    try {
        m_regions.clear();
        const auto px = [&](float dip) { return dip * m_dpiScale; };
        const auto addReg = [&](int id, float l, float t, float r, float b, int dataIdx = -1) {
            m_regions.push_back({id, D2D1::RectF(l, t, r, b), dataIdx});
        };
        const auto rectPx = [&](float l, float t, float r, float b) {
            return D2D1::RectF(px(l), px(t), px(r), px(b));
        };

        const int pxW = std::max(32, static_cast<int>(std::round(px(m_panelW))));
        const int pxH = std::max(32, static_cast<int>(std::round(px(m_panelH))));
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

            winrt::com_ptr<ID2D1SolidColorBrush> textBr, subBr, cardBg, cardHoverBg, cardBorder, sepBr, accentBr,
                offPillBr, whiteBr, greenBr, dangerBg, dangerText, knobBr, shadowBr, sliderTrackBr;
            ctx->CreateSolidColorBrush(
                dark ? D2D1::ColorF(0.98f, 0.99f, 1.0f, 0.98f) : D2D1::ColorF(0.04f, 0.06f, 0.09f, 0.98f),
                textBr.put());
            ctx->CreateSolidColorBrush(
                dark ? D2D1::ColorF(0.76f, 0.80f, 0.88f, 0.78f) : D2D1::ColorF(0.22f, 0.26f, 0.34f, 0.84f),
                subBr.put());
            ctx->CreateSolidColorBrush(
                dark ? D2D1::ColorF(1.0f, 1.0f, 1.0f, 0.11f) : D2D1::ColorF(1.0f, 1.0f, 1.0f, 0.80f),
                cardBg.put());
            ctx->CreateSolidColorBrush(
                dark ? D2D1::ColorF(1.0f, 1.0f, 1.0f, 0.20f) : D2D1::ColorF(0.0f, 0.0f, 0.0f, 0.08f),
                cardHoverBg.put());
            ctx->CreateSolidColorBrush(
                dark ? D2D1::ColorF(1.0f, 1.0f, 1.0f, 0.16f) : D2D1::ColorF(0.0f, 0.0f, 0.0f, 0.08f),
                cardBorder.put());
            ctx->CreateSolidColorBrush(
                dark ? D2D1::ColorF(1.0f, 1.0f, 1.0f, 0.14f) : D2D1::ColorF(0.0f, 0.0f, 0.0f, 0.09f),
                sepBr.put());
            ctx->CreateSolidColorBrush(D2D1::ColorF(0.04f, 0.52f, 1.0f, 0.96f), accentBr.put());
            ctx->CreateSolidColorBrush(
                dark ? D2D1::ColorF(1.0f, 1.0f, 1.0f, 0.20f) : D2D1::ColorF(0.0f, 0.0f, 0.0f, 0.18f),
                offPillBr.put());
            ctx->CreateSolidColorBrush(D2D1::ColorF(1.0f, 1.0f, 1.0f, 0.99f), whiteBr.put());
            ctx->CreateSolidColorBrush(D2D1::ColorF(0.18f, 0.80f, 0.44f, 0.96f), greenBr.put());
            ctx->CreateSolidColorBrush(D2D1::ColorF(0.92f, 0.24f, 0.22f, 0.16f), dangerBg.put());
            ctx->CreateSolidColorBrush(
                dark ? D2D1::ColorF(1.0f, 0.45f, 0.42f, 0.98f) : D2D1::ColorF(0.80f, 0.10f, 0.12f, 0.98f),
                dangerText.put());
            ctx->CreateSolidColorBrush(D2D1::ColorF(1.0f, 1.0f, 1.0f, 0.99f), knobBr.put());
            ctx->CreateSolidColorBrush(D2D1::ColorF(0.0f, 0.0f, 0.0f, 0.22f), shadowBr.put());
            ctx->CreateSolidColorBrush(
                dark ? D2D1::ColorF(1.0f, 1.0f, 1.0f, 0.16f) : D2D1::ColorF(0.0f, 0.0f, 0.0f, 0.12f),
                sliderTrackBr.put());

            winrt::com_ptr<IDWriteTextFormat> fmtTitle, fmtBody, fmtSmall, fmtBigClock;
            dw->CreateTextFormat(L"Microsoft YaHei UI", nullptr, DWRITE_FONT_WEIGHT_SEMI_BOLD,
                                 DWRITE_FONT_STYLE_NORMAL, DWRITE_FONT_STRETCH_NORMAL, px(14.0f), L"zh-CN",
                                 fmtTitle.put());
            dw->CreateTextFormat(L"Microsoft YaHei UI", nullptr, DWRITE_FONT_WEIGHT_MEDIUM, DWRITE_FONT_STYLE_NORMAL,
                                 DWRITE_FONT_STRETCH_NORMAL, px(12.8f), L"zh-CN", fmtBody.put());
            dw->CreateTextFormat(L"Microsoft YaHei UI", nullptr, DWRITE_FONT_WEIGHT_NORMAL, DWRITE_FONT_STYLE_NORMAL,
                                 DWRITE_FONT_STRETCH_NORMAL, px(11.4f), L"zh-CN", fmtSmall.put());
            dw->CreateTextFormat(L"Microsoft YaHei UI", nullptr, DWRITE_FONT_WEIGHT_SEMI_BOLD,
                                 DWRITE_FONT_STYLE_NORMAL, DWRITE_FONT_STRETCH_NORMAL, px(26.0f), L"zh-CN",
                                 fmtBigClock.put());

            auto setFmt = [&](IDWriteTextFormat* f, DWRITE_TEXT_ALIGNMENT ha, DWRITE_PARAGRAPH_ALIGNMENT va) {
                if (!f) return;
                f->SetTextAlignment(ha);
                f->SetParagraphAlignment(va);
                f->SetWordWrapping(DWRITE_WORD_WRAPPING_NO_WRAP);
                DWRITE_TRIMMING trim{DWRITE_TRIMMING_GRANULARITY_CHARACTER, 0, 0};
                winrt::com_ptr<IDWriteInlineObject> ell;
                if (SUCCEEDED(dw->CreateEllipsisTrimmingSign(f, ell.put())) && ell) {
                    f->SetTrimming(&trim, ell.get());
                }
            };
            setFmt(fmtTitle.get(), DWRITE_TEXT_ALIGNMENT_LEADING, DWRITE_PARAGRAPH_ALIGNMENT_CENTER);
            setFmt(fmtBody.get(), DWRITE_TEXT_ALIGNMENT_LEADING, DWRITE_PARAGRAPH_ALIGNMENT_CENTER);
            setFmt(fmtSmall.get(), DWRITE_TEXT_ALIGNMENT_LEADING, DWRITE_PARAGRAPH_ALIGNMENT_CENTER);
            setFmt(fmtBigClock.get(), DWRITE_TEXT_ALIGNMENT_LEADING, DWRITE_PARAGRAPH_ALIGNMENT_CENTER);

            auto isHov = [&](int id, int dataIdx = -1) {
                return id != 0 && m_hoveredId == id && m_hoveredDataIdx == dataIdx;
            };

            const float pad = 14.0f;
            const float innerW = m_panelW - pad * 2.0f;

            if (m_kind == PopoverKind::Volume) {
                ctx->DrawText(L"声音", 2, fmtTitle.get(), rectPx(pad, 14.0f, pad + 100.0f, 38.0f), textBr.get());

                const int volPct = m_muted ? 0 : static_cast<int>(std::round(m_volume * 100.0f));
                wchar_t pctBuf[32]{};
                swprintf_s(pctBuf, m_muted ? L"已静音" : L"%d%%", volPct);
                setFmt(fmtBody.get(), DWRITE_TEXT_ALIGNMENT_TRAILING, DWRITE_PARAGRAPH_ALIGNMENT_CENTER);
                ctx->DrawText(pctBuf, static_cast<UINT32>(wcslen(pctBuf)), fmtBody.get(),
                              rectPx(m_panelW - pad - 110.0f, 14.0f, m_panelW - pad - 36.0f, 38.0f), subBr.get());
                setFmt(fmtBody.get(), DWRITE_TEXT_ALIGNMENT_LEADING, DWRITE_PARAGRAPH_ALIGNMENT_CENTER);

                // Mute pill button
                addReg(kRegVolMute, m_panelW - pad - 30.0f, 14.0f, m_panelW - pad, 38.0f);
                ctx->FillRoundedRectangle(
                    D2D1::RoundedRect(rectPx(m_panelW - pad - 30.0f, 14.0f, m_panelW - pad, 38.0f), px(7.0f), px(7.0f)),
                    m_muted ? accentBr.get() : (isHov(kRegVolMute) ? cardHoverBg.get() : cardBg.get()));
                setFmt(fmtSmall.get(), DWRITE_TEXT_ALIGNMENT_CENTER, DWRITE_PARAGRAPH_ALIGNMENT_CENTER);
                ctx->DrawText(m_muted ? L"开" : L"静音", m_muted ? 1 : 2, fmtSmall.get(),
                              rectPx(m_panelW - pad - 30.0f, 14.0f, m_panelW - pad, 38.0f),
                              m_muted ? whiteBr.get() : textBr.get());
                setFmt(fmtSmall.get(), DWRITE_TEXT_ALIGNMENT_LEADING, DWRITE_PARAGRAPH_ALIGNMENT_CENTER);

                // Interactive volume slider
                m_volSliderRect = {pad, 48.0f, m_panelW - pad, 72.0f};
                addReg(kRegVolSlider, m_volSliderRect.left, m_volSliderRect.top, m_volSliderRect.right,
                       m_volSliderRect.bottom);
                DrawMacSlider(ctx, rectPx(m_volSliderRect.left, m_volSliderRect.top, m_volSliderRect.right,
                                          m_volSliderRect.bottom),
                              m_muted ? 0.0f : m_volume, dark, m_dpiScale, sliderTrackBr.get(), accentBr.get(),
                              cardBorder.get(), knobBr.get(), shadowBr.get());

                ctx->DrawLine({px(pad), px(88.0f)}, {px(m_panelW - pad), px(88.0f)}, sepBr.get(), 1.0f);
                ctx->DrawText(L"输出设备", 4, fmtSmall.get(), rectPx(pad, 96.0f, m_panelW - pad, 114.0f),
                              subBr.get());

                float dy = 118.0f;
                const int devShow = std::min(6, static_cast<int>(m_audioDevices.size()));
                if (devShow == 0) {
                    ctx->DrawText(L"未检测到音频输出设备", 10, fmtBody.get(),
                                  rectPx(pad, dy, m_panelW - pad, dy + 32.0f), subBr.get());
                } else {
                    for (int i = 0; i < devShow; ++i) {
                        const auto& d = m_audioDevices[i];
                        addReg(kRegAudioDevice, pad, dy, m_panelW - pad, dy + 30.0f, i);
                        const D2D1_RECT_F rowR = rectPx(pad, dy, m_panelW - pad, dy + 30.0f);
                        if (d.isDefault || isHov(kRegAudioDevice, i)) {
                            ctx->FillRoundedRectangle(D2D1::RoundedRect(rowR, px(8.0f), px(8.0f)),
                                                      d.isDefault ? cardHoverBg.get() : cardBg.get());
                        }
                        ctx->FillEllipse(D2D1::Ellipse({px(pad + 14.0f), px(dy + 15.0f)}, px(4.5f), px(4.5f)),
                                         d.isDefault ? accentBr.get() : offPillBr.get());
                        ctx->DrawText(d.name.c_str(), static_cast<UINT32>(d.name.size()), fmtBody.get(),
                                      rectPx(pad + 28.0f, dy, m_panelW - pad - 10.0f, dy + 30.0f), textBr.get());
                        dy += 34.0f;
                    }
                }

                const float ftY = m_panelH - 38.0f;
                ctx->DrawLine({px(pad), px(ftY - 4.0f)}, {px(m_panelW - pad), px(ftY - 4.0f)}, sepBr.get(), 1.0f);
                addReg(kRegSoundSettings, pad, ftY, m_panelW - pad, ftY + 28.0f);
                if (isHov(kRegSoundSettings)) {
                    ctx->FillRoundedRectangle(
                        D2D1::RoundedRect(rectPx(pad, ftY, m_panelW - pad, ftY + 28.0f), px(7.0f), px(7.0f)),
                        cardHoverBg.get());
                }
                ctx->DrawText(L"声音设置...", 7, fmtBody.get(), rectPx(pad + 8.0f, ftY, m_panelW - pad, ftY + 28.0f),
                              textBr.get());
            } else if (m_kind == PopoverKind::Wifi) {
                ctx->DrawText(L"Wi-Fi", 5, fmtTitle.get(), rectPx(pad, 14.0f, pad + 90.0f, 38.0f), textBr.get());

                // Refresh button
                if (m_wifi.hasAdapter && m_wifi.radioOn) {
                    addReg(kRegWifiRefresh, m_panelW - pad - 80.0f, 14.0f, m_panelW - pad - 50.0f, 38.0f);
                    ctx->FillRoundedRectangle(
                        D2D1::RoundedRect(rectPx(m_panelW - pad - 80.0f, 14.0f, m_panelW - pad - 50.0f, 38.0f),
                                          px(7.0f), px(7.0f)),
                        isHov(kRegWifiRefresh) ? cardHoverBg.get() : cardBg.get());
                    setFmt(fmtSmall.get(), DWRITE_TEXT_ALIGNMENT_CENTER, DWRITE_PARAGRAPH_ALIGNMENT_CENTER);
                    ctx->DrawText(L"刷新", 2, fmtSmall.get(),
                                  rectPx(m_panelW - pad - 80.0f, 14.0f, m_panelW - pad - 50.0f, 38.0f),
                                  textBr.get());
                    setFmt(fmtSmall.get(), DWRITE_TEXT_ALIGNMENT_LEADING, DWRITE_PARAGRAPH_ALIGNMENT_CENTER);
                }

                // Wi-Fi toggle switch
                addReg(kRegWifiToggle, m_panelW - pad - 42.0f, 15.0f, m_panelW - pad, 37.0f);
                DrawSwitchPill(ctx, rectPx(m_panelW - pad - 42.0f, 15.0f, m_panelW - pad, 37.0f), m_wifi.radioOn, dark,
                               m_dpiScale, accentBr.get(), offPillBr.get(), whiteBr.get());

                float y = 48.0f;
                if (m_wifi.ethernetConnected) {
                    ctx->FillRoundedRectangle(
                        D2D1::RoundedRect(rectPx(pad, y, m_panelW - pad, y + 42.0f), px(9.0f), px(9.0f)), cardBg.get());
                    ctx->DrawRoundedRectangle(
                        D2D1::RoundedRect(rectPx(pad, y, m_panelW - pad, y + 42.0f), px(9.0f), px(9.0f)),
                        cardBorder.get(), 1.0f);
                    ctx->FillEllipse(D2D1::Ellipse({px(pad + 14.0f), px(y + 21.0f)}, px(5.0f), px(5.0f)), greenBr.get());
                    const std::wstring ethTitle = L"以太网 · " + m_wifi.ethernetName;
                    const std::wstring ethSub = m_wifi.ethernetSpeed +
                                                (m_wifi.ethernetIp.empty() ? L"" : (L" · " + m_wifi.ethernetIp));
                    ctx->DrawText(ethTitle.c_str(), static_cast<UINT32>(ethTitle.size()), fmtBody.get(),
                                  rectPx(pad + 28.0f, y + 3.0f, m_panelW - pad - 56.0f, y + 22.0f), textBr.get());
                    ctx->DrawText(ethSub.c_str(), static_cast<UINT32>(ethSub.size()), fmtSmall.get(),
                                  rectPx(pad + 28.0f, y + 21.0f, m_panelW - pad - 10.0f, y + 38.0f), subBr.get());
                    setFmt(fmtSmall.get(), DWRITE_TEXT_ALIGNMENT_TRAILING, DWRITE_PARAGRAPH_ALIGNMENT_CENTER);
                    ctx->DrawText(L"已连接", 3, fmtSmall.get(),
                                  rectPx(m_panelW - pad - 60.0f, y + 4.0f, m_panelW - pad - 10.0f, y + 22.0f),
                                  greenBr.get());
                    setFmt(fmtSmall.get(), DWRITE_TEXT_ALIGNMENT_LEADING, DWRITE_PARAGRAPH_ALIGNMENT_CENTER);
                    y += 50.0f;
                }

                if (!m_statusHint.empty()) {
                    ctx->DrawText(m_statusHint.c_str(), static_cast<UINT32>(m_statusHint.size()), fmtSmall.get(),
                                  rectPx(pad + 4.0f, y, m_panelW - pad, y + 20.0f), accentBr.get());
                    y += 24.0f;
                }

                if (!m_wifi.hasAdapter) {
                    setFmt(fmtBody.get(), DWRITE_TEXT_ALIGNMENT_CENTER, DWRITE_PARAGRAPH_ALIGNMENT_CENTER);
                    ctx->DrawText(L"未检测到无线网卡", 8, fmtBody.get(), rectPx(pad, y + 10.0f, m_panelW - pad, y + 60.0f),
                                  subBr.get());
                    setFmt(fmtBody.get(), DWRITE_TEXT_ALIGNMENT_LEADING, DWRITE_PARAGRAPH_ALIGNMENT_CENTER);
                } else if (!m_wifi.radioOn) {
                    setFmt(fmtBody.get(), DWRITE_TEXT_ALIGNMENT_CENTER, DWRITE_PARAGRAPH_ALIGNMENT_CENTER);
                    ctx->DrawText(L"Wi-Fi 已关闭", 8, fmtBody.get(), rectPx(pad, y + 6.0f, m_panelW - pad, y + 34.0f),
                                  subBr.get());
                    addReg(kRegWifiTurnOn, m_panelW * 0.5f - 54.0f, y + 42.0f, m_panelW * 0.5f + 54.0f, y + 72.0f);
                    ctx->FillRoundedRectangle(
                        D2D1::RoundedRect(rectPx(m_panelW * 0.5f - 54.0f, y + 42.0f, m_panelW * 0.5f + 54.0f, y + 72.0f),
                                          px(8.0f), px(8.0f)),
                        accentBr.get());
                    ctx->DrawText(L"开启 Wi-Fi", 8, fmtBody.get(),
                                  rectPx(m_panelW * 0.5f - 54.0f, y + 42.0f, m_panelW * 0.5f + 54.0f, y + 72.0f),
                                  whiteBr.get());
                    setFmt(fmtBody.get(), DWRITE_TEXT_ALIGNMENT_LEADING, DWRITE_PARAGRAPH_ALIGNMENT_CENTER);
                } else if (m_wifi.networks.empty()) {
                    setFmt(fmtBody.get(), DWRITE_TEXT_ALIGNMENT_CENTER, DWRITE_PARAGRAPH_ALIGNMENT_CENTER);
                    ctx->DrawText(L"正在搜索附近 Wi-Fi...", 14, fmtBody.get(),
                                  rectPx(pad, y + 4.0f, m_panelW - pad, y + 34.0f), subBr.get());
                    setFmt(fmtBody.get(), DWRITE_TEXT_ALIGNMENT_LEADING, DWRITE_PARAGRAPH_ALIGNMENT_CENTER);
                } else {
                    const int maxVis = 7;
                    const int total = static_cast<int>(m_wifi.networks.size());
                    const int start = std::clamp(m_wifiScroll, 0, std::max(0, total - maxVis));
                    const int end = std::min(total, start + maxVis);
                    for (int i = start; i < end; ++i) {
                        const auto& net = m_wifi.networks[i];
                        addReg(kRegWifiNetwork, pad, y, m_panelW - pad, y + 32.0f, i);
                        const bool hov = isHov(kRegWifiNetwork, i);
                        if (net.connected || hov) {
                            ctx->FillRoundedRectangle(
                                D2D1::RoundedRect(rectPx(pad, y, m_panelW - pad, y + 32.0f), px(8.0f), px(8.0f)),
                                net.connected ? cardHoverBg.get() : cardBg.get());
                        }
                        DrawSmallWifi(ctx, d2d, px(pad + 14.0f), px(y + 16.0f), m_dpiScale, net.signalQuality,
                                      net.connected ? accentBr.get() : textBr.get(), offPillBr.get());
                        ctx->DrawText(net.ssid.c_str(), static_cast<UINT32>(net.ssid.size()), fmtBody.get(),
                                      rectPx(pad + 30.0f, y, m_panelW - pad - 76.0f, y + 32.0f), textBr.get());

                        const D2D1_RECT_F badgeR = rectPx(m_panelW - pad - 62.0f, y + 5.0f, m_panelW - pad - 6.0f, y + 27.0f);
                        if (net.connected) {
                            ctx->FillRoundedRectangle(D2D1::RoundedRect(badgeR, px(6.0f), px(6.0f)), dangerBg.get());
                            setFmt(fmtSmall.get(), DWRITE_TEXT_ALIGNMENT_CENTER, DWRITE_PARAGRAPH_ALIGNMENT_CENTER);
                            ctx->DrawText(L"断开", 2, fmtSmall.get(), badgeR, dangerText.get());
                        } else if (hov) {
                            ctx->FillRoundedRectangle(D2D1::RoundedRect(badgeR, px(6.0f), px(6.0f)), accentBr.get());
                            setFmt(fmtSmall.get(), DWRITE_TEXT_ALIGNMENT_CENTER, DWRITE_PARAGRAPH_ALIGNMENT_CENTER);
                            ctx->DrawText(L"连接", 2, fmtSmall.get(), badgeR, whiteBr.get());
                        } else {
                            const std::wstring tag = net.hasProfile ? L"已保存" : (net.secured ? L"加密" : L"开放");
                            setFmt(fmtSmall.get(), DWRITE_TEXT_ALIGNMENT_TRAILING, DWRITE_PARAGRAPH_ALIGNMENT_CENTER);
                            ctx->DrawText(tag.c_str(), static_cast<UINT32>(tag.size()), fmtSmall.get(), badgeR,
                                          subBr.get());
                        }
                        setFmt(fmtSmall.get(), DWRITE_TEXT_ALIGNMENT_LEADING, DWRITE_PARAGRAPH_ALIGNMENT_CENTER);
                        y += 36.0f;
                    }
                }

                const float ftY = m_panelH - 38.0f;
                ctx->DrawLine({px(pad), px(ftY - 4.0f)}, {px(m_panelW - pad), px(ftY - 4.0f)}, sepBr.get(), 1.0f);
                addReg(kRegNetSettings, pad, ftY, m_panelW - pad, ftY + 28.0f);
                if (isHov(kRegNetSettings)) {
                    ctx->FillRoundedRectangle(
                        D2D1::RoundedRect(rectPx(pad, ftY, m_panelW - pad, ftY + 28.0f), px(7.0f), px(7.0f)),
                        cardHoverBg.get());
                }
                ctx->DrawText(L"网络和 Internet 设置...", 17, fmtBody.get(),
                              rectPx(pad + 8.0f, ftY, m_panelW - pad, ftY + 28.0f), textBr.get());
            } else if (m_kind == PopoverKind::Bluetooth) {
                ctx->DrawText(L"蓝牙", 2, fmtTitle.get(), rectPx(pad, 14.0f, pad + 100.0f, 38.0f), textBr.get());
                addReg(kRegBtToggle, m_panelW - pad - 42.0f, 15.0f, m_panelW - pad, 37.0f);
                DrawSwitchPill(ctx, rectPx(m_panelW - pad - 42.0f, 15.0f, m_panelW - pad, 37.0f), m_bt.radioOn, dark,
                               m_dpiScale, accentBr.get(), offPillBr.get(), whiteBr.get());

                ctx->DrawLine({px(pad), px(48.0f)}, {px(m_panelW - pad), px(48.0f)}, sepBr.get(), 1.0f);
                float y = 58.0f;
                const int devShow = std::min(7, static_cast<int>(m_bt.devices.size()));
                if (devShow == 0) {
                    ctx->DrawText(L"暂无已配对蓝牙设备", 9, fmtBody.get(), rectPx(pad, y, m_panelW - pad, y + 32.0f),
                                  subBr.get());
                } else {
                    for (int i = 0; i < devShow; ++i) {
                        const auto& d = m_bt.devices[i];
                        ctx->FillRoundedRectangle(
                            D2D1::RoundedRect(rectPx(pad, y, m_panelW - pad, y + 30.0f), px(8.0f), px(8.0f)),
                            d.connected ? cardHoverBg.get() : cardBg.get());
                        ctx->DrawText(d.name.c_str(), static_cast<UINT32>(d.name.size()), fmtBody.get(),
                                      rectPx(pad + 10.0f, y, m_panelW - pad - 60.0f, y + 30.0f), textBr.get());
                        setFmt(fmtSmall.get(), DWRITE_TEXT_ALIGNMENT_TRAILING, DWRITE_PARAGRAPH_ALIGNMENT_CENTER);
                        ctx->DrawText(d.connected ? L"已连接" : L"已配对", 3, fmtSmall.get(),
                                      rectPx(m_panelW - pad - 60.0f, y, m_panelW - pad - 10.0f, y + 30.0f),
                                      d.connected ? accentBr.get() : subBr.get());
                        setFmt(fmtSmall.get(), DWRITE_TEXT_ALIGNMENT_LEADING, DWRITE_PARAGRAPH_ALIGNMENT_CENTER);
                        y += 34.0f;
                    }
                }

                const float ftY = m_panelH - 38.0f;
                ctx->DrawLine({px(pad), px(ftY - 4.0f)}, {px(m_panelW - pad), px(ftY - 4.0f)}, sepBr.get(), 1.0f);
                addReg(kRegBtSettings, pad, ftY, m_panelW - pad, ftY + 28.0f);
                if (isHov(kRegBtSettings)) {
                    ctx->FillRoundedRectangle(
                        D2D1::RoundedRect(rectPx(pad, ftY, m_panelW - pad, ftY + 28.0f), px(7.0f), px(7.0f)),
                        cardHoverBg.get());
                }
                ctx->DrawText(L"蓝牙与其他设备设置...", 11, fmtBody.get(),
                              rectPx(pad + 8.0f, ftY, m_panelW - pad, ftY + 28.0f), textBr.get());
            } else if (m_kind == PopoverKind::Battery) {
                ctx->DrawText(L"电池状态", 4, fmtTitle.get(), rectPx(pad, 14.0f, pad + 110.0f, 38.0f), textBr.get());
                wchar_t pctBuf[16]{};
                swprintf_s(pctBuf, L"%d%%", m_batteryPercent);
                setFmt(fmtTitle.get(), DWRITE_TEXT_ALIGNMENT_TRAILING, DWRITE_PARAGRAPH_ALIGNMENT_CENTER);
                ctx->DrawText(pctBuf, static_cast<UINT32>(wcslen(pctBuf)), fmtTitle.get(),
                              rectPx(m_panelW - pad - 70.0f, 14.0f, m_panelW - pad, 38.0f), textBr.get());
                setFmt(fmtTitle.get(), DWRITE_TEXT_ALIGNMENT_LEADING, DWRITE_PARAGRAPH_ALIGNMENT_CENTER);

                const D2D1_RECT_F barR = rectPx(pad, 48.0f, m_panelW - pad, 62.0f);
                ctx->FillRoundedRectangle(D2D1::RoundedRect(barR, px(7.0f), px(7.0f)), sliderTrackBr.get());
                const float frac = std::clamp(m_batteryPercent / 100.0f, 0.04f, 1.0f);
                ctx->FillRoundedRectangle(
                    D2D1::RoundedRect(rectPx(pad, 48.0f, pad + innerW * frac, 62.0f), px(7.0f), px(7.0f)),
                    m_batteryCharging ? greenBr.get() : accentBr.get());

                std::wstring srcTxt = m_batteryCharging ? L"电源状态：接通电源充电中" : L"电源状态：使用电池供电";
                if (!m_batteryCharging && m_batteryLifeSec > 0) {
                    const int mins = m_batteryLifeSec / 60;
                    wchar_t rem[64]{};
                    swprintf_s(rem, L"（预计剩余 %d 小时 %d 分钟）", mins / 60, mins % 60);
                    srcTxt += rem;
                }
                ctx->DrawText(srcTxt.c_str(), static_cast<UINT32>(srcTxt.size()), fmtSmall.get(),
                              rectPx(pad, 72.0f, m_panelW - pad, 96.0f), subBr.get());

                const float ftY = m_panelH - 38.0f;
                ctx->DrawLine({px(pad), px(ftY - 4.0f)}, {px(m_panelW - pad), px(ftY - 4.0f)}, sepBr.get(), 1.0f);
                addReg(kRegPowerSettings, pad, ftY, m_panelW - pad, ftY + 28.0f);
                if (isHov(kRegPowerSettings)) {
                    ctx->FillRoundedRectangle(
                        D2D1::RoundedRect(rectPx(pad, ftY, m_panelW - pad, ftY + 28.0f), px(7.0f), px(7.0f)),
                        cardHoverBg.get());
                }
                ctx->DrawText(L"电源与电池设置...", 9, fmtBody.get(),
                              rectPx(pad + 8.0f, ftY, m_panelW - pad, ftY + 28.0f), textBr.get());
            } else if (m_kind == PopoverKind::ControlCenter) {
                const float tileW = (innerW - 8.0f) * 0.5f;
                const float tileH = 56.0f;
                const int tileCount = static_cast<int>(m_cfg.controlCenterTiles.size());

                auto drawTile = [&](float x, float y, float w, bool active, const std::wstring& title,
                                    const std::wstring& sub, int dataIdx, const std::wstring& tileId) {
                    const bool hoveredTile = isHov(kRegCcTile, dataIdx);
                    ctx->FillRoundedRectangle(D2D1::RoundedRect(rectPx(x, y, x + w, y + tileH), px(12.0f), px(12.0f)),
                                              hoveredTile ? cardHoverBg.get() : cardBg.get());
                    ctx->DrawRoundedRectangle(D2D1::RoundedRect(rectPx(x, y, x + w, y + tileH), px(12.0f), px(12.0f)),
                                              cardBorder.get(), 1.0f);
                    addReg(kRegCcTile, x, y, x + w, y + tileH, dataIdx);

                    const float icx = px(x + 23.0f);
                    const float icy = px(y + tileH * 0.5f);
                    ctx->FillEllipse(D2D1::Ellipse({icx, icy}, px(15.0f), px(15.0f)),
                                     active ? accentBr.get() : offPillBr.get());

                    ID2D1Brush* glyphBr = active ? whiteBr.get() : textBr.get();
                    const float s = m_dpiScale;
                    if (tileId == L"wifi") {
                        DrawSmallWifi(ctx, d2d, icx, icy + px(0.5f), s * 0.85f, 100, glyphBr, glyphBr);
                    } else if (tileId == L"bluetooth") {
                        ctx->DrawLine({icx, icy - 5.2f * s}, {icx, icy + 5.2f * s}, glyphBr, 1.45f * s);
                        ctx->DrawLine({icx, icy - 5.2f * s}, {icx + 3.2f * s, icy - 2.3f * s}, glyphBr, 1.45f * s);
                        ctx->DrawLine({icx + 3.2f * s, icy - 2.3f * s}, {icx - 2.8f * s, icy + 2.3f * s}, glyphBr,
                                      1.45f * s);
                        ctx->DrawLine({icx, icy + 5.2f * s}, {icx + 3.2f * s, icy + 2.3f * s}, glyphBr, 1.45f * s);
                        ctx->DrawLine({icx + 3.2f * s, icy + 2.3f * s}, {icx - 2.8f * s, icy - 2.3f * s}, glyphBr,
                                      1.45f * s);
                    } else if (tileId == L"snip") {
                        const float d = px(5.0f);
                        const float arm = px(2.6f);
                        const float sw = px(1.45f);
                        ctx->DrawLine({icx - d, icy - d}, {icx - d + arm, icy - d}, glyphBr, sw);
                        ctx->DrawLine({icx - d, icy - d}, {icx - d, icy - d + arm}, glyphBr, sw);
                        ctx->DrawLine({icx + d, icy - d}, {icx + d - arm, icy - d}, glyphBr, sw);
                        ctx->DrawLine({icx + d, icy - d}, {icx + d, icy - d + arm}, glyphBr, sw);
                        ctx->DrawLine({icx - d, icy + d}, {icx - d + arm, icy + d}, glyphBr, sw);
                        ctx->DrawLine({icx - d, icy + d}, {icx - d, icy + d - arm}, glyphBr, sw);
                        ctx->DrawLine({icx + d, icy + d}, {icx + d - arm, icy + d}, glyphBr, sw);
                        ctx->DrawLine({icx + d, icy + d}, {icx + d, icy + d - arm}, glyphBr, sw);
                        ctx->FillEllipse(D2D1::Ellipse({icx, icy}, px(1.6f), px(1.6f)), glyphBr);
                    } else if (tileId == L"lock") {
                        ctx->DrawRoundedRectangle(
                            D2D1::RoundedRect({icx - 4.4f * s, icy - 1.2f * s, icx + 4.4f * s, icy + 5.4f * s},
                                              1.6f * s, 1.6f * s),
                            glyphBr, 1.4f * s);
                        DrawArc(ctx, d2d, {icx - 2.8f * s, icy - 1.2f * s}, {icx + 2.8f * s, icy - 1.2f * s},
                                2.9f * s, glyphBr, 1.4f * s);
                    } else if (tileId == L"keep_awake") {
                        ctx->FillEllipse(D2D1::Ellipse({icx, icy}, 3.4f * s, 3.4f * s), glyphBr);
                        for (int k = 0; k < 8; ++k) {
                            const float ang = static_cast<float>(k) * 0.78539816f;
                            const float cs = std::cos(ang);
                            const float sn = std::sin(ang);
                            ctx->DrawLine({icx + cs * 5.0f * s, icy + sn * 5.0f * s},
                                          {icx + cs * 7.2f * s, icy + sn * 7.2f * s}, glyphBr, 1.35f * s);
                        }
                    } else if (tileId == L"power_mode") {
                        winrt::com_ptr<ID2D1PathGeometry> bolt;
                        if (SUCCEEDED(d2d->CreatePathGeometry(bolt.put())) && bolt) {
                            winrt::com_ptr<ID2D1GeometrySink> sink;
                            if (SUCCEEDED(bolt->Open(sink.put())) && sink) {
                                sink->BeginFigure({icx + 1.2f * s, icy - 6.8f * s}, D2D1_FIGURE_BEGIN_FILLED);
                                sink->AddLine({icx - 4.2f * s, icy + 0.6f * s});
                                sink->AddLine({icx - 0.3f * s, icy + 0.6f * s});
                                sink->AddLine({icx - 1.5f * s, icy + 6.8f * s});
                                sink->AddLine({icx + 4.4f * s, icy - 0.8f * s});
                                sink->AddLine({icx + 0.5f * s, icy - 0.8f * s});
                                sink->EndFigure(D2D1_FIGURE_END_CLOSED);
                                sink->Close();
                                ctx->FillGeometry(bolt.get(), glyphBr);
                            }
                        }
                    } else if (tileId == L"hotspot") {
                        ctx->FillEllipse(D2D1::Ellipse({icx, icy}, 1.7f * s, 1.7f * s), glyphBr);
                        const float r1 = 4.2f * s;
                        const float r2 = 7.0f * s;
                        DrawArc(ctx, d2d, {icx - 2.9f * s, icy - 3.0f * s}, {icx - 2.9f * s, icy + 3.0f * s},
                                r1, glyphBr, 1.35f * s);
                        DrawArc(ctx, d2d, {icx + 2.9f * s, icy + 3.0f * s}, {icx + 2.9f * s, icy - 3.0f * s},
                                r1, glyphBr, 1.35f * s);
                        DrawArc(ctx, d2d, {icx - 4.8f * s, icy - 5.0f * s}, {icx - 4.8f * s, icy + 5.0f * s},
                                r2, glyphBr, 1.35f * s);
                        DrawArc(ctx, d2d, {icx + 4.8f * s, icy + 5.0f * s}, {icx + 4.8f * s, icy - 5.0f * s},
                                r2, glyphBr, 1.35f * s);
                    } else if (tileId == L"project") {
                        ctx->DrawRoundedRectangle(
                            D2D1::RoundedRect({icx - 6.8f * s, icy - 4.6f * s, icx + 1.8f * s, icy + 2.0f * s},
                                              1.2f * s, 1.2f * s),
                            glyphBr, 1.35f * s);
                        ctx->DrawRoundedRectangle(
                            D2D1::RoundedRect({icx - 1.8f * s, icy - 1.8f * s, icx + 6.8f * s, icy + 4.8f * s},
                                              1.2f * s, 1.2f * s),
                            glyphBr, 1.35f * s);
                    } else if (tileId == L"screen_off") {
                        ctx->DrawRoundedRectangle(
                            D2D1::RoundedRect({icx - 6.4f * s, icy - 4.6f * s, icx + 6.4f * s, icy + 3.4f * s},
                                              1.4f * s, 1.4f * s),
                            glyphBr, 1.35f * s);
                        ctx->DrawLine({icx - 3.0f * s, icy + 5.6f * s}, {icx + 3.0f * s, icy + 5.6f * s}, glyphBr,
                                      1.4f * s);
                        ctx->DrawLine({icx - 4.8f * s, icy - 5.4f * s}, {icx + 4.8f * s, icy + 4.2f * s}, glyphBr,
                                      1.5f * s);
                    } else if (tileId == L"theme_mode") {
                        ctx->DrawEllipse(D2D1::Ellipse({icx, icy}, 6.2f * s, 6.2f * s), glyphBr, 1.45f * s);
                        winrt::com_ptr<ID2D1PathGeometry> half;
                        if (SUCCEEDED(d2d->CreatePathGeometry(half.put())) && half) {
                            winrt::com_ptr<ID2D1GeometrySink> sink;
                            if (SUCCEEDED(half->Open(sink.put())) && sink) {
                                sink->BeginFigure({icx, icy - 6.0f * s}, D2D1_FIGURE_BEGIN_FILLED);
                                sink->AddArc(D2D1::ArcSegment({icx, icy + 6.0f * s}, D2D1::SizeF(6.0f * s, 6.0f * s),
                                                              0.0f, D2D1_SWEEP_DIRECTION_CLOCKWISE,
                                                              D2D1_ARC_SIZE_SMALL));
                                sink->EndFigure(D2D1_FIGURE_END_CLOSED);
                                sink->Close();
                                ctx->FillGeometry(half.get(), glyphBr);
                            }
                        }
                    } else if (tileId == L"desktop_icons") {
                        const float gap = 1.6f * s;
                        const float sq = 4.2f * s;
                        for (int r = 0; r < 2; ++r) {
                            for (int c = 0; c < 2; ++c) {
                                const float sx0 = icx - sq - gap * 0.5f + static_cast<float>(c) * (sq + gap);
                                const float sy0 = icy - sq - gap * 0.5f + static_cast<float>(r) * (sq + gap);
                                ctx->FillRoundedRectangle(
                                    D2D1::RoundedRect({sx0, sy0, sx0 + sq, sy0 + sq}, 1.1f * s, 1.1f * s), glyphBr);
                            }
                        }
                    }

                    ctx->DrawText(title.c_str(), static_cast<UINT32>(title.size()), fmtBody.get(),
                                  rectPx(x + 44.0f, y + 8.0f, x + w - 8.0f, y + 28.0f), textBr.get());
                    ctx->DrawText(sub.c_str(), static_cast<UINT32>(sub.size()), fmtSmall.get(),
                                  rectPx(x + 44.0f, y + 28.0f, x + w - 8.0f, y + 48.0f), subBr.get());
                };

                float curY = 14.0f;
                for (int i = 0; i < tileCount; ++i) {
                    const std::wstring& tid = m_cfg.controlCenterTiles[static_cast<size_t>(i)];
                    const int row = i / 2;
                    const int col = i % 2;
                    const bool isLastOdd = (i == tileCount - 1) && (tileCount % 2 == 1);
                    const float tx = pad + (isLastOdd ? 0.0f : static_cast<float>(col) * (tileW + 8.0f));
                    const float ty = 14.0f + static_cast<float>(row) * (tileH + 8.0f);
                    const float tw = isLastOdd ? innerW : tileW;

                    bool active = false;
                    std::wstring title = tid;
                    std::wstring sub;
                    if (tid == L"wifi") {
                        active = m_wifi.radioOn;
                        title = L"Wi-Fi";
                        sub = m_wifi.connected ? m_wifi.connectedSsid : (m_wifi.radioOn ? L"已开启" : L"已关闭");
                    } else if (tid == L"bluetooth") {
                        active = m_bt.available && m_bt.radioOn;
                        title = L"蓝牙";
                        sub = !m_bt.available ? L"不可用" : (m_bt.radioOn ? L"已开启" : L"已关闭");
                    } else if (tid == L"snip") {
                        title = L"屏幕截图";
                        sub = L"区域截屏";
                    } else if (tid == L"lock") {
                        title = L"锁定屏幕";
                        sub = L"立即锁屏";
                    } else if (tid == L"keep_awake") {
                        active = m_keepAwake;
                        title = L"保持亮屏";
                        sub = m_keepAwake ? L"防休眠中" : L"已关闭";
                    } else if (tid == L"power_mode") {
                        active = m_powerPlan.isHighPerformance;
                        title = L"电源模式";
                        sub = m_powerPlan.activeName.empty() ? L"平衡" : m_powerPlan.activeName;
                    } else if (tid == L"hotspot") {
                        active = m_hotspotBusy ? m_hotspotPendingTarget : m_hotspot.enabled;
                        title = L"移动热点";
                        if (m_hotspotBusy) {
                            sub = m_hotspotPendingTarget ? L"正在开启..." : L"正在关闭...";
                        } else if (!m_hotspot.available) {
                            sub = L"不可用";
                        } else if (m_hotspot.enabled) {
                            sub = (m_hotspot.clientCount > 0)
                                      ? (L"已连接 " + std::to_wstring(m_hotspot.clientCount) + L" 台")
                                      : L"已开启";
                        } else {
                            sub = L"已关闭";
                        }
                    } else if (tid == L"project") {
                        title = L"投屏切换";
                        sub = L"多屏显示";
                    } else if (tid == L"screen_off") {
                        title = L"立即熄屏";
                        sub = L"关闭屏幕";
                    } else if (tid == L"theme_mode") {
                        active = dark;
                        title = L"深浅模式";
                        sub = dark ? L"深色外观" : L"浅色外观";
                    } else if (tid == L"desktop_icons") {
                        active = m_desktopIconsVisible;
                        title = L"桌面图标";
                        sub = m_desktopIconsVisible ? L"已显示" : L"已隐藏";
                    }

                    drawTile(tx, ty, tw, active, title, sub, i, tid);
                    curY = ty + tileH;
                }

                if (tileCount > 0 && (m_cfg.ccShowBrightness || m_cfg.ccShowVolume)) {
                    curY += 10.0f;
                }

                if (m_cfg.ccShowBrightness) {
                    const float by = curY;
                    ctx->FillRoundedRectangle(
                        D2D1::RoundedRect(rectPx(pad, by, m_panelW - pad, by + 62.0f), px(12.0f), px(12.0f)),
                        cardBg.get());
                    ctx->DrawRoundedRectangle(
                        D2D1::RoundedRect(rectPx(pad, by, m_panelW - pad, by + 62.0f), px(12.0f), px(12.0f)),
                        cardBorder.get(), 1.0f);
                    ctx->DrawText(L"显示器亮度", 5, fmtBody.get(),
                                  rectPx(pad + 12.0f, by + 6.0f, pad + 120.0f, by + 26.0f), textBr.get());
                    if (m_brightness.supported) {
                        wchar_t bp[16]{};
                        swprintf_s(bp, L"%d%%", m_brightness.percent);
                        setFmt(fmtSmall.get(), DWRITE_TEXT_ALIGNMENT_TRAILING, DWRITE_PARAGRAPH_ALIGNMENT_CENTER);
                        ctx->DrawText(bp, static_cast<UINT32>(wcslen(bp)), fmtSmall.get(),
                                      rectPx(m_panelW - pad - 60.0f, by + 6.0f, m_panelW - pad - 12.0f, by + 26.0f),
                                      subBr.get());
                        setFmt(fmtSmall.get(), DWRITE_TEXT_ALIGNMENT_LEADING, DWRITE_PARAGRAPH_ALIGNMENT_CENTER);
                        m_brightSliderRect = {pad + 12.0f, by + 30.0f, m_panelW - pad - 12.0f, by + 52.0f};
                        addReg(kRegBrightSlider, m_brightSliderRect.left, m_brightSliderRect.top,
                               m_brightSliderRect.right, m_brightSliderRect.bottom);
                        DrawMacSlider(
                            ctx, rectPx(m_brightSliderRect.left, m_brightSliderRect.top, m_brightSliderRect.right,
                                        m_brightSliderRect.bottom),
                            m_brightness.percent / 100.0f, dark, m_dpiScale, sliderTrackBr.get(), accentBr.get(),
                            cardBorder.get(), knobBr.get(), shadowBr.get());
                    } else {
                        ctx->DrawText(L"当前显示器不支持 DDC 亮度调节", 16, fmtSmall.get(),
                                      rectPx(pad + 12.0f, by + 30.0f, m_panelW - pad - 12.0f, by + 52.0f),
                                      subBr.get());
                    }
                    curY += 62.0f + (m_cfg.ccShowVolume ? 8.0f : 0.0f);
                }

                if (m_cfg.ccShowVolume) {
                    const float vy = curY;
                    ctx->FillRoundedRectangle(
                        D2D1::RoundedRect(rectPx(pad, vy, m_panelW - pad, vy + 62.0f), px(12.0f), px(12.0f)),
                        cardBg.get());
                    ctx->DrawRoundedRectangle(
                        D2D1::RoundedRect(rectPx(pad, vy, m_panelW - pad, vy + 62.0f), px(12.0f), px(12.0f)),
                        cardBorder.get(), 1.0f);
                    ctx->DrawText(L"声音", 2, fmtBody.get(), rectPx(pad + 12.0f, vy + 6.0f, pad + 80.0f, vy + 26.0f),
                                  textBr.get());
                    wchar_t vp[24]{};
                    swprintf_s(vp, m_muted ? L"已静音" : L"%d%%", static_cast<int>(std::round(m_volume * 100.0f)));
                    setFmt(fmtSmall.get(), DWRITE_TEXT_ALIGNMENT_TRAILING, DWRITE_PARAGRAPH_ALIGNMENT_CENTER);
                    ctx->DrawText(vp, static_cast<UINT32>(wcslen(vp)), fmtSmall.get(),
                                  rectPx(m_panelW - pad - 80.0f, vy + 6.0f, m_panelW - pad - 12.0f, vy + 26.0f),
                                  subBr.get());
                    setFmt(fmtSmall.get(), DWRITE_TEXT_ALIGNMENT_LEADING, DWRITE_PARAGRAPH_ALIGNMENT_CENTER);
                    m_volSliderRect = {pad + 12.0f, vy + 30.0f, m_panelW - pad - 12.0f, vy + 52.0f};
                    addReg(kRegVolSlider, m_volSliderRect.left, m_volSliderRect.top, m_volSliderRect.right,
                           m_volSliderRect.bottom);
                    DrawMacSlider(ctx, rectPx(m_volSliderRect.left, m_volSliderRect.top, m_volSliderRect.right,
                                              m_volSliderRect.bottom),
                                  m_muted ? 0.0f : m_volume, dark, m_dpiScale, sliderTrackBr.get(), accentBr.get(),
                                  cardBorder.get(), knobBr.get(), shadowBr.get());
                }

                if (tileCount == 0 && !m_cfg.ccShowBrightness && !m_cfg.ccShowVolume) {
                    setFmt(fmtSmall.get(), DWRITE_TEXT_ALIGNMENT_CENTER, DWRITE_PARAGRAPH_ALIGNMENT_CENTER);
                    const std::wstring emptyHint = L"请在偏好设置 -> 控制中心中勾选开关";
                    ctx->DrawText(emptyHint.c_str(), static_cast<UINT32>(emptyHint.size()), fmtSmall.get(),
                                  rectPx(pad, 14.0f, m_panelW - pad, m_panelH - 14.0f), subBr.get());
                    setFmt(fmtSmall.get(), DWRITE_TEXT_ALIGNMENT_LEADING, DWRITE_PARAGRAPH_ALIGNMENT_CENTER);
                }
            } else if (m_kind == PopoverKind::Calendar) {
                const bool showLunar = m_cfg.showLunarCalendar;
                SYSTEMTIME st{};
                GetLocalTime(&st);
                wchar_t timeBuf[32]{};
                swprintf_s(timeBuf, L"%02u:%02u:%02u", st.wHour, st.wMinute, st.wSecond);
                ctx->DrawText(timeBuf, static_cast<UINT32>(wcslen(timeBuf)), fmtBigClock.get(),
                              rectPx(pad, 12.0f, m_panelW - pad, 44.0f), textBr.get());

                static constexpr const wchar_t* kWdFull[7] = {L"日", L"一", L"二", L"三", L"四", L"五", L"六"};
                wchar_t dateBuf[48]{};
                swprintf_s(dateBuf, L"%u年%u月%u日 星期%s", st.wYear, st.wMonth, st.wDay, kWdFull[st.wDayOfWeek % 7]);
                ctx->DrawText(dateBuf, static_cast<UINT32>(wcslen(dateBuf)), fmtSmall.get(),
                              rectPx(pad, 44.0f, m_panelW - pad, showLunar ? 62.0f : 64.0f), subBr.get());

                if (showLunar) {
                    const LunarDate todayLunar = SolarToLunar(st.wYear, st.wMonth, st.wDay);
                    const std::wstring lunarHdr = FormatLunarHeader(todayLunar);
                    if (!lunarHdr.empty()) {
                        ctx->DrawText(lunarHdr.c_str(), static_cast<UINT32>(lunarHdr.size()), fmtSmall.get(),
                                      rectPx(pad, 62.0f, m_panelW - pad, 79.0f), subBr.get());
                    }
                }

                // Month navigation
                const float navY = showLunar ? 86.0f : 70.0f;
                wchar_t ymBuf[32]{};
                swprintf_s(ymBuf, L"%d年%d月", m_calYear, m_calMonth);
                ctx->DrawText(ymBuf, static_cast<UINT32>(wcslen(ymBuf)), fmtBody.get(),
                              rectPx(pad, navY, pad + 110.0f, navY + 24.0f), textBr.get());

                auto drawNav = [&](int id, float x0, float x1, const wchar_t* txt) {
                    addReg(id, x0, navY, x1, navY + 24.0f);
                    ctx->FillRoundedRectangle(D2D1::RoundedRect(rectPx(x0, navY, x1, navY + 24.0f), px(6.0f), px(6.0f)),
                                              isHov(id) ? cardHoverBg.get() : cardBg.get());
                    setFmt(fmtSmall.get(), DWRITE_TEXT_ALIGNMENT_CENTER, DWRITE_PARAGRAPH_ALIGNMENT_CENTER);
                    ctx->DrawText(txt, static_cast<UINT32>(wcslen(txt)), fmtSmall.get(),
                                  rectPx(x0, navY, x1, navY + 24.0f), textBr.get());
                };
                drawNav(kRegCalPrev, m_panelW - pad - 100.0f, m_panelW - pad - 74.0f, L"<");
                drawNav(kRegCalToday, m_panelW - pad - 70.0f, m_panelW - pad - 30.0f, L"今天");
                drawNav(kRegCalNext, m_panelW - pad - 26.0f, m_panelW - pad, L">");

                // Weekday header
                const float wdY = showLunar ? 116.0f : 102.0f;
                const float wdH = showLunar ? 18.0f : 20.0f;
                const float cellW = innerW / 7.0f;
                const wchar_t* wdHdr[7] = {L"一", L"二", L"三", L"四", L"五", L"六", L"日"};
                setFmt(fmtSmall.get(), DWRITE_TEXT_ALIGNMENT_CENTER, DWRITE_PARAGRAPH_ALIGNMENT_CENTER);
                for (int c = 0; c < 7; ++c) {
                    const float x0 = pad + c * cellW;
                    ctx->DrawText(wdHdr[c], 1, fmtSmall.get(), rectPx(x0, wdY, x0 + cellW, wdY + wdH), subBr.get());
                }

                winrt::com_ptr<IDWriteTextFormat> fmtCalDay, fmtLunar;
                winrt::com_ptr<ID2D1SolidColorBrush> festivalBr, whiteSubBr;
                if (showLunar) {
                    dw->CreateTextFormat(L"Microsoft YaHei UI", nullptr, DWRITE_FONT_WEIGHT_MEDIUM,
                                         DWRITE_FONT_STYLE_NORMAL, DWRITE_FONT_STRETCH_NORMAL, px(12.2f), L"zh-CN",
                                         fmtCalDay.put());
                    dw->CreateTextFormat(L"Microsoft YaHei UI", nullptr, DWRITE_FONT_WEIGHT_NORMAL,
                                         DWRITE_FONT_STYLE_NORMAL, DWRITE_FONT_STRETCH_NORMAL, px(9.2f), L"zh-CN",
                                         fmtLunar.put());
                    for (IDWriteTextFormat* f : {fmtCalDay.get(), fmtLunar.get()}) {
                        if (!f) continue;
                        f->SetTextAlignment(DWRITE_TEXT_ALIGNMENT_CENTER);
                        f->SetParagraphAlignment(DWRITE_PARAGRAPH_ALIGNMENT_CENTER);
                        f->SetWordWrapping(DWRITE_WORD_WRAPPING_NO_WRAP);
                    }
                    ctx->CreateSolidColorBrush(
                        dark ? D2D1::ColorF(1.0f, 0.52f, 0.45f, 0.98f) : D2D1::ColorF(0.84f, 0.18f, 0.16f, 0.96f),
                        festivalBr.put());
                    ctx->CreateSolidColorBrush(D2D1::ColorF(1.0f, 1.0f, 1.0f, 0.88f), whiteSubBr.put());
                }

                // 6x7 day grid
                const int firstWd = FirstWeekdayMon0(m_calYear, m_calMonth);
                const int daysCur = DaysInMonth(m_calYear, m_calMonth);
                const int prevM = (m_calMonth == 1) ? 12 : (m_calMonth - 1);
                const int prevY = (m_calMonth == 1) ? (m_calYear - 1) : m_calYear;
                const int nextM = (m_calMonth == 12) ? 1 : (m_calMonth + 1);
                const int nextY = (m_calMonth == 12) ? (m_calYear + 1) : m_calYear;
                const int daysPrev = DaysInMonth(prevY, prevM);
                const float gridTop = showLunar ? 136.0f : 124.0f;
                const float rowH = showLunar ? 37.0f : 26.0f;

                for (int r = 0; r < 6; ++r) {
                    const float y0 = gridTop + r * rowH;
                    for (int c = 0; c < 7; ++c) {
                        const int idx = r * 7 + c - firstWd + 1;
                        int dispDay = idx;
                        int cellYear = m_calYear;
                        int cellMonth = m_calMonth;
                        bool inMonth = true;
                        if (idx < 1) {
                            dispDay = daysPrev + idx;
                            cellYear = prevY;
                            cellMonth = prevM;
                            inMonth = false;
                        } else if (idx > daysCur) {
                            dispDay = idx - daysCur;
                            cellYear = nextY;
                            cellMonth = nextM;
                            inMonth = false;
                        }
                        const bool isToday = inMonth && (m_calYear == st.wYear && m_calMonth == st.wMonth &&
                                                         dispDay == st.wDay);
                        const float x0 = pad + c * cellW;
                        wchar_t dbuf[8]{};
                        swprintf_s(dbuf, L"%d", dispDay);
                        ID2D1SolidColorBrush* br = isToday ? whiteBr.get() : (inMonth ? textBr.get() : offPillBr.get());

                        if (showLunar) {
                            if (isToday) {
                                ctx->FillRoundedRectangle(
                                    D2D1::RoundedRect(rectPx(x0 + 2.0f, y0 + 1.5f, x0 + cellW - 2.0f, y0 + rowH - 1.5f),
                                                      px(8.0f), px(8.0f)),
                                    accentBr.get());
                            }
                            ctx->DrawText(dbuf, static_cast<UINT32>(wcslen(dbuf)),
                                          fmtCalDay ? fmtCalDay.get() : fmtSmall.get(),
                                          rectPx(x0, y0 + 2.5f, x0 + cellW, y0 + 19.5f), br);

                            const LunarDate ld = SolarToLunar(cellYear, cellMonth, dispDay);
                            if (ld.valid && !ld.cellLabel.empty() && fmtLunar) {
                                ID2D1SolidColorBrush* lbr = subBr.get();
                                if (isToday) {
                                    lbr = whiteSubBr ? whiteSubBr.get() : whiteBr.get();
                                } else if (!inMonth) {
                                    lbr = offPillBr.get();
                                } else if (ld.isFestival && festivalBr) {
                                    lbr = festivalBr.get();
                                } else if (ld.isMonthStart) {
                                    lbr = accentBr.get();
                                }
                                ctx->DrawText(ld.cellLabel.c_str(), static_cast<UINT32>(ld.cellLabel.size()),
                                              fmtLunar.get(), rectPx(x0, y0 + 18.5f, x0 + cellW, y0 + rowH - 2.5f), lbr);
                            }
                        } else {
                            if (isToday) {
                                ctx->FillEllipse(
                                    D2D1::Ellipse({px(x0 + cellW * 0.5f), px(y0 + 13.0f)}, px(11.0f), px(11.0f)),
                                    accentBr.get());
                            }
                            ctx->DrawText(dbuf, static_cast<UINT32>(wcslen(dbuf)), fmtSmall.get(),
                                          rectPx(x0, y0, x0 + cellW, y0 + 26.0f), br);
                        }
                    }
                }

                // Bottom row
                const float ftY = m_panelH - 44.0f;
                const float halfW = (innerW - 8.0f) * 0.5f;
                addReg(kRegCalNotif, pad, ftY, pad + halfW, ftY + 30.0f);
                ctx->FillRoundedRectangle(D2D1::RoundedRect(rectPx(pad, ftY, pad + halfW, ftY + 30.0f), px(8.0f), px(8.0f)),
                                          isHov(kRegCalNotif) ? cardHoverBg.get() : cardBg.get());
                ctx->DrawText(L"通知中心", 4, fmtSmall.get(), rectPx(pad, ftY, pad + halfW, ftY + 30.0f), textBr.get());

                addReg(kRegCalDateSettings, pad + halfW + 8.0f, ftY, m_panelW - pad, ftY + 30.0f);
                ctx->FillRoundedRectangle(
                    D2D1::RoundedRect(rectPx(pad + halfW + 8.0f, ftY, m_panelW - pad, ftY + 30.0f), px(8.0f), px(8.0f)),
                    isHov(kRegCalDateSettings) ? cardHoverBg.get() : cardBg.get());
                ctx->DrawText(L"日期时间设置", 6, fmtSmall.get(),
                              rectPx(pad + halfW + 8.0f, ftY, m_panelW - pad, ftY + 30.0f), textBr.get());
                setFmt(fmtSmall.get(), DWRITE_TEXT_ALIGNMENT_LEADING, DWRITE_PARAGRAPH_ALIGNMENT_CENTER);
            } else if (m_kind == PopoverKind::TrayOverflow) {
                ctx->DrawText(L"托盘后台应用", 6, fmtTitle.get(), rectPx(pad, 14.0f, pad + 140.0f, 38.0f),
                              textBr.get());
                wchar_t cntBuf[32]{};
                swprintf_s(cntBuf, L"%zu 个运行中", m_trayApps.size());
                setFmt(fmtSmall.get(), DWRITE_TEXT_ALIGNMENT_TRAILING, DWRITE_PARAGRAPH_ALIGNMENT_CENTER);
                ctx->DrawText(cntBuf, static_cast<UINT32>(wcslen(cntBuf)), fmtSmall.get(),
                              rectPx(m_panelW - pad - 100.0f, 14.0f, m_panelW - pad, 38.0f), subBr.get());
                setFmt(fmtSmall.get(), DWRITE_TEXT_ALIGNMENT_LEADING, DWRITE_PARAGRAPH_ALIGNMENT_CENTER);

                ctx->DrawLine({px(pad), px(46.0f)}, {px(m_panelW - pad), px(46.0f)}, sepBr.get(), 1.0f);
                float y = 54.0f;
                const int show = std::min(8, static_cast<int>(m_trayApps.size()));
                if (show == 0) {
                    ctx->DrawText(L"暂无运行中的托盘应用", 10, fmtBody.get(),
                                  rectPx(pad, y, m_panelW - pad, y + 32.0f), subBr.get());
                } else {
                    for (int i = 0; i < show; ++i) {
                        const auto& app = m_trayApps[i];
                        const std::wstring appKeyNorm = NormalizeKey(app.key);
                        const bool isHiddenApp =
                            std::find(m_cfg.hiddenTrayApps.begin(), m_cfg.hiddenTrayApps.end(), appKeyNorm) !=
                            m_cfg.hiddenTrayApps.end();

                        addReg(kRegTrayOverflowItem, pad, y, m_panelW - pad - 82.0f, y + 32.0f, i);
                        addReg(kRegTrayOverflowToggleHide, m_panelW - pad - 80.0f, y + 4.0f, m_panelW - pad - 34.0f,
                               y + 28.0f, i);
                        addReg(kRegTrayOverflowClose, m_panelW - pad - 30.0f, y + 4.0f, m_panelW - pad, y + 28.0f, i);

                        const bool rowHov = isHov(kRegTrayOverflowItem, i) ||
                                            isHov(kRegTrayOverflowToggleHide, i) || isHov(kRegTrayOverflowClose, i);
                        if (rowHov) {
                            ctx->FillRoundedRectangle(
                                D2D1::RoundedRect(rectPx(pad, y, m_panelW - pad, y + 32.0f), px(8.0f), px(8.0f)),
                                cardHoverBg.get());
                        }

                        constexpr int kTrayIconPx = 48;
                        const size_t expectedBytes = static_cast<size_t>(kTrayIconPx) * kTrayIconPx * 4u;
                        auto itIcon = m_trayIcons.find(app.key);
                        if (itIcon == m_trayIcons.end() && m_gfx && m_gfx->WicFactory()) {
                            itIcon = m_trayIcons
                                         .emplace(app.key, ExtractExeIconBgra(app.exePath, m_gfx->WicFactory(), kTrayIconPx))
                                         .first;
                        }
                        const std::vector<uint8_t>* drawPixels = nullptr;
                        if (itIcon != m_trayIcons.end() && itIcon->second.size() == expectedBytes) {
                            if (m_cfg.topBarOriginalTrayIcons) {
                                drawPixels = &itIcon->second;
                            } else {
                                const std::wstring monoKey = appKeyNorm + (dark ? L"#d" : L"#l");
                                auto itMono = m_trayMonoIcons.find(monoKey);
                                if (itMono == m_trayMonoIcons.end()) {
                                    itMono = m_trayMonoIcons
                                                 .emplace(monoKey,
                                                          ConvertBgraToMonochrome(itIcon->second, kTrayIconPx, dark))
                                                 .first;
                                }
                                if (itMono != m_trayMonoIcons.end() && itMono->second.size() == expectedBytes) {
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
                                ctx->DrawBitmap(bmp.get(), rectPx(pad + 6.0f, y + 6.0f, pad + 26.0f, y + 26.0f),
                                                isHiddenApp ? 0.45f : 1.0f, D2D1_BITMAP_INTERPOLATION_MODE_LINEAR);
                            }
                        }

                        ctx->DrawText(app.name.c_str(), static_cast<UINT32>(app.name.size()), fmtBody.get(),
                                      rectPx(pad + 34.0f, y, m_panelW - pad - 86.0f, y + 32.0f),
                                      isHiddenApp ? subBr.get() : textBr.get());

                        const bool hideHov = isHov(kRegTrayOverflowToggleHide, i);
                        const D2D1_RECT_F hideR = rectPx(m_panelW - pad - 78.0f, y + 5.0f, m_panelW - pad - 34.0f,
                                                         y + 27.0f);
                        ctx->FillRoundedRectangle(D2D1::RoundedRect(hideR, px(6.0f), px(6.0f)),
                                                  hideHov ? cardHoverBg.get() : cardBg.get());
                        setFmt(fmtSmall.get(), DWRITE_TEXT_ALIGNMENT_CENTER, DWRITE_PARAGRAPH_ALIGNMENT_CENTER);
                        ctx->DrawText(isHiddenApp ? L"显示" : L"隐藏", 2, fmtSmall.get(), hideR,
                                      isHiddenApp ? accentBr.get() : textBr.get());

                        const bool xHov = isHov(kRegTrayOverflowClose, i);
                        if (xHov) {
                            ctx->FillRoundedRectangle(
                                D2D1::RoundedRect(rectPx(m_panelW - pad - 30.0f, y + 4.0f, m_panelW - pad - 4.0f,
                                                         y + 28.0f),
                                                  px(6.0f), px(6.0f)),
                                dangerBg.get());
                        }
                        ctx->DrawText(L"×", 1, fmtSmall.get(),
                                      rectPx(m_panelW - pad - 30.0f, y + 4.0f, m_panelW - pad - 4.0f, y + 28.0f),
                                      xHov ? dangerText.get() : subBr.get());
                        setFmt(fmtSmall.get(), DWRITE_TEXT_ALIGNMENT_LEADING, DWRITE_PARAGRAPH_ALIGNMENT_CENTER);
                        y += 36.0f;
                    }
                }
            }
        });

        m_contentVisual.Offset({px(kShadowPad), px(kShadowPad), 0.0f});
        m_contentVisual.Size({static_cast<float>(pxW), static_cast<float>(pxH)});
    } catch (const winrt::hresult_error& e) {
        LD_LOG(L"TopBarPopover::Redraw winrt error: 0x%08X", static_cast<unsigned>(e.code().value));
    }
}

const PopoverRegion* TopBarPopover::HitTestRegion(float panelDipX, float panelDipY) const noexcept {
    for (const auto& r : m_regions) {
        if (panelDipX >= r.rect.left && panelDipX <= r.rect.right && panelDipY >= r.rect.top &&
            panelDipY <= r.rect.bottom) {
            return &r;
        }
    }
    return nullptr;
}

void TopBarPopover::HandleSliderDrag(float panelDipX) {
    if (m_draggingSlider == 1) {
        const float w = std::max(1.0f, m_volSliderRect.right - m_volSliderRect.left);
        const float frac = std::clamp((panelDipX - m_volSliderRect.left) / w, 0.0f, 1.0f);
        m_volume = frac;
        m_muted = (frac <= 0.005f);
        SetSystemVolume(frac);
        Redraw();
        if (m_cb.onStatusChanged) m_cb.onStatusChanged();
    } else if (m_draggingSlider == 2 && m_brightness.supported) {
        const float w = std::max(1.0f, m_brightSliderRect.right - m_brightSliderRect.left);
        const float frac = std::clamp((panelDipX - m_brightSliderRect.left) / w, 0.0f, 1.0f);
        m_brightness.percent = static_cast<int>(std::round(frac * 100.0f));
        const ULONGLONG now = GetTickCount64();
        if (now - m_lastDdcWriteTick >= 50) {
            m_lastDdcWriteTick = now;
            SetMonitorBrightnessPercent(m_monitor, m_brightness.percent);
        }
        Redraw();
    }
}

void TopBarPopover::HandleRegionClick(const PopoverRegion& reg, float panelDipX) {
    switch (reg.id) {
        case kRegVolSlider:
            m_draggingSlider = 1;
            HandleSliderDrag(panelDipX);
            break;
        case kRegVolMute:
            ToggleSystemMute();
            RefreshData();
            Redraw();
            if (m_cb.onStatusChanged) m_cb.onStatusChanged();
            break;
        case kRegAudioDevice:
            if (reg.dataIndex >= 0 && reg.dataIndex < static_cast<int>(m_audioDevices.size())) {
                SetDefaultAudioOutputDevice(m_audioDevices[reg.dataIndex].id);
                RefreshData();
                Redraw();
                if (m_cb.onStatusChanged) m_cb.onStatusChanged();
            }
            break;
        case kRegSoundSettings:
            Hide();
            ShellExecuteW(nullptr, L"open", L"ms-settings:sound", nullptr, nullptr, SW_SHOWNORMAL);
            break;

        case kRegWifiToggle:
        case kRegWifiTurnOn: {
            const bool next = (reg.id == kRegWifiTurnOn) ? true : !m_wifi.radioOn;
            SetWifiRadioEnabled(next);
            m_statusHint = next ? L"正在开启 Wi-Fi..." : L"已关闭 Wi-Fi";
            RefreshData(next);
            ComputeDimensions();
            ResizeAndPositionWindow();
            Redraw();
            SetTimer(m_hwnd, kTimerWifiRecheck, 1500, nullptr);
            if (m_cb.onStatusChanged) m_cb.onStatusChanged();
            break;
        }
        case kRegWifiRefresh:
            m_statusHint = L"正在扫描附近无线网络...";
            RefreshData(true);
            Redraw();
            SetTimer(m_hwnd, kTimerWifiRecheck, 1500, nullptr);
            break;
        case kRegWifiNetwork:
            if (reg.dataIndex >= 0 && reg.dataIndex < static_cast<int>(m_wifi.networks.size())) {
                const WifiNetworkInfo net = m_wifi.networks[reg.dataIndex];
                if (net.connected) {
                    DisconnectWifi();
                    m_statusHint = L"已断开「" + net.ssid + L"」";
                    RefreshData(false);
                    Redraw();
                    SetTimer(m_hwnd, kTimerWifiRecheck, 1200, nullptr);
                } else {
                    std::wstring pwd;
                    if (net.secured && !net.hasProfile) {
                        m_inSubDialog = true;
                        auto res = PromptWifiPassword(m_hInst, m_hwnd, net.ssid, m_dpiScale);
                        m_inSubDialog = false;
                        if (m_hwnd && IsWindow(m_hwnd)) SetForegroundWindow(m_hwnd);
                        if (!res.has_value()) break;
                        pwd = *res;
                    }
                    ConnectWifiNetwork(net, pwd);
                    m_statusHint = L"正在连接「" + net.ssid + L"」...";
                    Redraw();
                    SetTimer(m_hwnd, kTimerWifiRecheck, 1800, nullptr);
                }
                if (m_cb.onStatusChanged) m_cb.onStatusChanged();
            }
            break;
        case kRegNetSettings:
            Hide();
            ShellExecuteW(nullptr, L"open", L"ms-settings:network-wifi", nullptr, nullptr, SW_SHOWNORMAL);
            break;

        case kRegBtToggle:
            SetBluetoothRadioEnabled(!m_bt.radioOn);
            RefreshData();
            Redraw();
            if (m_cb.onStatusChanged) m_cb.onStatusChanged();
            break;
        case kRegBtSettings:
            Hide();
            ShellExecuteW(nullptr, L"open", L"ms-settings:bluetooth", nullptr, nullptr, SW_SHOWNORMAL);
            break;
        case kRegPowerSettings:
            Hide();
            ShellExecuteW(nullptr, L"open", L"ms-settings:powersleep", nullptr, nullptr, SW_SHOWNORMAL);
            break;

        case kRegCcTile:
            if (reg.dataIndex >= 0 && reg.dataIndex < static_cast<int>(m_cfg.controlCenterTiles.size())) {
                const std::wstring tileId = m_cfg.controlCenterTiles[static_cast<size_t>(reg.dataIndex)];
                if (tileId == L"wifi") {
                    SetWifiRadioEnabled(!m_wifi.radioOn);
                    RefreshData(false);
                    Redraw();
                    SetTimer(m_hwnd, kTimerWifiRecheck, 1200, nullptr);
                    if (m_cb.onStatusChanged) m_cb.onStatusChanged();
                } else if (tileId == L"bluetooth") {
                    SetBluetoothRadioEnabled(!m_bt.radioOn);
                    RefreshData(false);
                    Redraw();
                    if (m_cb.onStatusChanged) m_cb.onStatusChanged();
                } else if (tileId == L"snip") {
                    Hide();
                    ShellExecuteW(nullptr, L"open", L"ms-screenclip:", nullptr, nullptr, SW_SHOWNORMAL);
                } else if (tileId == L"lock") {
                    Hide();
                    LockWorkStation();
                } else if (tileId == L"keep_awake") {
                    SetKeepAwakeEnabled(!m_keepAwake);
                    m_keepAwake = IsKeepAwakeEnabled();
                    Redraw();
                } else if (tileId == L"power_mode") {
                    CyclePowerPlan();
                    m_powerPlan = QueryPowerPlanStatus();
                    Redraw();
                } else if (tileId == L"hotspot") {
                    if (m_hotspot.available && !m_hotspotBusy) {
                        const bool nextState = !m_hotspot.enabled;
                        m_hotspotBusy = true;
                        m_hotspotPendingTarget = nextState;
                        Redraw();
                        std::thread([nextState]() { SetHotspotEnabled(nextState); }).detach();
                        SetTimer(m_hwnd, kTimerHotspotRecheck, 1800, nullptr);
                    }
                } else if (tileId == L"project") {
                    Hide();
                    OpenDisplayProjectFlyout();
                } else if (tileId == L"screen_off") {
                    Hide();
                    if (m_hwnd && IsWindow(m_hwnd)) {
                        SetTimer(m_hwnd, kTimerScreenOff, 220, nullptr);
                    }
                } else if (tileId == L"theme_mode") {
                    const GlassTheme next = m_glass.IsDarkEffective() ? GlassTheme::Light : GlassTheme::Dark;
                    if (m_cb.onChangeTheme) m_cb.onChangeTheme(next);
                } else if (tileId == L"desktop_icons") {
                    ToggleDesktopIcons();
                    m_desktopIconsVisible = AreDesktopIconsVisible();
                    Redraw();
                }
            }
            break;
        case kRegBrightSlider:
            if (m_brightness.supported) {
                m_draggingSlider = 2;
                HandleSliderDrag(panelDipX);
            }
            break;

        case kRegCalPrev:
            if (--m_calMonth < 1) {
                m_calMonth = 12;
                --m_calYear;
            }
            Redraw();
            break;
        case kRegCalNext:
            if (++m_calMonth > 12) {
                m_calMonth = 1;
                ++m_calYear;
            }
            Redraw();
            break;
        case kRegCalToday: {
            SYSTEMTIME st{};
            GetLocalTime(&st);
            m_calYear = st.wYear;
            m_calMonth = st.wMonth;
            Redraw();
            break;
        }
        case kRegCalNotif:
            Hide();
            if (m_cb.onOpenNotifications) m_cb.onOpenNotifications();
            else SendWinKeyCombo('N');
            break;
        case kRegCalDateSettings:
            Hide();
            ShellExecuteW(nullptr, L"open", L"ms-settings:dateandtime", nullptr, nullptr, SW_SHOWNORMAL);
            break;

        case kRegTrayOverflowItem:
            if (reg.dataIndex >= 0 && reg.dataIndex < static_cast<int>(m_trayApps.size())) {
                const TrayAppIcon app = m_trayApps[reg.dataIndex];
                Hide();
                ActivateTrayApp(app);
            }
            break;
        case kRegTrayOverflowToggleHide:
            if (reg.dataIndex >= 0 && reg.dataIndex < static_cast<int>(m_trayApps.size())) {
                const std::wstring key = NormalizeKey(m_trayApps[reg.dataIndex].key);
                auto it = std::find(m_cfg.hiddenTrayApps.begin(), m_cfg.hiddenTrayApps.end(), key);
                if (it != m_cfg.hiddenTrayApps.end()) {
                    m_cfg.hiddenTrayApps.erase(it);
                } else {
                    m_cfg.hiddenTrayApps.push_back(key);
                }
                if (m_cb.onToggleHideTrayApp) m_cb.onToggleHideTrayApp(key);
                Redraw();
            }
            break;
        case kRegTrayOverflowClose:
            if (reg.dataIndex >= 0 && reg.dataIndex < static_cast<int>(m_trayApps.size())) {
                // Drop the row now; the process may take a moment to exit and RefreshData would still see it.
                const std::wstring closedKey = NormalizeKey(m_trayApps[reg.dataIndex].key);
                SuppressTrayApp(closedKey);
                CloseTrayApp(m_trayApps[reg.dataIndex]);
                m_trayApps.erase(std::remove_if(m_trayApps.begin(), m_trayApps.end(),
                                                [&](const TrayAppIcon& t) { return NormalizeKey(t.key) == closedKey; }),
                                 m_trayApps.end());
                ComputeDimensions();
                ResizeAndPositionWindow();
                Redraw();
                if (m_cb.onStatusChanged) m_cb.onStatusChanged();
            }
            break;
    }
}

LRESULT CALLBACK TopBarPopover::WndProc(HWND hwnd, UINT msg, WPARAM wParam, LPARAM lParam) {
    TopBarPopover* self = nullptr;
    if (msg == WM_NCCREATE) {
        auto* cs = reinterpret_cast<CREATESTRUCTW*>(lParam);
        self = static_cast<TopBarPopover*>(cs->lpCreateParams);
        SetWindowLongPtrW(hwnd, GWLP_USERDATA, reinterpret_cast<LONG_PTR>(self));
        self->m_hwnd = hwnd;
    } else {
        self = reinterpret_cast<TopBarPopover*>(GetWindowLongPtrW(hwnd, GWLP_USERDATA));
    }
    if (self) return self->HandleMessage(msg, wParam, lParam);
    return DefWindowProcW(hwnd, msg, wParam, lParam);
}

LRESULT TopBarPopover::HandleMessage(UINT msg, WPARAM wParam, LPARAM lParam) {
    try {
        switch (msg) {
            case WM_ACTIVATE:
                if (LOWORD(wParam) == WA_INACTIVE && m_visible && !m_inSubDialog &&
                    (GetTickCount64() - m_openedTick) >= 120) {
                    Hide();
                }
                return 0;

            case WM_KEYDOWN:
                if (wParam == VK_ESCAPE) {
                    Hide();
                    return 0;
                }
                break;

            case WM_TIMER:
                if (wParam == kTimerScreenOff) {
                    KillTimer(m_hwnd, kTimerScreenOff);
                    TurnOffDisplayNow();
                } else if (wParam == kTimerHotspotRecheck && m_visible) {
                    KillTimer(m_hwnd, kTimerHotspotRecheck);
                    m_hotspotBusy = false;
                    m_hotspot = QueryHotspotStatus();
                    Redraw();
                } else if (wParam == kTimerPopoverRefresh && m_visible) {
                    if (m_kind == PopoverKind::Calendar) {
                        Redraw();
                    }
                } else if (wParam == kTimerWifiRecheck && m_visible) {
                    KillTimer(m_hwnd, kTimerWifiRecheck);
                    m_statusHint.clear();
                    RefreshData(false);
                    ComputeDimensions();
                    ResizeAndPositionWindow();
                    Redraw();
                    if (m_cb.onStatusChanged) m_cb.onStatusChanged();
                }
                return 0;

            case WM_MOUSEMOVE: {
                if (!m_trackingLeave) {
                    TRACKMOUSEEVENT tme{sizeof(tme), TME_LEAVE, m_hwnd, 0};
                    TrackMouseEvent(&tme);
                    m_trackingLeave = true;
                }
                const float x = static_cast<float>(GET_X_LPARAM(lParam)) / m_dpiScale - kShadowPad;
                const float y = static_cast<float>(GET_Y_LPARAM(lParam)) / m_dpiScale - kShadowPad;
                if (m_draggingSlider != 0) {
                    HandleSliderDrag(x);
                    return 0;
                }
                const PopoverRegion* reg = HitTestRegion(x, y);
                const int hid = reg ? reg->id : 0;
                const int hidx = reg ? reg->dataIndex : -1;
                if (hid != m_hoveredId || hidx != m_hoveredDataIdx) {
                    m_hoveredId = hid;
                    m_hoveredDataIdx = hidx;
                    Redraw();
                }
                return 0;
            }

            case WM_MOUSELEAVE:
                m_trackingLeave = false;
                if (m_hoveredId != 0 || m_hoveredDataIdx != -1) {
                    m_hoveredId = 0;
                    m_hoveredDataIdx = -1;
                    Redraw();
                }
                return 0;

            case WM_LBUTTONDOWN: {
                const float x = static_cast<float>(GET_X_LPARAM(lParam)) / m_dpiScale - kShadowPad;
                const float y = static_cast<float>(GET_Y_LPARAM(lParam)) / m_dpiScale - kShadowPad;
                if (const PopoverRegion* reg = HitTestRegion(x, y)) {
                    if (reg->id == kRegVolSlider) {
                        m_draggingSlider = 1;
                        SetCapture(m_hwnd);
                        HandleSliderDrag(x);
                        return 0;
                    }
                    if (reg->id == kRegBrightSlider && m_brightness.supported) {
                        m_draggingSlider = 2;
                        SetCapture(m_hwnd);
                        HandleSliderDrag(x);
                        return 0;
                    }
                }
                return 0;
            }

            case WM_LBUTTONUP: {
                const float x = static_cast<float>(GET_X_LPARAM(lParam)) / m_dpiScale - kShadowPad;
                const float y = static_cast<float>(GET_Y_LPARAM(lParam)) / m_dpiScale - kShadowPad;
                if (m_draggingSlider != 0) {
                    const int was = m_draggingSlider;
                    HandleSliderDrag(x);
                    m_draggingSlider = 0;
                    if (GetCapture() == m_hwnd) ReleaseCapture();
                    if (was == 2 && m_brightness.supported) {
                        SetMonitorBrightnessPercent(m_monitor, m_brightness.percent);
                    }
                    return 0;
                }
                if (x < 0.0f || x > m_panelW || y < 0.0f || y > m_panelH) {
                    Hide();
                    return 0;
                }
                if (const PopoverRegion* reg = HitTestRegion(x, y)) {
                    const PopoverRegion regCopy = *reg;
                    HandleRegionClick(regCopy, x);
                }
                return 0;
            }

            case WM_MOUSEWHEEL: {
                const short delta = GET_WHEEL_DELTA_WPARAM(wParam);
                if (m_kind == PopoverKind::Volume) {
                    AdjustSystemVolume(delta > 0 ? 0.04f : -0.04f);
                    RefreshData();
                    Redraw();
                    if (m_cb.onStatusChanged) m_cb.onStatusChanged();
                    return 0;
                }
                if (m_kind == PopoverKind::Wifi && m_wifi.networks.size() > 7) {
                    m_wifiScroll = std::clamp(m_wifiScroll + (delta < 0 ? 1 : -1), 0,
                                              static_cast<int>(m_wifi.networks.size()) - 7);
                    Redraw();
                    return 0;
                }
                break;
            }

            case WM_CAPTURECHANGED:
                m_draggingSlider = 0;
                return 0;
        }
    } catch (const winrt::hresult_error& e) {
        LD_LOG(L"TopBarPopover::HandleMessage winrt error: 0x%08X", static_cast<unsigned>(e.code().value));
    } catch (...) {
    }
    return DefWindowProcW(m_hwnd, msg, wParam, lParam);
}

}  // namespace litedock

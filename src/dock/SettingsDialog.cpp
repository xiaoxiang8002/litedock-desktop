#include "pch.h"

#include "dock/SettingsDialog.h"
#include "render/FrostedGlass.h"
#include "resource.h"
#include "shell/AppLauncher.h"

namespace litedock {

namespace {

constexpr wchar_t kSettingsClass[] = L"LiteDockSettingsWindow";

#ifndef DWMWA_USE_IMMERSIVE_DARK_MODE
#define DWMWA_USE_IMMERSIVE_DARK_MODE 20
#endif
#ifndef DWMWA_WINDOW_CORNER_PREFERENCE
#define DWMWA_WINDOW_CORNER_PREFERENCE 33
#endif
#ifndef DWMWA_CAPTION_COLOR
#define DWMWA_CAPTION_COLOR 35
#endif

enum SettingsRegionId {
    kRegTab = 10,

    // Sliders (1..4 match m_sliderRects indices)
    kRegSliderIcon = 1,
    kRegSliderScale = 2,
    kRegSliderOpacity = 3,
    kRegSliderAllAppsAlpha = 4,

    kRegChkMagnify = 20,
    kRegChkMacIcons = 21,
    kRegChkHideTaskbar = 22,
    kRegThemeSeg = 23,
    kRegChkShowTopBar = 24,
    kRegChkTopBarReserve = 25,
    kRegChkDnd = 26,
    kRegChkAutoStart = 27,
    kRegChkHideDockOnFs = 28,
    kRegChkShowLunar = 29,
    kRegChkOriginalTrayIcons = 35,

    kRegBtnToggleTb = 30,
    kRegBtnRestoreTray = 31,
    kRegBtnReset = 32,
    kRegBtnDone = 33,

    kRegCcTileToggle = 40,
    kRegChkCcBright = 41,
    kRegChkCcVol = 42,
};

struct CcTileOption {
    const wchar_t* id;
    const wchar_t* label;
};

constexpr CcTileOption kCcTileOptions[] = {
    {L"wifi", L"Wi-Fi"},
    {L"bluetooth", L"蓝牙"},
    {L"snip", L"屏幕截图"},
    {L"lock", L"锁定屏幕"},
    {L"keep_awake", L"保持亮屏"},
    {L"power_mode", L"电源模式"},
    {L"hotspot", L"移动热点"},
    {L"project", L"投屏切换"},
    {L"screen_off", L"立即熄屏"},
    {L"theme_mode", L"深浅模式"},
    {L"desktop_icons", L"桌面图标"},
};

void DrawMacSwitch(ID2D1RenderTarget* rt, D2D1_RECT_F r, bool on, bool disabled, ID2D1Brush* onBr, ID2D1Brush* offBr,
                   ID2D1Brush* knobBr) {
    const float h = r.bottom - r.top;
    const float rad = h * 0.5f;
    const float prevOpacity = 1.0f;
    (void)prevOpacity;
    rt->FillRoundedRectangle(D2D1::RoundedRect(r, rad, rad), on ? onBr : offBr);
    const float pad = 2.5f;
    const float kr = rad - pad;
    const float kx = on ? (r.right - pad - kr) : (r.left + pad + kr);
    const float ky = (r.top + r.bottom) * 0.5f;
    if (disabled) {
        winrt::com_ptr<ID2D1SolidColorBrush> dimKnob;
        rt->CreateSolidColorBrush(D2D1::ColorF(0.85f, 0.87f, 0.90f, 0.65f), dimKnob.put());
        rt->FillEllipse(D2D1::Ellipse({kx, ky}, kr, kr), dimKnob.get());
    } else {
        rt->FillEllipse(D2D1::Ellipse({kx, ky}, kr, kr), knobBr);
    }
}

void DrawMacSlider(ID2D1RenderTarget* rt, D2D1_RECT_F r, float frac, bool disabled, ID2D1Brush* trackBr,
                   ID2D1Brush* fillBr, ID2D1Brush* disabledFillBr, ID2D1Brush* borderBr, ID2D1Brush* knobBr,
                   ID2D1Brush* shadowBr) {
    const float h = r.bottom - r.top;
    const float rad = h * 0.5f;
    const float clamped = std::clamp(frac, 0.0f, 1.0f);
    const float knobR = rad + 1.5f;
    const float span = std::max(1.0f, (r.right - r.left) - knobR * 2.0f);
    const float kx = r.left + knobR + span * clamped;
    const float ky = (r.top + r.bottom) * 0.5f;

    const D2D1_RECT_F trackR{r.left, ky - 3.5f, r.right, ky + 3.5f};
    rt->FillRoundedRectangle(D2D1::RoundedRect(trackR, 3.5f, 3.5f), trackBr);

    const D2D1_RECT_F fillR{r.left, ky - 3.5f, std::min(r.right, kx), ky + 3.5f};
    rt->FillRoundedRectangle(D2D1::RoundedRect(fillR, 3.5f, 3.5f), disabled ? disabledFillBr : fillBr);

    rt->FillEllipse(D2D1::Ellipse({kx, ky + 1.2f}, knobR + 0.5f, knobR + 0.5f), shadowBr);
    rt->FillEllipse(D2D1::Ellipse({kx, ky}, knobR, knobR), knobBr);
    rt->DrawEllipse(D2D1::Ellipse({kx, ky}, knobR, knobR), borderBr, 1.0f);
}

void DrawNavIcon(ID2D1RenderTarget* rt, int tabIdx, float cx, float cy, ID2D1Brush* br) {
    if (tabIdx == 0) {
        // Dock pill + squares icon
        rt->DrawRoundedRectangle(D2D1::RoundedRect({cx - 7.5f, cy - 6.0f, cx + 7.5f, cy + 6.0f}, 3.0f, 3.0f), br, 1.4f);
        rt->FillRoundedRectangle(D2D1::RoundedRect({cx - 5.2f, cy + 1.2f, cx + 5.2f, cy + 3.8f}, 1.3f, 1.3f), br);
    } else if (tabIdx == 1) {
        // Layered glass & transparency diamond/squares icon
        rt->DrawRoundedRectangle(D2D1::RoundedRect({cx - 6.8f, cy - 6.2f, cx + 2.2f, cy + 2.8f}, 2.2f, 2.2f), br, 1.4f);
        rt->FillRoundedRectangle(D2D1::RoundedRect({cx - 2.2f, cy - 2.8f, cx + 6.8f, cy + 6.2f}, 2.2f, 2.2f), br);
    } else if (tabIdx == 2) {
        // Dual horizontal Control Center toggle pills icon
        rt->DrawRoundedRectangle(D2D1::RoundedRect({cx - 7.5f, cy - 5.8f, cx + 7.5f, cy - 0.8f}, 2.5f, 2.5f), br, 1.3f);
        rt->FillEllipse(D2D1::Ellipse({cx + 4.4f, cy - 3.3f}, 1.7f, 1.7f), br);
        rt->DrawRoundedRectangle(D2D1::RoundedRect({cx - 7.5f, cy + 0.8f, cx + 7.5f, cy + 5.8f}, 2.5f, 2.5f), br, 1.3f);
        rt->FillEllipse(D2D1::Ellipse({cx - 4.4f, cy + 3.3f}, 1.7f, 1.7f), br);
    } else if (tabIdx == 3) {
        // TopBar & sliders icon
        rt->DrawRoundedRectangle(D2D1::RoundedRect({cx - 7.5f, cy - 6.0f, cx + 7.5f, cy + 6.0f}, 3.0f, 3.0f), br, 1.4f);
        rt->FillRectangle(D2D1::RectF(cx - 7.0f, cy - 5.5f, cx + 7.0f, cy - 2.3f), br);
    } else {
        // Info circle 'i' icon for About tab
        rt->DrawEllipse(D2D1::Ellipse({cx, cy}, 6.8f, 6.8f), br, 1.4f);
        rt->FillEllipse(D2D1::Ellipse({cx, cy - 2.9f}, 1.0f, 1.0f), br);
        rt->DrawLine({cx, cy - 0.6f}, {cx, cy + 3.4f}, br, 1.6f);
    }
}

winrt::com_ptr<ID2D1Bitmap> LoadEmbeddedPngBitmap(HINSTANCE hInst, UINT resId, IWICImagingFactory* wic,
                                                  ID2D1RenderTarget* rt, UINT targetPx = 0) {
    if (!hInst || !wic || !rt) return nullptr;
    HRSRC hrsrc = FindResourceW(hInst, MAKEINTRESOURCEW(resId), RT_RCDATA);
    if (!hrsrc) return nullptr;
    const DWORD size = SizeofResource(hInst, hrsrc);
    if (size == 0) return nullptr;
    HGLOBAL hMem = LoadResource(hInst, hrsrc);
    if (!hMem) return nullptr;
    void* data = LockResource(hMem);
    if (!data) return nullptr;

    winrt::com_ptr<IWICStream> stream;
    if (FAILED(wic->CreateStream(stream.put())) || !stream) return nullptr;
    if (FAILED(stream->InitializeFromMemory(static_cast<BYTE*>(data), size))) return nullptr;

    winrt::com_ptr<IWICBitmapDecoder> decoder;
    if (FAILED(wic->CreateDecoderFromStream(stream.get(), nullptr, WICDecodeMetadataCacheOnDemand, decoder.put())) ||
        !decoder) {
        return nullptr;
    }
    winrt::com_ptr<IWICBitmapFrameDecode> frame;
    if (FAILED(decoder->GetFrame(0, frame.put())) || !frame) return nullptr;

    winrt::com_ptr<IWICBitmapSource> src = frame;
    if (targetPx > 0) {
        winrt::com_ptr<IWICBitmapScaler> scaler;
        if (SUCCEEDED(wic->CreateBitmapScaler(scaler.put())) && scaler &&
            SUCCEEDED(scaler->Initialize(frame.get(), targetPx, targetPx, WICBitmapInterpolationModeFant))) {
            src = scaler;
        }
    }

    winrt::com_ptr<IWICFormatConverter> conv;
    if (FAILED(wic->CreateFormatConverter(conv.put())) || !conv) return nullptr;
    if (FAILED(conv->Initialize(src.get(), GUID_WICPixelFormat32bppPBGRA, WICBitmapDitherTypeNone, nullptr, 0.0,
                                WICBitmapPaletteTypeCustom))) {
        return nullptr;
    }

    winrt::com_ptr<ID2D1Bitmap> bmp;
    if (FAILED(rt->CreateBitmapFromWicBitmap(conv.get(), nullptr, bmp.put()))) return nullptr;
    return bmp;
}

}  // namespace

SettingsDialog::~SettingsDialog() {
    Close();
}

void SettingsDialog::Show(HINSTANCE hInst, HWND owner, GraphicsDevice& gfx, const DockConfig& current, Callbacks cb) {
    m_hInst = hInst;
    m_gfx = &gfx;
    m_cfg = current;
    m_cfg.Clamp();
    m_cfg.autoStart = GetAutoStartEnabled();
    m_cb = std::move(cb);

    if (m_hwnd && IsWindow(m_hwnd)) {
        ApplyFrameTheme();
        ShowWindow(m_hwnd, SW_SHOWNORMAL);
        SetForegroundWindow(m_hwnd);
        Invalidate();
        return;
    }

    WNDCLASSEXW wc{};
    wc.cbSize = sizeof(wc);
    wc.hInstance = hInst;
    wc.hCursor = LoadCursorW(nullptr, IDC_ARROW);
    wc.hIcon = static_cast<HICON>(LoadImageW(hInst, MAKEINTRESOURCEW(IDI_LITEDOCK_APP), IMAGE_ICON,
                                             GetSystemMetrics(SM_CXICON), GetSystemMetrics(SM_CYICON), 0));
    wc.hIconSm = static_cast<HICON>(LoadImageW(hInst, MAKEINTRESOURCEW(IDI_LITEDOCK_APP), IMAGE_ICON,
                                               GetSystemMetrics(SM_CXSMICON), GetSystemMetrics(SM_CYSMICON), 0));
    wc.lpfnWndProc = &SettingsDialog::WndProc;
    wc.lpszClassName = kSettingsClass;
    RegisterClassExW(&wc);

    const UINT dpi = GetDpiForSystem();
    m_dpiScale = std::max(1.0f, static_cast<float>(dpi) / 96.0f);

    RECT rc{0, 0, static_cast<LONG>(std::round(m_widthDip * m_dpiScale)),
            static_cast<LONG>(std::round(m_heightDip * m_dpiScale))};
    const DWORD style = WS_OVERLAPPED | WS_CAPTION | WS_SYSMENU | WS_MINIMIZEBOX;
    AdjustWindowRectExForDpi(&rc, style, FALSE, 0, dpi);
    const int winW = rc.right - rc.left;
    const int winH = rc.bottom - rc.top;

    RECT wa{};
    SystemParametersInfoW(SPI_GETWORKAREA, 0, &wa, 0);
    const int x = wa.left + (wa.right - wa.left - winW) / 2;
    const int y = wa.top + (wa.bottom - wa.top - winH) / 2;

    m_hoveredId = 0;
    m_hoveredArg = 0;
    m_draggingSlider = 0;

    m_hwnd = CreateWindowExW(
        0, kSettingsClass, L"LiteDock 偏好设置",
        style, x, y, winW, winH, owner, nullptr, hInst, this);

    if (m_hwnd) {
        ApplyFrameTheme();
        ShowWindow(m_hwnd, SW_SHOWNORMAL);
        UpdateWindow(m_hwnd);
    }
}

void SettingsDialog::Close() {
    ReleaseBitmaps();
    m_rt = nullptr;
    if (m_hwnd && IsWindow(m_hwnd)) {
        DestroyWindow(m_hwnd);
    }
    m_hwnd = nullptr;
}

void SettingsDialog::ReleaseBitmaps() {
    m_bmpAppIconSide = nullptr;
    m_bmpAppIconHero = nullptr;
    m_bmpQrWechat = nullptr;
    m_bmpQrAlipay = nullptr;
    m_bitmapDpiScale = 0.0f;
}

void SettingsDialog::EnsureAboutBitmaps() {
    if (!m_rt || !m_gfx || !m_gfx->WicFactory()) return;
    if (std::fabs(m_bitmapDpiScale - m_dpiScale) > 0.01f) {
        ReleaseBitmaps();
    }
    const UINT sidePx = std::max<UINT>(32, static_cast<UINT>(std::lround(38.0f * m_dpiScale)));
    const UINT heroPx = std::max<UINT>(48, static_cast<UINT>(std::lround(60.0f * m_dpiScale)));
    const UINT qrPx = std::max<UINT>(96, static_cast<UINT>(std::lround(110.0f * m_dpiScale)));

    if (!m_bmpAppIconSide) {
        m_bmpAppIconSide = LoadEmbeddedPngBitmap(m_hInst, IDR_PNG_APP_ICON, m_gfx->WicFactory(), m_rt.get(), sidePx);
    }
    if (!m_bmpAppIconHero) {
        m_bmpAppIconHero = LoadEmbeddedPngBitmap(m_hInst, IDR_PNG_APP_ICON, m_gfx->WicFactory(), m_rt.get(), heroPx);
    }
    if (!m_bmpQrWechat) {
        m_bmpQrWechat = LoadEmbeddedPngBitmap(m_hInst, IDR_PNG_QR_WECHAT, m_gfx->WicFactory(), m_rt.get(), qrPx);
    }
    if (!m_bmpQrAlipay) {
        m_bmpQrAlipay = LoadEmbeddedPngBitmap(m_hInst, IDR_PNG_QR_ALIPAY, m_gfx->WicFactory(), m_rt.get(), qrPx);
    }
    m_bitmapDpiScale = m_dpiScale;
}

void SettingsDialog::ApplyFrameTheme() {
    if (!m_hwnd) return;
    const bool dark = FrostedGlassPlate::ResolveDarkMode(m_cfg.theme);
    const BOOL darkFlag = dark ? TRUE : FALSE;
    DwmSetWindowAttribute(m_hwnd, DWMWA_USE_IMMERSIVE_DARK_MODE, &darkFlag, sizeof(darkFlag));

    const DWORD cornerPref = 2;  // DWMWCP_ROUND
    DwmSetWindowAttribute(m_hwnd, DWMWA_WINDOW_CORNER_PREFERENCE, &cornerPref, sizeof(cornerPref));

    const COLORREF capColor = dark ? RGB(24, 26, 33) : RGB(241, 243, 247);
    DwmSetWindowAttribute(m_hwnd, DWMWA_CAPTION_COLOR, &capColor, sizeof(capColor));
}

void SettingsDialog::EnsureRenderTarget() {
    if (m_rt || !m_hwnd || !m_gfx || !m_gfx->D2DFactory()) return;
    RECT cr{};
    GetClientRect(m_hwnd, &cr);
    const UINT w = std::max<UINT>(1, cr.right - cr.left);
    const UINT h = std::max<UINT>(1, cr.bottom - cr.top);
    const UINT dpi = GetDpiForWindow(m_hwnd);
    m_dpiScale = std::max(1.0f, static_cast<float>(dpi) / 96.0f);

    const D2D1_RENDER_TARGET_PROPERTIES rtProps = D2D1::RenderTargetProperties(
        D2D1_RENDER_TARGET_TYPE_DEFAULT, D2D1::PixelFormat(DXGI_FORMAT_UNKNOWN, D2D1_ALPHA_MODE_PREMULTIPLIED),
        static_cast<float>(dpi), static_cast<float>(dpi));
    const D2D1_HWND_RENDER_TARGET_PROPERTIES hwndProps =
        D2D1::HwndRenderTargetProperties(m_hwnd, D2D1::SizeU(w, h), D2D1_PRESENT_OPTIONS_NONE);
    m_gfx->D2DFactory()->CreateHwndRenderTarget(rtProps, hwndProps, m_rt.put());
}

void SettingsDialog::Invalidate() const noexcept {
    if (m_hwnd && IsWindow(m_hwnd)) {
        InvalidateRect(m_hwnd, nullptr, FALSE);
    }
}

const SettingsDialog::ControlRegion* SettingsDialog::HitTestRegion(float dipX, float dipY) const noexcept {
    for (const auto& r : m_regions) {
        if (dipX >= r.rect.left && dipX <= r.rect.right && dipY >= r.rect.top && dipY <= r.rect.bottom) {
            return &r;
        }
    }
    return nullptr;
}

void SettingsDialog::NotifyChanged() {
    m_cfg.Clamp();
    ApplyFrameTheme();
    Invalidate();
    if (m_cb.onChanged) m_cb.onChanged(m_cfg);
}

void SettingsDialog::HandleSliderDrag(float dipX) {
    if (m_draggingSlider < 1 || m_draggingSlider > 4) return;
    const D2D1_RECT_F& r = m_sliderRects[m_draggingSlider];
    const float w = std::max(1.0f, r.right - r.left);
    const float frac = std::clamp((dipX - r.left) / w, 0.0f, 1.0f);

    if (m_draggingSlider == kRegSliderIcon) {
        m_cfg.iconSize = std::round(32.0f + frac * 40.0f);
    } else if (m_draggingSlider == kRegSliderScale) {
        m_cfg.magnifyScale = std::round((1.0f + frac * 1.0f) * 20.0f) / 20.0f;
    } else if (m_draggingSlider == kRegSliderOpacity) {
        m_cfg.glassOpacity = std::round(frac * 85.0f) / 100.0f;
    } else if (m_draggingSlider == kRegSliderAllAppsAlpha) {
        m_cfg.allAppsTransparency = std::round(frac * 100.0f) / 100.0f;
    }
    NotifyChanged();
}

void SettingsDialog::HandleRegionClick(const ControlRegion& reg, float dipX) {
    switch (reg.id) {
        case kRegTab:
            if (m_activeTab != reg.arg) {
                m_activeTab = reg.arg;
                Invalidate();
            }
            break;

        case kRegSliderIcon:
        case kRegSliderOpacity:
        case kRegSliderAllAppsAlpha:
            m_draggingSlider = reg.id;
            HandleSliderDrag(dipX);
            break;

        case kRegSliderScale:
            if (m_cfg.magnifyEnabled) {
                m_draggingSlider = reg.id;
                HandleSliderDrag(dipX);
            }
            break;

        case kRegChkMagnify:
            m_cfg.magnifyEnabled = !m_cfg.magnifyEnabled;
            NotifyChanged();
            break;

        case kRegChkMacIcons:
            m_cfg.useMacIcons = !m_cfg.useMacIcons;
            NotifyChanged();
            break;

        case kRegChkHideTaskbar:
            m_cfg.hideTaskbar = !m_cfg.hideTaskbar;
            NotifyChanged();
            break;

        case kRegChkHideDockOnFs:
            m_cfg.hideDockOnFullscreen = !m_cfg.hideDockOnFullscreen;
            NotifyChanged();
            break;

        case kRegThemeSeg:
            if (reg.arg >= 0 && reg.arg <= 2) {
                m_cfg.theme = static_cast<GlassTheme>(reg.arg);
                NotifyChanged();
            }
            break;

        case kRegChkShowTopBar:
            m_cfg.showTopBar = !m_cfg.showTopBar;
            NotifyChanged();
            break;

        case kRegChkTopBarReserve:
            if (m_cfg.showTopBar) {
                m_cfg.topBarReserveSpace = !m_cfg.topBarReserveSpace;
                NotifyChanged();
            }
            break;

        case kRegChkShowLunar:
            if (m_cfg.showTopBar) {
                m_cfg.showLunarCalendar = !m_cfg.showLunarCalendar;
                NotifyChanged();
            }
            break;

        case kRegChkOriginalTrayIcons:
            if (m_cfg.showTopBar) {
                m_cfg.topBarOriginalTrayIcons = !m_cfg.topBarOriginalTrayIcons;
                NotifyChanged();
            }
            break;

        case kRegChkDnd:
            m_cfg.doNotDisturb = !m_cfg.doNotDisturb;
            NotifyChanged();
            break;

        case kRegChkAutoStart:
            m_cfg.autoStart = !m_cfg.autoStart;
            SetAutoStartEnabled(m_cfg.autoStart);
            NotifyChanged();
            break;

        case kRegBtnToggleTb:
            if (m_cb.onToggleTaskbar) m_cb.onToggleTaskbar();
            m_cfg.hideTaskbar = !m_cfg.hideTaskbar;
            Invalidate();
            break;

        case kRegBtnRestoreTray:
            m_cfg.hiddenTrayApps.clear();
            NotifyChanged();
            break;

        case kRegBtnReset:
            if (m_cb.onResetDefaults) m_cb.onResetDefaults();
            m_cfg = MakeDefaultConfig();
            m_cfg.autoStart = GetAutoStartEnabled();
            ApplyFrameTheme();
            Invalidate();
            break;

        case kRegBtnDone:
            Close();
            break;

        case kRegCcTileToggle:
            if (reg.arg >= 0 && reg.arg < static_cast<int>(std::size(kCcTileOptions))) {
                const std::wstring targetId = kCcTileOptions[reg.arg].id;
                auto& tiles = m_cfg.controlCenterTiles;
                auto it = std::find(tiles.begin(), tiles.end(), targetId);
                if (it != tiles.end()) {
                    tiles.erase(it);
                } else {
                    std::vector<std::wstring> ordered;
                    for (const auto& opt : kCcTileOptions) {
                        if (opt.id == targetId ||
                            std::find(tiles.begin(), tiles.end(), opt.id) != tiles.end()) {
                            ordered.emplace_back(opt.id);
                        }
                    }
                    tiles = std::move(ordered);
                }
                NotifyChanged();
            }
            break;

        case kRegChkCcBright:
            m_cfg.ccShowBrightness = !m_cfg.ccShowBrightness;
            NotifyChanged();
            break;

        case kRegChkCcVol:
            m_cfg.ccShowVolume = !m_cfg.ccShowVolume;
            NotifyChanged();
            break;
    }
}

void SettingsDialog::Render() {
    EnsureRenderTarget();
    if (!m_rt || !m_gfx || !m_gfx->DWriteFactory()) return;
    EnsureAboutBitmaps();

    m_regions.clear();
    const D2D1_SIZE_F sz = m_rt->GetSize();
    m_widthDip = std::max(540.0f, sz.width);
    m_heightDip = std::max(440.0f, sz.height);

    const bool dark = FrostedGlassPlate::ResolveDarkMode(m_cfg.theme);
    IDWriteFactory* dw = m_gfx->DWriteFactory();

    auto addReg = [&](int id, float l, float t, float r, float b, int arg = 0) {
        m_regions.push_back({id, D2D1::RectF(l, t, r, b), arg});
    };
    auto isHov = [&](int id, int arg = 0) {
        return id != 0 && m_hoveredId == id && m_hoveredArg == arg;
    };

    m_rt->BeginDraw();
    m_rt->SetTextAntialiasMode(D2D1_TEXT_ANTIALIAS_MODE_GRAYSCALE);

    winrt::com_ptr<ID2D1SolidColorBrush> sidebarBg, contentBg, cardBg, cardBorder, sepBr, textBr, subBr, dimBr,
        accentBr, accentSoftBr, navHoverBr, pillBg, pillHoverBr, switchOffBr, knobBr, sliderTrackBr, sliderShadowBr,
        whiteBr, segBg, segSelBg;

    m_rt->CreateSolidColorBrush(
        dark ? D2D1::ColorF(0.094f, 0.102f, 0.129f, 1.0f) : D2D1::ColorF(0.945f, 0.953f, 0.969f, 1.0f),
        sidebarBg.put());
    m_rt->CreateSolidColorBrush(
        dark ? D2D1::ColorF(0.118f, 0.125f, 0.157f, 1.0f) : D2D1::ColorF(0.976f, 0.980f, 0.992f, 1.0f),
        contentBg.put());
    m_rt->CreateSolidColorBrush(
        dark ? D2D1::ColorF(0.157f, 0.169f, 0.208f, 1.0f) : D2D1::ColorF(1.0f, 1.0f, 1.0f, 1.0f),
        cardBg.put());
    m_rt->CreateSolidColorBrush(
        dark ? D2D1::ColorF(1.0f, 1.0f, 1.0f, 0.085f) : D2D1::ColorF(0.0f, 0.0f, 0.0f, 0.08f),
        cardBorder.put());
    m_rt->CreateSolidColorBrush(
        dark ? D2D1::ColorF(1.0f, 1.0f, 1.0f, 0.07f) : D2D1::ColorF(0.0f, 0.0f, 0.0f, 0.065f),
        sepBr.put());
    m_rt->CreateSolidColorBrush(
        dark ? D2D1::ColorF(0.95f, 0.96f, 0.99f, 1.0f) : D2D1::ColorF(0.09f, 0.11f, 0.16f, 1.0f),
        textBr.put());
    m_rt->CreateSolidColorBrush(
        dark ? D2D1::ColorF(0.65f, 0.69f, 0.78f, 1.0f) : D2D1::ColorF(0.39f, 0.43f, 0.51f, 1.0f),
        subBr.put());
    m_rt->CreateSolidColorBrush(
        dark ? D2D1::ColorF(0.45f, 0.48f, 0.55f, 0.7f) : D2D1::ColorF(0.62f, 0.65f, 0.70f, 0.8f),
        dimBr.put());
    m_rt->CreateSolidColorBrush(D2D1::ColorF(0.04f, 0.52f, 1.0f, 1.0f), accentBr.put());
    m_rt->CreateSolidColorBrush(
        dark ? D2D1::ColorF(0.04f, 0.52f, 1.0f, 0.22f) : D2D1::ColorF(0.04f, 0.52f, 1.0f, 0.13f),
        accentSoftBr.put());
    m_rt->CreateSolidColorBrush(
        dark ? D2D1::ColorF(1.0f, 1.0f, 1.0f, 0.06f) : D2D1::ColorF(0.0f, 0.0f, 0.0f, 0.05f),
        navHoverBr.put());
    m_rt->CreateSolidColorBrush(
        dark ? D2D1::ColorF(1.0f, 1.0f, 1.0f, 0.08f) : D2D1::ColorF(0.0f, 0.0f, 0.0f, 0.055f),
        pillBg.put());
    m_rt->CreateSolidColorBrush(
        dark ? D2D1::ColorF(1.0f, 1.0f, 1.0f, 0.15f) : D2D1::ColorF(0.0f, 0.0f, 0.0f, 0.11f),
        pillHoverBr.put());
    m_rt->CreateSolidColorBrush(
        dark ? D2D1::ColorF(1.0f, 1.0f, 1.0f, 0.18f) : D2D1::ColorF(0.0f, 0.0f, 0.0f, 0.18f),
        switchOffBr.put());
    m_rt->CreateSolidColorBrush(D2D1::ColorF(1.0f, 1.0f, 1.0f, 0.99f), knobBr.put());
    m_rt->CreateSolidColorBrush(
        dark ? D2D1::ColorF(1.0f, 1.0f, 1.0f, 0.14f) : D2D1::ColorF(0.0f, 0.0f, 0.0f, 0.12f),
        sliderTrackBr.put());
    m_rt->CreateSolidColorBrush(D2D1::ColorF(0.0f, 0.0f, 0.0f, 0.24f), sliderShadowBr.put());
    m_rt->CreateSolidColorBrush(D2D1::ColorF(1.0f, 1.0f, 1.0f, 1.0f), whiteBr.put());
    m_rt->CreateSolidColorBrush(
        dark ? D2D1::ColorF(0.08f, 0.09f, 0.11f, 0.9f) : D2D1::ColorF(0.925f, 0.935f, 0.955f, 1.0f),
        segBg.put());
    m_rt->CreateSolidColorBrush(
        dark ? D2D1::ColorF(0.24f, 0.26f, 0.31f, 1.0f) : D2D1::ColorF(1.0f, 1.0f, 1.0f, 1.0f),
        segSelBg.put());

    winrt::com_ptr<IDWriteTextFormat> fmtPageTitle, fmtSecTitle, fmtBody, fmtSmall, fmtBadge;
    dw->CreateTextFormat(L"Microsoft YaHei UI", nullptr, DWRITE_FONT_WEIGHT_BOLD, DWRITE_FONT_STYLE_NORMAL,
                         DWRITE_FONT_STRETCH_NORMAL, 20.0f, L"zh-CN", fmtPageTitle.put());
    dw->CreateTextFormat(L"Microsoft YaHei UI", nullptr, DWRITE_FONT_WEIGHT_SEMI_BOLD, DWRITE_FONT_STYLE_NORMAL,
                         DWRITE_FONT_STRETCH_NORMAL, 12.5f, L"zh-CN", fmtSecTitle.put());
    dw->CreateTextFormat(L"Microsoft YaHei UI", nullptr, DWRITE_FONT_WEIGHT_MEDIUM, DWRITE_FONT_STYLE_NORMAL,
                         DWRITE_FONT_STRETCH_NORMAL, 13.5f, L"zh-CN", fmtBody.put());
    dw->CreateTextFormat(L"Microsoft YaHei UI", nullptr, DWRITE_FONT_WEIGHT_NORMAL, DWRITE_FONT_STYLE_NORMAL,
                         DWRITE_FONT_STRETCH_NORMAL, 11.8f, L"zh-CN", fmtSmall.put());
    dw->CreateTextFormat(L"Microsoft YaHei UI", nullptr, DWRITE_FONT_WEIGHT_SEMI_BOLD, DWRITE_FONT_STYLE_NORMAL,
                         DWRITE_FONT_STRETCH_NORMAL, 12.2f, L"zh-CN", fmtBadge.put());

    auto prep = [](IDWriteTextFormat* f, DWRITE_TEXT_ALIGNMENT ha) {
        if (!f) return;
        f->SetTextAlignment(ha);
        f->SetParagraphAlignment(DWRITE_PARAGRAPH_ALIGNMENT_CENTER);
        f->SetWordWrapping(DWRITE_WORD_WRAPPING_NO_WRAP);
    };
    prep(fmtPageTitle.get(), DWRITE_TEXT_ALIGNMENT_LEADING);
    prep(fmtSecTitle.get(), DWRITE_TEXT_ALIGNMENT_LEADING);
    prep(fmtBody.get(), DWRITE_TEXT_ALIGNMENT_LEADING);
    prep(fmtSmall.get(), DWRITE_TEXT_ALIGNMENT_LEADING);
    prep(fmtBadge.get(), DWRITE_TEXT_ALIGNMENT_CENTER);

    constexpr float kSideW = 176.0f;
    constexpr float kFooterH = 56.0f;

    auto drawStr = [&](const wchar_t* s, IDWriteTextFormat* tf, D2D1_RECT_F r, ID2D1Brush* br) {
        if (!s || !tf || !br) return;
        m_rt->DrawText(s, static_cast<UINT32>(wcslen(s)), tf, r, br);
    };

    // Backgrounds & vertical divider
    m_rt->FillRectangle(D2D1::RectF(0.0f, 0.0f, kSideW, m_heightDip), sidebarBg.get());
    m_rt->FillRectangle(D2D1::RectF(kSideW, 0.0f, m_widthDip, m_heightDip), contentBg.get());
    m_rt->DrawLine({kSideW, 0.0f}, {kSideW, m_heightDip}, sepBr.get(), 1.0f);

    // Brand badge on left sidebar
    if (m_bmpAppIconSide) {
        m_rt->DrawBitmap(m_bmpAppIconSide.get(), D2D1::RectF(16.0f, 18.0f, 54.0f, 56.0f), 1.0f,
                         D2D1_BITMAP_INTERPOLATION_MODE_LINEAR);
    } else {
        m_rt->FillRoundedRectangle(D2D1::RoundedRect({18.0f, 20.0f, 52.0f, 54.0f}, 9.0f, 9.0f), accentBr.get());
        drawStr(L"LD", fmtBody.get(), D2D1::RectF(23.0f, 20.0f, 52.0f, 54.0f), whiteBr.get());
    }
    drawStr(L"LiteDock", fmtBody.get(), D2D1::RectF(62.0f, 19.0f, kSideW - 10.0f, 38.0f), textBr.get());
    drawStr(L"偏好设置", fmtSmall.get(), D2D1::RectF(62.0f, 37.0f, kSideW - 10.0f, 54.0f), subBr.get());

    const wchar_t* tabLabels[5] = {L"程序坞", L"外观与透明", L"控制中心", L"顶部栏与系统", L"关于"};
    for (int t = 0; t < 5; ++t) {
        const float ty = 78.0f + static_cast<float>(t) * 42.0f;
        const D2D1_RECT_F tr{12.0f, ty, kSideW - 12.0f, ty + 36.0f};
        addReg(kRegTab, tr.left, tr.top, tr.right, tr.bottom, t);
        const bool sel = (m_activeTab == t);
        if (sel) {
            m_rt->FillRoundedRectangle(D2D1::RoundedRect(tr, 9.0f, 9.0f), accentSoftBr.get());
        } else if (isHov(kRegTab, t)) {
            m_rt->FillRoundedRectangle(D2D1::RoundedRect(tr, 9.0f, 9.0f), navHoverBr.get());
        }
        DrawNavIcon(m_rt.get(), t, 28.0f, ty + 18.0f, sel ? accentBr.get() : subBr.get());
        drawStr(tabLabels[t], fmtBody.get(), D2D1::RectF(44.0f, ty, tr.right - 8.0f, ty + 36.0f), textBr.get());
    }

    drawStr(L"Alt+Space 全部应用", fmtSmall.get(),
            D2D1::RectF(14.0f, m_heightDip - 48.0f, kSideW - 8.0f, m_heightDip - 30.0f), dimBr.get());
    drawStr(L"Ctrl+Alt+, 偏好设置", fmtSmall.get(),
            D2D1::RectF(14.0f, m_heightDip - 30.0f, kSideW - 8.0f, m_heightDip - 12.0f), dimBr.get());

    // Main content helpers
    const float cx0 = kSideW + 24.0f;
    const float cx1 = m_widthDip - 24.0f;
    const float cardW = cx1 - cx0;

    auto drawCardBox = [&](float top, float height) {
        const D2D1_ROUNDED_RECT rr = D2D1::RoundedRect({cx0, top, cx1, top + height}, 12.0f, 12.0f);
        m_rt->FillRoundedRectangle(rr, cardBg.get());
        m_rt->DrawRoundedRectangle(rr, cardBorder.get(), 1.0f);
    };

    auto drawToggleRow = [&](float y, const wchar_t* title, bool on, bool disabled, int regId, bool sepBelow) {
        addReg(regId, cx0 + 16.0f, y, cx1 - 16.0f, y + 44.0f);
        drawStr(title, fmtBody.get(), D2D1::RectF(cx0 + 18.0f, y, cx1 - 80.0f, y + 44.0f),
                disabled ? dimBr.get() : textBr.get());
        const D2D1_RECT_F swR{cx1 - 60.0f, y + 10.0f, cx1 - 18.0f, y + 34.0f};
        DrawMacSwitch(m_rt.get(), swR, on, disabled, accentBr.get(), switchOffBr.get(), knobBr.get());
        if (sepBelow) {
            m_rt->DrawLine({cx0 + 18.0f, y + 44.0f}, {cx1 - 18.0f, y + 44.0f}, sepBr.get(), 1.0f);
        }
    };

    auto drawSliderBlock = [&](float y, const wchar_t* title, const std::wstring& valText, const wchar_t* hint,
                               float frac, bool disabled, int sliderId, bool sepBelow) {
        drawStr(title, fmtBody.get(), D2D1::RectF(cx0 + 18.0f, y + 8.0f, cx1 - 104.0f, y + 30.0f),
                disabled ? dimBr.get() : textBr.get());

        const D2D1_RECT_F badgeR{cx1 - 92.0f, y + 8.0f, cx1 - 18.0f, y + 30.0f};
        m_rt->FillRoundedRectangle(D2D1::RoundedRect(badgeR, 6.0f, 6.0f), pillBg.get());
        m_rt->DrawText(valText.c_str(), static_cast<UINT32>(valText.size()), fmtBadge.get(), badgeR,
                       disabled ? dimBr.get() : textBr.get());

        const D2D1_RECT_F sr{cx0 + 18.0f, y + 34.0f, cx1 - 18.0f, y + 54.0f};
        m_sliderRects[sliderId] = sr;
        addReg(sliderId, sr.left - 4.0f, sr.top - 4.0f, sr.right + 4.0f, sr.bottom + 4.0f);
        DrawMacSlider(m_rt.get(), sr, frac, disabled, sliderTrackBr.get(), accentBr.get(), switchOffBr.get(),
                      cardBorder.get(), knobBr.get(), sliderShadowBr.get());

        if (hint && hint[0] != L'\0') {
            drawStr(hint, fmtSmall.get(), D2D1::RectF(cx0 + 18.0f, y + 58.0f, cx1 - 18.0f, y + 76.0f), subBr.get());
        }
        if (sepBelow) {
            const float sepY = y + (hint ? 82.0f : 62.0f);
            m_rt->DrawLine({cx0 + 18.0f, sepY}, {cx1 - 18.0f, sepY}, sepBr.get(), 1.0f);
        }
    };

    if (m_activeTab == 0) {
        drawStr(L"程序坞", fmtPageTitle.get(), D2D1::RectF(cx0, 18.0f, cx1, 46.0f), textBr.get());
        drawStr(L"调整 Dock 图标尺寸、鱼眼放大动效与桌面交互方式", fmtSmall.get(),
                D2D1::RectF(cx0, 48.0f, cx1, 66.0f), subBr.get());

        drawStr(L"尺寸与动效", fmtSecTitle.get(), D2D1::RectF(cx0 + 4.0f, 80.0f, cx1, 98.0f), subBr.get());
        drawCardBox(102.0f, 174.0f);

        wchar_t iconBuf[32]{};
        swprintf_s(iconBuf, L"%d px", static_cast<int>(std::round(m_cfg.iconSize)));
        drawSliderBlock(104.0f, L"图标大小", iconBuf, nullptr, (m_cfg.iconSize - 32.0f) / 40.0f, false,
                        kRegSliderIcon, true);

        drawToggleRow(166.0f, L"启用鼠标鱼眼放大", m_cfg.magnifyEnabled, false, kRegChkMagnify, true);

        wchar_t scaleBuf[32]{};
        swprintf_s(scaleBuf, L"%.2fx", m_cfg.magnifyScale);
        drawSliderBlock(210.0f, L"放大倍率", scaleBuf, nullptr, (m_cfg.magnifyScale - 1.0f) / 1.0f,
                        !m_cfg.magnifyEnabled, kRegSliderScale, false);

        drawStr(L"图标风格与行为", fmtSecTitle.get(), D2D1::RectF(cx0 + 4.0f, 294.0f, cx1, 312.0f), subBr.get());
        drawCardBox(316.0f, 146.0f);
        drawToggleRow(316.0f, L"使用 macOS 风格超椭圆图标", m_cfg.useMacIcons, false, kRegChkMacIcons, true);
        drawToggleRow(360.0f, L"启动时自动隐藏 Windows 原生任务栏", m_cfg.hideTaskbar, false, kRegChkHideTaskbar,
                      true);
        addReg(kRegChkHideDockOnFs, cx0 + 16.0f, 404.0f, cx1 - 16.0f, 462.0f);
        drawStr(L"全屏/最大化应用时自动隐藏程序坞", fmtBody.get(),
                D2D1::RectF(cx0 + 18.0f, 408.0f, cx1 - 80.0f, 432.0f), textBr.get());
        drawStr(L"隐藏后将鼠标移至屏幕底部 Dock 区域可自动滑出", fmtSmall.get(),
                D2D1::RectF(cx0 + 18.0f, 432.0f, cx1 - 80.0f, 454.0f), subBr.get());
        DrawMacSwitch(m_rt.get(), D2D1::RectF(cx1 - 60.0f, 421.0f, cx1 - 18.0f, 445.0f),
                      m_cfg.hideDockOnFullscreen, false, accentBr.get(), switchOffBr.get(), knobBr.get());
    } else if (m_activeTab == 1) {
        drawStr(L"外观与透明", fmtPageTitle.get(), D2D1::RectF(cx0, 18.0f, cx1, 46.0f), textBr.get());
        drawStr(L"调整外观主题、玻璃浓度与全部应用背景透明度", fmtSmall.get(),
                D2D1::RectF(cx0, 48.0f, cx1, 66.0f), subBr.get());

        // Card 1: Theme Segmented Control
        drawStr(L"主题外观", fmtSecTitle.get(), D2D1::RectF(cx0 + 4.0f, 80.0f, cx1, 98.0f), subBr.get());
        drawCardBox(102.0f, 54.0f);
        drawStr(L"色彩主题", fmtBody.get(), D2D1::RectF(cx0 + 18.0f, 102.0f, cx0 + 150.0f, 156.0f), textBr.get());

        const float segW = 246.0f;
        const D2D1_RECT_F segBox{cx1 - 16.0f - segW, 113.0f, cx1 - 16.0f, 145.0f};
        m_rt->FillRoundedRectangle(D2D1::RoundedRect(segBox, 8.0f, 8.0f), segBg.get());
        const wchar_t* segLbls[3] = {L"跟随系统", L"深色", L"浅色"};
        const float eachW = (segW - 6.0f) / 3.0f;
        for (int i = 0; i < 3; ++i) {
            const float sx = segBox.left + 3.0f + static_cast<float>(i) * eachW;
            const D2D1_RECT_F sr{sx, segBox.top + 3.0f, sx + eachW, segBox.bottom - 3.0f};
            addReg(kRegThemeSeg, sr.left, sr.top, sr.right, sr.bottom, i);
            const bool sel = (static_cast<int>(m_cfg.theme) == i);
            if (sel) {
                m_rt->FillRoundedRectangle(D2D1::RoundedRect(sr, 6.0f, 6.0f), segSelBg.get());
            } else if (isHov(kRegThemeSeg, i)) {
                m_rt->FillRoundedRectangle(D2D1::RoundedRect(sr, 6.0f, 6.0f), navHoverBr.get());
            }
            drawStr(segLbls[i], fmtBadge.get(), sr, textBr.get());
        }

        // Card 2: Dock & TopBar Liquid Glass Density
        drawStr(L"程序坞与顶部栏", fmtSecTitle.get(), D2D1::RectF(cx0 + 4.0f, 172.0f, cx1, 190.0f),
                subBr.get());
        drawCardBox(194.0f, 84.0f);
        const int glassPct = static_cast<int>(std::round(m_cfg.glassOpacity * 100.0f));
        const std::wstring opStr = (glassPct == 0) ? L"0% 全透" : (std::to_wstring(glassPct) + L"%");
        drawSliderBlock(196.0f, L"玻璃浓度", opStr,
                        L"调节程序坞与顶部栏的玻璃磨砂浓度（0% 为纯透）",
                        m_cfg.glassOpacity / 0.85f, false, kRegSliderOpacity, false);

        // Card 3: AllApps Background Transparency
        drawStr(L"全部应用界面", fmtSecTitle.get(), D2D1::RectF(cx0 + 4.0f, 294.0f, cx1, 312.0f),
                subBr.get());
        drawCardBox(316.0f, 84.0f);
        const int alphaPct = static_cast<int>(std::round(m_cfg.allAppsTransparency * 100.0f));
        const std::wstring aaStr =
            (alphaPct == 0) ? L"0% 不透" : (alphaPct == 100 ? L"100% 全透" : (std::to_wstring(alphaPct) + L"%"));
        drawSliderBlock(318.0f, L"背景透明度", aaStr,
                        L"调节全部应用界面的背景透明程度",
                        m_cfg.allAppsTransparency, false, kRegSliderAllAppsAlpha, false);
    } else if (m_activeTab == 2) {
        drawStr(L"控制中心", fmtPageTitle.get(), D2D1::RectF(cx0, 18.0f, cx1, 46.0f), textBr.get());
        drawStr(L"自由选择显示在顶部控制中心内的快捷开关与调节滑块", fmtSmall.get(),
                D2D1::RectF(cx0, 48.0f, cx1, 66.0f), subBr.get());

        drawStr(L"快捷开关磁贴", fmtSecTitle.get(), D2D1::RectF(cx0 + 4.0f, 76.0f, cx1, 94.0f), subBr.get());
        constexpr float kRowH = 38.0f;
        constexpr int kTileRows = (static_cast<int>(std::size(kCcTileOptions)) + 1) / 2;
        drawCardBox(98.0f, static_cast<float>(kTileRows) * kRowH);
        const float halfW = cardW * 0.5f;
        const float midX = cx0 + halfW;
        m_rt->DrawLine({midX, 108.0f}, {midX, 98.0f + static_cast<float>(kTileRows) * kRowH - 10.0f},
                       sepBr.get(), 1.0f);

        for (int i = 0; i < static_cast<int>(std::size(kCcTileOptions)); ++i) {
            const int r = i / 2;
            const int c = i % 2;
            const float x0 = cx0 + static_cast<float>(c) * halfW;
            const float x1 = x0 + halfW;
            const float y = 98.0f + static_cast<float>(r) * kRowH;
            addReg(kRegCcTileToggle, x0 + 6.0f, y, x1 - 6.0f, y + kRowH, i);
            drawStr(kCcTileOptions[i].label, fmtBody.get(),
                    D2D1::RectF(x0 + 16.0f, y, x1 - 58.0f, y + kRowH), textBr.get());
            const bool on = std::find(m_cfg.controlCenterTiles.begin(), m_cfg.controlCenterTiles.end(),
                                      kCcTileOptions[i].id) != m_cfg.controlCenterTiles.end();
            DrawMacSwitch(m_rt.get(), D2D1::RectF(x1 - 52.0f, y + 9.0f, x1 - 16.0f, y + 29.0f),
                          on, false, accentBr.get(), switchOffBr.get(), knobBr.get());
            if (c == 0 && r + 1 < kTileRows) {
                m_rt->DrawLine({cx0 + 16.0f, y + kRowH}, {cx1 - 16.0f, y + kRowH}, sepBr.get(), 1.0f);
            }
        }

        const float sec2Y = 98.0f + static_cast<float>(kTileRows) * kRowH + 14.0f;
        drawStr(L"滑块模块", fmtSecTitle.get(), D2D1::RectF(cx0 + 4.0f, sec2Y, cx1, sec2Y + 18.0f), subBr.get());
        const float card2Y = sec2Y + 22.0f;
        drawCardBox(card2Y, 88.0f);
        drawToggleRow(card2Y, L"显示显示器亮度滑块", m_cfg.ccShowBrightness, false, kRegChkCcBright, true);
        drawToggleRow(card2Y + 44.0f, L"显示系统声音滑块", m_cfg.ccShowVolume, false, kRegChkCcVol, false);
    } else if (m_activeTab == 3) {
        drawStr(L"顶部栏与系统", fmtPageTitle.get(), D2D1::RectF(cx0, 18.0f, cx1, 46.0f), textBr.get());
        drawStr(L"管理顶部状态栏布局、通知勿扰模式及 Windows 集成", fmtSmall.get(),
                D2D1::RectF(cx0, 48.0f, cx1, 66.0f), subBr.get());

        drawStr(L"顶部栏与通知", fmtSecTitle.get(), D2D1::RectF(cx0 + 4.0f, 78.0f, cx1, 96.0f), subBr.get());
        drawCardBox(100.0f, 220.0f);
        drawToggleRow(100.0f, L"显示 macOS 风格顶部状态栏", m_cfg.showTopBar, false, kRegChkShowTopBar, true);
        drawToggleRow(144.0f, L"顶部栏预留桌面工作区（防遮挡标题栏）", m_cfg.topBarReserveSpace, !m_cfg.showTopBar,
                      kRegChkTopBarReserve, true);
        drawToggleRow(188.0f, L"托盘显示应用原始图标（关闭则统一为单色）", m_cfg.topBarOriginalTrayIcons,
                      !m_cfg.showTopBar, kRegChkOriginalTrayIcons, true);
        drawToggleRow(232.0f, L"日历显示农历（含传统节日与干支纪年）", m_cfg.showLunarCalendar, !m_cfg.showTopBar,
                      kRegChkShowLunar, true);
        drawToggleRow(276.0f, L"通知勿扰模式（关闭右上角新通知弹窗）", m_cfg.doNotDisturb, false, kRegChkDnd, false);

        drawStr(L"系统与维护", fmtSecTitle.get(), D2D1::RectF(cx0 + 4.0f, 332.0f, cx1, 350.0f), subBr.get());
        drawCardBox(354.0f, 102.0f);
        drawToggleRow(354.0f, L"开机自动启动 LiteDock", m_cfg.autoStart, false, kRegChkAutoStart, true);

        const bool hasHiddenTray = !m_cfg.hiddenTrayApps.empty();
        const float actY = 406.0f;
        const float btnW1 = hasHiddenTray ? (cardW - 44.0f) * 0.5f : 184.0f;
        const D2D1_RECT_F tbBtnR{cx0 + 18.0f, actY, cx0 + 18.0f + btnW1, actY + 34.0f};
        addReg(kRegBtnToggleTb, tbBtnR.left, tbBtnR.top, tbBtnR.right, tbBtnR.bottom);
        m_rt->FillRoundedRectangle(D2D1::RoundedRect(tbBtnR, 8.0f, 8.0f),
                                   isHov(kRegBtnToggleTb) ? pillHoverBr.get() : pillBg.get());
        drawStr(L"切换显示 Windows 任务栏", fmtBadge.get(), tbBtnR, textBr.get());

        if (hasHiddenTray) {
            const D2D1_RECT_F trBtnR{tbBtnR.right + 10.0f, actY, cx1 - 18.0f, actY + 34.0f};
            addReg(kRegBtnRestoreTray, trBtnR.left, trBtnR.top, trBtnR.right, trBtnR.bottom);
            m_rt->FillRoundedRectangle(D2D1::RoundedRect(trBtnR, 8.0f, 8.0f),
                                       isHov(kRegBtnRestoreTray) ? pillHoverBr.get() : pillBg.get());
            // No count here: hiddenTrayApps also keeps keys of apps that are not running, so its size is
            // not the number of icons currently hidden. The tray menu shows the live number.
            const std::wstring lbl = L"恢复已隐藏托盘图标";
            m_rt->DrawText(lbl.c_str(), static_cast<UINT32>(lbl.size()), fmtBadge.get(), trBtnR, textBr.get());
        }
    } else {
        // Tab 4: 关于
        drawCardBox(16.0f, 104.0f);
        if (m_bmpAppIconHero) {
            m_rt->DrawBitmap(m_bmpAppIconHero.get(), D2D1::RectF(cx0 + 18.0f, 38.0f, cx0 + 78.0f, 98.0f), 1.0f,
                             D2D1_BITMAP_INTERPOLATION_MODE_LINEAR);
        } else {
            m_rt->FillRoundedRectangle(D2D1::RoundedRect({cx0 + 18.0f, 38.0f, cx0 + 78.0f, 98.0f}, 14.0f, 14.0f),
                                       accentBr.get());
            drawStr(L"LD", fmtPageTitle.get(), D2D1::RectF(cx0 + 30.0f, 38.0f, cx0 + 78.0f, 98.0f), whiteBr.get());
        }
        drawStr(L"LiteDock", fmtPageTitle.get(), D2D1::RectF(cx0 + 92.0f, 22.0f, cx0 + 188.0f, 48.0f), textBr.get());
        const D2D1_RECT_F verR{cx0 + 190.0f, 26.0f, cx0 + 248.0f, 46.0f};
        m_rt->FillRoundedRectangle(D2D1::RoundedRect(verR, 7.0f, 7.0f), accentSoftBr.get());
        drawStr(L"v1.0.0", fmtBadge.get(), verR, accentBr.get());

        drawStr(L"作者：CosmicMap", fmtSecTitle.get(), D2D1::RectF(cx0 + 92.0f, 50.0f, cx1 - 16.0f, 68.0f),
                textBr.get());

        winrt::com_ptr<IDWriteTextFormat> fmtAboutWrap, fmtFeatureTitle, fmtFeatureDesc, fmtHintRight;
        dw->CreateTextFormat(L"Microsoft YaHei UI", nullptr, DWRITE_FONT_WEIGHT_NORMAL, DWRITE_FONT_STYLE_NORMAL,
                             DWRITE_FONT_STRETCH_NORMAL, 11.5f, L"zh-CN", fmtAboutWrap.put());
        if (fmtAboutWrap) {
            fmtAboutWrap->SetTextAlignment(DWRITE_TEXT_ALIGNMENT_LEADING);
            fmtAboutWrap->SetParagraphAlignment(DWRITE_PARAGRAPH_ALIGNMENT_NEAR);
            fmtAboutWrap->SetWordWrapping(DWRITE_WORD_WRAPPING_WRAP);
            const wchar_t* intro = L"专为 Windows 10/11 打造的轻量原生 macOS 风格玻璃程序坞与顶部状态栏";
            m_rt->DrawText(intro, static_cast<UINT32>(wcslen(intro)), fmtAboutWrap.get(),
                           D2D1::RectF(cx0 + 92.0f, 71.0f, cx1 - 16.0f, 114.0f), subBr.get(),
                           D2D1_DRAW_TEXT_OPTIONS_CLIP);
        }

        // Advantages Card
        drawCardBox(130.0f, 140.0f);
        drawStr(L"软件特色与核心优势", fmtSecTitle.get(), D2D1::RectF(cx0 + 18.0f, 137.0f, cx1 - 18.0f, 155.0f),
                subBr.get());

        struct AdvItem {
            const wchar_t* title;
            const wchar_t* desc;
        };
        static constexpr AdvItem kAdvantages[6] = {
            {L"原生单文件零依赖", L"C++20 静态编译，极低内存占用"},
            {L"硬件加速磨砂动效", L"GPU 硬件加速，鱼眼弹簧丝滑跟手"},
            {L"一体化顶部状态栏", L"托盘图标统一、控制中心与农历"},
            {L"智能应用启动台", L"文件夹归组、字母索引与即时搜索"},
            {L"高度自由可定制", L"开关模块、主题与透明度自由搭配"},
            {L"安全友好可还原", L"自动守护原生任务栏，隐藏可还原"},
        };

        dw->CreateTextFormat(L"Microsoft YaHei UI", nullptr, DWRITE_FONT_WEIGHT_SEMI_BOLD, DWRITE_FONT_STYLE_NORMAL,
                             DWRITE_FONT_STRETCH_NORMAL, 12.2f, L"zh-CN", fmtFeatureTitle.put());
        dw->CreateTextFormat(L"Microsoft YaHei UI", nullptr, DWRITE_FONT_WEIGHT_NORMAL, DWRITE_FONT_STYLE_NORMAL,
                             DWRITE_FONT_STRETCH_NORMAL, 10.6f, L"zh-CN", fmtFeatureDesc.put());
        dw->CreateTextFormat(L"Microsoft YaHei UI", nullptr, DWRITE_FONT_WEIGHT_NORMAL, DWRITE_FONT_STYLE_NORMAL,
                             DWRITE_FONT_STRETCH_NORMAL, 11.2f, L"zh-CN", fmtHintRight.put());
        prep(fmtFeatureTitle.get(), DWRITE_TEXT_ALIGNMENT_LEADING);
        prep(fmtFeatureDesc.get(), DWRITE_TEXT_ALIGNMENT_LEADING);
        prep(fmtHintRight.get(), DWRITE_TEXT_ALIGNMENT_TRAILING);

        for (int i = 0; i < 6; ++i) {
            const int row = i / 2;
            const int col = i % 2;
            const float fx = cx0 + 18.0f + static_cast<float>(col) * 214.0f;
            const float fy = 159.0f + static_cast<float>(row) * 34.0f;
            m_rt->FillEllipse(D2D1::Ellipse({fx + 4.0f, fy + 9.0f}, 2.6f, 2.6f), accentBr.get());
            if (fmtFeatureTitle) {
                m_rt->DrawText(kAdvantages[i].title, static_cast<UINT32>(wcslen(kAdvantages[i].title)),
                               fmtFeatureTitle.get(), D2D1::RectF(fx + 12.0f, fy, fx + 206.0f, fy + 17.0f),
                               textBr.get(), D2D1_DRAW_TEXT_OPTIONS_CLIP);
            }
            if (fmtFeatureDesc) {
                m_rt->DrawText(kAdvantages[i].desc, static_cast<UINT32>(wcslen(kAdvantages[i].desc)),
                               fmtFeatureDesc.get(), D2D1::RectF(fx + 12.0f, fy + 17.0f, fx + 206.0f, fy + 33.0f),
                               subBr.get(), D2D1_DRAW_TEXT_OPTIONS_CLIP);
            }
        }

        // Donation QR Card
        drawCardBox(280.0f, 192.0f);
        drawStr(L"赞赏与支持", fmtSecTitle.get(), D2D1::RectF(cx0 + 18.0f, 287.0f, cx0 + 140.0f, 308.0f), textBr.get());
        drawStr(L"如果喜欢 LiteDock，欢迎请作者喝杯咖啡", fmtHintRight.get(),
                D2D1::RectF(cx0 + 140.0f, 287.0f, cx1 - 18.0f, 308.0f), subBr.get());

        winrt::com_ptr<ID2D1SolidColorBrush> wxDotBr, aliDotBr;
        m_rt->CreateSolidColorBrush(D2D1::ColorF(0.027f, 0.757f, 0.376f, 1.0f), wxDotBr.put());
        m_rt->CreateSolidColorBrush(D2D1::ColorF(0.086f, 0.467f, 1.0f, 1.0f), aliDotBr.put());

        const float qrCenters[2] = {cx0 + cardW * 0.27f, cx0 + cardW * 0.73f};
        ID2D1Bitmap* qrBmps[2] = {m_bmpQrWechat.get(), m_bmpQrAlipay.get()};
        const wchar_t* qrLabels[2] = {L"微信赞赏", L"支付宝赞赏"};
        ID2D1SolidColorBrush* qrDots[2] = {wxDotBr.get(), aliDotBr.get()};

        for (int i = 0; i < 2; ++i) {
            const float qrBox = 122.0f;
            const float ql = qrCenters[i] - qrBox * 0.5f;
            const float qt = 314.0f;
            const D2D1_ROUNDED_RECT qrr = D2D1::RoundedRect({ql, qt, ql + qrBox, qt + qrBox}, 10.0f, 10.0f);
            m_rt->FillRoundedRectangle(qrr, whiteBr.get());
            m_rt->DrawRoundedRectangle(qrr, cardBorder.get(), 1.0f);
            if (qrBmps[i]) {
                m_rt->DrawBitmap(qrBmps[i], D2D1::RectF(ql + 6.0f, qt + 6.0f, ql + qrBox - 6.0f, qt + qrBox - 6.0f),
                                 1.0f, D2D1_BITMAP_INTERPOLATION_MODE_LINEAR);
            }
            m_rt->FillEllipse(D2D1::Ellipse({qrCenters[i] - 34.0f, 453.0f}, 3.6f, 3.6f), qrDots[i]);
            drawStr(qrLabels[i], fmtBadge.get(),
                    D2D1::RectF(qrCenters[i] - 28.0f, 442.0f, qrCenters[i] + 46.0f, 464.0f), textBr.get());
        }
    }

    // Bottom footer bar across right content area
    const float footerTop = m_heightDip - kFooterH;
    m_rt->DrawLine({kSideW, footerTop}, {m_widthDip, footerTop}, sepBr.get(), 1.0f);
    if (m_activeTab == 4) {
        drawStr(L"LiteDock v1.0.0  by CosmicMap", fmtSmall.get(),
                D2D1::RectF(cx0, footerTop, cx1 - 104.0f, m_heightDip), subBr.get());
    } else {
        drawStr(L"更改实时生效并自动保存", fmtSmall.get(),
                D2D1::RectF(cx0, footerTop, cx0 + 180.0f, m_heightDip), subBr.get());

        const D2D1_RECT_F resetR{cx1 - 196.0f, footerTop + 12.0f, cx1 - 102.0f, footerTop + 44.0f};
        addReg(kRegBtnReset, resetR.left, resetR.top, resetR.right, resetR.bottom);
        m_rt->FillRoundedRectangle(D2D1::RoundedRect(resetR, 8.0f, 8.0f),
                                   isHov(kRegBtnReset) ? pillHoverBr.get() : pillBg.get());
        drawStr(L"恢复默认", fmtBadge.get(), resetR, textBr.get());
    }

    const D2D1_RECT_F doneR{cx1 - 92.0f, footerTop + 12.0f, cx1, footerTop + 44.0f};
    addReg(kRegBtnDone, doneR.left, doneR.top, doneR.right, doneR.bottom);
    m_rt->FillRoundedRectangle(D2D1::RoundedRect(doneR, 8.0f, 8.0f), accentBr.get());
    drawStr(L"完成", fmtBadge.get(), doneR, whiteBr.get());

    const HRESULT hr = m_rt->EndDraw();
    if (hr == D2DERR_RECREATE_TARGET) {
        ReleaseBitmaps();
        m_rt = nullptr;
    }
}

LRESULT CALLBACK SettingsDialog::WndProc(HWND hwnd, UINT msg, WPARAM wParam, LPARAM lParam) {
    SettingsDialog* self = nullptr;
    if (msg == WM_NCCREATE) {
        auto* cs = reinterpret_cast<CREATESTRUCTW*>(lParam);
        self = static_cast<SettingsDialog*>(cs->lpCreateParams);
        SetWindowLongPtrW(hwnd, GWLP_USERDATA, reinterpret_cast<LONG_PTR>(self));
        self->m_hwnd = hwnd;
    } else {
        self = reinterpret_cast<SettingsDialog*>(GetWindowLongPtrW(hwnd, GWLP_USERDATA));
    }
    if (self) return self->HandleMessage(msg, wParam, lParam);
    return DefWindowProcW(hwnd, msg, wParam, lParam);
}

LRESULT SettingsDialog::HandleMessage(UINT msg, WPARAM wParam, LPARAM lParam) {
    try {
        switch (msg) {
        case WM_ERASEBKGND:
            return 1;

        case WM_SIZE:
            if (m_rt) {
                const UINT w = std::max<UINT>(1, LOWORD(lParam));
                const UINT h = std::max<UINT>(1, HIWORD(lParam));
                m_rt->Resize(D2D1::SizeU(w, h));
            }
            Invalidate();
            return 0;

        case WM_PAINT: {
            PAINTSTRUCT ps{};
            BeginPaint(m_hwnd, &ps);
            Render();
            EndPaint(m_hwnd, &ps);
            return 0;
        }

        case WM_KEYDOWN:
            if (wParam == VK_ESCAPE) {
                Close();
                return 0;
            }
            break;

        case WM_MOUSEMOVE: {
            if (!m_trackingLeave) {
                TRACKMOUSEEVENT tme{sizeof(tme), TME_LEAVE, m_hwnd, 0};
                TrackMouseEvent(&tme);
                m_trackingLeave = true;
            }
            const float x = static_cast<float>(GET_X_LPARAM(lParam)) / m_dpiScale;
            const float y = static_cast<float>(GET_Y_LPARAM(lParam)) / m_dpiScale;
            if (m_draggingSlider != 0) {
                HandleSliderDrag(x);
                return 0;
            }
            const ControlRegion* reg = HitTestRegion(x, y);
            const int hid = reg ? reg->id : 0;
            const int harg = reg ? reg->arg : 0;
            if (hid != m_hoveredId || harg != m_hoveredArg) {
                m_hoveredId = hid;
                m_hoveredArg = harg;
                Invalidate();
            }
            return 0;
        }

        case WM_MOUSELEAVE:
            m_trackingLeave = false;
            if (m_hoveredId != 0 || m_hoveredArg != 0) {
                m_hoveredId = 0;
                m_hoveredArg = 0;
                Invalidate();
            }
            return 0;

        case WM_LBUTTONDOWN: {
            const float x = static_cast<float>(GET_X_LPARAM(lParam)) / m_dpiScale;
            const float y = static_cast<float>(GET_Y_LPARAM(lParam)) / m_dpiScale;
            if (const ControlRegion* reg = HitTestRegion(x, y)) {
                if (reg->id == kRegSliderIcon || reg->id == kRegSliderOpacity ||
                    reg->id == kRegSliderAllAppsAlpha ||
                    (reg->id == kRegSliderScale && m_cfg.magnifyEnabled)) {
                    m_draggingSlider = reg->id;
                    SetCapture(m_hwnd);
                    HandleSliderDrag(x);
                    return 0;
                }
            }
            return 0;
        }

        case WM_LBUTTONUP: {
            const float x = static_cast<float>(GET_X_LPARAM(lParam)) / m_dpiScale;
            const float y = static_cast<float>(GET_Y_LPARAM(lParam)) / m_dpiScale;
            if (m_draggingSlider != 0) {
                HandleSliderDrag(x);
                m_draggingSlider = 0;
                if (GetCapture() == m_hwnd) ReleaseCapture();
                return 0;
            }
            if (const ControlRegion* reg = HitTestRegion(x, y)) {
                const ControlRegion copy = *reg;
                HandleRegionClick(copy, x);
            }
            return 0;
        }

        case WM_CAPTURECHANGED:
            m_draggingSlider = 0;
            return 0;

        case WM_CLOSE:
            Close();
            return 0;

        case WM_NCDESTROY:
            ReleaseBitmaps();
            m_rt = nullptr;
            m_hwnd = nullptr;
            break;
        }
    } catch (...) {
    }
    return DefWindowProcW(m_hwnd, msg, wParam, lParam);
}

}  // namespace litedock

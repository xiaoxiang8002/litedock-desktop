#include "pch.h"

#include "core/Log.h"
#include "render/FrostedGlass.h"

namespace litedock {

namespace {

namespace wge = winrt::Windows::Graphics::Effects;
namespace wf = winrt::Windows::Foundation;
namespace abi_wge = ABI::Windows::Graphics::Effects;
namespace abi_wf = ABI::Windows::Foundation;

template <typename Derived>
struct D2DEffectBase : winrt::implements<Derived, wge::IGraphicsEffect, wge::IGraphicsEffectSource,
                                        abi_wge::IGraphicsEffectD2D1Interop> {
    winrt::hstring Name() const { return m_name; }
    void Name(winrt::hstring const& value) { m_name = value; }

    HRESULT STDMETHODCALLTYPE GetNamedPropertyMapping(
        LPCWSTR, UINT*, abi_wge::GRAPHICS_EFFECT_PROPERTY_MAPPING*) noexcept override {
        return E_INVALIDARG;
    }

    HRESULT STDMETHODCALLTYPE GetSourceCount(UINT* count) noexcept override {
        if (!count) return E_POINTER;
        *count = m_source ? 1u : 0u;
        return S_OK;
    }

    HRESULT STDMETHODCALLTYPE GetSource(UINT index, abi_wge::IGraphicsEffectSource** source) noexcept override {
        if (!source) return E_POINTER;
        *source = nullptr;
        if (index != 0 || !m_source) return E_INVALIDARG;
        return winrt::get_unknown(m_source)->QueryInterface(IID_PPV_ARGS(source));
    }

protected:
    static HRESULT ReturnFloat(float v, abi_wf::IPropertyValue** out) noexcept {
        if (!out) return E_POINTER;
        auto pv = wf::PropertyValue::CreateSingle(v);
        return winrt::get_unknown(pv)->QueryInterface(IID_PPV_ARGS(out));
    }

    static HRESULT ReturnUInt32(uint32_t v, abi_wf::IPropertyValue** out) noexcept {
        if (!out) return E_POINTER;
        auto pv = wf::PropertyValue::CreateUInt32(v);
        return winrt::get_unknown(pv)->QueryInterface(IID_PPV_ARGS(out));
    }

    static HRESULT ReturnFloatArray(const float* vals, UINT32 count, abi_wf::IPropertyValue** out) noexcept {
        if (!out) return E_POINTER;
        auto pv = wf::PropertyValue::CreateSingleArray(winrt::array_view<const float>(vals, count));
        return winrt::get_unknown(pv)->QueryInterface(IID_PPV_ARGS(out));
    }

    winrt::hstring m_name;
    wge::IGraphicsEffectSource m_source{nullptr};
};

struct SaturationEffect : D2DEffectBase<SaturationEffect> {
    SaturationEffect(wge::IGraphicsEffectSource source, float sat) : m_sat(sat) {
        m_name = L"Saturation";
        m_source = std::move(source);
    }

    HRESULT STDMETHODCALLTYPE GetEffectId(GUID* id) noexcept override {
        if (!id) return E_POINTER;
        *id = CLSID_D2D1Saturation;
        return S_OK;
    }

    HRESULT STDMETHODCALLTYPE GetPropertyCount(UINT* count) noexcept override {
        if (!count) return E_POINTER;
        *count = 1;
        return S_OK;
    }

    HRESULT STDMETHODCALLTYPE GetProperty(UINT index, abi_wf::IPropertyValue** value) noexcept override {
        if (index == D2D1_SATURATION_PROP_SATURATION) return ReturnFloat(m_sat, value);
        return E_INVALIDARG;
    }

private:
    float m_sat = 1.68f;
};

struct GaussianBlurEffect : D2DEffectBase<GaussianBlurEffect> {
    GaussianBlurEffect(wge::IGraphicsEffectSource source, float sigma) : m_sigma(sigma) {
        m_name = L"Blur";
        m_source = std::move(source);
    }

    HRESULT STDMETHODCALLTYPE GetEffectId(GUID* id) noexcept override {
        if (!id) return E_POINTER;
        *id = CLSID_D2D1GaussianBlur;
        return S_OK;
    }

    HRESULT STDMETHODCALLTYPE GetPropertyCount(UINT* count) noexcept override {
        if (!count) return E_POINTER;
        *count = 3;
        return S_OK;
    }

    HRESULT STDMETHODCALLTYPE GetProperty(UINT index, abi_wf::IPropertyValue** value) noexcept override {
        switch (index) {
            case D2D1_GAUSSIANBLUR_PROP_STANDARD_DEVIATION:
                return ReturnFloat(m_sigma, value);
            case D2D1_GAUSSIANBLUR_PROP_OPTIMIZATION:
                return ReturnUInt32(static_cast<uint32_t>(D2D1_GAUSSIANBLUR_OPTIMIZATION_BALANCED), value);
            case D2D1_GAUSSIANBLUR_PROP_BORDER_MODE:
                return ReturnUInt32(static_cast<uint32_t>(D2D1_BORDER_MODE_HARD), value);
            default:
                return E_INVALIDARG;
        }
    }

private:
    float m_sigma = 13.0f;
};

struct Transform2DEffect : D2DEffectBase<Transform2DEffect> {
    Transform2DEffect(wge::IGraphicsEffectSource source, float tx, float ty) : m_tx(tx), m_ty(ty) {
        m_name = L"Transform2D";
        m_source = std::move(source);
    }

    HRESULT STDMETHODCALLTYPE GetEffectId(GUID* id) noexcept override {
        if (!id) return E_POINTER;
        *id = CLSID_D2D12DAffineTransform;
        return S_OK;
    }

    HRESULT STDMETHODCALLTYPE GetPropertyCount(UINT* count) noexcept override {
        if (!count) return E_POINTER;
        *count = 4;
        return S_OK;
    }

    HRESULT STDMETHODCALLTYPE GetProperty(UINT index, abi_wf::IPropertyValue** value) noexcept override {
        switch (index) {
            case D2D1_2DAFFINETRANSFORM_PROP_INTERPOLATION_MODE:
                return ReturnUInt32(static_cast<uint32_t>(D2D1_2DAFFINETRANSFORM_INTERPOLATION_MODE_LINEAR), value);
            case D2D1_2DAFFINETRANSFORM_PROP_BORDER_MODE:
                return ReturnUInt32(static_cast<uint32_t>(D2D1_BORDER_MODE_HARD), value);
            case D2D1_2DAFFINETRANSFORM_PROP_TRANSFORM_MATRIX: {
                const float mat[6] = {1.0f, 0.0f, 0.0f, 1.0f, m_tx, m_ty};
                return ReturnFloatArray(mat, 6, value);
            }
            case D2D1_2DAFFINETRANSFORM_PROP_SHARPNESS:
                return ReturnFloat(1.0f, value);
            default:
                return E_INVALIDARG;
        }
    }

private:
    float m_tx = 0.0f;
    float m_ty = 0.0f;
};

wuc::CompositionEffectBrush BuildBackdropBrush(const wuc::Compositor& c, const wuc::CompositionBackdropBrush& host,
                                               float blurSigma, GlassSurfaceKind kind) {
    wuc::CompositionEffectSourceParameter param(L"backdrop");
    float satLevel = 1.40f;
    if (kind == GlassSurfaceKind::DockPill) {
        satLevel = 1.48f;
    } else if (kind == GlassSurfaceKind::TopBar) {
        satLevel = 1.12f;
    }
    auto sat = winrt::make<SaturationEffect>(param, satLevel);
    auto blur = winrt::make<GaussianBlurEffect>(sat, std::max(2.0f, blurSigma));
    auto factory = c.CreateEffectFactory(blur);
    auto brush = factory.CreateBrush();
    brush.SetSourceParameter(L"backdrop", host);
    return brush;
}

wuc::CompositionEffectBrush BuildRefractionBrush(const wuc::Compositor& c, const wuc::CompositionBackdropBrush& host,
                                                 GlassSurfaceKind kind, bool& outRefracted) {
    wuc::CompositionEffectSourceParameter param(L"backdrop");
    try {
        auto sat = winrt::make<SaturationEffect>(param, 1.80f);
        auto blur = winrt::make<GaussianBlurEffect>(sat, 1.4f);
        const float shiftY = (kind == GlassSurfaceKind::TopBar) ? -6.0f : 7.5f;
        auto xform = winrt::make<Transform2DEffect>(blur, 0.0f, shiftY);
        auto factory = c.CreateEffectFactory(xform);
        auto brush = factory.CreateBrush();
        brush.SetSourceParameter(L"backdrop", host);
        outRefracted = true;
        return brush;
    } catch (const winrt::hresult_error& e) {
        LD_LOG(L"LiquidGlass Transform2D unavailable (0x%08X), using clear lens rim fallback",
               static_cast<unsigned>(e.code().value));
        outRefracted = false;
        auto sat = winrt::make<SaturationEffect>(param, 1.80f);
        auto blur = winrt::make<GaussianBlurEffect>(sat, 1.4f);
        auto factory = c.CreateEffectFactory(blur);
        auto brush = factory.CreateBrush();
        brush.SetSourceParameter(L"backdrop", host);
        return brush;
    }
}

std::atomic<float> g_wallpaperTopLuma{-1.0f};

}  // namespace

void FrostedGlassPlate::UpdateWallpaperLuminance(float luma) noexcept {
    g_wallpaperTopLuma.store(luma);
}

bool FrostedGlassPlate::IsSystemTransparencyEnabled() noexcept {
    DWORD val = 1;
    DWORD cb = sizeof(val);
    const LSTATUS st = RegGetValueW(
        HKEY_CURRENT_USER,
        L"Software\\Microsoft\\Windows\\CurrentVersion\\Themes\\Personalize",
        L"EnableTransparency", RRF_RT_REG_DWORD, nullptr, &val, &cb);
    if (st == ERROR_SUCCESS) {
        return val != 0;
    }
    return true;
}

bool FrostedGlassPlate::ResolveDarkMode(GlassTheme theme) {
    if (theme == GlassTheme::Dark) return true;
    if (theme == GlassTheme::Light) return false;

    const float luma = g_wallpaperTopLuma.load();
    if (luma >= 0.0f) {
        return luma < 0.58f;
    }

    DWORD val = 1;
    DWORD cb = sizeof(val);
    const LSTATUS st = RegGetValueW(
        HKEY_CURRENT_USER,
        L"Software\\Microsoft\\Windows\\CurrentVersion\\Themes\\Personalize",
        L"AppsUseLightTheme", RRF_RT_REG_DWORD, nullptr, &val, &cb);
    if (st == ERROR_SUCCESS) {
        return val == 0;
    }
    return true;
}

void FrostedGlassPlate::Initialize(CompositionHost& host, float blurSigma, GlassSurfaceKind kind) {
    m_host = &host;
    m_kind = kind;
    m_blurSigma = blurSigma;
    m_texturesBuilt = false;
    const auto& c = host.GetCompositor();

    m_root = c.CreateContainerVisual();
    m_shadow = c.CreateSpriteVisual();
    if (m_kind == GlassSurfaceKind::TopBar) {
        m_shadow.IsVisible(false);
    }

    m_plate = c.CreateContainerVisual();
    m_clipGeo = c.CreateRoundedRectangleGeometry();
    if (m_kind != GlassSurfaceKind::TopBar) {
        m_plate.Clip(c.CreateGeometricClip(m_clipGeo));
    }

    m_backdrop = c.CreateSpriteVisual();
    m_backdrop.RelativeSizeAdjustment({1.0f, 1.0f});

    m_refractRim = c.CreateSpriteVisual();
    m_refractRim.RelativeSizeAdjustment({1.0f, 1.0f});

    try {
        m_hostBackdrop = c.CreateHostBackdropBrush();
        m_backdropEffectBrush = BuildBackdropBrush(c, m_hostBackdrop, blurSigma, m_kind);
        m_backdrop.Brush(m_backdropEffectBrush);
        m_backdropSupported = true;
        if (m_kind == GlassSurfaceKind::TopBar) {
            m_refractBrush = nullptr;
            m_refractSupported = false;
            m_refractRim.IsVisible(false);
        } else {
            try {
                m_refractBrush = BuildRefractionBrush(c, m_hostBackdrop, m_kind, m_refractSupported);
            } catch (const winrt::hresult_error& e) {
                LD_LOG(L"LiquidGlass BuildRefractionBrush failed (0x%08X)", static_cast<unsigned>(e.code().value));
                m_refractBrush = nullptr;
                m_refractSupported = false;
            }
        }
    } catch (const winrt::hresult_error& e) {
        LD_LOG(L"HostBackdropBrush unavailable (0x%08X), using liquid fallback", static_cast<unsigned>(e.code().value));
        m_backdropEffectBrush = nullptr;
        m_backdropSupported = false;
        m_refractSupported = false;
    }

    m_tintBrush = c.CreateColorBrush();
    m_tint = c.CreateSpriteVisual();
    m_tint.RelativeSizeAdjustment({1.0f, 1.0f});
    m_tint.Brush(m_tintBrush);

    m_sheen = c.CreateSpriteVisual();
    m_sheen.RelativeSizeAdjustment({1.0f, 1.0f});

    m_border = c.CreateSpriteVisual();

    m_plate.Children().InsertAtTop(m_backdrop);
    m_plate.Children().InsertAtTop(m_refractRim);
    m_plate.Children().InsertAtTop(m_tint);
    m_plate.Children().InsertAtTop(m_sheen);

    m_root.Children().InsertAtTop(m_shadow);
    m_root.Children().InsertAtTop(m_plate);
    m_root.Children().InsertAtTop(m_border);
}

void FrostedGlassPlate::ApplyTheme(GlassTheme theme, float glassOpacity, float dpiScale) {
    m_theme = theme;
    m_opacity = std::clamp(glassOpacity, 0.0f, 0.85f);
    m_darkEffective = ResolveDarkMode(theme);
    m_dpiScale = std::max(1.0f, dpiScale);

    if (!m_tintBrush) return;

    const bool opaqueSurface = (m_kind == GlassSurfaceKind::Menu || m_kind == GlassSurfaceKind::Panel);
    const bool useHostBackdrop =
        !opaqueSurface && m_backdropSupported && IsSystemTransparencyEnabled() && (m_opacity > 0.01f);
    if (m_backdrop) {
        m_backdrop.IsVisible(useHostBackdrop);
        m_backdrop.Opacity(
            (m_kind == GlassSurfaceKind::TopBar)
                ? (useHostBackdrop ? std::clamp(m_opacity / 0.55f, 0.0f, 1.0f) : 0.0f)
                : 1.0f);
    }
    if (!useHostBackdrop && m_refractRim) {
        m_refractRim.IsVisible(false);
    }

    if (m_kind == GlassSurfaceKind::TopBar) {
        if (m_tint) m_tint.IsVisible(false);
    } else if (opaqueSurface) {
        if (m_tint) m_tint.IsVisible(true);
        if (m_darkEffective) {
            m_tintBrush.Color(winrt::Windows::UI::ColorHelper::FromArgb(255, 30, 33, 42));
        } else {
            m_tintBrush.Color(winrt::Windows::UI::ColorHelper::FromArgb(255, 238, 241, 247));
        }
    } else {
        if (m_tint) m_tint.IsVisible(true);
        float baseAlpha = 0.08f;
        if (useHostBackdrop) {
            baseAlpha = std::clamp(m_opacity * 0.14f, 0.01f, 0.22f);
        } else {
            baseAlpha = std::clamp(m_opacity * 0.18f, 0.03f, 0.20f);
        }
        const uint8_t alpha = static_cast<uint8_t>(std::round(baseAlpha * 255.0f));

        if (m_darkEffective) {
            m_tintBrush.Color(winrt::Windows::UI::ColorHelper::FromArgb(alpha, 10, 14, 22));
        } else {
            m_tintBrush.Color(winrt::Windows::UI::ColorHelper::FromArgb(alpha, 255, 255, 255));
        }
    }
    if (m_sheen) m_sheen.Opacity(opaqueSurface ? 0.28f : 1.0f);
    if (m_shadow) m_shadow.Opacity(1.0f);

    RenderStaticTextures(m_lastRadius, m_dpiScale);
}

void FrostedGlassPlate::ApplyThemeDirectAlpha(GlassTheme theme, float backgroundAlpha01, float dpiScale) {
    m_theme = theme;
    const float a01 = std::clamp(backgroundAlpha01, 0.0f, 1.0f);
    m_opacity = a01;
    m_darkEffective = ResolveDarkMode(theme);
    m_dpiScale = std::max(1.0f, dpiScale);

    if (!m_tintBrush) return;

    if (m_backdrop) m_backdrop.IsVisible(false);
    if (m_refractRim) m_refractRim.IsVisible(false);

    const uint8_t alpha = static_cast<uint8_t>(std::round(a01 * 255.0f));
    if (m_darkEffective) {
        m_tintBrush.Color(winrt::Windows::UI::ColorHelper::FromArgb(alpha, 20, 24, 34));
    } else {
        m_tintBrush.Color(winrt::Windows::UI::ColorHelper::FromArgb(alpha, 246, 248, 252));
    }

    RenderStaticTextures(m_lastRadius, m_dpiScale);
    if (m_sheen) m_sheen.Opacity(std::clamp(a01 * 0.75f, 0.0f, 0.55f));
    if (m_shadow) m_shadow.Opacity(std::clamp(a01 * 2.5f, 0.0f, 1.0f));
}

void FrostedGlassPlate::RenderStaticTextures(float cornerRadius, float dpiScale) {
    if (!m_host) return;
    const auto& c = m_host->GetCompositor();
    const float r = (m_kind == GlassSurfaceKind::TopBar && cornerRadius <= 0.5f) ? 0.0f : std::max(4.0f, cornerRadius);
    const bool opaqueSurface = (m_kind == GlassSurfaceKind::Menu || m_kind == GlassSurfaceKind::Panel);
    const bool useHostBackdrop =
        !opaqueSurface && m_backdropSupported && IsSystemTransparencyEnabled() && (m_opacity > 0.01f);

    // 1. 9-grid outer-only hollow drop shadow (skipped on TopBar; interior punched out for true alpha glass)
    if (m_kind != GlassSurfaceKind::TopBar) {
        const float shadowSigma = 9.0f * dpiScale;
        m_shadowExtent = std::ceil(shadowSigma * 2.5f);
        const int corner = static_cast<int>(std::ceil(m_shadowExtent + r));
        const int shadowSide = corner * 2 + 4;
        m_shadowSurface = m_host->CreateDrawingSurface(shadowSide, shadowSide);
        if (m_shadowSurface) {
            m_host->Draw(m_shadowSurface, shadowSide, shadowSide, [&](ID2D1DeviceContext* ctx) {
                const float fSide = static_cast<float>(shadowSide);
                winrt::com_ptr<ID2D1BitmapRenderTarget> off;
                if (FAILED(ctx->CreateCompatibleRenderTarget(D2D1::SizeF(fSide, fSide), off.put()))) {
                    return;
                }
                const float pad = m_shadowExtent;
                const float shiftY = std::min(3.0f * dpiScale, pad * 0.25f);
                off->BeginDraw();
                off->Clear(D2D1::ColorF(0, 0.0f));
                winrt::com_ptr<ID2D1SolidColorBrush> black;
                off->CreateSolidColorBrush(D2D1::ColorF(0.0f, 0.0f, 0.0f, m_darkEffective ? 0.34f : 0.22f),
                                           black.put());
                off->FillRoundedRectangle(
                    D2D1::RoundedRect(D2D1::RectF(pad, pad + shiftY, fSide - pad, fSide - pad + shiftY), r, r),
                    black.get());
                off->EndDraw();

                winrt::com_ptr<ID2D1Bitmap> bmp;
                if (FAILED(off->GetBitmap(bmp.put()))) return;
                winrt::com_ptr<ID2D1Effect> blur;
                if (SUCCEEDED(ctx->CreateEffect(CLSID_D2D1GaussianBlur, blur.put()))) {
                    blur->SetInput(0, bmp.get());
                    blur->SetValue(D2D1_GAUSSIANBLUR_PROP_STANDARD_DEVIATION, shadowSigma);
                    ctx->DrawImage(blur.get());
                }

                // Punch out glass interior with COPY blend so transparent glass never darkens from its own shadow
                winrt::com_ptr<ID2D1SolidColorBrush> clearBr;
                if (SUCCEEDED(ctx->CreateSolidColorBrush(D2D1::ColorF(0.0f, 0.0f, 0.0f, 0.0f), clearBr.put())) &&
                    clearBr) {
                    ctx->SetPrimitiveBlend(D2D1_PRIMITIVE_BLEND_COPY);
                    ctx->FillRoundedRectangle(
                        D2D1::RoundedRect(D2D1::RectF(pad, pad, fSide - pad, fSide - pad), r, r),
                        clearBr.get());
                    ctx->SetPrimitiveBlend(D2D1_PRIMITIVE_BLEND_SOURCE_OVER);
                }
            });
            auto sb = c.CreateSurfaceBrush(m_shadowSurface);
            sb.Stretch(wuc::CompositionStretch::Fill);
            auto ng = c.CreateNineGridBrush();
            ng.Source(sb);
            ng.SetInsets(static_cast<float>(corner));
            m_shadow.Brush(ng);
            m_shadow.IsVisible(true);
        }
    } else {
        m_shadow.Brush(nullptr);
        m_shadow.IsVisible(false);
    }

    // 2. Backdrop vertical feather mask for TopBar + Optical Rim Refraction Mask for floating surfaces
    if (m_kind == GlassSurfaceKind::TopBar) {
        if (m_refractRim) {
            m_refractRim.Brush(nullptr);
            m_refractRim.IsVisible(false);
        }
        if (useHostBackdrop && m_backdrop && m_backdropEffectBrush) {
            try {
                constexpr int mw = 16;
                constexpr int mh = 128;
                m_topBarMaskSurface = m_host->CreateDrawingSurface(mw, mh);
                if (m_topBarMaskSurface) {
                    m_host->Draw(m_topBarMaskSurface, mw, mh, [&](ID2D1DeviceContext* ctx) {
                        D2D1_GRADIENT_STOP stops[5] = {
                            {0.00f, D2D1::ColorF(1.0f, 1.0f, 1.0f, 0.90f)},
                            {0.45f, D2D1::ColorF(1.0f, 1.0f, 1.0f, 0.78f)},
                            {0.72f, D2D1::ColorF(1.0f, 1.0f, 1.0f, 0.36f)},
                            {0.88f, D2D1::ColorF(1.0f, 1.0f, 1.0f, 0.10f)},
                            {1.00f, D2D1::ColorF(1.0f, 1.0f, 1.0f, 0.00f)},
                        };
                        winrt::com_ptr<ID2D1GradientStopCollection> sc;
                        ctx->CreateGradientStopCollection(stops, 5, sc.put());
                        if (sc) {
                            winrt::com_ptr<ID2D1LinearGradientBrush> lb;
                            ctx->CreateLinearGradientBrush(
                                D2D1::LinearGradientBrushProperties({0.0f, 0.0f}, {0.0f, static_cast<float>(mh)}),
                                sc.get(), lb.put());
                            if (lb) {
                                ctx->FillRectangle(D2D1::RectF(0.0f, 0.0f, static_cast<float>(mw),
                                                               static_cast<float>(mh)),
                                                   lb.get());
                            }
                        }
                    });
                    auto msb = c.CreateSurfaceBrush(m_topBarMaskSurface);
                    msb.Stretch(wuc::CompositionStretch::Fill);
                    auto mb = c.CreateMaskBrush();
                    mb.Source(m_backdropEffectBrush);
                    mb.Mask(msb);
                    m_backdrop.Brush(mb);
                } else {
                    m_backdrop.Brush(m_backdropEffectBrush);
                }
            } catch (const winrt::hresult_error& e) {
                LD_LOG(L"TopBar MaskBrush failed (0x%08X), using unmasked backdrop",
                       static_cast<unsigned>(e.code().value));
                m_backdrop.Brush(m_backdropEffectBrush);
            }
        } else if (m_backdrop && m_backdropEffectBrush) {
            m_backdrop.Brush(m_backdropEffectBrush);
        }
    } else if (useHostBackdrop && m_refractBrush) {
        try {
            wuc::CompositionBrush maskBrush{nullptr};
            if (m_kind == GlassSurfaceKind::TopBar) {
                constexpr int mw = 16;
                constexpr int mh = 64;
                m_refractMaskSurface = m_host->CreateDrawingSurface(mw, mh);
                if (m_refractMaskSurface) {
                    m_host->Draw(m_refractMaskSurface, mw, mh, [&](ID2D1DeviceContext* ctx) {
                        D2D1_GRADIENT_STOP stops[4] = {
                            {0.00f, D2D1::ColorF(1.0f, 1.0f, 1.0f, 0.55f)},
                            {0.12f, D2D1::ColorF(1.0f, 1.0f, 1.0f, 0.00f)},
                            {0.75f, D2D1::ColorF(1.0f, 1.0f, 1.0f, 0.00f)},
                            {1.00f, D2D1::ColorF(1.0f, 1.0f, 1.0f, 0.90f)},
                        };
                        winrt::com_ptr<ID2D1GradientStopCollection> sc;
                        ctx->CreateGradientStopCollection(stops, 4, sc.put());
                        if (sc) {
                            winrt::com_ptr<ID2D1LinearGradientBrush> lb;
                            ctx->CreateLinearGradientBrush(D2D1::LinearGradientBrushProperties({0.0f, 0.0f},
                                                                                               {0.0f, static_cast<float>(mh)}),
                                                           sc.get(), lb.put());
                            if (lb) {
                                ctx->FillRectangle(D2D1::RectF(0.0f, 0.0f, static_cast<float>(mw),
                                                               static_cast<float>(mh)),
                                                   lb.get());
                            }
                        }
                    });
                    auto msb = c.CreateSurfaceBrush(m_refractMaskSurface);
                    msb.Stretch(wuc::CompositionStretch::Fill);
                    maskBrush = msb;
                }
            } else {
                const float rimW = (m_kind == GlassSurfaceKind::Panel ? 14.0f : 10.0f) * dpiScale;
                const int capInset = static_cast<int>(std::ceil(r + rimW)) + 4;
                const int side = capInset * 2 + 8;
                m_refractMaskSurface = m_host->CreateDrawingSurface(side, side);
                if (m_refractMaskSurface) {
                    m_host->Draw(m_refractMaskSurface, side, side, [&](ID2D1DeviceContext* ctx) {
                        const float fSide = static_cast<float>(side);
                        winrt::com_ptr<ID2D1SolidColorBrush> br;
                        // Concentric feathered stroke rings forming a smooth curved rim mask
                        const int steps = 5;
                        for (int s = 0; s < steps; ++s) {
                            const float frac = static_cast<float>(s) / static_cast<float>(steps - 1);
                            const float alpha = 0.24f * (1.0f - frac * 0.72f);
                            const float stroke = rimW * (1.0f - frac * 0.78f);
                            const float inset = std::max(0.5f, stroke * 0.5f);
                            const float rr = std::max(2.0f, r - inset * 0.45f);
                            br = nullptr;
                            ctx->CreateSolidColorBrush(D2D1::ColorF(1.0f, 1.0f, 1.0f, alpha), br.put());
                            if (br) {
                                ctx->DrawRoundedRectangle(
                                    D2D1::RoundedRect(D2D1::RectF(inset, inset, fSide - inset, fSide - inset), rr, rr),
                                    br.get(), stroke);
                            }
                        }
                    });
                    auto msb = c.CreateSurfaceBrush(m_refractMaskSurface);
                    msb.Stretch(wuc::CompositionStretch::Fill);
                    auto mng = c.CreateNineGridBrush();
                    mng.Source(msb);
                    mng.SetInsets(static_cast<float>(capInset));
                    maskBrush = mng;
                }
            }

            if (maskBrush) {
                auto mb = c.CreateMaskBrush();
                mb.Source(m_refractBrush);
                mb.Mask(maskBrush);
                m_refractRim.Brush(mb);
                m_refractRim.IsVisible(true);
            } else {
                m_refractRim.IsVisible(false);
            }
        } catch (const winrt::hresult_error& e) {
            LD_LOG(L"LiquidGlass MaskBrush failed (0x%08X)", static_cast<unsigned>(e.code().value));
            m_refractRim.Brush(nullptr);
            m_refractRim.IsVisible(false);
        }
    } else {
        m_refractRim.Brush(nullptr);
        m_refractRim.IsVisible(false);
    }

    // 3. 3D Convex Liquid Meniscus Sheen (or soft atmospheric top-down scrim for TopBar)
    if (m_kind == GlassSurfaceKind::TopBar) {
        constexpr int sw = 16;
        constexpr int sh = 128;
        m_sheenSurface = m_host->CreateDrawingSurface(sw, sh);
        if (m_sheenSurface) {
            const float topA = useHostBackdrop
                                   ? std::clamp(m_opacity * (m_darkEffective ? 0.28f : 0.34f), 0.0f, 0.36f)
                                   : std::clamp(m_opacity * (m_darkEffective ? 0.34f : 0.38f), 0.0f, 0.42f);
            const float rC = m_darkEffective ? 0.04f : 0.97f;
            const float gC = m_darkEffective ? 0.055f : 0.98f;
            const float bC = m_darkEffective ? 0.085f : 1.00f;
            m_host->Draw(m_sheenSurface, sw, sh, [&](ID2D1DeviceContext* ctx) {
                D2D1_GRADIENT_STOP stops[6] = {
                    {0.00f, D2D1::ColorF(rC, gC, bC, topA * 1.00f)},
                    {0.35f, D2D1::ColorF(rC, gC, bC, topA * 0.82f)},
                    {0.62f, D2D1::ColorF(rC, gC, bC, topA * 0.45f)},
                    {0.82f, D2D1::ColorF(rC, gC, bC, topA * 0.14f)},
                    {0.93f, D2D1::ColorF(rC, gC, bC, topA * 0.03f)},
                    {1.00f, D2D1::ColorF(rC, gC, bC, 0.00f)},
                };
                winrt::com_ptr<ID2D1GradientStopCollection> sc;
                ctx->CreateGradientStopCollection(stops, 6, sc.put());
                if (sc) {
                    winrt::com_ptr<ID2D1LinearGradientBrush> lb;
                    ctx->CreateLinearGradientBrush(
                        D2D1::LinearGradientBrushProperties({0.0f, 0.0f}, {0.0f, static_cast<float>(sh)}),
                        sc.get(), lb.put());
                    if (lb) {
                        ctx->FillRectangle(D2D1::RectF(0.0f, 0.0f, static_cast<float>(sw), static_cast<float>(sh)),
                                           lb.get());
                    }
                }
            });
            auto ssb = c.CreateSurfaceBrush(m_sheenSurface);
            ssb.Stretch(wuc::CompositionStretch::Fill);
            m_sheen.Brush(ssb);
        }
    } else {
        constexpr int sw = 16;
        constexpr int sh = 128;
        m_sheenSurface = m_host->CreateDrawingSurface(sw, sh);
        if (m_sheenSurface) {
            const bool rich = (m_kind == GlassSurfaceKind::DockPill);
            const float topA = rich ? (m_darkEffective ? 0.28f : 0.44f) : (m_darkEffective ? 0.18f : 0.28f);
            const float edgeA = m_darkEffective ? 0.05f : 0.08f;
            const float botA = m_darkEffective ? 0.14f : 0.22f;
            m_host->Draw(m_sheenSurface, sw, sh, [&](ID2D1DeviceContext* ctx) {
                D2D1_GRADIENT_STOP stops[5] = {
                    {0.00f, D2D1::ColorF(1.0f, 1.0f, 1.0f, topA)},
                    {0.06f, D2D1::ColorF(1.0f, 1.0f, 1.0f, edgeA)},
                    {0.14f, D2D1::ColorF(1.0f, 1.0f, 1.0f, 0.00f)},
                    {0.88f, D2D1::ColorF(0.84f, 0.94f, 1.0f, 0.00f)},
                    {1.00f, D2D1::ColorF(0.88f, 0.96f, 1.0f, botA)},
                };
                winrt::com_ptr<ID2D1GradientStopCollection> sc;
                ctx->CreateGradientStopCollection(stops, 5, sc.put());
                if (sc) {
                    winrt::com_ptr<ID2D1LinearGradientBrush> lb;
                    ctx->CreateLinearGradientBrush(
                        D2D1::LinearGradientBrushProperties({0.0f, 0.0f}, {0.0f, static_cast<float>(sh)}),
                        sc.get(), lb.put());
                    if (lb) {
                        ctx->FillRectangle(D2D1::RectF(0.0f, 0.0f, static_cast<float>(sw), static_cast<float>(sh)),
                                           lb.get());
                    }
                }
            });
            auto ssb = c.CreateSurfaceBrush(m_sheenSurface);
            ssb.Stretch(wuc::CompositionStretch::Fill);
            m_sheen.Brush(ssb);
        }
    }

    // 4. Prismatic Specular Rim Border (omitted on TopBar for seamless desktop transition)
    if (m_kind == GlassSurfaceKind::TopBar) {
        m_borderSurface = nullptr;
        if (m_border) {
            m_border.Brush(nullptr);
            m_border.IsVisible(false);
        }
    } else {
        if (m_border) m_border.IsVisible(true);
        const int capInset = static_cast<int>(std::ceil(r)) + 6;
        const int borderSide = capInset * 2 + 12;
        m_borderSurface = m_host->CreateDrawingSurface(borderSide, borderSide);
        if (m_borderSurface) {
            m_host->Draw(m_borderSurface, borderSide, borderSide, [&](ID2D1DeviceContext* ctx) {
                const float w = static_cast<float>(borderSide);
                const float h = static_cast<float>(borderSide);

                winrt::com_ptr<ID2D1SolidColorBrush> outerBrush;
                ctx->CreateSolidColorBrush(D2D1::ColorF(0.05f, 0.08f, 0.14f, m_darkEffective ? 0.44f : 0.16f),
                                           outerBrush.put());
                if (outerBrush) {
                    ctx->DrawRoundedRectangle(D2D1::RoundedRect(D2D1::RectF(0.5f, 0.5f, w - 0.5f, h - 0.5f), r, r),
                                              outerBrush.get(), 1.0f);
                }

                // Diagonal Liquid Glass specular bevel
                D2D1_GRADIENT_STOP specStops[3] = {
                    {0.00f, D2D1::ColorF(1.0f, 1.0f, 1.0f, m_darkEffective ? 0.78f : 0.96f)},
                    {0.45f, D2D1::ColorF(1.0f, 1.0f, 1.0f, 0.18f)},
                    {1.00f, D2D1::ColorF(1.0f, 1.0f, 1.0f, m_darkEffective ? 0.48f : 0.76f)},
                };
                winrt::com_ptr<ID2D1GradientStopCollection> specCol;
                ctx->CreateGradientStopCollection(specStops, 3, specCol.put());
                if (specCol) {
                    winrt::com_ptr<ID2D1LinearGradientBrush> specBr;
                    ctx->CreateLinearGradientBrush(D2D1::LinearGradientBrushProperties({0.0f, 0.0f}, {w, h}),
                                                   specCol.get(), specBr.put());
                    if (specBr) {
                        const float rSpec = std::max(2.0f, r - 0.8f);
                        ctx->DrawRoundedRectangle(
                            D2D1::RoundedRect(D2D1::RectF(1.2f, 1.2f, w - 1.2f, h - 1.2f), rSpec, rSpec),
                            specBr.get(), 1.5f);
                    }
                }

                // Prismatic chromatic dispersion inner caustic (cyan -> clear -> violet-rose)
                D2D1_GRADIENT_STOP prismStops[3] = {
                    {0.00f, D2D1::ColorF(0.48f, 0.85f, 1.00f, m_darkEffective ? 0.22f : 0.28f)},
                    {0.50f, D2D1::ColorF(1.00f, 1.00f, 1.00f, 0.00f)},
                    {1.00f, D2D1::ColorF(0.84f, 0.66f, 1.00f, m_darkEffective ? 0.20f : 0.24f)},
                };
                winrt::com_ptr<ID2D1GradientStopCollection> prismCol;
                ctx->CreateGradientStopCollection(prismStops, 3, prismCol.put());
                if (prismCol) {
                    winrt::com_ptr<ID2D1LinearGradientBrush> prismBr;
                    ctx->CreateLinearGradientBrush(D2D1::LinearGradientBrushProperties({0.0f, 0.0f}, {w, h}),
                                                   prismCol.get(), prismBr.put());
                    if (prismBr) {
                        const float rPrism = std::max(2.0f, r - 2.2f);
                        ctx->DrawRoundedRectangle(
                            D2D1::RoundedRect(D2D1::RectF(2.6f, 2.6f, w - 2.6f, h - 2.6f), rPrism, rPrism),
                            prismBr.get(), 2.0f);
                    }
                }
            });
            auto sb = c.CreateSurfaceBrush(m_borderSurface);
            sb.Stretch(wuc::CompositionStretch::Fill);
            auto ng = c.CreateNineGridBrush();
            ng.Source(sb);
            ng.SetInsets(static_cast<float>(capInset));
            m_border.Brush(ng);
        }
    }

    m_texturesBuilt = true;
}

void FrostedGlassPlate::SetBounds(float x, float y, float width, float height, float cornerRadius) {
    if (!m_root) return;
    const auto& c = m_host->GetCompositor();
    const float w = std::max(1.0f, width);
    const float h = std::max(1.0f, height);
    const float r = (m_kind == GlassSurfaceKind::TopBar && cornerRadius <= 0.5f) ? 0.0f : std::min(cornerRadius, h * 0.48f);

    if (std::fabs(r - m_lastRadius) > 2.0f && m_texturesBuilt) {
        m_lastRadius = r;
        RenderStaticTextures(r, m_dpiScale);
    } else {
        m_lastRadius = r;
    }

    m_root.Offset({x, y, 0.0f});
    m_root.Size({w, h});

    m_plate.Size({w, h});
    if (m_kind == GlassSurfaceKind::TopBar && cornerRadius <= 0.5f) {
        m_plate.Clip(nullptr);
    } else {
        if (!m_plate.Clip()) {
            m_plate.Clip(c.CreateGeometricClip(m_clipGeo));
        }
        m_clipGeo.Size({w, h});
        m_clipGeo.CornerRadius({r, r});
    }

    m_border.Size({w, h});

    if (m_kind == GlassSurfaceKind::TopBar) {
        m_shadow.IsVisible(false);
    } else {
        m_shadow.IsVisible(true);
        m_shadow.Offset({-m_shadowExtent, -m_shadowExtent, 0.0f});
        m_shadow.Size({w + m_shadowExtent * 2.0f, h + m_shadowExtent * 2.0f});
    }
}

void FrostedGlassPlate::SetVisible(bool visible) {
    if (m_root) m_root.IsVisible(visible);
}

}  // namespace litedock

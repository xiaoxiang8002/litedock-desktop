#pragma once

#include "core/Config.h"
#include "render/CompositionHost.h"

namespace litedock {

enum class GlassSurfaceKind {
    DockPill = 0,
    TopBar = 1,
    Panel = 2,
    Menu = 3,
};

class FrostedGlassPlate {
public:
    void Initialize(CompositionHost& host, float blurSigma = 13.0f,
                    GlassSurfaceKind kind = GlassSurfaceKind::DockPill);
    void ApplyTheme(GlassTheme theme, float glassOpacity, float dpiScale);
    void ApplyThemeDirectAlpha(GlassTheme theme, float backgroundAlpha01, float dpiScale);
    void SetBounds(float x, float y, float width, float height, float cornerRadius);
    void SetVisible(bool visible);

    const wuc::ContainerVisual& Visual() const noexcept { return m_root; }
    bool IsDarkEffective() const noexcept { return m_darkEffective; }

    static bool ResolveDarkMode(GlassTheme theme);
    static void UpdateWallpaperLuminance(float luma) noexcept;
    static bool IsSystemTransparencyEnabled() noexcept;

private:
    void RenderStaticTextures(float cornerRadius, float dpiScale);

    CompositionHost* m_host = nullptr;
    wuc::ContainerVisual m_root{nullptr};
    wuc::SpriteVisual m_shadow{nullptr};
    wuc::ContainerVisual m_plate{nullptr};
    wuc::CompositionRoundedRectangleGeometry m_clipGeo{nullptr};
    wuc::SpriteVisual m_backdrop{nullptr};
    wuc::CompositionBackdropBrush m_hostBackdrop{nullptr};
    wuc::CompositionEffectBrush m_backdropEffectBrush{nullptr};
    wuc::SpriteVisual m_refractRim{nullptr};
    wuc::CompositionEffectBrush m_refractBrush{nullptr};
    wuc::SpriteVisual m_tint{nullptr};
    wuc::CompositionColorBrush m_tintBrush{nullptr};
    wuc::SpriteVisual m_sheen{nullptr};
    wuc::SpriteVisual m_border{nullptr};

    wuc::CompositionDrawingSurface m_shadowSurface{nullptr};
    wuc::CompositionDrawingSurface m_topBarMaskSurface{nullptr};
    wuc::CompositionDrawingSurface m_refractMaskSurface{nullptr};
    wuc::CompositionDrawingSurface m_sheenSurface{nullptr};
    wuc::CompositionDrawingSurface m_borderSurface{nullptr};

    GlassSurfaceKind m_kind = GlassSurfaceKind::DockPill;
    float m_blurSigma = 13.0f;
    bool m_backdropSupported = false;
    bool m_refractSupported = false;
    bool m_darkEffective = true;
    GlassTheme m_theme = GlassTheme::Auto;
    float m_opacity = 0.62f;
    float m_lastRadius = 18.0f;
    float m_shadowExtent = 24.0f;
    float m_dpiScale = 1.0f;
    bool m_texturesBuilt = false;
};

}  // namespace litedock

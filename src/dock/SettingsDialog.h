#pragma once

#include "core/Config.h"
#include "render/GraphicsDevice.h"

#include <functional>
#include <vector>

namespace litedock {

class SettingsDialog {
public:
    struct Callbacks {
        std::function<void(const DockConfig&)> onChanged;
        std::function<void()> onToggleTaskbar;
        std::function<void()> onResetDefaults;
    };

    ~SettingsDialog();

    void Show(HINSTANCE hInst, HWND owner, GraphicsDevice& gfx, const DockConfig& current, Callbacks cb);
    void Close();
    bool IsOpen() const noexcept { return m_hwnd != nullptr && IsWindow(m_hwnd); }
    HWND Hwnd() const noexcept { return m_hwnd; }

private:
    struct ControlRegion {
        int id = 0;
        D2D1_RECT_F rect{};
        int arg = 0;
    };

    static LRESULT CALLBACK WndProc(HWND hwnd, UINT msg, WPARAM wParam, LPARAM lParam);
    LRESULT HandleMessage(UINT msg, WPARAM wParam, LPARAM lParam);

    void ApplyFrameTheme();
    void EnsureRenderTarget();
    void EnsureAboutBitmaps();
    void ReleaseBitmaps();
    void Render();
    void Invalidate() const noexcept;
    const ControlRegion* HitTestRegion(float dipX, float dipY) const noexcept;
    void HandleSliderDrag(float dipX);
    void HandleRegionClick(const ControlRegion& reg, float dipX);
    void NotifyChanged();

    HINSTANCE m_hInst = nullptr;
    GraphicsDevice* m_gfx = nullptr;
    HWND m_hwnd = nullptr;
    winrt::com_ptr<ID2D1HwndRenderTarget> m_rt;
    winrt::com_ptr<ID2D1Bitmap> m_bmpAppIconSide;
    winrt::com_ptr<ID2D1Bitmap> m_bmpAppIconHero;
    winrt::com_ptr<ID2D1Bitmap> m_bmpQrWechat;
    winrt::com_ptr<ID2D1Bitmap> m_bmpQrAlipay;
    float m_bitmapDpiScale = 0.0f;
    DockConfig m_cfg;
    Callbacks m_cb;

    float m_dpiScale = 1.0f;
    float m_widthDip = 680.0f;
    float m_heightDip = 540.0f;
    int m_activeTab = 0;
    int m_hoveredId = 0;
    int m_hoveredArg = 0;
    int m_draggingSlider = 0;
    bool m_trackingLeave = false;

    D2D1_RECT_F m_sliderRects[5]{};
    std::vector<ControlRegion> m_regions;
};

}  // namespace litedock

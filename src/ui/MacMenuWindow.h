#pragma once

#include "core/Config.h"
#include "render/CompositionHost.h"
#include "render/FrostedGlass.h"

#include <string>
#include <vector>

namespace litedock {

struct MacMenuItem {
    int id = 0;
    std::wstring text;
    bool separator = false;
    bool disabled = false;
    bool destructive = false;
};

class MacMenuWindow {
public:
    ~MacMenuWindow();

    void Initialize(HINSTANCE hInst, GraphicsDevice& gfx, CompositionHost& comp);
    int ShowModal(HWND owner, POINT screenPt, const std::vector<MacMenuItem>& items, const DockConfig& cfg,
                  float dpiScale);

private:
    static LRESULT CALLBACK WndProc(HWND hwnd, UINT msg, WPARAM wParam, LPARAM lParam);
    LRESULT HandleMessage(UINT msg, WPARAM wParam, LPARAM lParam);

    void EnsureWindowCreated();
    void ComputeLayout(float dpiScale);
    void Redraw();
    int HitTestRow(float panelDipX, float panelDipY) const noexcept;
    void MoveSelection(int delta);
    void CloseWithResult(int cmdId);

    HINSTANCE m_hInst = nullptr;
    GraphicsDevice* m_gfx = nullptr;
    CompositionHost* m_comp = nullptr;

    HWND m_hwnd = nullptr;
    wuc::Desktop::DesktopWindowTarget m_target{nullptr};
    wuc::ContainerVisual m_root{nullptr};
    FrostedGlassPlate m_glass;
    wuc::SpriteVisual m_contentVisual{nullptr};
    wuc::CompositionDrawingSurface m_contentSurface{nullptr};
    wuc::CompositionSurfaceBrush m_contentBrush{nullptr};
    int m_contentSurfW = 0;
    int m_contentSurfH = 0;

    std::vector<MacMenuItem> m_items;
    std::vector<float> m_rowTops;
    std::vector<float> m_rowHeights;

    float m_dpiScale = 1.0f;
    float m_menuW = 190.0f;
    float m_menuH = 100.0f;
    int m_hoveredIdx = -1;
    bool m_active = false;
    int m_resultId = 0;
    ULONGLONG m_openedTick = 0;

    static constexpr float kShadowPad = 12.0f;
    static constexpr float kPadX = 5.0f;
    static constexpr float kPadY = 5.0f;
    static constexpr float kRowH = 30.0f;
    static constexpr float kSepH = 9.0f;
};

}  // namespace litedock

#pragma once

#include "render/GraphicsDevice.h"

namespace litedock {

namespace wuc = winrt::Windows::UI::Composition;

class CompositionHost {
public:
    bool Initialize(HWND hwnd, GraphicsDevice& gfx);
    void SetRenderingDevice(GraphicsDevice& gfx);

    const wuc::Compositor& GetCompositor() const noexcept { return m_compositor; }
    const wuc::ContainerVisual& Root() const noexcept { return m_root; }
    wuc::Desktop::DesktopWindowTarget CreateWindowTarget(HWND hwnd, bool isTopMost);

    wuc::CompositionDrawingSurface CreateDrawingSurface(int width, int height);

    template <typename Fn>
    bool Draw(const wuc::CompositionDrawingSurface& surface, int width, int height, Fn&& fn) {
        if (!surface || width <= 0 || height <= 0) return false;
        auto interop = surface.try_as<ABI::Windows::UI::Composition::ICompositionDrawingSurfaceInterop>();
        if (!interop) return false;

        winrt::com_ptr<ID2D1DeviceContext> ctx;
        POINT offset{};
        HRESULT hr = interop->BeginDraw(nullptr, IID_PPV_ARGS(ctx.put()), &offset);
        if (FAILED(hr) || !ctx) {
            NoteFailure(hr);
            return false;
        }
        ctx->SetTransform(D2D1::Matrix3x2F::Translation(static_cast<float>(offset.x), static_cast<float>(offset.y)));
        ctx->Clear(D2D1::ColorF(0, 0.0f));
        fn(ctx.get());
        hr = interop->EndDraw();
        if (FAILED(hr)) {
            NoteFailure(hr);
            return false;
        }
        return true;
    }

    bool UploadPremultipliedBgra(const wuc::CompositionDrawingSurface& surface, int width, int height, const void* bgra);
    bool ConsumeDeviceLost() noexcept { return m_deviceLost.exchange(false); }

private:
    void NoteFailure(HRESULT hr) noexcept;

    winrt::Windows::System::DispatcherQueueController m_dispatcherController{nullptr};
    wuc::Compositor m_compositor{nullptr};
    wuc::Desktop::DesktopWindowTarget m_target{nullptr};
    wuc::ContainerVisual m_root{nullptr};
    wuc::CompositionGraphicsDevice m_graphicsDevice{nullptr};
    std::atomic<bool> m_deviceLost{false};
};

}  // namespace litedock

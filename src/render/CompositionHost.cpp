#include "pch.h"

#include "core/Log.h"
#include "render/CompositionHost.h"

namespace litedock {

namespace {

void EnableHostBackdropForHwnd(HWND hwnd) {
    if (!hwnd) return;
    constexpr DWORD kDwmwaUseHostBackdropBrush = 17;
    BOOL enable = TRUE;
    const HRESULT hr = DwmSetWindowAttribute(hwnd, kDwmwaUseHostBackdropBrush, &enable, sizeof(enable));
    if (SUCCEEDED(hr)) {
        LD_LOG(L"EnableHostBackdropForHwnd(hwnd=%p): DWMWA_USE_HOSTBACKDROPBRUSH succeeded", hwnd);
        return;
    }

    struct AccentPolicy {
        DWORD accentState;
        DWORD accentFlags;
        DWORD gradientColor;
        DWORD animationId;
    };
    struct WindowCompositionAttribData {
        DWORD attrib;
        PVOID pvData;
        SIZE_T cbData;
    };
    using SetWcaFn = BOOL(WINAPI*)(HWND, WindowCompositionAttribData*);
    if (HMODULE hUser = GetModuleHandleW(L"user32.dll")) {
        if (auto fn = reinterpret_cast<SetWcaFn>(GetProcAddress(hUser, "SetWindowCompositionAttribute"))) {
            AccentPolicy policy{5 /* ACCENT_ENABLE_HOSTBACKDROP */, 0, 0, 0};
            WindowCompositionAttribData data{19 /* WCA_ACCENT_POLICY */, &policy, sizeof(policy)};
            const BOOL ok = fn(hwnd, &data);
            LD_LOG(L"EnableHostBackdropForHwnd(hwnd=%p): WCA fallback ok=%d (dwmHr=0x%08X)",
                   hwnd, ok ? 1 : 0, static_cast<unsigned>(hr));
        }
    }
}

}  // namespace

namespace abi = ABI::Windows::UI::Composition;
using winrt::Windows::Graphics::DirectX::DirectXAlphaMode;
using winrt::Windows::Graphics::DirectX::DirectXPixelFormat;
using winrt::Windows::Graphics::SizeInt32;

bool CompositionHost::Initialize(HWND hwnd, GraphicsDevice& gfx) {
    try {
        if (!winrt::Windows::System::DispatcherQueue::GetForCurrentThread()) {
            DispatcherQueueOptions options{sizeof(DispatcherQueueOptions), DQTYPE_THREAD_CURRENT, DQTAT_COM_NONE};
            winrt::check_hresult(CreateDispatcherQueueController(
                options, reinterpret_cast<ABI::Windows::System::IDispatcherQueueController**>(
                             winrt::put_abi(m_dispatcherController))));
        }

        EnableHostBackdropForHwnd(hwnd);
        m_compositor = wuc::Compositor();
        const auto desktopInterop = m_compositor.as<abi::Desktop::ICompositorDesktopInterop>();
        winrt::check_hresult(desktopInterop->CreateDesktopWindowTarget(
            hwnd, TRUE, reinterpret_cast<abi::Desktop::IDesktopWindowTarget**>(winrt::put_abi(m_target))));

        m_root = m_compositor.CreateContainerVisual();
        m_root.RelativeSizeAdjustment({1.0f, 1.0f});
        m_target.Root(m_root);

        const auto interop = m_compositor.as<abi::ICompositorInterop>();
        winrt::check_hresult(interop->CreateGraphicsDevice(
            gfx.D2DDevice(), reinterpret_cast<abi::ICompositionGraphicsDevice**>(winrt::put_abi(m_graphicsDevice))));
        return true;
    } catch (const winrt::hresult_error& e) {
        LD_LOG(L"CompositionHost::Initialize failed: 0x%08X", static_cast<unsigned>(e.code().value));
        return false;
    }
}

void CompositionHost::SetRenderingDevice(GraphicsDevice& gfx) {
    if (!m_graphicsDevice) return;
    try {
        const auto interop = m_graphicsDevice.as<abi::ICompositionGraphicsDeviceInterop>();
        winrt::check_hresult(interop->SetRenderingDevice(gfx.D2DDevice()));
    } catch (const winrt::hresult_error& e) {
        LD_LOG(L"SetRenderingDevice failed: 0x%08X", static_cast<unsigned>(e.code().value));
    }
}

wuc::Desktop::DesktopWindowTarget CompositionHost::CreateWindowTarget(HWND hwnd, bool isTopMost) {
    wuc::Desktop::DesktopWindowTarget target{nullptr};
    if (!m_compositor || !hwnd) return target;
    try {
        EnableHostBackdropForHwnd(hwnd);
        const auto desktopInterop = m_compositor.as<abi::Desktop::ICompositorDesktopInterop>();
        winrt::check_hresult(desktopInterop->CreateDesktopWindowTarget(
            hwnd, isTopMost ? TRUE : FALSE,
            reinterpret_cast<abi::Desktop::IDesktopWindowTarget**>(winrt::put_abi(target))));
    } catch (const winrt::hresult_error& e) {
        LD_LOG(L"CreateWindowTarget failed: 0x%08X", static_cast<unsigned>(e.code().value));
    }
    return target;
}

wuc::CompositionDrawingSurface CompositionHost::CreateDrawingSurface(int width, int height) {
    if (!m_graphicsDevice) return nullptr;
    try {
        return m_graphicsDevice.CreateDrawingSurface2(
            SizeInt32{std::max(1, width), std::max(1, height)},
            DirectXPixelFormat::B8G8R8A8UIntNormalized,
            DirectXAlphaMode::Premultiplied);
    } catch (const winrt::hresult_error& e) {
        NoteFailure(e.code().value);
        return nullptr;
    }
}

bool CompositionHost::UploadPremultipliedBgra(const wuc::CompositionDrawingSurface& surface, int width, int height,
                                              const void* bgra) {
    return Draw(surface, width, height, [&](ID2D1DeviceContext* ctx) {
        winrt::com_ptr<ID2D1Bitmap1> bitmap;
        const auto props = D2D1::BitmapProperties1(
            D2D1_BITMAP_OPTIONS_NONE, D2D1::PixelFormat(DXGI_FORMAT_B8G8R8A8_UNORM, D2D1_ALPHA_MODE_PREMULTIPLIED));
        if (SUCCEEDED(ctx->CreateBitmap(D2D1::SizeU(static_cast<UINT32>(width), static_cast<UINT32>(height)), bgra,
                                        static_cast<UINT32>(width) * 4, props, bitmap.put()))) {
            ctx->DrawImage(bitmap.get(), D2D1_INTERPOLATION_MODE_NEAREST_NEIGHBOR);
        }
    });
}

void CompositionHost::NoteFailure(HRESULT hr) noexcept {
    LD_LOG(L"Surface draw failed: 0x%08X", static_cast<unsigned>(hr));
    if (hr == DXGI_ERROR_DEVICE_REMOVED || hr == DXGI_ERROR_DEVICE_RESET || hr == D2DERR_RECREATE_TARGET) {
        m_deviceLost = true;
    }
}

}  // namespace litedock

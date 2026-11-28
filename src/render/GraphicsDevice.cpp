#include "pch.h"

#include "core/Log.h"
#include "render/GraphicsDevice.h"

namespace litedock {

bool GraphicsDevice::Initialize() {
    D2D1_FACTORY_OPTIONS opts{};
#ifdef _DEBUG
    opts.debugLevel = D2D1_DEBUG_LEVEL_WARNING;
#endif
    HRESULT hr = D2D1CreateFactory(D2D1_FACTORY_TYPE_SINGLE_THREADED, __uuidof(ID2D1Factory1), &opts,
                                   m_d2dFactory.put_void());
    if (FAILED(hr)) {
        LD_LOG(L"D2D1CreateFactory failed: 0x%08X", static_cast<unsigned>(hr));
        return false;
    }

    hr = DWriteCreateFactory(DWRITE_FACTORY_TYPE_SHARED, __uuidof(IDWriteFactory),
                             reinterpret_cast<IUnknown**>(m_dwriteFactory.put()));
    if (FAILED(hr)) {
        LD_LOG(L"DWriteCreateFactory failed: 0x%08X", static_cast<unsigned>(hr));
        return false;
    }

    hr = CoCreateInstance(CLSID_WICImagingFactory, nullptr, CLSCTX_INPROC_SERVER, IID_PPV_ARGS(m_wicFactory.put()));
    if (FAILED(hr)) {
        LD_LOG(L"WIC factory failed: 0x%08X", static_cast<unsigned>(hr));
        return false;
    }

    return Recreate();
}

bool GraphicsDevice::Recreate() {
    m_d2dDevice = nullptr;
    m_d3dContext = nullptr;
    m_d3dDevice = nullptr;

    constexpr UINT flags = D3D11_CREATE_DEVICE_BGRA_SUPPORT;
    const D3D_FEATURE_LEVEL levels[] = {
        D3D_FEATURE_LEVEL_11_1, D3D_FEATURE_LEVEL_11_0, D3D_FEATURE_LEVEL_10_1, D3D_FEATURE_LEVEL_10_0};

    HRESULT hr = D3D11CreateDevice(nullptr, D3D_DRIVER_TYPE_HARDWARE, nullptr, flags, levels, ARRAYSIZE(levels),
                                   D3D11_SDK_VERSION, m_d3dDevice.put(), nullptr, m_d3dContext.put());
    if (FAILED(hr)) {
        hr = D3D11CreateDevice(nullptr, D3D_DRIVER_TYPE_WARP, nullptr, flags, levels, ARRAYSIZE(levels),
                               D3D11_SDK_VERSION, m_d3dDevice.put(), nullptr, m_d3dContext.put());
    }
    if (FAILED(hr)) {
        LD_LOG(L"D3D11CreateDevice failed: 0x%08X", static_cast<unsigned>(hr));
        return false;
    }

    winrt::com_ptr<IDXGIDevice> dxgiDevice;
    hr = m_d3dDevice->QueryInterface(IID_PPV_ARGS(dxgiDevice.put()));
    if (FAILED(hr)) return false;

    hr = m_d2dFactory->CreateDevice(dxgiDevice.get(), m_d2dDevice.put());
    if (FAILED(hr)) {
        LD_LOG(L"CreateD2DDevice failed: 0x%08X", static_cast<unsigned>(hr));
        return false;
    }
    return true;
}

void GraphicsDevice::Trim() {
    if (!m_d3dDevice) return;
    winrt::com_ptr<IDXGIDevice3> dxgi3;
    if (SUCCEEDED(m_d3dDevice->QueryInterface(IID_PPV_ARGS(dxgi3.put()))) && dxgi3) {
        dxgi3->Trim();
    }
}

}  // namespace litedock

#pragma once

namespace litedock {

class GraphicsDevice {
public:
    bool Initialize();
    bool Recreate();
    void Trim();

    ID3D11Device* D3DDevice() const noexcept { return m_d3dDevice.get(); }
    ID2D1Factory1* D2DFactory() const noexcept { return m_d2dFactory.get(); }
    ID2D1Device* D2DDevice() const noexcept { return m_d2dDevice.get(); }
    IDWriteFactory* DWriteFactory() const noexcept { return m_dwriteFactory.get(); }
    IWICImagingFactory* WicFactory() const noexcept { return m_wicFactory.get(); }

private:
    winrt::com_ptr<ID3D11Device> m_d3dDevice;
    winrt::com_ptr<ID3D11DeviceContext> m_d3dContext;
    winrt::com_ptr<ID2D1Factory1> m_d2dFactory;
    winrt::com_ptr<ID2D1Device> m_d2dDevice;
    winrt::com_ptr<IDWriteFactory> m_dwriteFactory;
    winrt::com_ptr<IWICImagingFactory> m_wicFactory;
};

}  // namespace litedock

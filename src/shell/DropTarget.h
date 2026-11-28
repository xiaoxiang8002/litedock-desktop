#pragma once

#include <oleidl.h>

#include <functional>
#include <string>
#include <vector>

namespace litedock {

class DockDropTarget final : public IDropTarget {
public:
    struct Callbacks {
        std::function<void(POINT screenPt)> onDragEnterOrOver;
        std::function<void()> onDragLeave;
        std::function<void(const std::vector<std::wstring>& paths, POINT screenPt)> onDrop;
    };

    explicit DockDropTarget(Callbacks cb);

    // IUnknown
    HRESULT STDMETHODCALLTYPE QueryInterface(REFIID riid, void** ppv) override;
    ULONG STDMETHODCALLTYPE AddRef() override;
    ULONG STDMETHODCALLTYPE Release() override;

    // IDropTarget
    HRESULT STDMETHODCALLTYPE DragEnter(IDataObject* pDataObj, DWORD grfKeyState, POINTL pt, DWORD* pdwEffect) override;
    HRESULT STDMETHODCALLTYPE DragOver(DWORD grfKeyState, POINTL pt, DWORD* pdwEffect) override;
    HRESULT STDMETHODCALLTYPE DragLeave() override;
    HRESULT STDMETHODCALLTYPE Drop(IDataObject* pDataObj, DWORD grfKeyState, POINTL pt, DWORD* pdwEffect) override;

private:
    static bool HasHDrop(IDataObject* pDataObj);
    static std::vector<std::wstring> ExtractPaths(IDataObject* pDataObj);

    std::atomic<ULONG> m_refCount{1};
    Callbacks m_cb;
    bool m_canAccept = false;
};

}  // namespace litedock

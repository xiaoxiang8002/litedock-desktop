#include "pch.h"

#include "shell/DropTarget.h"

namespace litedock {

DockDropTarget::DockDropTarget(Callbacks cb) : m_cb(std::move(cb)) {}

HRESULT STDMETHODCALLTYPE DockDropTarget::QueryInterface(REFIID riid, void** ppv) {
    if (!ppv) return E_POINTER;
    if (riid == IID_IUnknown || riid == IID_IDropTarget) {
        *ppv = static_cast<IDropTarget*>(this);
        AddRef();
        return S_OK;
    }
    *ppv = nullptr;
    return E_NOINTERFACE;
}

ULONG STDMETHODCALLTYPE DockDropTarget::AddRef() {
    return m_refCount.fetch_add(1) + 1;
}

ULONG STDMETHODCALLTYPE DockDropTarget::Release() {
    const ULONG next = m_refCount.fetch_sub(1) - 1;
    if (next == 0) delete this;
    return next;
}

bool DockDropTarget::HasHDrop(IDataObject* pDataObj) {
    if (!pDataObj) return false;
    FORMATETC fmt{CF_HDROP, nullptr, DVASPECT_CONTENT, -1, TYMED_HGLOBAL};
    return pDataObj->QueryGetData(&fmt) == S_OK;
}

std::vector<std::wstring> DockDropTarget::ExtractPaths(IDataObject* pDataObj) {
    std::vector<std::wstring> out;
    if (!pDataObj) return out;

    FORMATETC fmt{CF_HDROP, nullptr, DVASPECT_CONTENT, -1, TYMED_HGLOBAL};
    STGMEDIUM stg{};
    if (FAILED(pDataObj->GetData(&fmt, &stg))) return out;

    if (stg.tymed == TYMED_HGLOBAL && stg.hGlobal) {
        HDROP hDrop = static_cast<HDROP>(GlobalLock(stg.hGlobal));
        if (hDrop) {
            const UINT count = DragQueryFileW(hDrop, 0xFFFFFFFF, nullptr, 0);
            for (UINT i = 0; i < count; ++i) {
                const UINT len = DragQueryFileW(hDrop, i, nullptr, 0);
                if (len > 0) {
                    // DragQueryFile writes len chars plus the terminator: the buffer must be len + 1.
                    std::wstring p(static_cast<size_t>(len) + 1, L'\0');
                    const UINT copied = DragQueryFileW(hDrop, i, p.data(), len + 1);
                    if (copied == 0) continue;
                    p.resize(copied);
                    out.push_back(std::move(p));
                }
            }
            GlobalUnlock(stg.hGlobal);
        }
    }
    ReleaseStgMedium(&stg);
    return out;
}

HRESULT STDMETHODCALLTYPE DockDropTarget::DragEnter(IDataObject* pDataObj, DWORD, POINTL pt, DWORD* pdwEffect) {
    m_canAccept = HasHDrop(pDataObj);
    if (pdwEffect) *pdwEffect = m_canAccept ? DROPEFFECT_LINK : DROPEFFECT_NONE;
    if (m_canAccept && m_cb.onDragEnterOrOver) {
        m_cb.onDragEnterOrOver(POINT{pt.x, pt.y});
    }
    return S_OK;
}

HRESULT STDMETHODCALLTYPE DockDropTarget::DragOver(DWORD, POINTL pt, DWORD* pdwEffect) {
    if (pdwEffect) *pdwEffect = m_canAccept ? DROPEFFECT_LINK : DROPEFFECT_NONE;
    if (m_canAccept && m_cb.onDragEnterOrOver) {
        m_cb.onDragEnterOrOver(POINT{pt.x, pt.y});
    }
    return S_OK;
}

HRESULT STDMETHODCALLTYPE DockDropTarget::DragLeave() {
    m_canAccept = false;
    if (m_cb.onDragLeave) m_cb.onDragLeave();
    return S_OK;
}

HRESULT STDMETHODCALLTYPE DockDropTarget::Drop(IDataObject* pDataObj, DWORD, POINTL pt, DWORD* pdwEffect) {
    const bool ok = m_canAccept;
    m_canAccept = false;
    if (ok) {
        auto paths = ExtractPaths(pDataObj);
        if (pdwEffect) *pdwEffect = paths.empty() ? DROPEFFECT_NONE : DROPEFFECT_LINK;
        if (m_cb.onDrop && !paths.empty()) {
            m_cb.onDrop(paths, POINT{pt.x, pt.y});
        }
    } else {
        if (pdwEffect) *pdwEffect = DROPEFFECT_NONE;
        if (m_cb.onDragLeave) m_cb.onDragLeave();
    }
    return S_OK;
}

}  // namespace litedock

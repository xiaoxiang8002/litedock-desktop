#include "pch.h"

#include "core/Config.h"
#include "core/Log.h"
#include "render/MacIcons.h"
#include "shell/IconLoader.h"

#include <cstdio>
#include <filesystem>

namespace litedock {

namespace {

constexpr uint32_t kDiskIconMagic = 0x3149444C;  // 'LDI1'
constexpr uint32_t kDiskIconVersion = 1;
constexpr size_t kDiskIconMaxSide = 512;
constexpr size_t kDiskIconMaxFiles = 800;
constexpr size_t kDiskIconTrimTo = 600;

struct DiskIconHeader {
    uint32_t magic = kDiskIconMagic;
    uint32_t version = kDiskIconVersion;
    int32_t width = 0;
    int32_t height = 0;
};

uint64_t Fnv1a64(std::wstring_view text) noexcept {
    uint64_t hash = 1469598103934665603ull;
    for (const wchar_t ch : text) {
        hash ^= static_cast<uint64_t>(ch);
        hash *= 1099511628211ull;
    }
    return hash;
}

bool IsFilesystemPath(const std::wstring& p) noexcept {
    if (p.empty()) return false;
    if (p.rfind(L"shell:", 0) == 0 || p.rfind(L"SHELL:", 0) == 0) return false;
    return p.size() >= 2 && p[1] == L':';
}

// The stamp keeps stale icons out of the cache: a rebuilt or updated exe gets a new key.
std::wstring StampedKey(const std::wstring& cacheKey, const std::wstring& sourcePath) {
    if (!IsFilesystemPath(sourcePath)) return cacheKey;
    std::error_code ec;
    const auto stamp = std::filesystem::last_write_time(sourcePath, ec);
    if (ec) return cacheKey;
    const auto size = std::filesystem::file_size(sourcePath, ec);
    if (ec) return cacheKey;
    return cacheKey + L"|" + std::to_wstring(stamp.time_since_epoch().count()) + L"|" + std::to_wstring(size);
}

std::wstring DiskCachePath(const std::wstring& cacheKey, const std::wstring& sourcePath) {
    const std::wstring dir = ResolveCacheDir();
    if (dir.empty()) return {};
    wchar_t name[32]{};
    swprintf_s(name, L"%016llX.ldi", static_cast<unsigned long long>(Fnv1a64(StampedKey(cacheKey, sourcePath))));
    return (std::filesystem::path(dir) / L"iconcache" / name).wstring();
}

HICON TryGetWindowIcon(HWND hwnd) {
    if (!hwnd || !IsWindow(hwnd)) return nullptr;
    DWORD_PTR res = 0;
    if (SendMessageTimeoutW(hwnd, WM_GETICON, ICON_BIG, 0, SMTO_ABORTIFHUNG | SMTO_BLOCK, 40, &res) && res) {
        return reinterpret_cast<HICON>(res);
    }
    res = 0;
    if (SendMessageTimeoutW(hwnd, WM_GETICON, ICON_SMALL2, 0, SMTO_ABORTIFHUNG | SMTO_BLOCK, 40, &res) && res) {
        return reinterpret_cast<HICON>(res);
    }
    ULONG_PTR clsIcon = GetClassLongPtrW(hwnd, GCLP_HICON);
    if (clsIcon) return reinterpret_cast<HICON>(clsIcon);
    return nullptr;
}

void DrawFolderCountBadge(ID2D1DeviceContext* ctx, IDWriteFactory* dw, int targetPx, int count) {
    if (!ctx || !dw || count < 2) return;
    const float sz = static_cast<float>(targetPx);
    const float r = std::max(7.0f, sz * 0.175f);
    const float cx = sz * 0.80f;
    const float cy = sz * 0.80f;

    winrt::com_ptr<ID2D1SolidColorBrush> shBr, bgBr, rimBr, txtBr;
    ctx->CreateSolidColorBrush(D2D1::ColorF(0.0f, 0.0f, 0.0f, 0.36f), shBr.put());
    ctx->CreateSolidColorBrush(D2D1::ColorF(0.10f, 0.12f, 0.18f, 0.90f), bgBr.put());
    ctx->CreateSolidColorBrush(D2D1::ColorF(1.0f, 1.0f, 1.0f, 0.90f), rimBr.put());
    ctx->CreateSolidColorBrush(D2D1::ColorF(1.0f, 1.0f, 1.0f, 0.98f), txtBr.put());

    if (shBr) ctx->FillEllipse(D2D1::Ellipse({cx, cy + std::max(1.0f, r * 0.12f)}, r + 0.8f, r + 0.8f), shBr.get());
    if (bgBr) ctx->FillEllipse(D2D1::Ellipse({cx, cy}, r, r), bgBr.get());
    if (rimBr) ctx->DrawEllipse(D2D1::Ellipse({cx, cy}, r, r), rimBr.get(), std::max(1.0f, sz * 0.018f));

    const std::wstring text = (count > 99) ? L"99+" : std::to_wstring(count);
    const float fontPx = (text.size() >= 3) ? (r * 0.85f) : ((text.size() == 2) ? (r * 1.00f) : (r * 1.18f));
    winrt::com_ptr<IDWriteTextFormat> fmt;
    if (SUCCEEDED(dw->CreateTextFormat(L"Microsoft YaHei UI", nullptr, DWRITE_FONT_WEIGHT_BOLD,
                                       DWRITE_FONT_STYLE_NORMAL, DWRITE_FONT_STRETCH_NORMAL, fontPx, L"zh-CN",
                                       fmt.put())) &&
        fmt && txtBr) {
        fmt->SetTextAlignment(DWRITE_TEXT_ALIGNMENT_CENTER);
        fmt->SetParagraphAlignment(DWRITE_PARAGRAPH_ALIGNMENT_CENTER);
        fmt->SetWordWrapping(DWRITE_WORD_WRAPPING_NO_WRAP);
        ctx->DrawText(text.c_str(), static_cast<UINT32>(text.size()), fmt.get(),
                      D2D1::RectF(cx - r * 1.25f, cy - r * 1.1f, cx + r * 1.25f, cy + r * 1.1f), txtBr.get());
    }
}

bool IsFilesystemParsingPath(const std::wstring& p) noexcept {
    if (p.empty()) return false;
    if (p.rfind(L"shell:", 0) == 0 || p.rfind(L"SHELL:", 0) == 0) return false;
    return p.find(L'\\') != std::wstring::npos || (p.size() >= 2 && p[1] == L':');
}

bool DecodeWicToRawPixels(IWICImagingFactory* wic, IWICBitmapSource* source, int targetPx, bool frameAsSquircle,
                          IconLoader::RawIconPixels& out) {
    if (!wic || !source) return false;

    winrt::com_ptr<IWICFormatConverter> conv;
    if (FAILED(wic->CreateFormatConverter(conv.put()))) return false;
    if (FAILED(conv->Initialize(source, GUID_WICPixelFormat32bppPBGRA, WICBitmapDitherTypeNone, nullptr, 0.0,
                                WICBitmapPaletteTypeCustom))) {
        return false;
    }

    UINT srcW = 0, srcH = 0;
    conv->GetSize(&srcW, &srcH);
    if (srcW == 0 || srcH == 0) return false;

    const int decodePx = frameAsSquircle ? std::max(32, static_cast<int>(std::round(targetPx * 0.64f))) : targetPx;
    winrt::com_ptr<IWICBitmapSource> finalSrc = conv;
    winrt::com_ptr<IWICBitmapScaler> scaler;
    if (static_cast<int>(srcW) != decodePx || static_cast<int>(srcH) != decodePx) {
        if (SUCCEEDED(wic->CreateBitmapScaler(scaler.put())) &&
            SUCCEEDED(scaler->Initialize(conv.get(), static_cast<UINT>(decodePx), static_cast<UINT>(decodePx),
                                         WICBitmapInterpolationModeFant))) {
            finalSrc = scaler;
        }
    }

    UINT w = 0, h = 0;
    finalSrc->GetSize(&w, &h);
    if (w == 0 || h == 0) return false;
    out.width = static_cast<int>(w);
    out.height = static_cast<int>(h);
    out.pbgra.resize(static_cast<size_t>(w) * h * 4);
    if (FAILED(finalSrc->CopyPixels(nullptr, w * 4, static_cast<UINT>(out.pbgra.size()), out.pbgra.data()))) {
        out.pbgra.clear();
        return false;
    }
    return true;
}

}  // namespace

void IconLoader::Initialize(GraphicsDevice& gfx, CompositionHost& host) {
    m_gfx = &gfx;
    m_host = &host;
    StartWorker();
}

void IconLoader::Shutdown() {
    {
        std::lock_guard<std::mutex> lock(m_reqMutex);
        m_stopWorker.store(true);
        m_requests.clear();
        m_queued.clear();
    }
    m_reqCv.notify_all();
    for (auto& worker : m_workers) {
        if (worker.joinable()) worker.join();
    }
    m_workers.clear();
    SaveRecentDiskPaths();
}

void IconLoader::SetNotifyTarget(HWND hwnd, UINT notifyMessage) {
    m_notifyMessage.store(notifyMessage);
    m_notifyHwnd.store(hwnd);
}

void IconLoader::Clear() {
    m_map.clear();
    m_lru.clear();
    std::lock_guard<std::mutex> lock(m_rawMutex);
    m_rawCache.clear();
}

bool IconLoader::HasDiskCachedIcon(const std::wstring& cacheKey, const std::wstring& sourcePath) {
    const std::wstring path = DiskCachePath(cacheKey, sourcePath);
    if (path.empty()) return false;
    std::error_code ec;
    return std::filesystem::is_regular_file(path, ec);
}

bool IconLoader::LoadDiskCachedIcon(const std::wstring& cacheKey, const std::wstring& sourcePath,
                                    RawIconPixels& out) {
    const std::wstring path = DiskCachePath(cacheKey, sourcePath);
    if (path.empty()) return false;

    FILE* f = nullptr;
    if (_wfopen_s(&f, path.c_str(), L"rb") != 0 || !f) return false;
    DiskIconHeader header{};
    bool ok = fread(&header, sizeof(header), 1, f) == 1;
    if (ok && (header.magic != kDiskIconMagic || header.version != kDiskIconVersion ||
               header.width <= 0 || header.height <= 0 ||
               static_cast<size_t>(header.width) > kDiskIconMaxSide ||
               static_cast<size_t>(header.height) > kDiskIconMaxSide)) {
        ok = false;
    }
    if (ok) {
        const size_t bytes = static_cast<size_t>(header.width) * static_cast<size_t>(header.height) * 4u;
        out.width = header.width;
        out.height = header.height;
        out.pbgra.resize(bytes);
        ok = fread(out.pbgra.data(), 1, bytes, f) == bytes;
        if (!ok) out.pbgra.clear();
    }
    fclose(f);
    if (!ok) {
        DeleteFileW(path.c_str());
        out = {};
    }
    return ok;
}

void IconLoader::StoreDiskCachedIcon(const std::wstring& cacheKey, const std::wstring& sourcePath,
                                     const RawIconPixels& pixels) {
    if (pixels.width <= 0 || pixels.height <= 0 || pixels.pbgra.empty()) return;
    const std::wstring path = DiskCachePath(cacheKey, sourcePath);
    if (path.empty()) return;

    std::error_code ec;
    std::filesystem::create_directories(std::filesystem::path(path).parent_path(), ec);
    if (ec) return;

    const std::wstring tmp = path + L".tmp";
    FILE* f = nullptr;
    if (_wfopen_s(&f, tmp.c_str(), L"wb") != 0 || !f) return;
    const DiskIconHeader header{kDiskIconMagic, kDiskIconVersion, pixels.width, pixels.height};
    bool ok = fwrite(&header, sizeof(header), 1, f) == 1;
    ok = ok && fwrite(pixels.pbgra.data(), 1, pixels.pbgra.size(), f) == pixels.pbgra.size();
    ok = (fflush(f) == 0) && ok;
    fclose(f);
    if (!ok || !MoveFileExW(tmp.c_str(), path.c_str(), MOVEFILE_REPLACE_EXISTING)) {
        DeleteFileW(tmp.c_str());
    }
}

void IconLoader::PruneDiskCache() {
    const std::wstring dir = ResolveCacheDir();
    if (dir.empty()) return;
    const std::filesystem::path iconDir = std::filesystem::path(dir) / L"iconcache";
    std::error_code ec;
    std::vector<std::pair<std::filesystem::file_time_type, std::filesystem::path>> files;
    for (std::filesystem::directory_iterator it(iconDir, ec); !ec && it != std::filesystem::directory_iterator();
         it.increment(ec)) {
        std::error_code fileEc;
        if (!it->is_regular_file(fileEc)) continue;
        files.emplace_back(it->last_write_time(fileEc), it->path());
    }
    if (files.size() <= kDiskIconMaxFiles) return;
    std::sort(files.begin(), files.end(),
              [](const auto& a, const auto& b) { return a.first < b.first; });
    const size_t drop = files.size() - kDiskIconTrimTo;
    for (size_t i = 0; i < drop; ++i) {
        std::error_code delEc;
        std::filesystem::remove(files[i].second, delEc);
    }
    LD_LOG(L"IconLoader: pruned %zu cached icon files", drop);
}

void IconLoader::RememberDiskPath(const std::wstring& path) {
    if (path.empty()) return;
    std::lock_guard<std::mutex> lock(m_usedMutex);
    if (std::find(m_usedDiskPaths.begin(), m_usedDiskPaths.end(), path) != m_usedDiskPaths.end()) return;
    if (m_usedDiskPaths.size() >= 48) m_usedDiskPaths.erase(m_usedDiskPaths.begin());
    m_usedDiskPaths.push_back(path);
}

void IconLoader::SaveRecentDiskPaths() {
    std::vector<std::wstring> paths;
    {
        std::lock_guard<std::mutex> lock(m_usedMutex);
        paths = m_usedDiskPaths;
    }
    if (paths.empty()) return;

    const std::wstring dir = ResolveCacheDir();
    if (dir.empty()) return;
    std::error_code ec;
    std::filesystem::create_directories(dir, ec);
    const std::wstring file = (std::filesystem::path(dir) / L"icon-recent.txt").wstring();

    std::wstring blob;
    blob.reserve(paths.size() * 72);
    for (const auto& p : paths) {
        blob += p;
        blob += L"\r\n";
    }

    HANDLE f = CreateFileW(file.c_str(), GENERIC_WRITE, FILE_SHARE_READ, nullptr, CREATE_ALWAYS,
                           FILE_ATTRIBUTE_NORMAL, nullptr);
    if (f == INVALID_HANDLE_VALUE) return;
    DWORD written = 0;
    WriteFile(f, blob.data(), static_cast<DWORD>(blob.size() * sizeof(wchar_t)), &written, nullptr);
    CloseHandle(f);
}

void IconLoader::StartWorker() {
    if (!m_workers.empty()) return;
    m_stopWorker.store(false);
    // Two is enough to halve a cold boot's icon wall-clock without flooding the shell with parallel
    // namespace calls while Explorer is still starting.
    const unsigned count = std::clamp(std::thread::hardware_concurrency(), 2u, 3u);
    for (unsigned i = 0; i < count; ++i) {
        m_workers.emplace_back([this]() { WorkerLoop(); });
    }
}

void IconLoader::WorkerLoop() {
    const HRESULT hrCom = CoInitializeEx(nullptr, COINIT_MULTITHREADED);
    // Boot-time extractions must never outbid the first frames (or Explorer) for CPU and disk.
    SetThreadPriority(GetCurrentThread(), THREAD_PRIORITY_BELOW_NORMAL);
    std::call_once(m_pruneOnce, [this]() { PruneDiskCache(); });

    winrt::com_ptr<IWICImagingFactory> wic;
    CoCreateInstance(CLSID_WICImagingFactory, nullptr, CLSCTX_INPROC_SERVER, IID_PPV_ARGS(wic.put()));

    for (;;) {
        Request req;
        {
            std::unique_lock<std::mutex> lock(m_reqMutex);
            m_reqCv.wait(lock, [this]() { return m_stopWorker.load() || !m_requests.empty(); });
            if (m_stopWorker.load()) break;
            req = std::move(m_requests.front());
            m_requests.pop_front();
        }

        const int sz = std::clamp(req.pixelSize, 32, 160);
        const std::wstring fullKey =
            NormalizeKey(req.key) + L"@" + std::to_wstring(sz) + (req.useMacIcons ? L"#mac" : L"#win");

        RawIconPixels raw;
        bool extracted = wic && ExtractShellIconPixels(wic.get(), L"", req.path, sz, req.useMacIcons, raw);
        if (!extracted && wic && IsFilesystemPath(req.path)) {
            SHFILEINFOW sfi{};
            if (SHGetFileInfoW(req.path.c_str(), 0, &sfi, sizeof(sfi), SHGFI_ICON | SHGFI_LARGEICON) && sfi.hIcon) {
                winrt::com_ptr<IWICBitmap> bmp;
                if (SUCCEEDED(wic->CreateBitmapFromHICON(sfi.hIcon, bmp.put())) && bmp) {
                    winrt::com_ptr<IWICFormatConverter> conv;
                    if (SUCCEEDED(wic->CreateFormatConverter(conv.put())) &&
                        SUCCEEDED(conv->Initialize(bmp.get(), GUID_WICPixelFormat32bppPBGRA, WICBitmapDitherTypeNone,
                                                   nullptr, 0.0, WICBitmapPaletteTypeCustom))) {
                        UINT w = 0, h = 0;
                        conv->GetSize(&w, &h);
                        if (w > 0 && h > 0) {
                            raw.width = static_cast<int>(w);
                            raw.height = static_cast<int>(h);
                            raw.pbgra.resize(static_cast<size_t>(w) * h * 4);
                            if (FAILED(conv->CopyPixels(nullptr, w * 4, static_cast<UINT>(raw.pbgra.size()),
                                                        raw.pbgra.data()))) {
                                raw.pbgra.clear();
                            } else {
                                extracted = true;
                            }
                        }
                    }
                }
                DestroyIcon(sfi.hIcon);
            }
        }

        if (extracted) {
            {
                std::lock_guard<std::mutex> lock(m_rawMutex);
                if (m_rawCache.size() < kMaxCacheEntries) {
                    m_rawCache[fullKey] = raw;
                }
            }
            StoreDiskCachedIcon(fullKey, req.path, raw);
        } else {
            LD_LOG(L"IconLoader: background extraction failed for %s", req.path.c_str());
        }

        {
            std::lock_guard<std::mutex> lock(m_reqMutex);
            m_queued.erase(fullKey);
        }

        if (extracted) {
            if (HWND target = m_notifyHwnd.load()) {
                if (const UINT msg = m_notifyMessage.load()) {
                    PostMessageW(target, msg, 0, 0);
                }
            }
        }
    }

    if (SUCCEEDED(hrCom)) CoUninitialize();
}

void IconLoader::RequestAppIcon(const std::wstring& key, const std::wstring& path, const std::wstring& name,
                                int pixelSize, bool useMacIcons) {
    if (path.empty()) return;
    const int sz = std::clamp(pixelSize, 32, 160);
    const std::wstring fullKey =
        NormalizeKey(key) + L"@" + std::to_wstring(sz) + (useMacIcons ? L"#mac" : L"#win");

    {
        std::lock_guard<std::mutex> lock(m_rawMutex);
        if (m_rawCache.count(fullKey) > 0) return;
    }
    {
        std::lock_guard<std::mutex> lock(m_reqMutex);
        if (m_stopWorker.load() || !m_queued.insert(fullKey).second) return;
        m_requests.push_back(Request{key, path, name, sz, useMacIcons});
    }
    StartWorker();
    m_reqCv.notify_one();
}

wuc::CompositionDrawingSurface IconLoader::SurfaceFromRawCache(const std::wstring& fullKey, int targetPx,
                                                               bool frameAsSquircle) {
    RawIconPixels raw;
    {
        std::lock_guard<std::mutex> lock(m_rawMutex);
        auto it = m_rawCache.find(fullKey);
        if (it == m_rawCache.end()) return nullptr;
        raw = it->second;
    }
    auto surf = SurfaceFromRawPixels(raw, targetPx, frameAsSquircle);
    if (surf) PutLru(fullKey, surf);
    return surf;
}

wuc::CompositionDrawingSurface IconLoader::GetAppIconCached(const std::wstring& key, const std::wstring& path,
                                                            const std::wstring& name, int pixelSize,
                                                            bool useMacIcons) {
    if (!m_host) return nullptr;
    const int sz = std::clamp(pixelSize, 32, 160);
    const std::wstring fullKey = NormalizeKey(key) + L"@" + std::to_wstring(sz) + (useMacIcons ? L"#mac" : L"#win");

    auto it = m_map.find(fullKey);
    if (it != m_map.end()) {
        m_lru.splice(m_lru.begin(), m_lru, it->second);
        return it->second->surface;
    }

    if (useMacIcons) {
        const std::wstring probe = !path.empty() ? path : key;
        const MacIconKind macKind = IdentifyMacIcon(probe, name, DockItemKind::App);
        if (macKind != MacIconKind::None) {
            if (auto surf = BuildMacSurface(sz, static_cast<int>(macKind))) {
                PutLru(fullKey, surf);
                return surf;
            }
        }
    }

    if (auto surf = SurfaceFromRawCache(fullKey, sz, useMacIcons)) {
        return surf;
    }

    RawIconPixels diskRaw;
    if (LoadDiskCachedIcon(fullKey, path, diskRaw)) {
        RememberDiskPath(DiskCachePath(fullKey, path));
        {
            std::lock_guard<std::mutex> lock(m_rawMutex);
            m_rawCache.emplace(fullKey, diskRaw);
        }
        if (auto surf = SurfaceFromRawPixels(diskRaw, sz, useMacIcons)) {
            PutLru(fullKey, surf);
            return surf;
        }
    }
    return nullptr;
}

void IconLoader::StorePredecodedShellIcon(const std::wstring& cacheKey, const std::wstring& sourcePath,
                                          RawIconPixels&& pixels) {
    if (cacheKey.empty() || pixels.pbgra.empty()) return;
    StoreDiskCachedIcon(cacheKey, sourcePath, pixels);
    std::lock_guard<std::mutex> lock(m_rawMutex);
    if (m_rawCache.size() >= kMaxCacheEntries) return;
    m_rawCache.emplace(cacheKey, std::move(pixels));
}


void IconLoader::PutLru(const std::wstring& cacheKey, const wuc::CompositionDrawingSurface& surf) {
    auto it = m_map.find(cacheKey);
    if (it != m_map.end()) {
        it->second->surface = surf;
        m_lru.splice(m_lru.begin(), m_lru, it->second);
        return;
    }
    if (m_lru.size() >= kMaxCacheEntries) {
        const std::wstring& oldKey = m_lru.back().cacheKey;
        m_map.erase(oldKey);
        m_lru.pop_back();
    }
    m_lru.push_front(CacheEntry{cacheKey, surf});
    m_map[cacheKey] = m_lru.begin();
}

bool IconLoader::ExtractShellIconPixels(IWICImagingFactory* wic, const std::wstring& parsingName,
                                        const std::wstring& targetPath, int pixelSize, bool frameAsSquircle,
                                        RawIconPixels& out) {
    if (!wic) return false;
    const int sz = std::clamp(pixelSize, 32, 160);

    auto extractFromPath = [&](const std::wstring& path) -> bool {
        if (path.empty()) return false;
        winrt::com_ptr<IShellItemImageFactory> factory;
        if (FAILED(SHCreateItemFromParsingName(path.c_str(), nullptr, IID_PPV_ARGS(factory.put()))) || !factory) {
            return false;
        }
        HBITMAP hbmp = nullptr;
        if (FAILED(factory->GetImage(SIZE{sz, sz}, SIIGBF_ICONONLY | SIIGBF_BIGGERSIZEOK, &hbmp)) || !hbmp) {
            return false;
        }
        winrt::com_ptr<IWICBitmap> wicBmp;
        const HRESULT hr = wic->CreateBitmapFromHBITMAP(hbmp, nullptr, WICBitmapUseAlpha, wicBmp.put());
        DeleteObject(hbmp);
        if (FAILED(hr) || !wicBmp) return false;
        return DecodeWicToRawPixels(wic, wicBmp.get(), sz, frameAsSquircle, out);
    };

    if (!parsingName.empty()) {
        const std::wstring shellPath =
            IsFilesystemParsingPath(parsingName) ? parsingName : (L"shell:AppsFolder\\" + parsingName);
        if (extractFromPath(shellPath)) {
            return true;
        }
    }
    if (!targetPath.empty() && extractFromPath(targetPath)) {
        return true;
    }
    return false;
}

bool IconLoader::HasPredecodedShellIcon(const std::wstring& cacheKey) const {
    if (cacheKey.empty()) return false;
    std::lock_guard<std::mutex> lock(m_rawMutex);
    return m_rawCache.count(cacheKey) > 0;
}

wuc::CompositionDrawingSurface IconLoader::SurfaceFromRawPixels(const RawIconPixels& raw, int targetPx,
                                                                bool frameAsSquircle, int folderBadgeCount) {
    if (!m_host || raw.width <= 0 || raw.height <= 0 || raw.pbgra.empty()) return nullptr;
    auto surf = m_host->CreateDrawingSurface(targetPx, targetPx);
    if (!surf) return nullptr;

    if (!frameAsSquircle && folderBadgeCount < 2) {
        m_host->UploadPremultipliedBgra(surf, raw.width, raw.height, raw.pbgra.data());
        return surf;
    }

    m_host->Draw(surf, targetPx, targetPx, [&](ID2D1DeviceContext* ctx) {
        winrt::com_ptr<ID2D1Bitmap1> bmp;
        const auto props = D2D1::BitmapProperties1(
            D2D1_BITMAP_OPTIONS_NONE, D2D1::PixelFormat(DXGI_FORMAT_B8G8R8A8_UNORM, D2D1_ALPHA_MODE_PREMULTIPLIED));
        if (SUCCEEDED(ctx->CreateBitmap(D2D1::SizeU(static_cast<UINT32>(raw.width), static_cast<UINT32>(raw.height)),
                                        raw.pbgra.data(), static_cast<UINT32>(raw.width) * 4u, props, bmp.put())) &&
            bmp) {
            if (frameAsSquircle) {
                DrawFramedWindowsIcon(ctx, bmp.get(), static_cast<float>(targetPx));
            } else {
                const float fSz = static_cast<float>(targetPx);
                ctx->DrawBitmap(bmp.get(), D2D1::RectF(0.0f, 0.0f, fSz, fSz), 1.0f,
                                D2D1_BITMAP_INTERPOLATION_MODE_LINEAR);
            }
        }
        if (folderBadgeCount >= 2 && m_gfx) {
            DrawFolderCountBadge(ctx, m_gfx->DWriteFactory(), targetPx, folderBadgeCount);
        }
    });
    return surf;
}

wuc::CompositionDrawingSurface IconLoader::SurfaceFromWicSource(IWICBitmapSource* source, int targetPx,
                                                                 bool frameAsSquircle) {
    if (!source || !m_gfx || !m_host) return nullptr;
    IWICImagingFactory* wic = m_gfx->WicFactory();
    if (!wic) return nullptr;

    RawIconPixels raw;
    if (!DecodeWicToRawPixels(wic, source, targetPx, frameAsSquircle, raw)) {
        return nullptr;
    }
    return SurfaceFromRawPixels(raw, targetPx, frameAsSquircle, 0);
}

wuc::CompositionDrawingSurface IconLoader::SurfaceFromHBitmap(HBITMAP hbmp, int targetPx, bool frameAsSquircle,
                                                              int folderBadgeCount) {
    if (!hbmp || !m_gfx || !m_host) return nullptr;
    IWICImagingFactory* wic = m_gfx->WicFactory();
    if (!wic) return nullptr;

    winrt::com_ptr<IWICBitmap> wicBmp;
    if (FAILED(wic->CreateBitmapFromHBITMAP(hbmp, nullptr, WICBitmapUseAlpha, wicBmp.put()))) {
        return nullptr;
    }
    RawIconPixels raw;
    if (!DecodeWicToRawPixels(wic, wicBmp.get(), targetPx, frameAsSquircle, raw)) {
        return nullptr;
    }
    return SurfaceFromRawPixels(raw, targetPx, frameAsSquircle, folderBadgeCount);
}

wuc::CompositionDrawingSurface IconLoader::SurfaceFromHIcon(HICON hicon, int targetPx, bool frameAsSquircle) {
    if (!hicon || !m_gfx) return nullptr;
    IWICImagingFactory* wic = m_gfx->WicFactory();
    if (!wic) return nullptr;

    winrt::com_ptr<IWICBitmap> wicBmp;
    if (FAILED(wic->CreateBitmapFromHICON(hicon, wicBmp.put()))) return nullptr;
    return SurfaceFromWicSource(wicBmp.get(), targetPx, frameAsSquircle);
}

wuc::CompositionDrawingSurface IconLoader::BuildMacSurface(int pixelSize, int kindInt, int folderBadgeCount) {
    if (!m_host) return nullptr;
    auto surf = m_host->CreateDrawingSurface(pixelSize, pixelSize);
    if (!surf) return nullptr;
    const MacIconKind kind = static_cast<MacIconKind>(kindInt);
    m_host->Draw(surf, pixelSize, pixelSize, [&](ID2D1DeviceContext* ctx) {
        DrawMacIcon(ctx, kind, static_cast<float>(pixelSize));
        if (folderBadgeCount >= 2 && m_gfx) {
            DrawFolderCountBadge(ctx, m_gfx->DWriteFactory(), pixelSize, folderBadgeCount);
        }
    });
    return surf;
}

wuc::CompositionDrawingSurface IconLoader::GetAppIcon(const std::wstring& key, const std::wstring& path,
                                                      const std::wstring& name, HWND sampleHwnd,
                                                      int pixelSize, bool useMacIcons) {
    if (!m_host) return nullptr;
    const int sz = std::clamp(pixelSize, 32, 160);
    const std::wstring fullKey = NormalizeKey(key) + L"@" + std::to_wstring(sz) + (useMacIcons ? L"#mac" : L"#win");

    if (auto cached = GetAppIconCached(key, path, name, sz, useMacIcons)) {
        return cached;
    }

    wuc::CompositionDrawingSurface surf{nullptr};

    // 1. Prefer IShellItemImageFactory for crisp high-DPI icon
    if (!path.empty()) {
        winrt::com_ptr<IShellItemImageFactory> factory;
        if (SUCCEEDED(SHCreateItemFromParsingName(path.c_str(), nullptr, IID_PPV_ARGS(factory.put())))) {
            HBITMAP hbmp = nullptr;
            if (SUCCEEDED(factory->GetImage(SIZE{sz, sz}, SIIGBF_ICONONLY | SIIGBF_BIGGERSIZEOK, &hbmp)) && hbmp) {
                IWICImagingFactory* wic = m_gfx ? m_gfx->WicFactory() : nullptr;
                winrt::com_ptr<IWICBitmap> wicBmp;
                RawIconPixels raw;
                if (wic && SUCCEEDED(wic->CreateBitmapFromHBITMAP(hbmp, nullptr, WICBitmapUseAlpha, wicBmp.put())) &&
                    wicBmp && DecodeWicToRawPixels(wic, wicBmp.get(), sz, useMacIcons, raw)) {
                    surf = SurfaceFromRawPixels(raw, sz, useMacIcons);
                    StoreDiskCachedIcon(fullKey, path, raw);
                }
                DeleteObject(hbmp);
            }
        }
    }

    // 2. Try running window icon (crucial for UWP / ApplicationFrameHost)
    if (!surf && sampleHwnd) {
        if (HICON wIcon = TryGetWindowIcon(sampleHwnd)) {
            surf = SurfaceFromHIcon(wIcon, sz, useMacIcons);
        }
    }

    // 3. Fallback SHGetFileInfoW
    if (!surf && !path.empty()) {
        SHFILEINFOW sfi{};
        if (SHGetFileInfoW(path.c_str(), 0, &sfi, sizeof(sfi), SHGFI_ICON | SHGFI_LARGEICON) && sfi.hIcon) {
            surf = SurfaceFromHIcon(sfi.hIcon, sz, useMacIcons);
            DestroyIcon(sfi.hIcon);
        }
    }

    if (surf) {
        PutLru(fullKey, surf);
    }
    return surf;
}

wuc::CompositionDrawingSurface IconLoader::GetShellAppIcon(const std::wstring& parsingName,
                                                           const std::wstring& displayName,
                                                           const std::wstring& targetPath,
                                                           int pixelSize, bool useMacIcons, int folderBadgeCount) {
    if (!m_host) return nullptr;
    const int sz = std::clamp(pixelSize, 32, 160);
    const int badge = (folderBadgeCount >= 2) ? folderBadgeCount : 0;
    const std::wstring gpuKey = MakeShellIconCacheKey(parsingName, targetPath, sz, useMacIcons, badge);

    auto it = m_map.find(gpuKey);
    if (it != m_map.end()) {
        m_lru.splice(m_lru.begin(), m_lru, it->second);
        return it->second->surface;
    }

    wuc::CompositionDrawingSurface surf{nullptr};

    if (useMacIcons) {
        const std::wstring probe = !targetPath.empty() ? targetPath : parsingName;
        const MacIconKind macKind = IdentifyMacIcon(probe, displayName, DockItemKind::App);
        if (macKind != MacIconKind::None) {
            surf = BuildMacSurface(sz, static_cast<int>(macKind), badge);
            if (surf) PutLru(gpuKey, surf);
            return surf;
        }
    }

    const std::wstring rawKey = MakeShellIconCacheKey(parsingName, targetPath, sz, useMacIcons, 0);
    RawIconPixels predecoded;
    bool hasPredecoded = false;
    {
        std::lock_guard<std::mutex> lock(m_rawMutex);
        auto rit = m_rawCache.find(rawKey);
        if (rit != m_rawCache.end()) {
            predecoded = rit->second;
            hasPredecoded = true;
        }
    }
    if (hasPredecoded) {
        surf = SurfaceFromRawPixels(predecoded, sz, useMacIcons, badge);
        if (surf) {
            PutLru(gpuKey, surf);
            return surf;
        }
    }

    // Persistent cache: the all-apps grid reopens instantly on the next boot even before the prewarm
    // thread has finished enumerating.
    const std::wstring diskSource = !targetPath.empty() ? targetPath : parsingName;
    {
        RawIconPixels diskRaw;
        if (LoadDiskCachedIcon(rawKey, diskSource, diskRaw)) {
            {
                std::lock_guard<std::mutex> lock(m_rawMutex);
                m_rawCache.emplace(rawKey, diskRaw);
            }
            surf = SurfaceFromRawPixels(diskRaw, sz, useMacIcons, badge);
            if (surf) {
                PutLru(gpuKey, surf);
                return surf;
            }
        }
    }

    auto extractToSurface = [&](const std::wstring& source) {
        if (source.empty() || !m_gfx) return wuc::CompositionDrawingSurface{nullptr};
        winrt::com_ptr<IShellItemImageFactory> factory;
        if (FAILED(SHCreateItemFromParsingName(source.c_str(), nullptr, IID_PPV_ARGS(factory.put())))) {
            return wuc::CompositionDrawingSurface{nullptr};
        }
        HBITMAP hbmp = nullptr;
        if (FAILED(factory->GetImage(SIZE{sz, sz}, SIIGBF_ICONONLY | SIIGBF_BIGGERSIZEOK, &hbmp)) || !hbmp) {
            return wuc::CompositionDrawingSurface{nullptr};
        }
        wuc::CompositionDrawingSurface result{nullptr};
        IWICImagingFactory* wic = m_gfx->WicFactory();
        winrt::com_ptr<IWICBitmap> wicBmp;
        RawIconPixels raw;
        if (wic && SUCCEEDED(wic->CreateBitmapFromHBITMAP(hbmp, nullptr, WICBitmapUseAlpha, wicBmp.put())) &&
            wicBmp && DecodeWicToRawPixels(wic, wicBmp.get(), sz, useMacIcons, raw)) {
            result = SurfaceFromRawPixels(raw, sz, useMacIcons, badge);
            StoreDiskCachedIcon(rawKey, diskSource, raw);
        }
        DeleteObject(hbmp);
        return result;
    };

    if (!parsingName.empty()) {
        surf = extractToSurface(IsFilesystemParsingPath(parsingName) ? parsingName
                                                                    : (L"shell:AppsFolder\\" + parsingName));
    }
    if (!surf && !targetPath.empty()) {
        surf = extractToSurface(targetPath);
    }
    if (surf) {
        PutLru(gpuKey, surf);
    }
    return surf;
}
wuc::CompositionDrawingSurface IconLoader::GetLaunchpadIcon(int pixelSize, bool useMacIcons) {
    const int sz = std::clamp(pixelSize, 32, 160);
    const std::wstring key = L"::launchpad@" + std::to_wstring(sz) + (useMacIcons ? L"#mac" : L"#win");
    auto it = m_map.find(key);
    if (it != m_map.end()) {
        m_lru.splice(m_lru.begin(), m_lru, it->second);
        return it->second->surface;
    }

    auto surf = BuildMacSurface(sz, static_cast<int>(MacIconKind::Launchpad));
    if (surf) PutLru(key, surf);
    return surf;
}

wuc::CompositionDrawingSurface IconLoader::GetRecycleBinIcon(int pixelSize, bool useMacIcons, bool* outIsFull) {
    SHQUERYRBINFO rbInfo{};
    rbInfo.cbSize = sizeof(rbInfo);
    bool isFull = false;
    if (SUCCEEDED(SHQueryRecycleBinW(nullptr, &rbInfo))) {
        isFull = (rbInfo.i64NumItems > 0);
    }
    if (outIsFull) *outIsFull = isFull;

    const int sz = std::clamp(pixelSize, 32, 160);
    const std::wstring key = std::wstring(isFull ? L"::bin_full@" : L"::bin_empty@") +
                             std::to_wstring(sz) + (useMacIcons ? L"#mac" : L"#win");
    auto it = m_map.find(key);
    if (it != m_map.end()) {
        m_lru.splice(m_lru.begin(), m_lru, it->second);
        return it->second->surface;
    }

    wuc::CompositionDrawingSurface surf{nullptr};
    if (useMacIcons) {
        surf = BuildMacSurface(sz, static_cast<int>(isFull ? MacIconKind::TrashFull : MacIconKind::TrashEmpty));
    } else {
        SHSTOCKICONINFO sii{};
        sii.cbSize = sizeof(sii);
        if (SUCCEEDED(SHGetStockIconInfo(isFull ? SIID_RECYCLERFULL : SIID_RECYCLER, SHGFI_ICON | SHGFI_LARGEICON,
                                         &sii)) &&
            sii.hIcon) {
            surf = SurfaceFromHIcon(sii.hIcon, sz, false);
            DestroyIcon(sii.hIcon);
        }
    }
    if (surf) PutLru(key, surf);
    return surf;
}

wuc::CompositionDrawingSurface IconLoader::GetSettingsIcon(int pixelSize, bool useMacIcons) {
    const int sz = std::clamp(pixelSize, 32, 160);
    const std::wstring key = L"::settings@" + std::to_wstring(sz) + (useMacIcons ? L"#mac" : L"#win");
    auto it = m_map.find(key);
    if (it != m_map.end()) {
        m_lru.splice(m_lru.begin(), m_lru, it->second);
        return it->second->surface;
    }
    auto surf = BuildMacSurface(sz, static_cast<int>(MacIconKind::Settings));
    if (surf) PutLru(key, surf);
    return surf;
}

}  // namespace litedock

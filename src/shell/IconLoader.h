#pragma once

#include "core/Config.h"
#include "dock/DockModel.h"
#include "render/CompositionHost.h"

#include <algorithm>
#include <atomic>
#include <condition_variable>
#include <deque>
#include <list>
#include <mutex>
#include <string>
#include <thread>
#include <unordered_map>
#include <unordered_set>
#include <vector>

namespace litedock {

class IconLoader {
public:
    struct RawIconPixels {
        int width = 0;
        int height = 0;
        std::vector<uint8_t> pbgra;
    };

    void Initialize(GraphicsDevice& gfx, CompositionHost& host);
    // Stops the background extraction thread. Safe to call twice.
    void Shutdown();
    void Clear();

    // Where to post notifyMessage once a background extraction has finished.
    void SetNotifyTarget(HWND hwnd, UINT notifyMessage);

    // Fast path only: surface LRU -> raw RAM cache -> on-disk cache. Never enters the shell namespace, so
    // it costs a few milliseconds at most and can run before the first frame is presented.
    wuc::CompositionDrawingSurface GetAppIconCached(const std::wstring& key, const std::wstring& path,
                                                    const std::wstring& name, int pixelSize, bool useMacIcons);
    // Queues a background extraction for a key the fast path missed; notifyMessage is posted when the
    // pixels landed in the RAM/disk cache. Repeated requests for the same key are coalesced.
    void RequestAppIcon(const std::wstring& key, const std::wstring& path, const std::wstring& name,
                        int pixelSize, bool useMacIcons);

    wuc::CompositionDrawingSurface GetAppIcon(const std::wstring& key, const std::wstring& path,
                                              const std::wstring& name, HWND sampleHwnd,
                                              int pixelSize, bool useMacIcons);
    wuc::CompositionDrawingSurface GetShellAppIcon(const std::wstring& parsingName, const std::wstring& displayName,
                                                   const std::wstring& targetPath, int pixelSize, bool useMacIcons,
                                                   int folderBadgeCount = 0);
    wuc::CompositionDrawingSurface GetLaunchpadIcon(int pixelSize, bool useMacIcons);
    wuc::CompositionDrawingSurface GetRecycleBinIcon(int pixelSize, bool useMacIcons, bool* outIsFull = nullptr);
    wuc::CompositionDrawingSurface GetSettingsIcon(int pixelSize, bool useMacIcons);

    static std::wstring MakeShellIconCacheKey(const std::wstring& parsingName, const std::wstring& targetPath,
                                              int pixelSize, bool useMacIcons, int folderBadgeCount = 0) {
        const int sz = std::clamp(pixelSize, 32, 160);
        const std::wstring base = NormalizeKey(!parsingName.empty() ? parsingName : targetPath);
        std::wstring key = L"shell:" + base + L"@" + std::to_wstring(sz) + (useMacIcons ? L"#mac" : L"#win");
        if (folderBadgeCount >= 2) {
            key += L"#f" + std::to_wstring(folderBadgeCount);
        }
        return key;
    }
    static bool ExtractShellIconPixels(IWICImagingFactory* wic, const std::wstring& parsingName,
                                       const std::wstring& targetPath, int pixelSize, bool frameAsSquircle,
                                       RawIconPixels& out);
    void StorePredecodedShellIcon(const std::wstring& cacheKey, const std::wstring& sourcePath,
                                  RawIconPixels&& pixels);
    bool HasPredecodedShellIcon(const std::wstring& cacheKey) const;

    // Persistent icon cache: one raw PBGRA file per key inside %LOCALAPPDATA%\LiteDock\iconcache.
    // Cold boots used to run every icon through the shell namespace (and the AV scanner) again.
    // sourcePath is the icon source (exe / shortcut); its timestamp and size are part of the key, so an
    // updated application invalidates its own entry without any manual cache flush.
    static bool HasDiskCachedIcon(const std::wstring& cacheKey, const std::wstring& sourcePath);
    static bool LoadDiskCachedIcon(const std::wstring& cacheKey, const std::wstring& sourcePath, RawIconPixels& out);
    static void StoreDiskCachedIcon(const std::wstring& cacheKey, const std::wstring& sourcePath,
                                    const RawIconPixels& pixels);

private:
    struct CacheEntry {
        std::wstring cacheKey;
        wuc::CompositionDrawingSurface surface{nullptr};
    };

    struct Request {
        std::wstring key;
        std::wstring path;
        std::wstring name;
        int pixelSize = 48;
        bool useMacIcons = false;
    };

    wuc::CompositionDrawingSurface SurfaceFromRawPixels(const RawIconPixels& raw, int targetPx, bool frameAsSquircle,
                                                        int folderBadgeCount = 0);
    wuc::CompositionDrawingSurface SurfaceFromHBitmap(HBITMAP hbmp, int targetPx, bool frameAsSquircle,
                                                      int folderBadgeCount = 0);
    wuc::CompositionDrawingSurface SurfaceFromHIcon(HICON hicon, int targetPx, bool frameAsSquircle);
    wuc::CompositionDrawingSurface SurfaceFromWicSource(IWICBitmapSource* source, int targetPx, bool frameAsSquircle);
    wuc::CompositionDrawingSurface BuildMacSurface(int pixelSize, int kindInt, int folderBadgeCount = 0);
    void PutLru(const std::wstring& cacheKey, const wuc::CompositionDrawingSurface& surf);

    wuc::CompositionDrawingSurface SurfaceFromRawCache(const std::wstring& fullKey, int targetPx, bool frameAsSquircle);
    void StartWorker();
    // Records a cache file the fast path actually read. Shutdown writes the set to disk so the next
    // start-up can hand exactly those files to the prefetcher.
    void RememberDiskPath(const std::wstring& path);
    void SaveRecentDiskPaths();
    void WorkerLoop();
    void PruneDiskCache();

    GraphicsDevice* m_gfx = nullptr;
    CompositionHost* m_host = nullptr;

    static constexpr size_t kMaxCacheEntries = 256;
    std::list<CacheEntry> m_lru;
    std::unordered_map<std::wstring, std::list<CacheEntry>::iterator> m_map;

    mutable std::mutex m_rawMutex;
    std::unordered_map<std::wstring, RawIconPixels> m_rawCache;

    std::atomic<HWND> m_notifyHwnd{nullptr};
    std::atomic<UINT> m_notifyMessage{0};
    std::mutex m_usedMutex;
    std::vector<std::wstring> m_usedDiskPaths;
    std::mutex m_reqMutex;
    std::condition_variable m_reqCv;
    std::deque<Request> m_requests;
    std::unordered_set<std::wstring> m_queued;
    // A small pool, not one thread: on a cold boot every dock icon is a fresh shell extraction and a
    // single worker serialises seven 30-80 ms calls behind the first frame.
    std::vector<std::thread> m_workers;
    std::once_flag m_pruneOnce;
    std::atomic<bool> m_stopWorker{false};
};

}  // namespace litedock

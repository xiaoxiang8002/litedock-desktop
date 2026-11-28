#pragma once

#include "dock/DockModel.h"

#include <string>

struct ID2D1DeviceContext;
struct ID2D1Bitmap1;

namespace litedock {

enum class MacIconKind {
    None = 0,
    Launchpad,
    Finder,
    Safari,
    Notes,
    Terminal,
    Calculator,
    Settings,
    ActivityMonitor,
    Paint,
    Photos,
    AppStore,
    Mail,
    Camera,
    Screenshot,
    Clock,
    Folder,
    DownloadsFolder,
    TrashEmpty,
    TrashFull,
};

MacIconKind IdentifyMacIcon(const std::wstring& pathOrKey, const std::wstring& name, DockItemKind kind,
                            bool recycleFull = false);

void DrawMacIcon(ID2D1DeviceContext* ctx, MacIconKind kind, float sizePx);

void DrawFramedWindowsIcon(ID2D1DeviceContext* ctx, ID2D1Bitmap1* srcBitmap, float sizePx);

}  // namespace litedock

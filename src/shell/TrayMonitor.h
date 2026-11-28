#pragma once

#include <string>
#include <utility>
#include <vector>

namespace litedock {

struct TrayAppIcon {
    std::wstring key;
    std::wstring name;
    std::wstring exePath;
    DWORD pid = 0;
    bool promoted = true;
    HWND win10TrayHwnd = nullptr;
    UINT win10Uid = 0;
    UINT win10CallbackMsg = 0;

    bool operator==(const TrayAppIcon& o) const noexcept {
        return key == o.key && name == o.name && pid == o.pid && promoted == o.promoted &&
               win10TrayHwnd == o.win10TrayHwnd && win10Uid == o.win10Uid;
    }
};

std::wstring ResolveKnownFolderPrefix(const std::wstring& rawPath);
bool IsIgnoredTrayWindowClass(std::wstring_view className) noexcept;
bool IsTrayHelperExeName(std::wstring_view exeStem) noexcept;
std::wstring ResolveTrayAppTargetExe(const std::wstring& exePath, const std::wstring& displayName);
// Every message-only window of the desktop as (window, process id). EnumWindows cannot see them.
void EnumerateDesktopMessageOnlyWindows(std::vector<std::pair<HWND, DWORD>>& out);
// Lists exactly the tray icons that are registered right now; an icon whose owner exited or removed it is
// gone on the next pass:
//  - Win10 / classic taskbar: read the notification-area toolbars directly.
//  - Win11 XAML taskbar: keep a candidate only when the shell confirms its icon via
//    Shell_NotifyIconGetRect (bar and hidden-icons flyout alike). UI Automation only tells bar icons
//    (own rectangle) from hidden ones (chevron rectangle).
// Computed on a background thread; callers receive the latest snapshot and never block on the shell.
// Kicks the background scan without touching the cache: the caller is the start-up path, where
// even a 500 ms first-pass wait used to sit in front of the first frame.
void StartTrayEnumerationAsync();

std::vector<TrayAppIcon> EnumerateRunningTrayApps();
bool TrayLiveNameMatches(std::wstring_view liveName, const std::vector<std::wstring>& candidates);
std::vector<uint8_t> NormalizeIconBgraBounds(const std::vector<uint8_t>& srcPbgra, int srcW, int srcH, int dstSize);
std::vector<uint8_t> ExtractExeIconBgra(const std::wstring& exePath, IWICImagingFactory* wic, int pixelSize);
std::vector<uint8_t> ConvertBgraToMonochrome(const std::vector<uint8_t>& srcPbgra, int pixelSize, bool darkSurface);
void ActivateTrayApp(const TrayAppIcon& item);
// Closes the app behind a tray icon: graceful close first, then the whole process group is terminated.
void CloseTrayApp(const TrayAppIcon& item);
// Hides an entry from the published snapshot right away, so the bar reacts the moment the user picks
// "close": the icon must not linger for as long as the app takes to die. Cleared automatically once the
// process is gone (or after a safety window if the close did not succeed) so a relaunch shows up again.
void SuppressTrayApp(std::wstring_view key);
// Icons hidden right now: live snapshot entries whose key is in the persistent hide list. That list is a
// preference set and keeps keys of apps that are not running (so they stay hidden when they return), so
// its size is not the number of icons the user cannot see.
size_t CountHiddenTrayIcons(const std::vector<TrayAppIcon>& live, const std::vector<std::wstring>& hiddenKeys);

}  // namespace litedock

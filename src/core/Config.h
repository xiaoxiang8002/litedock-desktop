#pragma once

#include <string>
#include <vector>

namespace litedock {

enum class GlassTheme {
    Auto = 0,
    Dark = 1,
    Light = 2,
};

struct PinnedApp {
    std::wstring name;
    std::wstring path;
    std::wstring args;
    std::wstring appId;
};

std::wstring NormalizeKey(std::wstring_view text);
std::vector<std::wstring> MakeDefaultControlCenterTiles();
bool IsValidControlCenterTileId(std::wstring_view id) noexcept;

struct DockConfig {
    float iconSize = 48.0f;
    bool magnifyEnabled = true;
    float magnifyScale = 1.55f;
    float magnifySigma = 110.0f;
    GlassTheme theme = GlassTheme::Auto;
    float glassOpacity = 0.62f;
    float allAppsTransparency = 0.25f;
    bool hideTaskbar = true;
    bool hideDockOnFullscreen = false;
    bool autoStart = false;
    bool useMacIcons = true;
    bool showTopBar = true;
    bool topBarReserveSpace = true;
    bool topBarTrayCollapsed = false;
    bool topBarOriginalTrayIcons = true;
    bool showLunarCalendar = true;
    bool doNotDisturb = false;
    uint64_t clearedNotifWatermark = 0;
    int bottomMargin = 8;
    std::vector<std::wstring> controlCenterTiles = MakeDefaultControlCenterTiles();
    bool ccShowBrightness = true;
    bool ccShowVolume = true;
    std::vector<PinnedApp> pinned;
    std::vector<std::wstring> hiddenApps;
    std::vector<std::wstring> hiddenTrayApps;

    void Clamp() noexcept;
};

std::wstring ResolveConfigPath();
// %LOCALAPPDATA%\LiteDock\cache: derived data only (icon bitmaps, wallpaper luminance). Losing it costs
// one re-decode, never user settings.
std::wstring ResolveCacheDir();
DockConfig MakeDefaultConfig();
void PopulateDefaultPinned(DockConfig& cfg);

std::string SerializeConfigJson(const DockConfig& cfg);
bool DeserializeConfigJson(std::string_view json, DockConfig& outCfg);

DockConfig LoadConfig(const std::wstring& path);
bool SaveConfig(const std::wstring& path, const DockConfig& cfg);

}  // namespace litedock

#pragma once

#include "core/Config.h"

#include <string>
#include <vector>

namespace litedock {

struct SystemStatusSnapshot {
    float volume = 0.5f;
    bool muted = false;
    bool audioAvailable = false;
    bool networkConnected = false;
    bool wifiConnected = false;
    int wifiSignal = 0;
    bool ethernetConnected = false;
    bool hasBluetooth = false;
    bool bluetoothOn = false;
    bool hasBattery = false;
    bool batteryCharging = false;
    int batteryPercent = 100;
    int batteryLifeSeconds = -1;
    std::wstring clockText;
    std::wstring imeLabel = L"中";

    bool operator==(const SystemStatusSnapshot& o) const noexcept {
        return static_cast<int>(volume * 100.0f + 0.5f) == static_cast<int>(o.volume * 100.0f + 0.5f) &&
               muted == o.muted && audioAvailable == o.audioAvailable &&
               networkConnected == o.networkConnected && wifiConnected == o.wifiConnected &&
               wifiSignal == o.wifiSignal && ethernetConnected == o.ethernetConnected &&
               hasBluetooth == o.hasBluetooth && bluetoothOn == o.bluetoothOn &&
               hasBattery == o.hasBattery && batteryCharging == o.batteryCharging &&
               batteryPercent == o.batteryPercent && batteryLifeSeconds == o.batteryLifeSeconds &&
               clockText == o.clockText && imeLabel == o.imeLabel;
    }
};

struct ActiveAppInfo {
    HWND hwnd = nullptr;
    std::wstring appName = L"桌面";
    std::wstring exePath;
    bool isTopMost = false;
    bool isMaximized = false;
};

struct AudioDeviceInfo {
    std::wstring id;
    std::wstring name;
    bool isDefault = false;
};

struct WifiNetworkInfo {
    std::wstring ssid;
    std::wstring profileName;
    int signalQuality = 0;
    bool connected = false;
    bool secured = false;
    bool hasProfile = false;
};

struct WifiStatusInfo {
    bool hasAdapter = false;
    bool radioOn = false;
    bool connected = false;
    std::wstring interfaceName;
    std::wstring connectedSsid;
    int connectedSignal = 0;
    bool ethernetConnected = false;
    std::wstring ethernetName;
    std::wstring ethernetSpeed;
    std::wstring ethernetIp;
    std::vector<WifiNetworkInfo> networks;
};

struct BluetoothDeviceInfo {
    std::wstring name;
    bool connected = false;
    bool remembered = false;
};

struct BluetoothStatusInfo {
    bool available = false;
    bool radioOn = false;
    std::vector<BluetoothDeviceInfo> devices;
};

struct BrightnessInfo {
    bool supported = false;
    int percent = 100;
};

struct PowerPlanInfo {
    bool available = false;
    std::wstring activeName;
    bool isHighPerformance = false;
};

struct HotspotStatusInfo {
    bool available = false;
    bool enabled = false;
    int clientCount = 0;
};

struct InputMethodProfile {
    DWORD profileType = 0;  // TF_PROFILETYPE_INPUTPROCESSOR or TF_PROFILETYPE_KEYBOARDLAYOUT
    LANGID langId = 0;
    CLSID clsid{};
    GUID guidProfile{};
    HKL hkl = nullptr;
    std::wstring displayName;
    bool active = false;
};

std::wstring FormatTopBarClock(const SYSTEMTIME& st);
float SampleTopBarWallpaperLuminance(IWICImagingFactory* wic);
// Cached result of SampleTopBarWallpaperLuminance for the current wallpaper file. -1 means "unknown"
// (no cache, wallpaper changed, slideshow without a deskWallpaper path).
float LoadCachedWallpaperLuminance();
void StoreWallpaperLuminance(float luma);
bool ResolveTopBarDarkSurface(GlassTheme theme, float wallpaperTopLuma, bool osDarkDefault = false) noexcept;

SystemStatusSnapshot QuerySystemStatus(bool querySlowDevices = true, const SystemStatusSnapshot* prev = nullptr,
                                       HWND activeHwnd = nullptr);

bool SetSystemVolume(float level01);
bool AdjustSystemVolume(float delta);
bool ToggleSystemMute();
std::vector<AudioDeviceInfo> EnumerateAudioOutputDevices();
bool SetDefaultAudioOutputDevice(const std::wstring& deviceId);

WifiStatusInfo QueryWifiStatus(bool triggerScan = false);
bool SetWifiRadioEnabled(bool enable);
bool ConnectWifiNetwork(const WifiNetworkInfo& net, const std::wstring& password = L"");
bool DisconnectWifi();

BluetoothStatusInfo QueryBluetoothStatus();
bool SetBluetoothRadioEnabled(bool enable);

BrightnessInfo QueryMonitorBrightness(HMONITOR monitor);
bool SetMonitorBrightnessPercent(HMONITOR monitor, int percent);

std::wstring QueryInputMethodLabel(HWND targetHwnd);
void ToggleInputMethod(HWND targetHwnd);
std::vector<InputMethodProfile> EnumerateInputMethods(HWND targetHwnd = nullptr);
bool ActivateInputMethodProfile(const InputMethodProfile& prof, HWND targetHwnd = nullptr);

bool IsKeepAwakeEnabled() noexcept;
bool SetKeepAwakeEnabled(bool enable) noexcept;
PowerPlanInfo QueryPowerPlanStatus();
bool CyclePowerPlan();
HotspotStatusInfo QueryHotspotStatus();
bool SetHotspotEnabled(bool enable);
bool AreDesktopIconsVisible();
bool ToggleDesktopIcons();
void OpenDisplayProjectFlyout();
void TurnOffDisplayNow();

ActiveAppInfo QueryActiveAppInfo(const ActiveAppInfo* keepIfOwnProcess = nullptr);
void SnapWindowLeft(HWND hwnd, HMONITOR monitor);
void SnapWindowRight(HWND hwnd, HMONITOR monitor);
void CenterWindowLarge(HWND hwnd, HMONITOR monitor);
void ToggleWindowTopMost(HWND hwnd);
void SendWinKeyCombo(WORD vk);

}  // namespace litedock

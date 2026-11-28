#include "pch.h"

#include "shell/SystemStatus.h"

#include <cstdio>
#include <winsock2.h>
#include <ws2tcpip.h>
#include <iphlpapi.h>
#include <bluetoothapis.h>
#include <endpointvolume.h>
#include <functiondiscoverykeys_devpkey.h>
#include <highlevelmonitorconfigurationapi.h>
#include <imm.h>
#include <mmdeviceapi.h>
#include <msctf.h>
#include <netlistmgr.h>
#include <physicalmonitorenumerationapi.h>
#include <powrprof.h>
#include <wlanapi.h>

#include <winrt/Windows.Devices.Radios.h>
#include <winrt/Windows.Foundation.Collections.h>
#include <winrt/Windows.Networking.Connectivity.h>
#include <winrt/Windows.Networking.NetworkOperators.h>

#include <atomic>
#include <future>
#include <memory>
#include <thread>
#include <chrono>
#include <future>
#include <map>
#include <unordered_set>

namespace litedock {

namespace {

using winrt::Windows::Devices::Radios::Radio;
using winrt::Windows::Devices::Radios::RadioKind;
using winrt::Windows::Devices::Radios::RadioState;

struct __declspec(uuid("f8679f50-850a-41cf-9c72-430f290290c8")) IPolicyConfig : public IUnknown {
    virtual HRESULT STDMETHODCALLTYPE GetMixFormat(PCWSTR, void**) = 0;
    virtual HRESULT STDMETHODCALLTYPE GetDeviceFormat(PCWSTR, INT, void**) = 0;
    virtual HRESULT STDMETHODCALLTYPE ResetDeviceFormat(PCWSTR) = 0;
    virtual HRESULT STDMETHODCALLTYPE SetDeviceFormat(PCWSTR, void*, void*) = 0;
    virtual HRESULT STDMETHODCALLTYPE GetProcessingPeriod(PCWSTR, INT, PINT64, PINT64) = 0;
    virtual HRESULT STDMETHODCALLTYPE SetProcessingPeriod(PCWSTR, PINT64) = 0;
    virtual HRESULT STDMETHODCALLTYPE GetShareMode(PCWSTR, void*) = 0;
    virtual HRESULT STDMETHODCALLTYPE SetShareMode(PCWSTR, void*) = 0;
    virtual HRESULT STDMETHODCALLTYPE GetPropertyValue(PCWSTR, const PROPERTYKEY&, PROPVARIANT*) = 0;
    virtual HRESULT STDMETHODCALLTYPE SetPropertyValue(PCWSTR, const PROPERTYKEY&, PROPVARIANT*) = 0;
    virtual HRESULT STDMETHODCALLTYPE SetDefaultEndpoint(PCWSTR wszDeviceId, ERole role) = 0;
    virtual HRESULT STDMETHODCALLTYPE SetEndpointVisibility(PCWSTR, INT) = 0;
};

struct __declspec(uuid("870af99c-171d-4f9e-af0d-e63df40c2bc9")) CPolicyConfigClient;

std::wstring Utf8ToWide(std::string_view u) {
    if (u.empty()) return {};
    const int n = MultiByteToWideChar(CP_UTF8, 0, u.data(), static_cast<int>(u.size()), nullptr, 0);
    if (n <= 0) return {};
    std::wstring out(static_cast<size_t>(n), L'\0');
    MultiByteToWideChar(CP_UTF8, 0, u.data(), static_cast<int>(u.size()), out.data(), n);
    return out;
}

std::wstring SsidToWide(const DOT11_SSID& ssid) {
    if (ssid.uSSIDLength == 0) return {};
    const size_t len = std::min<size_t>(ssid.uSSIDLength, DOT11_SSID_MAX_LENGTH);
    return Utf8ToWide(std::string_view(reinterpret_cast<const char*>(ssid.ucSSID), len));
}

std::wstring EscapeXml(std::wstring_view in) {
    std::wstring out;
    out.reserve(in.size() + 8);
    for (wchar_t c : in) {
        switch (c) {
            case L'&': out += L"&amp;"; break;
            case L'<': out += L"&lt;"; break;
            case L'>': out += L"&gt;"; break;
            case L'"': out += L"&quot;"; break;
            case L'\'': out += L"&apos;"; break;
            default: out.push_back(c); break;
        }
    }
    return out;
}

std::wstring HexEncodeSsid(const DOT11_SSID& ssid) {
    static constexpr wchar_t kHex[] = L"0123456789ABCDEF";
    std::wstring out;
    const ULONG n = std::min<ULONG>(ssid.uSSIDLength, DOT11_SSID_MAX_LENGTH);
    out.reserve(n * 2);
    for (ULONG i = 0; i < n; ++i) {
        const BYTE b = ssid.ucSSID[i];
        out.push_back(kHex[(b >> 4) & 0xF]);
        out.push_back(kHex[b & 0xF]);
    }
    return out;
}

winrt::com_ptr<IAudioEndpointVolume> GetDefaultAudioEndpointVolume() {
    winrt::com_ptr<IMMDeviceEnumerator> enumerator;
    if (FAILED(CoCreateInstance(__uuidof(MMDeviceEnumerator), nullptr, CLSCTX_INPROC_SERVER,
                                IID_PPV_ARGS(enumerator.put()))) ||
        !enumerator) {
        return nullptr;
    }
    winrt::com_ptr<IMMDevice> device;
    if (FAILED(enumerator->GetDefaultAudioEndpoint(eRender, eConsole, device.put())) || !device) {
        return nullptr;
    }
    winrt::com_ptr<IAudioEndpointVolume> vol;
    if (FAILED(device->Activate(__uuidof(IAudioEndpointVolume), CLSCTX_INPROC_SERVER, nullptr,
                                reinterpret_cast<void**>(vol.put())))) {
        return nullptr;
    }
    return vol;
}

bool QueryNetworkConnected() {
    winrt::com_ptr<INetworkListManager> nlm;
    if (FAILED(CoCreateInstance(__uuidof(NetworkListManager), nullptr, CLSCTX_ALL, IID_PPV_ARGS(nlm.put()))) || !nlm) {
        return false;
    }
    NLM_CONNECTIVITY conn = NLM_CONNECTIVITY_DISCONNECTED;
    if (FAILED(nlm->GetConnectivity(&conn))) return false;
    constexpr int kMask = NLM_CONNECTIVITY_IPV4_INTERNET | NLM_CONNECTIVITY_IPV6_INTERNET |
                          NLM_CONNECTIVITY_IPV4_LOCALNETWORK | NLM_CONNECTIVITY_IPV6_LOCALNETWORK;
    return (static_cast<int>(conn) & kMask) != 0;
}

struct RadioQueryResult {
    bool available = false;
    bool on = false;
};

namespace {

// Runs the WinRT call on its own thread and never joins it. std::async's future blocks in its
// destructor, so a radio query that hangs past the timeout used to freeze the caller (the UI thread)
// anyway - the timeout bought nothing.
template <typename Fn>
auto RunDetached(Fn&& fn) -> std::future<decltype(fn())> {
    using Result = decltype(fn());
    auto task = std::make_shared<std::packaged_task<Result()>>(std::forward<Fn>(fn));
    auto fut = task->get_future();
    std::thread([task]() { (*task)(); }).detach();
    return fut;
}

}  // namespace

RadioQueryResult QueryWinRtRadioState(RadioKind kind) {
    auto fut = RunDetached([kind]() -> RadioQueryResult {
        RadioQueryResult res{};
        try {
            winrt::init_apartment(winrt::apartment_type::multi_threaded);
            auto radios = Radio::GetRadiosAsync().get();
            for (const auto& r : radios) {
                if (r.Kind() == kind) {
                    res.available = true;
                    if (r.State() == RadioState::On) {
                        res.on = true;
                        break;
                    }
                }
            }
        } catch (...) {
        }
        winrt::uninit_apartment();
        return res;
    });
    if (fut.wait_for(std::chrono::milliseconds(1500)) == std::future_status::ready) {
        return fut.get();
    }
    return {};
}

bool SetWinRtRadioState(RadioKind kind, bool enable) {
    auto fut = RunDetached([kind, enable]() -> bool {
        bool ok = false;
        try {
            winrt::init_apartment(winrt::apartment_type::multi_threaded);
            auto radios = Radio::GetRadiosAsync().get();
            for (const auto& r : radios) {
                if (r.Kind() == kind) {
                    const auto status = r.SetStateAsync(enable ? RadioState::On : RadioState::Off).get();
                    if (status == winrt::Windows::Devices::Radios::RadioAccessStatus::Allowed) {
                        ok = true;
                    }
                }
            }
        } catch (...) {
        }
        winrt::uninit_apartment();
        return ok;
    });
    if (fut.wait_for(std::chrono::milliseconds(1500)) == std::future_status::ready) {
        return fut.get();
    }
    return false;
}

bool IsVirtualAdapterDesc(const std::wstring& descLower) {
    static constexpr const wchar_t* kSkip[] = {
        L"hyper-v", L"virtual", L"bluetooth", L"loopback", L"vmware", L"vbox", L"tap", L"wintun", L"wan miniport",
    };
    for (const wchar_t* s : kSkip) {
        if (descLower.find(s) != std::wstring::npos) return true;
    }
    return false;
}

void QueryEthernetAdapter(bool& outConnected, std::wstring& outName, std::wstring& outSpeed, std::wstring& outIp) {
    outConnected = false;
    outName.clear();
    outSpeed.clear();
    outIp.clear();

    ULONG bufLen = 16384;
    std::vector<BYTE> buf(bufLen);
    ULONG flags = GAA_FLAG_SKIP_ANYCAST | GAA_FLAG_SKIP_MULTICAST | GAA_FLAG_SKIP_DNS_SERVER;
    ULONG ret = GetAdaptersAddresses(AF_INET, flags, nullptr,
                                     reinterpret_cast<PIP_ADAPTER_ADDRESSES>(buf.data()), &bufLen);
    if (ret == ERROR_BUFFER_OVERFLOW) {
        buf.resize(bufLen);
        ret = GetAdaptersAddresses(AF_INET, flags, nullptr,
                                   reinterpret_cast<PIP_ADAPTER_ADDRESSES>(buf.data()), &bufLen);
    }
    if (ret != NO_ERROR) return;

    for (auto* aa = reinterpret_cast<PIP_ADAPTER_ADDRESSES>(buf.data()); aa != nullptr; aa = aa->Next) {
        if (aa->IfType != IF_TYPE_ETHERNET_CSMACD || aa->OperStatus != IfOperStatusUp) continue;
        const std::wstring descLow = NormalizeKey(aa->Description ? aa->Description : L"");
        if (IsVirtualAdapterDesc(descLow)) continue;

        outConnected = true;
        outName = (aa->FriendlyName && aa->FriendlyName[0]) ? aa->FriendlyName
                                                            : (aa->Description ? aa->Description : L"以太网");
        const ULONG64 mbps = aa->TransmitLinkSpeed / 1000000ULL;
        wchar_t sp[32]{};
        if (mbps >= 1000ULL) {
            swprintf_s(sp, L"%llu Gbps", static_cast<unsigned long long>(mbps / 1000ULL));
        } else if (mbps > 0) {
            swprintf_s(sp, L"%llu Mbps", static_cast<unsigned long long>(mbps));
        }
        outSpeed = sp;

        for (auto* ua = aa->FirstUnicastAddress; ua != nullptr; ua = ua->Next) {
            if (ua->Address.lpSockaddr && ua->Address.lpSockaddr->sa_family == AF_INET) {
                const auto* sin = reinterpret_cast<const sockaddr_in*>(ua->Address.lpSockaddr);
                wchar_t ipBuf[48]{};
                if (InetNtopW(AF_INET, const_cast<IN_ADDR*>(&sin->sin_addr), ipBuf, ARRAYSIZE(ipBuf))) {
                    outIp = ipBuf;
                    break;
                }
            }
        }
        return;
    }
}

bool IsDesktopShellClass(HWND hwnd) {
    wchar_t cls[64]{};
    if (GetClassNameW(hwnd, cls, ARRAYSIZE(cls)) == 0) return true;
    return wcscmp(cls, L"Progman") == 0 || wcscmp(cls, L"WorkerW") == 0 ||
           wcscmp(cls, L"Shell_TrayWnd") == 0 || wcscmp(cls, L"Shell_SecondaryTrayWnd") == 0;
}

std::wstring ResolveFriendlyAppName(const std::wstring& exePath, HWND hwnd) {
    std::filesystem::path p(exePath);
    const std::wstring stem = p.stem().wstring();
    const std::wstring low = NormalizeKey(stem);

    if (low == L"applicationframehost") {
        wchar_t title[256]{};
        GetWindowTextW(hwnd, title, ARRAYSIZE(title));
        std::wstring t(title);
        if (!t.empty()) return t;
    }

    static constexpr struct {
        const wchar_t* key;
        const wchar_t* label;
    } kNames[] = {
        {L"explorer", L"文件资源管理器"},
        {L"notepad", L"记事本"},
        {L"msedge", L"Microsoft Edge"},
        {L"chrome", L"Google Chrome"},
        {L"firefox", L"Firefox"},
        {L"wt", L"终端"},
        {L"windowsterminal", L"终端"},
        {L"powershell", L"PowerShell"},
        {L"pwsh", L"PowerShell"},
        {L"cmd", L"命令提示符"},
        {L"code", L"Visual Studio Code"},
        {L"taskmgr", L"任务管理器"},
        {L"calc", L"计算器"},
        {L"calculatorapp", L"计算器"},
        {L"mspaint", L"画图"},
        {L"wechat", L"微信"},
        {L"weixin", L"微信"},
        {L"qq", L"QQ"},
        {L"quark", L"夸克"},
        {L"antigravity", L"Antigravity"},
    };
    for (const auto& entry : kNames) {
        if (low == entry.key) return entry.label;
    }

    return stem.empty() ? L"应用" : stem;
}

}  // namespace

std::wstring FormatTopBarClock(const SYSTEMTIME& st) {
    static constexpr const wchar_t* kWeekdays[7] = {L"日", L"一", L"二", L"三", L"四", L"五", L"六"};
    const int wd = (st.wDayOfWeek < 7) ? static_cast<int>(st.wDayOfWeek) : 0;
    wchar_t buf[64]{};
    swprintf_s(buf, L"%u月%u日 周%s  %02u:%02u", st.wMonth, st.wDay, kWeekdays[wd], st.wHour, st.wMinute);
    return buf;
}

float SampleTopBarWallpaperLuminance(IWICImagingFactory* wic) {
    wchar_t path[MAX_PATH]{};
    if (wic && SystemParametersInfoW(SPI_GETDESKWALLPAPER, ARRAYSIZE(path), path, 0) && path[0] != L'\0') {
        try {
            winrt::com_ptr<IWICBitmapDecoder> decoder;
            if (SUCCEEDED(wic->CreateDecoderFromFilename(path, nullptr, GENERIC_READ, WICDecodeMetadataCacheOnDemand,
                                                         decoder.put())) &&
                decoder) {
                winrt::com_ptr<IWICBitmapFrameDecode> frame;
                winrt::com_ptr<IWICBitmapScaler> scaler;
                winrt::com_ptr<IWICFormatConverter> conv;
                if (SUCCEEDED(decoder->GetFrame(0, frame.put())) && frame &&
                    SUCCEEDED(wic->CreateBitmapScaler(scaler.put())) && scaler &&
                    SUCCEEDED(scaler->Initialize(frame.get(), 64, 36, WICBitmapInterpolationModeFant)) &&
                    SUCCEEDED(wic->CreateFormatConverter(conv.put())) && conv &&
                    SUCCEEDED(conv->Initialize(scaler.get(), GUID_WICPixelFormat32bppBGRA, WICBitmapDitherTypeNone,
                                               nullptr, 0.0, WICBitmapPaletteTypeCustom))) {
                    std::vector<BYTE> px(64 * 36 * 4);
                    if (SUCCEEDED(conv->CopyPixels(nullptr, 64 * 4, static_cast<UINT>(px.size()), px.data()))) {
                        double sumLuma = 0.0;
                        int count = 0;
                        for (int y = 0; y < 3; ++y) {
                            for (int x = 0; x < 64; ++x) {
                                const size_t off = static_cast<size_t>((y * 64 + x) * 4);
                                const double b = px[off + 0] / 255.0;
                                const double g = px[off + 1] / 255.0;
                                const double r = px[off + 2] / 255.0;
                                sumLuma += (0.2126 * r + 0.7152 * g + 0.0722 * b);
                                ++count;
                            }
                        }
                        if (count > 0) {
                            return static_cast<float>(sumLuma / static_cast<double>(count));
                        }
                    }
                }
            }
        } catch (...) {
        }
    }

    const COLORREF cr = GetSysColor(COLOR_DESKTOP);
    const double r = GetRValue(cr) / 255.0;
    const double g = GetGValue(cr) / 255.0;
    const double b = GetBValue(cr) / 255.0;
    return static_cast<float>(0.2126 * r + 0.7152 * g + 0.0722 * b);
}

namespace {

std::wstring WallpaperLumaCachePath() {
    const std::wstring dir = ResolveCacheDir();
    if (dir.empty()) return {};
    return (std::filesystem::path(dir) / L"wallpaper.luma").wstring();
}

// Identity of the current wallpaper: file path + write timestamp. A changed wallpaper (or a new one from
// a slideshow folder) invalidates the cached luminance automatically.
bool CurrentWallpaperStamp(std::wstring& outPath, unsigned long long& outStamp) {
    wchar_t path[MAX_PATH]{};
    if (!SystemParametersInfoW(SPI_GETDESKWALLPAPER, ARRAYSIZE(path), path, 0) || path[0] == L'\0') {
        return false;
    }
    std::error_code ec;
    const auto stamp = std::filesystem::last_write_time(path, ec);
    if (ec) return false;
    outPath = path;
    outStamp = static_cast<unsigned long long>(stamp.time_since_epoch().count());
    return true;
}

}  // namespace

float LoadCachedWallpaperLuminance() {
    std::wstring path;
    unsigned long long stamp = 0;
    if (!CurrentWallpaperStamp(path, stamp)) return -1.0f;
    const std::wstring cachePath = WallpaperLumaCachePath();
    if (cachePath.empty()) return -1.0f;

    FILE* f = nullptr;
    if (_wfopen_s(&f, cachePath.c_str(), L"r, ccs=UTF-8") != 0 || !f) return -1.0f;
    unsigned long long cachedStamp = 0;
    double cachedLuma = -1.0;
    wchar_t cachedPath[MAX_PATH]{};
    const int fields = fwscanf_s(f, L"%llu|%lf|%[^\n]", &cachedStamp, &cachedLuma,
                                 cachedPath, static_cast<unsigned>(_countof(cachedPath)));
    fclose(f);
    if (fields != 3 || cachedStamp != stamp || cachedLuma < 0.0 || cachedLuma > 1.0) return -1.0f;
    if (path != cachedPath) return -1.0f;
    return static_cast<float>(cachedLuma);
}

void StoreWallpaperLuminance(float luma) {
    if (luma < 0.0f || luma > 1.0f) return;
    std::wstring path;
    unsigned long long stamp = 0;
    if (!CurrentWallpaperStamp(path, stamp)) return;
    const std::wstring cachePath = WallpaperLumaCachePath();
    if (cachePath.empty()) return;

    FILE* f = nullptr;
    if (_wfopen_s(&f, cachePath.c_str(), L"w, ccs=UTF-8") != 0 || !f) return;
    fwprintf(f, L"%llu|%.4f|%s\n", stamp, static_cast<double>(luma), path.c_str());
    fclose(f);
}

bool ResolveTopBarDarkSurface(GlassTheme theme, float wallpaperTopLuma, bool osDarkDefault) noexcept {    if (theme == GlassTheme::Dark) return true;
    if (theme == GlassTheme::Light) return false;
    if (wallpaperTopLuma >= 0.0f) {
        return wallpaperTopLuma < 0.58f;
    }
    return osDarkDefault;
}

SystemStatusSnapshot QuerySystemStatus(bool querySlowDevices, const SystemStatusSnapshot* prev, HWND activeHwnd) {
    SystemStatusSnapshot out;
    if (prev) out = *prev;

    SYSTEMTIME st{};
    GetLocalTime(&st);
    out.clockText = FormatTopBarClock(st);
    out.imeLabel = QueryInputMethodLabel(activeHwnd);

    if (!querySlowDevices && prev) {
        return out;
    }

    if (auto ep = GetDefaultAudioEndpointVolume()) {
        float vol = 0.5f;
        BOOL muted = FALSE;
        if (SUCCEEDED(ep->GetMasterVolumeLevelScalar(&vol))) {
            out.volume = std::clamp(vol, 0.0f, 1.0f);
            out.audioAvailable = true;
        }
        if (SUCCEEDED(ep->GetMute(&muted))) {
            out.muted = (muted != FALSE);
        }
    } else {
        out.audioAvailable = false;
    }

    out.networkConnected = QueryNetworkConnected();

    bool ethUp = false;
    std::wstring ethName, ethSpeed, ethIp;
    QueryEthernetAdapter(ethUp, ethName, ethSpeed, ethIp);
    out.ethernetConnected = ethUp;

    out.wifiConnected = false;
    out.wifiSignal = 0;
    HANDLE hWlan = nullptr;
    DWORD negVer = 0;
    if (WlanOpenHandle(2, nullptr, &negVer, &hWlan) == ERROR_SUCCESS && hWlan) {
        PWLAN_INTERFACE_INFO_LIST pIfList = nullptr;
        if (WlanEnumInterfaces(hWlan, nullptr, &pIfList) == ERROR_SUCCESS && pIfList && pIfList->dwNumberOfItems > 0) {
            const GUID guid = pIfList->InterfaceInfo[0].InterfaceGuid;
            if (pIfList->InterfaceInfo[0].isState == wlan_interface_state_connected) {
                DWORD sz = 0;
                PWLAN_CONNECTION_ATTRIBUTES pAttr = nullptr;
                if (WlanQueryInterface(hWlan, &guid, wlan_intf_opcode_current_connection, nullptr, &sz,
                                       reinterpret_cast<PVOID*>(&pAttr), nullptr) == ERROR_SUCCESS &&
                    pAttr) {
                    if (pAttr->isState == wlan_interface_state_connected) {
                        out.wifiConnected = true;
                        out.wifiSignal = static_cast<int>(pAttr->wlanAssociationAttributes.wlanSignalQuality);
                    }
                    WlanFreeMemory(pAttr);
                }
            }
        }
        if (pIfList) WlanFreeMemory(pIfList);
        WlanCloseHandle(hWlan, nullptr);
    }

    const RadioQueryResult bt = QueryWinRtRadioState(RadioKind::Bluetooth);
    if (bt.available) {
        out.hasBluetooth = true;
        out.bluetoothOn = bt.on;
    } else {
        BLUETOOTH_FIND_RADIO_PARAMS bfp{sizeof(bfp)};
        HANDLE hRadio = nullptr;
        HBLUETOOTH_RADIO_FIND hFind = BluetoothFindFirstRadio(&bfp, &hRadio);
        if (hFind) {
            out.hasBluetooth = true;
            out.bluetoothOn = true;
            if (hRadio) CloseHandle(hRadio);
            BluetoothFindRadioClose(hFind);
        } else {
            out.hasBluetooth = false;
            out.bluetoothOn = false;
        }
    }

    SYSTEM_POWER_STATUS sps{};
    if (GetSystemPowerStatus(&sps) && (sps.BatteryFlag & 128) == 0 && sps.BatteryLifePercent <= 100) {
        out.hasBattery = true;
        out.batteryCharging = (sps.ACLineStatus == 1);
        out.batteryPercent = static_cast<int>(sps.BatteryLifePercent);
        out.batteryLifeSeconds = (sps.BatteryLifeTime != 0xFFFFFFFFu && !out.batteryCharging)
                                     ? static_cast<int>(sps.BatteryLifeTime)
                                     : -1;
    } else {
        out.hasBattery = false;
        out.batteryCharging = false;
        out.batteryPercent = 100;
        out.batteryLifeSeconds = -1;
    }

    return out;
}

bool SetSystemVolume(float level01) {
    auto ep = GetDefaultAudioEndpointVolume();
    if (!ep) return false;
    const float clamped = std::clamp(level01, 0.0f, 1.0f);
    const HRESULT hr = ep->SetMasterVolumeLevelScalar(clamped, nullptr);
    if (SUCCEEDED(hr) && clamped > 0.01f) {
        ep->SetMute(FALSE, nullptr);
    }
    return SUCCEEDED(hr);
}

bool AdjustSystemVolume(float delta) {
    auto ep = GetDefaultAudioEndpointVolume();
    if (!ep) return false;
    float cur = 0.5f;
    if (FAILED(ep->GetMasterVolumeLevelScalar(&cur))) return false;
    const float next = std::clamp(cur + delta, 0.0f, 1.0f);
    const HRESULT hr = ep->SetMasterVolumeLevelScalar(next, nullptr);
    if (SUCCEEDED(hr) && next > 0.01f) {
        ep->SetMute(FALSE, nullptr);
    }
    return SUCCEEDED(hr);
}

bool ToggleSystemMute() {
    auto ep = GetDefaultAudioEndpointVolume();
    if (!ep) return false;
    BOOL muted = FALSE;
    if (FAILED(ep->GetMute(&muted))) return false;
    return SUCCEEDED(ep->SetMute(muted ? FALSE : TRUE, nullptr));
}

std::vector<AudioDeviceInfo> EnumerateAudioOutputDevices() {
    std::vector<AudioDeviceInfo> devices;
    winrt::com_ptr<IMMDeviceEnumerator> enumerator;
    if (FAILED(CoCreateInstance(__uuidof(MMDeviceEnumerator), nullptr, CLSCTX_INPROC_SERVER,
                                IID_PPV_ARGS(enumerator.put()))) ||
        !enumerator) {
        return devices;
    }

    std::wstring defaultId;
    winrt::com_ptr<IMMDevice> defDev;
    if (SUCCEEDED(enumerator->GetDefaultAudioEndpoint(eRender, eConsole, defDev.put())) && defDev) {
        LPWSTR rawId = nullptr;
        if (SUCCEEDED(defDev->GetId(&rawId)) && rawId) {
            defaultId = rawId;
            CoTaskMemFree(rawId);
        }
    }

    winrt::com_ptr<IMMDeviceCollection> col;
    if (FAILED(enumerator->EnumAudioEndpoints(eRender, DEVICE_STATE_ACTIVE, col.put())) || !col) {
        return devices;
    }

    UINT count = 0;
    if (FAILED(col->GetCount(&count))) return devices;
    for (UINT i = 0; i < count; ++i) {
        winrt::com_ptr<IMMDevice> dev;
        if (FAILED(col->Item(i, dev.put())) || !dev) continue;

        AudioDeviceInfo info;
        LPWSTR rawId = nullptr;
        if (SUCCEEDED(dev->GetId(&rawId)) && rawId) {
            info.id = rawId;
            CoTaskMemFree(rawId);
        }
        info.isDefault = (!defaultId.empty() && _wcsicmp(info.id.c_str(), defaultId.c_str()) == 0);

        winrt::com_ptr<IPropertyStore> ps;
        if (SUCCEEDED(dev->OpenPropertyStore(STGM_READ, ps.put())) && ps) {
            PROPVARIANT pv{};
            if (SUCCEEDED(ps->GetValue(PKEY_Device_FriendlyName, &pv))) {
                if (pv.vt == VT_LPWSTR && pv.pwszVal) {
                    info.name = pv.pwszVal;
                }
                PropVariantClear(&pv);
            }
        }
        if (info.name.empty()) info.name = L"扬声器";
        if (!info.id.empty()) devices.push_back(std::move(info));
    }
    return devices;
}

bool SetDefaultAudioOutputDevice(const std::wstring& deviceId) {
    if (deviceId.empty()) return false;
    winrt::com_ptr<IPolicyConfig> pc;
    if (FAILED(CoCreateInstance(__uuidof(CPolicyConfigClient), nullptr, CLSCTX_ALL, IID_PPV_ARGS(pc.put()))) || !pc) {
        return false;
    }
    const HRESULT hr1 = pc->SetDefaultEndpoint(deviceId.c_str(), eConsole);
    pc->SetDefaultEndpoint(deviceId.c_str(), eMultimedia);
    pc->SetDefaultEndpoint(deviceId.c_str(), eCommunications);
    return SUCCEEDED(hr1);
}

WifiStatusInfo QueryWifiStatus(bool triggerScan) {
    WifiStatusInfo info;
    QueryEthernetAdapter(info.ethernetConnected, info.ethernetName, info.ethernetSpeed, info.ethernetIp);

    HANDLE hWlan = nullptr;
    DWORD negVer = 0;
    if (WlanOpenHandle(2, nullptr, &negVer, &hWlan) != ERROR_SUCCESS || !hWlan) {
        return info;
    }

    PWLAN_INTERFACE_INFO_LIST pIfList = nullptr;
    if (WlanEnumInterfaces(hWlan, nullptr, &pIfList) == ERROR_SUCCESS && pIfList && pIfList->dwNumberOfItems > 0) {
        info.hasAdapter = true;
        const auto& iface = pIfList->InterfaceInfo[0];
        const GUID guid = iface.InterfaceGuid;
        info.interfaceName = iface.strInterfaceDescription;

        DWORD sz = 0;
        PWLAN_RADIO_STATE pRadio = nullptr;
        if (WlanQueryInterface(hWlan, &guid, wlan_intf_opcode_radio_state, nullptr, &sz,
                               reinterpret_cast<PVOID*>(&pRadio), nullptr) == ERROR_SUCCESS &&
            pRadio) {
            for (DWORD i = 0; i < pRadio->dwNumberOfPhys; ++i) {
                if (pRadio->PhyRadioState[i].dot11SoftwareRadioState == dot11_radio_state_on &&
                    pRadio->PhyRadioState[i].dot11HardwareRadioState == dot11_radio_state_on) {
                    info.radioOn = true;
                    break;
                }
            }
            WlanFreeMemory(pRadio);
        } else {
            const RadioQueryResult rq = QueryWinRtRadioState(RadioKind::WiFi);
            info.radioOn = rq.available ? rq.on : (iface.isState != wlan_interface_state_not_ready);
        }

        if (triggerScan && info.radioOn) {
            WlanScan(hWlan, &guid, nullptr, nullptr, nullptr);
        }

        if (iface.isState == wlan_interface_state_connected) {
            PWLAN_CONNECTION_ATTRIBUTES pAttr = nullptr;
            if (WlanQueryInterface(hWlan, &guid, wlan_intf_opcode_current_connection, nullptr, &sz,
                                   reinterpret_cast<PVOID*>(&pAttr), nullptr) == ERROR_SUCCESS &&
                pAttr) {
                if (pAttr->isState == wlan_interface_state_connected) {
                    info.connected = true;
                    info.connectedSsid = SsidToWide(pAttr->wlanAssociationAttributes.dot11Ssid);
                    info.connectedSignal = static_cast<int>(pAttr->wlanAssociationAttributes.wlanSignalQuality);
                }
                WlanFreeMemory(pAttr);
            }
        }

        if (info.radioOn) {
            PWLAN_AVAILABLE_NETWORK_LIST pNetList = nullptr;
            if (WlanGetAvailableNetworkList(hWlan, &guid, WLAN_AVAILABLE_NETWORK_INCLUDE_ALL_MANUAL_HIDDEN_PROFILES,
                                            nullptr, &pNetList) == ERROR_SUCCESS &&
                pNetList) {
                std::map<std::wstring, WifiNetworkInfo> bySsid;
                for (DWORD i = 0; i < pNetList->dwNumberOfItems; ++i) {
                    const auto& n = pNetList->Network[i];
                    std::wstring ssid = SsidToWide(n.dot11Ssid);
                    if (ssid.empty()) continue;

                    WifiNetworkInfo item;
                    item.ssid = ssid;
                    item.profileName = n.strProfileName;
                    item.signalQuality = static_cast<int>(n.wlanSignalQuality);
                    item.connected = (n.dwFlags & WLAN_AVAILABLE_NETWORK_CONNECTED) != 0;
                    item.hasProfile = (n.dwFlags & WLAN_AVAILABLE_NETWORK_HAS_PROFILE) != 0;
                    item.secured = (n.bSecurityEnabled != FALSE);

                    auto it = bySsid.find(ssid);
                    if (it == bySsid.end()) {
                        bySsid.emplace(std::move(ssid), std::move(item));
                    } else {
                        auto& cur = it->second;
                        if (item.connected) cur.connected = true;
                        if (item.hasProfile && !cur.hasProfile) {
                            cur.hasProfile = true;
                            cur.profileName = item.profileName;
                        }
                        if (item.signalQuality > cur.signalQuality) cur.signalQuality = item.signalQuality;
                    }
                }
                for (auto& [k, v] : bySsid) {
                    info.networks.push_back(std::move(v));
                }
                std::sort(info.networks.begin(), info.networks.end(),
                          [](const WifiNetworkInfo& a, const WifiNetworkInfo& b) {
                              if (a.connected != b.connected) return a.connected > b.connected;
                              if (a.hasProfile != b.hasProfile) return a.hasProfile > b.hasProfile;
                              if (a.signalQuality != b.signalQuality) return a.signalQuality > b.signalQuality;
                              return a.ssid < b.ssid;
                          });
                WlanFreeMemory(pNetList);
            }
        }
    }

    if (pIfList) WlanFreeMemory(pIfList);
    WlanCloseHandle(hWlan, nullptr);
    return info;
}

bool SetWifiRadioEnabled(bool enable) {
    bool setViaWlan = false;
    HANDLE hWlan = nullptr;
    DWORD negVer = 0;
    if (WlanOpenHandle(2, nullptr, &negVer, &hWlan) == ERROR_SUCCESS && hWlan) {
        PWLAN_INTERFACE_INFO_LIST pIfList = nullptr;
        if (WlanEnumInterfaces(hWlan, nullptr, &pIfList) == ERROR_SUCCESS && pIfList && pIfList->dwNumberOfItems > 0) {
            const GUID guid = pIfList->InterfaceInfo[0].InterfaceGuid;
            DWORD sz = 0;
            PWLAN_RADIO_STATE pRadio = nullptr;
            if (WlanQueryInterface(hWlan, &guid, wlan_intf_opcode_radio_state, nullptr, &sz,
                                   reinterpret_cast<PVOID*>(&pRadio), nullptr) == ERROR_SUCCESS &&
                pRadio) {
                for (DWORD i = 0; i < pRadio->dwNumberOfPhys; ++i) {
                    WLAN_PHY_RADIO_STATE phy{};
                    phy.dwPhyIndex = pRadio->PhyRadioState[i].dwPhyIndex;
                    phy.dot11HardwareRadioState = pRadio->PhyRadioState[i].dot11HardwareRadioState;
                    phy.dot11SoftwareRadioState = enable ? dot11_radio_state_on : dot11_radio_state_off;
                    if (WlanSetInterface(hWlan, &guid, wlan_intf_opcode_radio_state, sizeof(phy), &phy, nullptr) ==
                        ERROR_SUCCESS) {
                        setViaWlan = true;
                    }
                }
                WlanFreeMemory(pRadio);
            } else {
                WLAN_PHY_RADIO_STATE phy{};
                phy.dwPhyIndex = 0;
                phy.dot11SoftwareRadioState = enable ? dot11_radio_state_on : dot11_radio_state_off;
                if (WlanSetInterface(hWlan, &guid, wlan_intf_opcode_radio_state, sizeof(phy), &phy, nullptr) ==
                    ERROR_SUCCESS) {
                    setViaWlan = true;
                }
            }
        }
        if (pIfList) WlanFreeMemory(pIfList);
        WlanCloseHandle(hWlan, nullptr);
    }

    if (setViaWlan) return true;
    return SetWinRtRadioState(RadioKind::WiFi, enable);
}

bool ConnectWifiNetwork(const WifiNetworkInfo& net, const std::wstring& password) {
    if (net.ssid.empty()) return false;
    HANDLE hWlan = nullptr;
    DWORD negVer = 0;
    if (WlanOpenHandle(2, nullptr, &negVer, &hWlan) != ERROR_SUCCESS || !hWlan) return false;

    bool ok = false;
    PWLAN_INTERFACE_INFO_LIST pIfList = nullptr;
    if (WlanEnumInterfaces(hWlan, nullptr, &pIfList) == ERROR_SUCCESS && pIfList && pIfList->dwNumberOfItems > 0) {
        const GUID guid = pIfList->InterfaceInfo[0].InterfaceGuid;
        std::wstring profileToUse = net.profileName;

        if (!net.hasProfile || profileToUse.empty() || !password.empty()) {
            const std::wstring escSsid = EscapeXml(net.ssid);
            DOT11_SSID dotSsid{};
            const int utf8Len = WideCharToMultiByte(CP_UTF8, 0, net.ssid.c_str(), static_cast<int>(net.ssid.size()),
                                                    reinterpret_cast<char*>(dotSsid.ucSSID), DOT11_SSID_MAX_LENGTH,
                                                    nullptr, nullptr);
            if (utf8Len > 0) {
                dotSsid.uSSIDLength = static_cast<ULONG>(utf8Len);
                std::wstring xml =
                    L"<?xml version=\"1.0\"?>\n"
                    L"<WLANProfile xmlns=\"http://www.microsoft.com/networking/WLAN/profile/v1\">\n"
                    L"  <name>" + escSsid + L"</name>\n"
                    L"  <SSIDConfig><SSID><hex>" + HexEncodeSsid(dotSsid) + L"</hex><name>" + escSsid +
                    L"</name></SSID></SSIDConfig>\n"
                    L"  <connectionType>ESS</connectionType>\n"
                    L"  <connectionMode>auto</connectionMode>\n"
                    L"  <MSM><security>\n";
                if (net.secured && !password.empty()) {
                    xml += L"    <authEncryption><authentication>WPA2PSK</authentication><encryption>AES</encryption>"
                           L"<useOneX>false</useOneX></authEncryption>\n"
                           L"    <sharedKey><keyType>passPhrase</keyType><protected>false</protected><keyMaterial>" +
                           EscapeXml(password) + L"</keyMaterial></sharedKey>\n";
                } else {
                    xml += L"    <authEncryption><authentication>open</authentication><encryption>none</encryption>"
                           L"<useOneX>false</useOneX></authEncryption>\n";
                }
                xml += L"  </security></MSM>\n</WLANProfile>\n";

                DWORD reasonCode = 0;
                if (WlanSetProfile(hWlan, &guid, 0, xml.c_str(), nullptr, TRUE, nullptr, &reasonCode) ==
                    ERROR_SUCCESS) {
                    profileToUse = net.ssid;
                }
            }
        }

        if (!profileToUse.empty()) {
            WLAN_CONNECTION_PARAMETERS params{};
            params.wlanConnectionMode = wlan_connection_mode_profile;
            params.strProfile = profileToUse.c_str();
            params.pDot11Ssid = nullptr;
            params.pDesiredBssidList = nullptr;
            params.dot11BssType = dot11_BSS_type_infrastructure;
            params.dwFlags = 0;
            ok = (WlanConnect(hWlan, &guid, &params, nullptr) == ERROR_SUCCESS);
        }
    }

    if (pIfList) WlanFreeMemory(pIfList);
    WlanCloseHandle(hWlan, nullptr);
    return ok;
}

bool DisconnectWifi() {
    HANDLE hWlan = nullptr;
    DWORD negVer = 0;
    if (WlanOpenHandle(2, nullptr, &negVer, &hWlan) != ERROR_SUCCESS || !hWlan) return false;

    bool ok = false;
    PWLAN_INTERFACE_INFO_LIST pIfList = nullptr;
    if (WlanEnumInterfaces(hWlan, nullptr, &pIfList) == ERROR_SUCCESS && pIfList && pIfList->dwNumberOfItems > 0) {
        const GUID guid = pIfList->InterfaceInfo[0].InterfaceGuid;
        ok = (WlanDisconnect(hWlan, &guid, nullptr) == ERROR_SUCCESS);
    }

    if (pIfList) WlanFreeMemory(pIfList);
    WlanCloseHandle(hWlan, nullptr);
    return ok;
}

BluetoothStatusInfo QueryBluetoothStatus() {
    BluetoothStatusInfo info;
    const RadioQueryResult rq = QueryWinRtRadioState(RadioKind::Bluetooth);
    if (rq.available) {
        info.available = true;
        info.radioOn = rq.on;
    } else {
        BLUETOOTH_FIND_RADIO_PARAMS bfp{sizeof(bfp)};
        HANDLE hRadio = nullptr;
        HBLUETOOTH_RADIO_FIND hFind = BluetoothFindFirstRadio(&bfp, &hRadio);
        if (hFind) {
            info.available = true;
            info.radioOn = true;
            if (hRadio) CloseHandle(hRadio);
            BluetoothFindRadioClose(hFind);
        }
    }

    if (!info.available) return info;

    BLUETOOTH_DEVICE_SEARCH_PARAMS sp{};
    sp.dwSize = sizeof(sp);
    sp.fReturnAuthenticated = TRUE;
    sp.fReturnRemembered = TRUE;
    sp.fReturnConnected = TRUE;
    sp.fReturnUnknown = FALSE;
    sp.fIssueInquiry = FALSE;

    BLUETOOTH_DEVICE_INFO bdi{};
    bdi.dwSize = sizeof(bdi);
    HBLUETOOTH_DEVICE_FIND hDevFind = BluetoothFindFirstDevice(&sp, &bdi);
    if (hDevFind) {
        do {
            if (bdi.szName[0] != L'\0') {
                BluetoothDeviceInfo d;
                d.name = bdi.szName;
                d.connected = (bdi.fConnected != FALSE);
                d.remembered = (bdi.fRemembered != FALSE);
                info.devices.push_back(std::move(d));
            }
        } while (BluetoothFindNextDevice(hDevFind, &bdi));
        BluetoothFindDeviceClose(hDevFind);

        std::sort(info.devices.begin(), info.devices.end(),
                  [](const BluetoothDeviceInfo& a, const BluetoothDeviceInfo& b) {
                      if (a.connected != b.connected) return a.connected > b.connected;
                      return a.name < b.name;
                  });
    }
    return info;
}

bool SetBluetoothRadioEnabled(bool enable) {
    return SetWinRtRadioState(RadioKind::Bluetooth, enable);
}

BrightnessInfo QueryMonitorBrightness(HMONITOR monitor) {
    BrightnessInfo out{};
    HMONITOR mon = monitor ? monitor : MonitorFromPoint(POINT{0, 0}, MONITOR_DEFAULTTOPRIMARY);
    DWORD count = 0;
    if (!GetNumberOfPhysicalMonitorsFromHMONITOR(mon, &count) || count == 0) return out;

    std::vector<PHYSICAL_MONITOR> pms(count);
    if (!GetPhysicalMonitorsFromHMONITOR(mon, count, pms.data())) return out;

    DWORD minB = 0, curB = 0, maxB = 100;
    if (GetMonitorBrightness(pms[0].hPhysicalMonitor, &minB, &curB, &maxB) && maxB > minB) {
        out.supported = true;
        out.percent = std::clamp(
            static_cast<int>(std::round(100.0 * static_cast<double>(curB - minB) / static_cast<double>(maxB - minB))),
            0, 100);
    }

    DestroyPhysicalMonitors(count, pms.data());
    return out;
}

bool SetMonitorBrightnessPercent(HMONITOR monitor, int percent) {
    HMONITOR mon = monitor ? monitor : MonitorFromPoint(POINT{0, 0}, MONITOR_DEFAULTTOPRIMARY);
    DWORD count = 0;
    if (!GetNumberOfPhysicalMonitorsFromHMONITOR(mon, &count) || count == 0) return false;

    std::vector<PHYSICAL_MONITOR> pms(count);
    if (!GetPhysicalMonitorsFromHMONITOR(mon, count, pms.data())) return false;

    bool anyOk = false;
    const int p = std::clamp(percent, 0, 100);
    for (DWORD i = 0; i < count; ++i) {
        DWORD minB = 0, curB = 0, maxB = 100;
        if (GetMonitorBrightness(pms[i].hPhysicalMonitor, &minB, &curB, &maxB) && maxB > minB) {
            const DWORD val = minB + static_cast<DWORD>(std::round((maxB - minB) * (p / 100.0)));
            if (SetMonitorBrightness(pms[i].hPhysicalMonitor, val)) {
                anyOk = true;
            }
        }
    }

    DestroyPhysicalMonitors(count, pms.data());
    return anyOk;
}

std::wstring QueryInputMethodLabel(HWND targetHwnd) {
    HWND w = (targetHwnd && IsWindow(targetHwnd)) ? targetHwnd : GetForegroundWindow();
    const DWORD tid = w ? GetWindowThreadProcessId(w, nullptr) : 0;
    const HKL hkl = GetKeyboardLayout(tid);
    const WORD lang = PRIMARYLANGID(LOWORD(reinterpret_cast<ULONG_PTR>(hkl)));
    if (lang == LANG_CHINESE) {
        if (HWND imeWnd = ImmGetDefaultIMEWnd(w)) {
            DWORD_PTR mode = 0;
            if (SendMessageTimeoutW(imeWnd, WM_IME_CONTROL, 0x0001 /* IMC_GETCONVERSIONMODE */, 0, SMTO_ABORTIFHUNG,
                                    40, &mode)) {
                return (mode & IME_CMODE_NATIVE) ? L"中" : L"英";
            }
        }
        return L"中";
    }
    return L"英";
}

void ToggleInputMethod(HWND targetHwnd) {
    HWND w = (targetHwnd && IsWindow(targetHwnd)) ? targetHwnd : GetForegroundWindow();
    const DWORD tid = w ? GetWindowThreadProcessId(w, nullptr) : 0;
    const HKL hkl = GetKeyboardLayout(tid);
    const WORD lang = PRIMARYLANGID(LOWORD(reinterpret_cast<ULONG_PTR>(hkl)));
    if (lang == LANG_CHINESE) {
        if (HWND imeWnd = ImmGetDefaultIMEWnd(w)) {
            DWORD_PTR mode = 0;
            if (SendMessageTimeoutW(imeWnd, WM_IME_CONTROL, 0x0001 /* IMC_GETCONVERSIONMODE */, 0, SMTO_ABORTIFHUNG,
                                    40, &mode)) {
                const DWORD_PTR nextMode = (mode & IME_CMODE_NATIVE) ? (mode & ~IME_CMODE_NATIVE)
                                                                     : (mode | IME_CMODE_NATIVE);
                DWORD_PTR res = 0;
                SendMessageTimeoutW(imeWnd, WM_IME_CONTROL, 0x0002 /* IMC_SETCONVERSIONMODE */,
                                    static_cast<LPARAM>(nextMode), SMTO_ABORTIFHUNG, 40, &res);
                return;
            }
        }
    }
    SendWinKeyCombo(VK_SPACE);
}

namespace {

std::atomic<bool> g_keepAwakeEnabled{false};

struct PowerSchemeEntry {
    GUID guid{};
    std::wstring name;
    bool active = false;
    int sortOrder = 100;
};

int ClassifyPowerSchemeOrder(const std::wstring& name) {
    if (name.find(L"节能") != std::wstring::npos || name.find(L"Saver") != std::wstring::npos) return 0;
    if (name.find(L"平衡") != std::wstring::npos || name.find(L"Balanced") != std::wstring::npos) return 1;
    if (name.find(L"高性能") != std::wstring::npos || name.find(L"High") != std::wstring::npos) return 2;
    if (name.find(L"卓越") != std::wstring::npos || name.find(L"Ultimate") != std::wstring::npos) return 3;
    return 10;
}

std::vector<PowerSchemeEntry> EnumerateUniquePowerSchemes() {
    std::vector<PowerSchemeEntry> out;
    GUID* activeGuid = nullptr;
    if (PowerGetActiveScheme(nullptr, &activeGuid) != ERROR_SUCCESS || !activeGuid) {
        if (activeGuid) LocalFree(activeGuid);
        activeGuid = nullptr;
    }

    for (ULONG idx = 0; idx < 32; ++idx) {
        GUID schemeGuid{};
        DWORD guidSize = sizeof(schemeGuid);
        if (PowerEnumerate(nullptr, nullptr, nullptr, ACCESS_SCHEME, idx,
                           reinterpret_cast<UCHAR*>(&schemeGuid), &guidSize) != ERROR_SUCCESS) {
            break;
        }
        DWORD nameBytes = 0;
        std::wstring friendly;
        if (PowerReadFriendlyName(nullptr, &schemeGuid, nullptr, nullptr, nullptr, &nameBytes) == ERROR_SUCCESS &&
            nameBytes >= sizeof(wchar_t) && nameBytes <= 1024) {
            std::vector<wchar_t> buf(nameBytes / sizeof(wchar_t) + 1, L'\0');
            if (PowerReadFriendlyName(nullptr, &schemeGuid, nullptr, nullptr,
                                      reinterpret_cast<UCHAR*>(buf.data()), &nameBytes) == ERROR_SUCCESS) {
                friendly = buf.data();
            }
        }
        if (friendly.empty()) friendly = L"电源方案";
        const bool isActive = (activeGuid != nullptr && IsEqualGUID(schemeGuid, *activeGuid) != FALSE);

        bool merged = false;
        for (auto& existing : out) {
            if (existing.name == friendly) {
                if (isActive) {
                    existing.guid = schemeGuid;
                    existing.active = true;
                }
                merged = true;
                break;
            }
        }
        if (!merged) {
            out.push_back(PowerSchemeEntry{schemeGuid, friendly, isActive, ClassifyPowerSchemeOrder(friendly)});
        }
    }
    if (activeGuid) LocalFree(activeGuid);

    std::sort(out.begin(), out.end(), [](const PowerSchemeEntry& a, const PowerSchemeEntry& b) {
        if (a.sortOrder != b.sortOrder) return a.sortOrder < b.sortOrder;
        return a.name < b.name;
    });
    return out;
}

HWND FindDesktopDefView() {
    HWND prog = FindWindowW(L"Progman", nullptr);
    HWND defView = prog ? FindWindowExW(prog, nullptr, L"SHELLDLL_DefView", nullptr) : nullptr;
    if (defView) return defView;

    EnumWindows(
        [](HWND hwnd, LPARAM lParam) -> BOOL {
            HWND dv = FindWindowExW(hwnd, nullptr, L"SHELLDLL_DefView", nullptr);
            if (dv) {
                *reinterpret_cast<HWND*>(lParam) = dv;
                return FALSE;
            }
            return TRUE;
        },
        reinterpret_cast<LPARAM>(&defView));
    return defView;
}

}  // namespace

std::vector<InputMethodProfile> EnumerateInputMethods(HWND targetHwnd) {
    std::vector<InputMethodProfile> list;
    std::unordered_set<std::wstring> seenNames;

    try {
        winrt::com_ptr<ITfInputProcessorProfileMgr> mgr;
        if (SUCCEEDED(CoCreateInstance(CLSID_TF_InputProcessorProfiles, nullptr, CLSCTX_INPROC_SERVER,
                                       IID_PPV_ARGS(mgr.put()))) &&
            mgr) {
            winrt::com_ptr<ITfInputProcessorProfiles> profiles;
            mgr->QueryInterface(IID_PPV_ARGS(profiles.put()));

            winrt::com_ptr<IEnumTfInputProcessorProfiles> enumProf;
            if (SUCCEEDED(mgr->EnumProfiles(0, enumProf.put())) && enumProf) {
                TF_INPUTPROCESSORPROFILE p{};
                ULONG fetched = 0;
                while (enumProf->Next(1, &p, &fetched) == S_OK && fetched == 1) {
                    if ((p.dwFlags & TF_IPP_FLAG_ENABLED) == 0) continue;
                    const bool isTip =
                        (p.dwProfileType == TF_PROFILETYPE_INPUTPROCESSOR && IsEqualGUID(p.catid, GUID_TFCAT_TIP_KEYBOARD));
                    const bool isKbd = (p.dwProfileType == TF_PROFILETYPE_KEYBOARDLAYOUT);
                    if (!isTip && !isKbd) continue;

                    std::wstring name;
                    if (isTip && profiles) {
                        BSTR bstr = nullptr;
                        if (SUCCEEDED(profiles->GetLanguageProfileDescription(p.clsid, p.langid, p.guidProfile, &bstr)) &&
                            bstr) {
                            name = bstr;
                            SysFreeString(bstr);
                        }
                    }
                    if (name.empty()) {
                        wchar_t locName[LOCALE_NAME_MAX_LENGTH]{};
                        if (LCIDToLocaleName(MAKELCID(p.langid, SORT_DEFAULT), locName, LOCALE_NAME_MAX_LENGTH, 0) > 0) {
                            wchar_t disp[128]{};
                            if (GetLocaleInfoEx(locName, LOCALE_SLOCALIZEDDISPLAYNAME, disp, ARRAYSIZE(disp)) > 0) {
                                name = disp;
                            }
                        }
                    }
                    if (name.empty()) continue;

                    const bool active = (p.dwFlags & TF_IPP_FLAG_ACTIVE) != 0;
                    const std::wstring key = NormalizeKey(name);
                    if (!seenNames.insert(key).second) {
                        if (active) {
                            for (auto& existing : list) {
                                if (NormalizeKey(existing.displayName) == key) {
                                    existing.profileType = p.dwProfileType;
                                    existing.langId = p.langid;
                                    existing.clsid = p.clsid;
                                    existing.guidProfile = p.guidProfile;
                                    existing.hkl = p.hkl;
                                    existing.active = true;
                                    break;
                                }
                            }
                        }
                        continue;
                    }

                    InputMethodProfile prof;
                    prof.profileType = p.dwProfileType;
                    prof.langId = p.langid;
                    prof.clsid = p.clsid;
                    prof.guidProfile = p.guidProfile;
                    prof.hkl = p.hkl;
                    prof.displayName = std::move(name);
                    prof.active = active;
                    list.push_back(std::move(prof));
                }
            }
        }
    } catch (...) {
    }

    if (list.empty()) {
        HWND w = (targetHwnd && IsWindow(targetHwnd)) ? targetHwnd : GetForegroundWindow();
        const DWORD tid = w ? GetWindowThreadProcessId(w, nullptr) : 0;
        const HKL activeHkl = GetKeyboardLayout(tid);
        const int count = GetKeyboardLayoutList(0, nullptr);
        if (count > 0 && count <= 32) {
            std::vector<HKL> hkls(static_cast<size_t>(count));
            GetKeyboardLayoutList(count, hkls.data());
            for (HKL hkl : hkls) {
                const LANGID lang = LOWORD(reinterpret_cast<ULONG_PTR>(hkl));
                wchar_t locName[LOCALE_NAME_MAX_LENGTH]{};
                std::wstring disp = L"键盘布局";
                if (LCIDToLocaleName(MAKELCID(lang, SORT_DEFAULT), locName, LOCALE_NAME_MAX_LENGTH, 0) > 0) {
                    wchar_t buf[128]{};
                    if (GetLocaleInfoEx(locName, LOCALE_SLOCALIZEDDISPLAYNAME, buf, ARRAYSIZE(buf)) > 0) {
                        disp = buf;
                    }
                }
                const std::wstring key = NormalizeKey(disp);
                if (!seenNames.insert(key).second) continue;
                InputMethodProfile prof;
                prof.profileType = TF_PROFILETYPE_KEYBOARDLAYOUT;
                prof.langId = lang;
                prof.hkl = hkl;
                prof.displayName = std::move(disp);
                prof.active = (hkl == activeHkl);
                list.push_back(std::move(prof));
            }
        }
    }

    return list;
}

bool ActivateInputMethodProfile(const InputMethodProfile& prof, HWND targetHwnd) {
    if (targetHwnd && IsWindow(targetHwnd) && IsWindowVisible(targetHwnd)) {
        SetForegroundWindow(targetHwnd);
    }
    bool ok = false;
    try {
        winrt::com_ptr<ITfInputProcessorProfileMgr> mgr;
        if (SUCCEEDED(CoCreateInstance(CLSID_TF_InputProcessorProfiles, nullptr, CLSCTX_INPROC_SERVER,
                                       IID_PPV_ARGS(mgr.put()))) &&
            mgr) {
            const HRESULT hr = mgr->ActivateProfile(prof.profileType, prof.langId, prof.clsid, prof.guidProfile,
                                                    prof.hkl, TF_IPPMF_FORSESSION | TF_IPPMF_ENABLEPROFILE);
            ok = SUCCEEDED(hr);
        }
    } catch (...) {
    }
    if (prof.profileType == TF_PROFILETYPE_KEYBOARDLAYOUT && prof.hkl && targetHwnd && IsWindow(targetHwnd)) {
        PostMessageW(targetHwnd, WM_INPUTLANGCHANGEREQUEST, 0, reinterpret_cast<LPARAM>(prof.hkl));
        ok = true;
    }
    return ok;
}

bool IsKeepAwakeEnabled() noexcept {
    return g_keepAwakeEnabled.load();
}

bool SetKeepAwakeEnabled(bool enable) noexcept {
    const EXECUTION_STATE flags =
        enable ? (ES_CONTINUOUS | ES_DISPLAY_REQUIRED | ES_SYSTEM_REQUIRED) : ES_CONTINUOUS;
    const EXECUTION_STATE prev = SetThreadExecutionState(flags);
    if (prev == 0 && enable) return false;
    g_keepAwakeEnabled.store(enable);
    return true;
}

PowerPlanInfo QueryPowerPlanStatus() {
    PowerPlanInfo info;
    const auto plans = EnumerateUniquePowerSchemes();
    for (const auto& p : plans) {
        if (p.active) {
            info.available = true;
            info.activeName = p.name;
            info.isHighPerformance = (p.sortOrder >= 2 && p.sortOrder <= 3);
            return info;
        }
    }
    if (!plans.empty()) {
        info.available = true;
        info.activeName = plans[0].name;
    }
    return info;
}

bool CyclePowerPlan() {
    const auto plans = EnumerateUniquePowerSchemes();
    if (plans.size() <= 1) return false;
    size_t curIdx = 0;
    for (size_t i = 0; i < plans.size(); ++i) {
        if (plans[i].active) {
            curIdx = i;
            break;
        }
    }
    const size_t nextIdx = (curIdx + 1) % plans.size();
    return PowerSetActiveScheme(nullptr, &plans[nextIdx].guid) == ERROR_SUCCESS;
}

HotspotStatusInfo QueryHotspotStatus() {
    auto fut = std::async(std::launch::async, []() -> HotspotStatusInfo {
        HotspotStatusInfo res;
        try {
            winrt::init_apartment(winrt::apartment_type::multi_threaded);
            using winrt::Windows::Networking::Connectivity::NetworkInformation;
            using winrt::Windows::Networking::NetworkOperators::NetworkOperatorTetheringManager;
            using winrt::Windows::Networking::NetworkOperators::TetheringOperationalState;

            auto profile = NetworkInformation::GetInternetConnectionProfile();
            if (!profile) {
                for (const auto& p : NetworkInformation::GetConnectionProfiles()) {
                    if (p) {
                        profile = p;
                        break;
                    }
                }
            }
            if (profile) {
                if (auto tm = NetworkOperatorTetheringManager::CreateFromConnectionProfile(profile)) {
                    res.available = true;
                    res.enabled = (tm.TetheringOperationalState() == TetheringOperationalState::On);
                    res.clientCount = static_cast<int>(tm.ClientCount());
                }
            }
        } catch (...) {
        }
        winrt::uninit_apartment();
        return res;
    });
    if (fut.wait_for(std::chrono::milliseconds(800)) == std::future_status::ready) {
        return fut.get();
    }
    return {};
}

bool SetHotspotEnabled(bool enable) {
    auto fut = std::async(std::launch::async, [enable]() -> bool {
        bool ok = false;
        try {
            winrt::init_apartment(winrt::apartment_type::multi_threaded);
            using winrt::Windows::Networking::Connectivity::NetworkInformation;
            using winrt::Windows::Networking::NetworkOperators::NetworkOperatorTetheringManager;
            using winrt::Windows::Networking::NetworkOperators::TetheringOperationStatus;

            auto profile = NetworkInformation::GetInternetConnectionProfile();
            if (!profile) {
                for (const auto& p : NetworkInformation::GetConnectionProfiles()) {
                    if (p) {
                        profile = p;
                        break;
                    }
                }
            }
            if (profile) {
                if (auto tm = NetworkOperatorTetheringManager::CreateFromConnectionProfile(profile)) {
                    auto opRes = enable ? tm.StartTetheringAsync().get() : tm.StopTetheringAsync().get();
                    ok = (opRes.Status() == TetheringOperationStatus::Success);
                }
            }
        } catch (...) {
        }
        winrt::uninit_apartment();
        return ok;
    });
    if (fut.wait_for(std::chrono::milliseconds(3500)) == std::future_status::ready) {
        return fut.get();
    }
    return false;
}

bool AreDesktopIconsVisible() {
    if (HWND defView = FindDesktopDefView()) {
        if (HWND lv = FindWindowExW(defView, nullptr, L"SysListView32", nullptr)) {
            return IsWindowVisible(lv) != FALSE;
        }
    }
    DWORD hideVal = 0;
    DWORD cb = sizeof(hideVal);
    if (RegGetValueW(HKEY_CURRENT_USER,
                     L"Software\\Microsoft\\Windows\\CurrentVersion\\Explorer\\Advanced",
                     L"HideIcons", RRF_RT_REG_DWORD, nullptr, &hideVal, &cb) == ERROR_SUCCESS) {
        return hideVal == 0;
    }
    return true;
}

bool ToggleDesktopIcons() {
    HWND defView = FindDesktopDefView();
    if (!defView) return false;
    DWORD_PTR res = 0;
    return SendMessageTimeoutW(defView, WM_COMMAND, 0x7402, 0, SMTO_ABORTIFHUNG, 500, &res) != 0;
}

void OpenDisplayProjectFlyout() {
    ShellExecuteW(nullptr, L"open", L"DisplaySwitch.exe", nullptr, nullptr, SW_SHOWNORMAL);
}

void TurnOffDisplayNow() {
    PostMessageW(HWND_BROADCAST, WM_SYSCOMMAND, SC_MONITORPOWER, 2);
}

ActiveAppInfo QueryActiveAppInfo(const ActiveAppInfo* keepIfOwnProcess) {
    HWND fg = GetForegroundWindow();
    if (!fg || !IsWindow(fg) || !IsWindowVisible(fg)) {
        return {};
    }

    DWORD pid = 0;
    GetWindowThreadProcessId(fg, &pid);
    if (pid == GetCurrentProcessId()) {
        if (keepIfOwnProcess && keepIfOwnProcess->hwnd && IsWindow(keepIfOwnProcess->hwnd) &&
            IsWindowVisible(keepIfOwnProcess->hwnd)) {
            ActiveAppInfo refreshed = *keepIfOwnProcess;
            refreshed.isTopMost = (GetWindowLongPtrW(refreshed.hwnd, GWL_EXSTYLE) & WS_EX_TOPMOST) != 0;
            refreshed.isMaximized = IsZoomed(refreshed.hwnd) != FALSE;
            return refreshed;
        }
        return {};
    }

    if (IsDesktopShellClass(fg)) {
        return {};
    }

    HANDLE hProc = OpenProcess(PROCESS_QUERY_LIMITED_INFORMATION, FALSE, pid);
    std::wstring exePath;
    if (hProc) {
        wchar_t buf[MAX_PATH * 2]{};
        DWORD len = ARRAYSIZE(buf);
        if (QueryFullProcessImageNameW(hProc, 0, buf, &len)) {
            exePath.assign(buf, len);
        }
        CloseHandle(hProc);
    }

    ActiveAppInfo info;
    info.hwnd = fg;
    info.exePath = exePath;
    info.appName = exePath.empty() ? L"应用" : ResolveFriendlyAppName(exePath, fg);
    info.isTopMost = (GetWindowLongPtrW(fg, GWL_EXSTYLE) & WS_EX_TOPMOST) != 0;
    info.isMaximized = IsZoomed(fg) != FALSE;
    return info;
}

void SnapWindowLeft(HWND hwnd, HMONITOR monitor) {
    if (!hwnd || !IsWindow(hwnd)) return;
    HMONITOR mon = monitor ? monitor : MonitorFromWindow(hwnd, MONITOR_DEFAULTTONEAREST);
    MONITORINFO mi{sizeof(mi)};
    if (!GetMonitorInfoW(mon, &mi)) return;
    if (IsIconic(hwnd) || IsZoomed(hwnd)) ShowWindow(hwnd, SW_RESTORE);
    const int w = (mi.rcWork.right - mi.rcWork.left) / 2;
    const int h = mi.rcWork.bottom - mi.rcWork.top;
    SetWindowPos(hwnd, nullptr, mi.rcWork.left, mi.rcWork.top, w, h, SWP_NOZORDER | SWP_NOACTIVATE);
}

void SnapWindowRight(HWND hwnd, HMONITOR monitor) {
    if (!hwnd || !IsWindow(hwnd)) return;
    HMONITOR mon = monitor ? monitor : MonitorFromWindow(hwnd, MONITOR_DEFAULTTONEAREST);
    MONITORINFO mi{sizeof(mi)};
    if (!GetMonitorInfoW(mon, &mi)) return;
    if (IsIconic(hwnd) || IsZoomed(hwnd)) ShowWindow(hwnd, SW_RESTORE);
    const int fullW = mi.rcWork.right - mi.rcWork.left;
    const int leftW = fullW / 2;
    const int w = fullW - leftW;
    const int h = mi.rcWork.bottom - mi.rcWork.top;
    SetWindowPos(hwnd, nullptr, mi.rcWork.left + leftW, mi.rcWork.top, w, h, SWP_NOZORDER | SWP_NOACTIVATE);
}

void CenterWindowLarge(HWND hwnd, HMONITOR monitor) {
    if (!hwnd || !IsWindow(hwnd)) return;
    HMONITOR mon = monitor ? monitor : MonitorFromWindow(hwnd, MONITOR_DEFAULTTONEAREST);
    MONITORINFO mi{sizeof(mi)};
    if (!GetMonitorInfoW(mon, &mi)) return;
    if (IsIconic(hwnd) || IsZoomed(hwnd)) ShowWindow(hwnd, SW_RESTORE);
    const int workW = mi.rcWork.right - mi.rcWork.left;
    const int workH = mi.rcWork.bottom - mi.rcWork.top;
    const int w = static_cast<int>(workW * 0.84f);
    const int h = static_cast<int>(workH * 0.86f);
    const int x = mi.rcWork.left + (workW - w) / 2;
    const int y = mi.rcWork.top + (workH - h) / 2;
    SetWindowPos(hwnd, nullptr, x, y, w, h, SWP_NOZORDER | SWP_NOACTIVATE);
}

void ToggleWindowTopMost(HWND hwnd) {
    if (!hwnd || !IsWindow(hwnd)) return;
    const bool isTop = (GetWindowLongPtrW(hwnd, GWL_EXSTYLE) & WS_EX_TOPMOST) != 0;
    SetWindowPos(hwnd, isTop ? HWND_NOTOPMOST : HWND_TOPMOST, 0, 0, 0, 0,
                 SWP_NOMOVE | SWP_NOSIZE | SWP_NOACTIVATE);
}

void SendWinKeyCombo(WORD vk) {
    INPUT inputs[4]{};
    inputs[0].type = INPUT_KEYBOARD;
    inputs[0].ki.wVk = VK_LWIN;
    inputs[1].type = INPUT_KEYBOARD;
    inputs[1].ki.wVk = vk;
    inputs[2].type = INPUT_KEYBOARD;
    inputs[2].ki.wVk = vk;
    inputs[2].ki.dwFlags = KEYEVENTF_KEYUP;
    inputs[3].type = INPUT_KEYBOARD;
    inputs[3].ki.wVk = VK_LWIN;
    inputs[3].ki.dwFlags = KEYEVENTF_KEYUP;
    SendInput(4, inputs, sizeof(INPUT));
}

}  // namespace litedock

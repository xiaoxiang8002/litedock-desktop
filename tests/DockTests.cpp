#include "pch.h"

#include "core/Config.h"
#include "core/LunarCalendar.h"
#include "core/Spring.h"
#include "dock/DockLayout.h"
#include "dock/DockModel.h"
#include "render/MacIcons.h"
#include "shell/AppCatalog.h"
#include "shell/AppLauncher.h"
#include "shell/IconLoader.h"
#include "shell/NotificationMonitor.h"
#include "shell/SystemStatus.h"
#include "shell/TrayMonitor.h"

#include <cmath>
#include <cstdio>
#include <cstdlib>

using namespace litedock;

#define CHECK(expr)                                                                 \
    do {                                                                            \
        if (!(expr)) {                                                              \
            fprintf(stderr, "Test assertion failed at line %d: %s\n", __LINE__, #expr); \
            std::abort();                                                           \
        }                                                                           \
    } while (false)

namespace {

void TestSpring() {
    SpringValue s;
    s.value = 0.0f;
    s.target = 1.0f;
    bool moving = true;
    for (int i = 0; i < 300 && moving; ++i) {
        moving = s.Step(1.0f / 60.0f);
    }
    CHECK(!moving);
    CHECK(std::fabs(s.value - 1.0f) < 0.01f);

    LaunchBounce b;
    b.Trigger(2);
    CHECK(b.IsActive());
    bool bouncing = true;
    for (int i = 0; i < 300 && bouncing; ++i) {
        bouncing = b.Step(1.0f / 60.0f);
    }
    CHECK(!bouncing);
    CHECK(std::fabs(b.offsetY) < 0.1f);
}

void TestDockLayout() {
    DockLayoutInput in;
    in.kinds = {DockItemKind::Launchpad, DockItemKind::App, DockItemKind::App, DockItemKind::App,
                DockItemKind::Separator, DockItemKind::RecycleBin};
    in.canvasWidth = 1280.0f;
    in.canvasHeight = 200.0f;
    in.baseIconSize = 48.0f;
    in.hoverActive = false;

    auto rest = ComputeDockLayout(in);
    CHECK(rest.items.size() == 6);
    CHECK(std::fabs((rest.pillX + rest.pillWidth * 0.5f) - 640.0f) < 0.5f);
    CHECK(std::fabs(rest.items[1].size - 48.0f) < 0.01f);

    // Drop slot must remain within [firstAppIndex, firstAppIndex + appCount]
    const int slotLeft = rest.ComputeDropSlot(0.0f, 1, 3);
    const int slotRight = rest.ComputeDropSlot(1280.0f, 1, 3);
    CHECK(slotLeft == 1);
    CHECK(slotRight == 4);

    // Hover over middle app (index 2)
    in.hoverActive = true;
    in.hoverStrength = 1.0f;
    in.hoverX = rest.items[2].centerX;
    auto mag = ComputeDockLayout(in);
    CHECK(mag.items[2].scale > 1.5f);
    CHECK(mag.items[2].scale > mag.items[1].scale);
    CHECK(mag.items[2].centerY < rest.items[2].centerY);  // grows upward
    CHECK(mag.HitTest(mag.items[2].centerX, mag.items[2].centerY) == 2);

    // Width clamping when many icons
    DockLayoutInput many = in;
    many.kinds.assign(30, DockItemKind::App);
    many.maxDockWidth = 800.0f;
    many.hoverActive = false;
    auto clamped = ComputeDockLayout(many);
    CHECK(clamped.pillWidth <= 801.0f);
    CHECK(clamped.effectiveIconSize < 48.0f);
}

void TestDragTargetSlot() {
    DockLayoutInput in;
    in.kinds = {DockItemKind::Launchpad, DockItemKind::App, DockItemKind::App, DockItemKind::App,
                DockItemKind::App, DockItemKind::Separator, DockItemKind::RecycleBin};
    in.canvasWidth = 1280.0f;
    in.canvasHeight = 200.0f;
    in.baseIconSize = 48.0f;
    in.itemSpacing = 10.0f;
    in.paddingX = 12.0f;
    const int firstApp = 1;
    const int appCount = 4;
    const int lastApp = 4;

    // Independent rest geometry of the row (the skipped slot keeps its width, like the raised icon's hole).
    auto restCenter = [&](int index) {
        const int n = static_cast<int>(in.kinds.size());
        auto w = [&](int i) { return in.kinds[i] == DockItemKind::Separator ? 14.0f : in.baseIconSize; };
        float total = in.paddingX * 2.0f;
        for (int i = 0; i < n; ++i) {
            total += w(i);
            if (i > 0) total += in.itemSpacing;
        }
        float x = (in.canvasWidth - total) * 0.5f + in.paddingX;
        for (int i = 0; i < n; ++i) {
            if (i == index) return x + w(i) * 0.5f;
            x += w(i) + in.itemSpacing;
        }
        return 0.0f;
    };
    auto rawSlotFor = [&](float x, int skip) {
        int k = 0;
        for (int i = 0; i < static_cast<int>(in.kinds.size()); ++i) {
            if (i != skip && restCenter(i) < x) ++k;
        }
        return std::clamp(k, firstApp, lastApp);
    };

    // The answer may only differ from the plain geometric count by the dead band, and repeating the call has
    // to converge instead of walking or flipping -- the old feedback loop did neither.
    for (int start = firstApp; start <= lastApp; ++start) {
        for (float x = -200.0f; x <= 1480.0f; x += 7.0f) {
            int cur = start;
            for (int iter = 0; iter < 8; ++iter) {
                DockLayoutInput probe = in;
                probe.draggingIndex = cur;
                const int target = ComputeDragTargetSlot(probe, x, firstApp, appCount);
                CHECK(target >= firstApp && target <= lastApp);
                CHECK(std::abs(target - rawSlotFor(x, cur)) <= 1);
                if (target == cur) break;
                cur = target;
            }
            DockLayoutInput settled = in;
            settled.draggingIndex = cur;
            CHECK(ComputeDragTargetSlot(settled, x, firstApp, appCount) == cur);
        }
    }

    // The way the dock actually runs it: the cursor advances a pixel at a time. Monotone, and it reaches the
    // last app slot instead of stalling on a boundary.
    int current = firstApp;
    for (float x = -200.0f; x <= 1480.0f; x += 2.0f) {
        DockLayoutInput probe = in;
        probe.draggingIndex = current;
        const int t = ComputeDragTargetSlot(probe, x, firstApp, appCount);
        CHECK(t >= current);
        current = t;
    }
    CHECK(current == lastApp);

    // A hand resting on a boundary (jitter of a few DIP) must not flip the order back and forth.
    {
        int held = 2;
        float boundary = 0.0f;
        for (float x = -200.0f; x <= 1480.0f; x += 1.0f) {
            DockLayoutInput probe = in;
            probe.draggingIndex = held;
            const int t = ComputeDragTargetSlot(probe, x, firstApp, appCount);
            if (t != held) {
                held = t;
                boundary = x;
            }
        }
        int flips = 0;
        for (int i = 0; i < 60; ++i) {
            const float x = boundary + ((i % 2) ? 3.0f : -3.0f);
            DockLayoutInput probe = in;
            probe.draggingIndex = held;
            const int t = ComputeDragTargetSlot(probe, x, firstApp, appCount);
            if (t != held) {
                ++flips;
                held = t;
            }
        }
        CHECK(flips <= 1);
    }

    // Cursor parked on the launchpad / trash must still resolve to a valid app slot.
    DockLayoutInput parked = in;
    parked.draggingIndex = firstApp;
    CHECK(ComputeDragTargetSlot(parked, -500.0f, firstApp, appCount) == firstApp);
    CHECK(ComputeDragTargetSlot(parked, 4000.0f, firstApp, appCount) == lastApp);

    // The lifted icon is drawn at the pointer, not at slot+offset: the slot centre moves with the fisheye
    // and with every reorder, which used to drag the icon away from the cursor.
    DockLayoutInput drag = in;
    drag.draggingIndex = 2;
    drag.dragCursorX = 703.0f;
    drag.dragOffsetY = 40.0f;
    drag.dragOffsetX = -300.0f;  // must be ignored now
    auto dragLayout = ComputeDockLayout(drag);
    CHECK(std::fabs(dragLayout.items[2].centerX - 703.0f) < 0.01f);
    auto restLayout = ComputeDockLayout(in);
    CHECK(std::fabs(dragLayout.items[2].centerY - restLayout.items[2].centerY - 40.0f) < 0.01f);
}

void TestDockModel() {
    DockConfig cfg;
    cfg.pinned = {
        {L"Edge", L"C:\\Program Files\\Edge\\msedge.exe", L"", L"c:\\program files\\edge\\msedge.exe"},
        {L"Notepad", L"C:\\Windows\\System32\\notepad.exe", L"", L"c:\\windows\\system32\\notepad.exe"},
    };

    DockModel model;
    model.LoadFromConfig(cfg);
    CHECK(model.FirstAppIndex() == 1);
    CHECK(model.Items()[0].kind == DockItemKind::Launchpad);
    CHECK(model.AppCount() == 2);
    CHECK(model.Items().size() == 5);  // launchpad + 2 apps + sep + bin

    WindowGroup g1;
    g1.appKey = L"c:\\program files\\edge\\msedge.exe";
    g1.exePath = L"C:\\Program Files\\Edge\\msedge.exe";
    g1.displayName = L"Edge";
    g1.windows = {reinterpret_cast<HWND>(0x1001), reinterpret_cast<HWND>(0x1002)};
    g1.isActive = true;

    WindowGroup g2;
    g2.appKey = L"c:\\tools\\foo.exe";
    g2.exePath = L"C:\\Tools\\foo.exe";
    g2.displayName = L"Foo";
    g2.windows = {reinterpret_cast<HWND>(0x2001)};

    CHECK(model.SyncRunningWindows({g1, g2}));
    CHECK(!model.SyncRunningWindows({g1, g2}));
    CHECK(model.AppCount() == 3);
    CHECK(model.Items()[1].running && model.Items()[1].active && !model.Items()[1].minimized);
    CHECK(model.Items()[1].windows.size() == 2);
    CHECK(!model.Items()[3].pinned && model.Items()[3].running);

    g1.isActive = false;
    g1.isMinimized = true;
    CHECK(model.SyncRunningWindows({g1, g2}));
    CHECK(!model.SyncRunningWindows({g1, g2}));
    CHECK(model.Items()[1].running && !model.Items()[1].active && model.Items()[1].minimized);
    g1.isMinimized = false;
    g1.isActive = true;
    CHECK(model.SyncRunningWindows({g1, g2}));
    CHECK(!model.Items()[1].minimized);

    CHECK(model.PinById(model.Items()[3].id));
    CHECK(model.Items()[3].pinned);
    CHECK(!model.MoveApp(3, 0));  // Cannot move onto Launchpad slot 0
    CHECK(model.MoveApp(3, 1));
    CHECK(model.Items()[1].name == L"Foo");

    // Unpin running app keeps it until closed
    CHECK(model.UnpinById(model.Items()[1].id));
    CHECK(model.AppCount() == 3);
    model.SyncRunningWindows({g1});
    CHECK(model.AppCount() == 2);
}

void TestConfigJson() {
    DockConfig cfg;
    CHECK(cfg.topBarOriginalTrayIcons);
    CHECK(cfg.showLunarCalendar);
    CHECK(cfg.controlCenterTiles.size() == 6);
    CHECK(cfg.ccShowBrightness);
    CHECK(cfg.ccShowVolume);
    cfg.iconSize = 54.0f;
    cfg.magnifyEnabled = false;
    cfg.magnifyScale = 1.42f;
    cfg.theme = GlassTheme::Dark;
    cfg.glassOpacity = 0.75f;
    cfg.allAppsTransparency = 0.42f;
    cfg.hideTaskbar = false;
    cfg.hideDockOnFullscreen = true;
    cfg.autoStart = true;
    cfg.useMacIcons = false;
    cfg.showTopBar = false;
    cfg.topBarReserveSpace = false;
    cfg.topBarTrayCollapsed = true;
    cfg.topBarOriginalTrayIcons = false;
    cfg.showLunarCalendar = false;
    cfg.doNotDisturb = true;
    cfg.ccShowBrightness = false;
    cfg.ccShowVolume = false;
    cfg.controlCenterTiles = {L"wifi", L"keep_awake", L"screen_off"};
    cfg.clearedNotifWatermark = 134359253840586648ULL;
    cfg.pinned = {
        {L"文件资源管理器", L"C:\\Windows\\explorer.exe", L"", L"c:\\windows\\explorer.exe"},
        {L"终端", L"D:\\Tools\\wt.exe", L"--tab \"你好\"", L"wt.app"},
    };
    cfg.hiddenApps = {L"noisy.app.id"};
    cfg.hiddenTrayApps = {L"d:\\tools\\hidden.exe"};

    const std::string json = SerializeConfigJson(cfg);
    DockConfig parsed;
    CHECK(DeserializeConfigJson(json, parsed));
    CHECK(std::fabs(parsed.iconSize - 54.0f) < 0.01f);
    CHECK(!parsed.magnifyEnabled);
    CHECK(std::fabs(parsed.magnifyScale - 1.42f) < 0.01f);
    CHECK(parsed.theme == GlassTheme::Dark);
    CHECK(std::fabs(parsed.allAppsTransparency - 0.42f) < 0.01f);
    CHECK(!parsed.hideTaskbar);
    CHECK(parsed.hideDockOnFullscreen);
    CHECK(parsed.autoStart);
    CHECK(!parsed.useMacIcons);
    CHECK(!parsed.showTopBar);
    CHECK(!parsed.topBarReserveSpace);
    CHECK(parsed.topBarTrayCollapsed);
    CHECK(!parsed.topBarOriginalTrayIcons);
    CHECK(!parsed.showLunarCalendar);
    CHECK(parsed.doNotDisturb);
    CHECK(!parsed.ccShowBrightness);
    CHECK(!parsed.ccShowVolume);
    CHECK(parsed.controlCenterTiles.size() == 3);
    CHECK(parsed.controlCenterTiles[0] == L"wifi");
    CHECK(parsed.controlCenterTiles[1] == L"keep_awake");
    CHECK(parsed.controlCenterTiles[2] == L"screen_off");
    CHECK(parsed.clearedNotifWatermark == 134359253840586648ULL);
    CHECK(parsed.pinned.size() == 2);
    CHECK(parsed.pinned[0].name == L"文件资源管理器");
    CHECK(parsed.pinned[1].args == L"--tab \"你好\"");
    CHECK(parsed.hiddenApps.size() == 1 && parsed.hiddenApps[0] == L"noisy.app.id");
    CHECK(parsed.hiddenTrayApps.size() == 1 && parsed.hiddenTrayApps[0] == L"d:\\tools\\hidden.exe");

    DockConfig legacyParsed;
    CHECK(DeserializeConfigJson("{\"iconSize\":48.0}", legacyParsed));
    CHECK(legacyParsed.controlCenterTiles.size() == 6);
    CHECK(legacyParsed.ccShowBrightness && legacyParsed.ccShowVolume);
    CHECK(legacyParsed.topBarOriginalTrayIcons);

    DockConfig emptyCcParsed;
    CHECK(DeserializeConfigJson("{\"controlCenterTiles\":[]}", emptyCcParsed));
    CHECK(emptyCcParsed.controlCenterTiles.empty());
}

void TestPrimaryAppFilter() {
    CHECK(IsPrimaryUserApp(L"文件资源管理器", L"C:\\Windows\\explorer.exe", L"explorer.exe"));
    CHECK(IsPrimaryUserApp(L"Microsoft Edge", L"C:\\Program Files\\Edge\\msedge.exe", L"msedge.exe"));
    CHECK(IsPrimaryUserApp(L"Visual Studio Code", L"D:\\Tools\\VSCode\\Code.exe", L"Code.exe"));
    CHECK(IsPrimaryUserApp(L"微信", L"D:\\Apps\\WeChat\\WeChat.exe", L"WeChat.exe"));
    CHECK(IsPrimaryUserApp(L"记事本", L"C:\\Windows\\System32\\notepad.exe", L"notepad.exe"));
    CHECK(IsPrimaryUserApp(L"计算器", L"C:\\Windows\\System32\\calc.exe", L"calc.exe"));

    CHECK(!IsPrimaryUserApp(L"卸载 Foo", L"D:\\Foo\\unins000.exe", L"unins"));
    CHECK(!IsPrimaryUserApp(L"Python 3.12 Manuals", L"D:\\Python\\python312.chm", L"manuals"));
    CHECK(!IsPrimaryUserApp(L"命令提示符", L"C:\\Windows\\System32\\cmd.exe", L"cmd.exe"));
    CHECK(!IsPrimaryUserApp(L"注册表编辑器", L"C:\\Windows\\regedit.exe", L"regedit.exe"));
    CHECK(!IsPrimaryUserApp(L"Developer Command Prompt", L"C:\\Windows\\System32\\cmd.exe", L"devcmd"));
    CHECK(!IsPrimaryUserApp(L"官网链接", L"D:\\App\\site.url", L"url"));
}

void TestCategoriesAndUninstallGuard() {
    CHECK(ClassifyApp(L"网易云音乐", L"D:\\CloudMusic\\cloudmusic.exe", L"cloudmusic") == AppCategory::Media);
    CHECK(ClassifyApp(L"微信", L"D:\\WeChat\\WeChat.exe", L"wechat") == AppCategory::Social);
    CHECK(ClassifyApp(L"WPS Office", L"D:\\WPS\\wps.exe", L"wps") == AppCategory::Office);
    CHECK(ClassifyApp(L"Visual Studio Code", L"D:\\VSCode\\Code.exe", L"code") == AppCategory::DevTools);
    CHECK(ClassifyApp(L"Steam", L"D:\\Steam\\steam.exe", L"steam") == AppCategory::Games);

    CHECK(IsProtectedSystemApp(L"文件资源管理器", L"C:\\Windows\\explorer.exe", L"explorer.exe"));
    CHECK(!CanUninstallApp(L"文件资源管理器", L"C:\\Windows\\explorer.exe", L"explorer.exe"));
    CHECK(!CanUninstallApp(L"记事本", L"C:\\Windows\\System32\\notepad.exe", L"Microsoft.WindowsNotepad_8wekyb3d8bbwe!App"));
    CHECK(!CanUninstallApp(L"计算器", L"C:\\Windows\\System32\\calc.exe", L"Microsoft.WindowsCalculator_8wekyb3d8bbwe!App"));
    CHECK(!CanUninstallApp(L"Microsoft Store", L"shell:AppsFolder\\Microsoft.WindowsStore_8wekyb3d8bbwe!App",
                           L"Microsoft.WindowsStore_8wekyb3d8bbwe!App"));
    CHECK(!CanUninstallApp(L"Microsoft Edge", L"C:\\Program Files (x86)\\Microsoft\\Edge\\Application\\msedge.exe",
                           L"MSEdge"));
}

void TestMacIconMatching() {
    CHECK(IdentifyMacIcon(L"", L"全部应用", DockItemKind::Launchpad) == MacIconKind::Launchpad);
    CHECK(IdentifyMacIcon(L"C:\\Windows\\explorer.exe", L"文件资源管理器", DockItemKind::App) == MacIconKind::Finder);
    CHECK(IdentifyMacIcon(L"C:\\Program Files\\Edge\\msedge.exe", L"Microsoft Edge", DockItemKind::App) ==
          MacIconKind::Safari);
    CHECK(IdentifyMacIcon(L"C:\\Windows\\System32\\notepad.exe", L"记事本", DockItemKind::App) == MacIconKind::Notes);
    CHECK(IdentifyMacIcon(L"wt.exe", L"终端", DockItemKind::App) == MacIconKind::Terminal);
    CHECK(IdentifyMacIcon(L"C:\\Windows\\System32\\calc.exe", L"计算器", DockItemKind::App) == MacIconKind::Calculator);
    CHECK(IdentifyMacIcon(L"", L"回收站", DockItemKind::RecycleBin, false) == MacIconKind::TrashEmpty);
    CHECK(IdentifyMacIcon(L"", L"回收站", DockItemKind::RecycleBin, true) == MacIconKind::TrashFull);
}

void TestTopBarClockFormat() {
    SYSTEMTIME st{};
    st.wYear = 2026;
    st.wMonth = 11;
    st.wDay = 27;
    st.wDayOfWeek = 5;
    st.wHour = 16;
    st.wMinute = 45;
    CHECK(FormatTopBarClock(st) == L"11月27日 周五  16:45");

    st.wMonth = 1;
    st.wDay = 3;
    st.wDayOfWeek = 0;
    st.wHour = 9;
    st.wMinute = 5;
    CHECK(FormatTopBarClock(st) == L"1月3日 周日  09:05");
}

void TestTopBarContrastResolution() {
    CHECK(ResolveTopBarDarkSurface(GlassTheme::Auto, 0.36f, false) == true);
    CHECK(ResolveTopBarDarkSurface(GlassTheme::Auto, 0.82f, true) == false);
    CHECK(ResolveTopBarDarkSurface(GlassTheme::Auto, -1.0f, true) == true);
    CHECK(ResolveTopBarDarkSurface(GlassTheme::Auto, -1.0f, false) == false);
    CHECK(ResolveTopBarDarkSurface(GlassTheme::Dark, 0.90f, false) == true);
    CHECK(ResolveTopBarDarkSurface(GlassTheme::Light, 0.10f, true) == false);
}

void TestTrayPathResolution() {
    const std::wstring plain = ResolveKnownFolderPrefix(L"D:\\Tools\\App.exe");
    CHECK(plain == L"D:\\Tools\\App.exe");

    const std::wstring win = ResolveKnownFolderPrefix(L"{F38BF404-1D43-42F2-9305-67DE0B28FC23}\\explorer.exe");
    CHECK(win.find(L"{F38BF404") == std::wstring::npos);
    CHECK(win.find(L"explorer.exe") != std::wstring::npos);

    CHECK(IsIgnoredTrayWindowClass(L"IME"));
    CHECK(IsIgnoredTrayWindowClass(L"MSCTFIME UI"));
    CHECK(IsIgnoredTrayWindowClass(L"OleDdeWndClass"));
    CHECK(IsIgnoredTrayWindowClass(L"Chrome_WidgetWin_0"));
    CHECK(IsIgnoredTrayWindowClass(L"Electron_NotifyIconHostWindow"));
    CHECK(IsIgnoredTrayWindowClass(L"FlClashTray"));
    CHECK(IsIgnoredTrayWindowClass(L"SoPY_Status"));
    CHECK(IsIgnoredTrayWindowClass(L"Base_PowerMessageWindow"));
    CHECK(!IsIgnoredTrayWindowClass(L"FLUTTER_RUNNER_WIN32_WINDOW"));
    CHECK(!IsIgnoredTrayWindowClass(L"Chrome_WidgetWin_1"));
    CHECK(!IsIgnoredTrayWindowClass(L"Qt650QWindowIcon"));

    CHECK(IsTrayHelperExeName(L"GeminiAppLauncher"));
    CHECK(IsTrayHelperExeName(L"lghub_system_tray"));
    CHECK(IsTrayHelperExeName(L"FooHelper"));
    CHECK(IsTrayHelperExeName(L"BarDaemon"));
    CHECK(!IsTrayHelperExeName(L"Gemini"));
    CHECK(!IsTrayHelperExeName(L"FlClash"));
    CHECK(!IsTrayHelperExeName(L"DeepSeek Harness"));
    CHECK(!IsTrayHelperExeName(L"ego"));
    CHECK(ResolveTrayAppTargetExe(L"C:\\Program Files\\FlClash\\FlClash.exe", L"FlClash") ==
          L"C:\\Program Files\\FlClash\\FlClash.exe");
}

void TestTrayMonochromeConversion() {
    // 2x2 flat red PBGRA icon (premultiplied) -> strict grayscale white on dark, charcoal on light
    std::vector<uint8_t> flat(2 * 2 * 4, 0);
    for (size_t i = 0; i < 4; ++i) {
        flat[i * 4 + 0] = 20;   // B
        flat[i * 4 + 1] = 40;   // G
        flat[i * 4 + 2] = 220;  // R
        flat[i * 4 + 3] = 255;  // A
    }
    const auto darkFlat = ConvertBgraToMonochrome(flat, 2, true);
    const auto lightFlat = ConvertBgraToMonochrome(flat, 2, false);
    CHECK(darkFlat.size() == flat.size() && lightFlat.size() == flat.size());
    CHECK(darkFlat[0] == darkFlat[1] && darkFlat[1] == darkFlat[2] && darkFlat[0] >= 240);
    CHECK(lightFlat[0] == lightFlat[1] && lightFlat[1] == lightFlat[2] && lightFlat[0] <= 30);

    // Dual-tone icon: 3 dark body pixels + 1 bright glyph pixel -> on darkSurface body adapts bright
    std::vector<uint8_t> dual(2 * 2 * 4, 0);
    for (size_t i = 0; i < 3; ++i) {
        dual[i * 4 + 0] = 20;
        dual[i * 4 + 1] = 20;
        dual[i * 4 + 2] = 20;
        dual[i * 4 + 3] = 255;
    }
    dual[3 * 4 + 0] = 240;
    dual[3 * 4 + 1] = 240;
    dual[3 * 4 + 2] = 240;
    dual[3 * 4 + 3] = 255;
    const auto darkDual = ConvertBgraToMonochrome(dual, 2, true);
    for (size_t i = 0; i < 4; ++i) {
        CHECK(darkDual[i * 4 + 0] == darkDual[i * 4 + 1] && darkDual[i * 4 + 1] == darkDual[i * 4 + 2]);
        CHECK(darkDual[i * 4 + 0] <= darkDual[i * 4 + 3]);
    }
    CHECK(darkDual[0] > darkDual[3 * 4 + 0]);  // dark body inverted to bright
}

void TestNotificationParsing() {
    std::wstring title, body;
    const std::string xml =
        "<toast><visual><binding template=\"ToastGeneric\">"
        "<text>新消息 &amp; 提醒</text>"
        "<text><![CDATA[Line <One>]]></text>"
        "<text placement=\"attribution\">ShouldBeSkipped</text>"
        "<text>Second line</text>"
        "</binding></visual></toast>";
    ParseToastXmlPayload(xml, title, body);
    CHECK(title == L"新消息 & 提醒");
    CHECK(body == L"Line <One>\nSecond line");

    CHECK(ResolveNotificationAppName(L"Windows.Defender", L"") == L"Windows 安全中心");
    CHECK(ResolveNotificationAppName(L"Microsoft.WindowsStore_8wekyb3d8bbwe!App", L"") == L"WindowsStore");
    CHECK(ResolveNotificationAppName(L"Windows.System", L"设置") == L"设置");
    std::wstring exe;
    CHECK(ResolveNotificationAppName(L"D:\\Apps\\WeChat\\WeChat.exe", L"", &exe) == L"WeChat");
    CHECK(exe == L"D:\\Apps\\WeChat\\WeChat.exe");

    const uint64_t now = 20000000000000000ULL;
    CHECK(FormatNotificationRelativeTime(now - 20ULL * 10000000ULL, now) == L"刚刚");
    CHECK(FormatNotificationRelativeTime(now - 300ULL * 10000000ULL, now) == L"5 分钟前");
    CHECK(FormatNotificationRelativeTime(now - 7200ULL * 10000000ULL, now) == L"2 小时前");
    CHECK(FormatNotificationRelativeTime(now - 90000ULL * 10000000ULL, now) == L"昨天");
}

void TestAppInitialIndex() {
    CHECK(ComputeAppInitial(L"Edge") == L'E');
    CHECK(ComputeAppInitial(L"  vscode") == L'V');
    CHECK(ComputeAppInitial(L"[Demo] App") == L'D');
    CHECK(ComputeAppInitial(L"Ａdobｅ") == L'A');
    CHECK(ComputeAppInitial(L"7-Zip") == L'#');
    CHECK(ComputeAppInitial(L"360安全卫士") == L'#');
    CHECK(ComputeAppInitial(L"微信") == L'W');
    CHECK(ComputeAppInitial(L"记事本") == L'J');
    CHECK(ComputeAppInitial(L"计算器") == L'J');
    CHECK(ComputeAppInitial(L"爱奇艺") == L'A');
    CHECK(ComputeAppInitial(L"腾讯会议") == L'T');
    CHECK(ComputeAppInitial(L"抖音") == L'D');
    CHECK(ComputeAppInitial(L"网易云音乐") == L'W');
    CHECK(ComputeAppInitial(L"剪映") == L'J');
    CHECK(ComputeAppInitial(L"哔哩哔哩") == L'B');
}

void TestLunarCalendar() {
    {
        const LunarDate d = SolarToLunar(1901, 2, 19);
        CHECK(d.valid);
        CHECK(d.lunarYear == 1901 && d.lunarMonth == 1 && d.lunarDay == 1 && !d.isLeapMonth);
        CHECK(d.ganZhi == L"辛丑" && d.zodiac == L"牛");
        CHECK(d.festival == L"春节" && d.cellLabel == L"春节");
    }
    {
        const LunarDate d = SolarToLunar(2025, 1, 28);
        CHECK(d.valid && d.lunarYear == 2024 && d.lunarMonth == 12 && d.lunarDay == 29);
        CHECK(d.ganZhi == L"甲辰" && d.zodiac == L"龙");
        CHECK(d.festival == L"除夕" && d.cellLabel == L"除夕");
    }
    {
        const LunarDate d = SolarToLunar(2025, 1, 29);
        CHECK(d.valid && d.lunarYear == 2025 && d.lunarMonth == 1 && d.lunarDay == 1);
        CHECK(d.ganZhi == L"乙巳" && d.zodiac == L"蛇");
        CHECK(d.festival == L"春节");
    }
    {
        const LunarDate d = SolarToLunar(2025, 7, 25);
        CHECK(d.valid && d.lunarYear == 2025 && d.lunarMonth == 6 && d.lunarDay == 1 && d.isLeapMonth);
        CHECK(d.monthText == L"闰六月" && d.cellLabel == L"闰六月");
    }
    {
        const LunarDate eve = SolarToLunar(2026, 2, 16);
        CHECK(eve.valid && eve.lunarYear == 2025 && eve.lunarMonth == 12 && eve.lunarDay == 29);
        CHECK(eve.festival == L"除夕");

        const LunarDate cny = SolarToLunar(2026, 2, 17);
        CHECK(cny.valid && cny.lunarYear == 2026 && cny.lunarMonth == 1 && cny.lunarDay == 1);
        CHECK(cny.ganZhi == L"丙午" && cny.zodiac == L"马" && cny.festival == L"春节");

        CHECK(SolarToLunar(2026, 3, 3).festival == L"元宵");
        CHECK(SolarToLunar(2026, 6, 19).festival == L"端午");
        CHECK(SolarToLunar(2026, 9, 25).festival == L"中秋");
    }
    {
        const LunarDate today = SolarToLunar(2026, 11, 27);
        CHECK(today.valid && today.lunarYear == 2026 && today.lunarMonth == 10 && today.lunarDay == 19);
        CHECK(!today.isLeapMonth && today.ganZhi == L"丙午" && today.zodiac == L"马");
        CHECK(today.monthText == L"十月" && today.dayText == L"十九" && today.cellLabel == L"十九");
        CHECK(FormatLunarHeader(today) == L"农历 丙午马年 十月十九");
    }
    {
        CHECK(SolarToLunar(2027, 2, 5).festival == L"除夕");
        const LunarDate ny27 = SolarToLunar(2027, 2, 6);
        CHECK(ny27.valid && ny27.lunarYear == 2027 && ny27.lunarMonth == 1 && ny27.lunarDay == 1);
        CHECK(ny27.ganZhi == L"丁未" && ny27.zodiac == L"羊" && ny27.festival == L"春节");
    }
    {
        const LunarDate end = SolarToLunar(2100, 12, 31);
        CHECK(end.valid && end.lunarYear == 2100 && end.lunarMonth == 12 && end.lunarDay == 1);
        CHECK(end.cellLabel == L"腊月");
    }
    {
        CHECK(!SolarToLunar(1900, 1, 1).valid);
        CHECK(!SolarToLunar(2102, 1, 1).valid);
    }
}

void TestShellIconCacheKey() {
    const std::wstring k1 = IconLoader::MakeShellIconCacheKey(L"Microsoft.Edge", L"C:\\Edge.exe", 72, true);
    const std::wstring k2 = IconLoader::MakeShellIconCacheKey(L"microsoft.edge", L"c:\\edge.exe", 72, true);
    const std::wstring k3 = IconLoader::MakeShellIconCacheKey(L"Microsoft.Edge", L"C:\\Edge.exe", 72, false);
    const std::wstring kSmall = IconLoader::MakeShellIconCacheKey(L"", L"D:\\Foo\\Bar.exe", 12, false);
    const std::wstring kLarge = IconLoader::MakeShellIconCacheKey(L"", L"D:\\Foo\\Bar.exe", 300, false);

    CHECK(k1 == k2);
    CHECK(k1 != k3);
    CHECK(kSmall.find(L"@32#win") != std::wstring::npos);
    CHECK(kLarge.find(L"@160#win") != std::wstring::npos);
}

void TestControlCenterAndImeHelpers() {
    CHECK(IsValidControlCenterTileId(L"keep_awake"));
    CHECK(IsValidControlCenterTileId(L"power_mode"));
    CHECK(IsValidControlCenterTileId(L"hotspot"));
    CHECK(IsValidControlCenterTileId(L"project"));
    CHECK(IsValidControlCenterTileId(L"screen_off"));
    CHECK(IsValidControlCenterTileId(L"theme_mode"));
    CHECK(IsValidControlCenterTileId(L"desktop_icons"));
    CHECK(!IsValidControlCenterTileId(L"unknown_tile"));

    CHECK(!IsKeepAwakeEnabled());
    const PowerPlanInfo pp = QueryPowerPlanStatus();
    CHECK(pp.available && !pp.activeName.empty());

    (void)EnumerateInputMethods();
}

void TestAppFolderHelpers() {
    CHECK(!IsFolderJunkShortcut(L"输入法管理器", L"C:\\Program Files\\SogouInput\\ConfigTool.exe"));
    CHECK(!IsFolderJunkShortcut(L"设置", L"C:\\Program Files\\SogouInput\\Config.exe"));
    CHECK(!IsFolderJunkShortcut(L"注册表编辑器", L"C:\\Windows\\regedit.exe"));
    CHECK(!IsFolderJunkShortcut(L"IDLE (Python 3.12 64-bit)", L"C:\\Python312\\pythonw.exe"));

    CHECK(IsFolderJunkShortcut(L"官方网站", L"C:\\Program Files\\SogouInput\\home.url"));
    CHECK(IsFolderJunkShortcut(L"7-Zip Help", L"C:\\Program Files\\7-Zip\\7-zip.chm"));
    CHECK(IsFolderJunkShortcut(L"卸载 搜狗输入法", L"C:\\Program Files\\SogouInput\\uninst.exe"));
    CHECK(IsFolderJunkShortcut(L"What is new in the latest version", L"C:\\Program Files\\WinRAR\\whatsnew.txt"));

    InstalledApp a{L"输入法修复器", L"fix.lnk", L"fix.exe", L"输入法修复器", AppCategory::Other, L'S', false};
    InstalledApp b{L"输入法管理器", L"mgr.lnk", L"mgr.exe", L"输入法管理器", AppCategory::Other, L'S', true};
    InstalledApp c{L"设置向导", L"wiz.lnk", L"wiz.exe", L"设置向导", AppCategory::Other, L'S', true};
    std::vector<InstalledApp> sogouChildren = {a, b, c};
    CHECK(SelectPrimaryChildIndex(L"搜狗输入法", sogouChildren) == 1);

    InstalledApp w1{L"WinRAR help", L"h.lnk", L"h.exe", L"winrar help", AppCategory::Other, L'W', false};
    InstalledApp w2{L"WinRAR", L"w.lnk", L"w.exe", L"winrar", AppCategory::Other, L'W', true};
    std::vector<InstalledApp> rarChildren = {w1, w2};
    CHECK(SelectPrimaryChildIndex(L"WinRAR", rarChildren) == 1);
}

void TestTrayIconSizeNormalization() {
    auto measureSpan = [](const std::vector<uint8_t>& buf, int size, int& outW, int& outH, int& minX, int& minY) {
        int maxX = -1, maxY = -1;
        minX = size;
        minY = size;
        for (int y = 0; y < size; ++y) {
            for (int x = 0; x < size; ++x) {
                const uint8_t a = buf[(static_cast<size_t>(y) * size + x) * 4u + 3u];
                if (a >= 32) {
                    minX = std::min(minX, x);
                    minY = std::min(minY, y);
                    maxX = std::max(maxX, x);
                    maxY = std::max(maxY, y);
                }
            }
        }
        outW = (maxX >= minX) ? (maxX - minX + 1) : 0;
        outH = (maxY >= minY) ? (maxY - minY + 1) : 0;
    };

    auto makeBox = [](int size, int x0, int y0, int x1, int y1) {
        std::vector<uint8_t> buf(static_cast<size_t>(size) * size * 4u, 0);
        for (int y = y0; y <= y1; ++y) {
            for (int x = x0; x <= x1; ++x) {
                const size_t i = (static_cast<size_t>(y) * size + x) * 4u;
                buf[i + 0] = 240;
                buf[i + 1] = 180;
                buf[i + 2] = 60;
                buf[i + 3] = 255;
            }
        }
        return buf;
    };

    const auto smallPadded = NormalizeIconBgraBounds(makeBox(64, 26, 26, 37, 37), 64, 64, 48);
    const auto fullSquare = NormalizeIconBgraBounds(makeBox(64, 0, 0, 63, 63), 64, 64, 48);
    const auto wideRect = NormalizeIconBgraBounds(makeBox(64, 12, 22, 51, 41), 64, 64, 48);
    CHECK(smallPadded.size() == 48u * 48u * 4u);
    CHECK(fullSquare.size() == 48u * 48u * 4u);
    CHECK(wideRect.size() == 48u * 48u * 4u);

    int w1 = 0, h1 = 0, x1 = 0, y1 = 0;
    int w2 = 0, h2 = 0, x2 = 0, y2 = 0;
    int w3 = 0, h3 = 0, x3 = 0, y3 = 0;
    measureSpan(smallPadded, 48, w1, h1, x1, y1);
    measureSpan(fullSquare, 48, w2, h2, x2, y2);
    measureSpan(wideRect, 48, w3, h3, x3, y3);

    CHECK(w1 >= 34 && w1 <= 44 && h1 >= 34 && h1 <= 44);
    CHECK(w2 >= 34 && w2 <= 44 && h2 >= 34 && h2 <= 44);
    CHECK(std::abs(w1 - w2) <= 4);
    CHECK(std::abs((x1 + w1 * 0.5) - 24.0) <= 2.5);
    CHECK(w3 >= 34 && h3 >= 16 && w3 > h3);
    CHECK(static_cast<double>(w3) / static_cast<double>(h3) > 1.7 &&
          static_cast<double>(w3) / static_cast<double>(h3) < 2.25);
}

void TestHiddenTrayIconCount() {
    auto make = [](const wchar_t* key) {
        TrayAppIcon item;
        item.key = NormalizeKey(key);
        item.name = key;
        return item;
    };

    // Live icons that are all on the hide list: every icon counts, including two icons of one executable.
    const std::vector<TrayAppIcon> live{
        make(L"C:\\Apps\\A\\a.exe"), make(L"C:\\Apps\\A\\a.exe"), make(L"D:\\Apps\\B\\b.exe"),
        make(L"E:\\Apps\\C\\c.exe")};
    CHECK(CountHiddenTrayIcons(live, {}) == 0);
    CHECK(CountHiddenTrayIcons({}, {L"c:\\apps\\a\\a.exe"}) == 0);

    // Exe paths are case-insensitive and slash-normalised on both sides.
    CHECK(CountHiddenTrayIcons(live, {L"c:/apps/a/a.exe", L"d:\\apps\\b\\b.exe"}) == 3);

    // Stale entries must not inflate the count: an app that already exited keeps its key in the list, a
    // different executable of the same vendor is a different key. This is the bug the menu showed.
    const std::vector<std::wstring> withStale{L"c:\\apps\\a\\a.exe", L"f:\\gone\\old.exe",
                                              L"g:\\gone\\other.exe"};
    CHECK(CountHiddenTrayIcons(live, withStale) == 2);

    // A key present in the list but not in the snapshot (app not running) contributes nothing.
    CHECK(CountHiddenTrayIcons(live, {L"h:\\never\\ran.exe"}) == 0);
}

void TestTrayLiveNameMatching() {
    const std::vector<std::wstring> clash{L"FlClash", L"flclash", L"clash"};
    CHECK(TrayLiveNameMatches(L" FlClash", clash));
    CHECK(TrayLiveNameMatches(L"FlClash  混合", {L"FlClash"}));
    CHECK(!TrayLiveNameMatches(L"FlClashX", {L"FlClash"}));

    // Tooltip with status suffix must still match the exe stem.
    CHECK(TrayLiveNameMatches(L"WinSpeedGuard - 满血性能引擎运行中", {L"WinSpeedGuard"}));
    CHECK(TrayLiveNameMatches(L"Antigravity 截图 (Ctrl+Alt+A)", {L"Antigravity"}));

    // Case / separator folding (the caller supplies the spaced stem variant itself).
    CHECK(TrayLiveNameMatches(L"deepseek harness", {L"DeepSeek Harness"}));
    CHECK(TrayLiveNameMatches(L"DeepSeek Harness (beta)", {L"DeepSeek Harness"}));
    CHECK(!TrayLiveNameMatches(L"DeepSeekHarness", {L"DeepSeek Harness"}));

    // Chinese caption vs. latin exe name: no false positive.
    CHECK(!TrayLiveNameMatches(L" 微信 ", {L"Weixin", L"Weixin"}));
    CHECK(!TrayLiveNameMatches(L"Q", {L"QQ"}));
    CHECK(!TrayLiveNameMatches(L"QQ", {L""}));
}

void TestMessageOnlyWindowEnumeration() {
    WNDCLASSW wc{};
    wc.lpfnWndProc = DefWindowProcW;
    wc.hInstance = GetModuleHandleW(nullptr);
    wc.lpszClassName = L"LiteDockDockTestsMessageWindow";
    CHECK(RegisterClassW(&wc) != 0 || GetLastError() == ERROR_CLASS_ALREADY_EXISTS);
    const HWND mine =
        CreateWindowExW(0, wc.lpszClassName, L"", 0, 0, 0, 0, 0, HWND_MESSAGE, nullptr, wc.hInstance, nullptr);
    CHECK(mine != nullptr);

    // EnumWindows cannot see `mine`: the desktop-wide sibling walk must, together with its process id.
    std::vector<std::pair<HWND, DWORD>> windows;
    EnumerateDesktopMessageOnlyWindows(windows);
    bool found = false;
    size_t foreign = 0;
    for (const auto& [hwnd, pid] : windows) {
        if (hwnd == mine) found = (pid == GetCurrentProcessId());
        if (pid != GetCurrentProcessId()) ++foreign;
    }
    CHECK(found);
    CHECK(foreign > 0);  // explorer and the input method always own message-only windows

    // A destroyed window must not be reported any more.
    DestroyWindow(mine);
    EnumerateDesktopMessageOnlyWindows(windows);
    for (const auto& [hwnd, pid] : windows) {
        CHECK(hwnd != mine);
    }
}

}  // namespace

int main() {
    TestSpring();
    TestDockLayout();
    TestDragTargetSlot();
    TestDockModel();
    TestConfigJson();
    TestMacIconMatching();
    TestPrimaryAppFilter();
    TestCategoriesAndUninstallGuard();
    TestTopBarClockFormat();
    TestTopBarContrastResolution();
    TestTrayPathResolution();
    TestTrayMonochromeConversion();
    TestNotificationParsing();
    TestAppInitialIndex();
    TestLunarCalendar();
    TestShellIconCacheKey();
    TestControlCenterAndImeHelpers();
    TestAppFolderHelpers();
    TestTrayIconSizeNormalization();
    TestTrayLiveNameMatching();
    TestHiddenTrayIconCount();
    TestMessageOnlyWindowEnumeration();
    printf("All DockTests passed.\n");
    return 0;
}

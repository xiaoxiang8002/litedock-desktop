# LiteDock

兼容 **Windows 10 (1803+) / Windows 11** 的超轻量 C++20 原生毛玻璃程序坞（Dock）。

## 核心特点

- **极致轻量化**：纯 C++20 + Win32 + Direct2D + `Windows.UI.Composition` 静态链接编译（`/MT`），单文件零外部运行库依赖；静止时自动挂起渲染循环（0% CPU / GPU），常驻内存占用极低。
- **真·毛玻璃质感**：基于 `HostBackdropBrush` + 高斯模糊 + 自适应深浅半透明染色 + 细微噪点防色带 + 1px 玻璃高光边缘。
- **macOS 原生超椭圆图标套件**：纯 Direct2D 矢量绘制 Finder（资源管理器）、Safari（Edge）、备忘录、终端、计算器、废纸篓、设置与启动台，其余第三方应用自动居中加框统一质感（支持在设置中一键切换原生图标）。
- **全部应用启动面板（替代 Windows 开始菜单）**：Dock 左侧固定「全部应用」按钮（或按 `Alt + Space` 呼出），支持中英文实时搜索、滚轮翻页、右键固定到程序坞、文件管理器/设置/电源快捷操作及右上角 Windows 风格 `×` 关闭按钮。
- **Windows 原生逻辑**：不篡改、不注入第三方应用窗口，窗口关闭按钮与行为完全保持 Windows 原生右侧关闭习惯。
- **丝滑物理动效**：高斯鱼眼平滑放大、弹簧点击弹跳、同排拖拽换位、向上撕离取消固定、支持从资源管理器直接拖入图标固定。
- **任务栏安全接管**：启动自动隐藏 Windows 原生任务栏并释放底部工作区，内置独立极轻量看门狗进程与崩溃保护，任何异常退出自动无损恢复系统任务栏。

## 快捷键与命令行

- `Alt + Space`：打开 / 关闭「全部应用」毛玻璃面板
- `Ctrl + Alt + T`：一键显示 / 隐藏 Windows 原生任务栏
- `Ctrl + Alt + ,`：打开程序坞设置窗口
- `LiteDock.exe --keep-taskbar`：启动时不隐藏原生任务栏（调试友好）
- `LiteDock.exe --restore-taskbar`：立即恢复系统任务栏并退出

## 编译构建

需要 Visual Studio 2022 Build Tools（含 C++ 桌面开发与 CMake/Ninja）：

```powershell
powershell -ExecutionPolicy Bypass -File .\build.ps1 -Clean
```

编译产物位于 `dist\LiteDock.exe`。

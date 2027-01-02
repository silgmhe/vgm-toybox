# 原生标题栏跟随应用主题：调研

> 日期：2027-01-02
> 分支：`feature/optimisation`（基线 `master` `c723bff`；实现提交 `0f48b17`、`8dcbd97`、`8925d20`）
> 范围：standalone 主窗口与设置对话框由系统绘制的标题栏（Windows / macOS / Linux）；插件 wrapper 的窗口归宿主，不在范围内
> 关联：`docs/desgin/2027-01-02-titlebar-theme.md`（设计，含 D1–D10 与里程碑）、`docs/desgin/native-window-and-audio-settings.md` §4 第 1 条（已按本次决定改写）、`docs/desgin/settings-and-theme-design.md`、`docs/desgin/2027-01-01-oscilloscope-panel.md` §4.6（主题色）
> 状态：**已确认并实现**（2027-01-02：Q1–Q7 见 §8；设计见 `docs/desgin/2027-01-02-titlebar-theme.md`；M0 文档 `3b307da`、M1 `0f48b17`、M2/M3 `8dcbd97`、M5 对话框 `8925d20`；自动验证完成，真实窗口人工验收待用户实测；插件内字体对话框按方案 A 保持系统标题栏）

## 0. 结论先行

**需求可行，但三个系统的"标题栏"由不同的人绘制，能改到的程度并不一样。**

- **现状**：我们的 standalone 窗口用的是系统原生标题栏（`StandaloneApp.cpp:363` `setUsingNativeTitleBar (true)`）。标题栏由 DWM（Windows）、AppKit（macOS）或窗口管理器（Linux）绘制，颜色**不读我们的 Theme**，所以应用选深色而系统是浅色时就会看到白色标题栏。并且 JUCE 8.0.9 从不调用 `DwmSetWindowAttribute`（Windows 端只有无边框阴影路径会调 `DwmExtendFrameIntoClientArea`，`juce_Windowing_windows.cpp:2456`），而 Windows 对 Win32 窗口**默认按浅色绘制标题栏**（Microsoft 文档明确写"出于兼容性默认按不支持深色处理"），所以 Windows 上标题栏既不会跟应用主题、也不会自动跟系统深色。
- **平台能力差异（决定性的事实）**：
  - **Windows 11（build 22000 及以上）**：`DwmSetWindowAttribute` 的 `DWMWA_CAPTION_COLOR`(35) / `DWMWA_TEXT_COLOR`(36) / `DWMWA_BORDER_COLOR`(34) 可把标题栏底色、文字色、边框色设成任意 `COLORREF`，加上 `DWMWA_USE_IMMERSIVE_DARK_MODE`(20) 即可**精确匹配我们的浅/深主题**，同时保留系统标题栏的全部能力（贴靠、系统菜单、最大化、阴影）。
  - **Windows 10（1809 及以上）**：只有深/浅开关（`DWMWA_USE_IMMERSIVE_DARK_MODE`，20H1+ 为 20，早期为 19；Windows 10 支持不在官方枚举文档里，是社区与 Electron/Qt 等常用的做法），不能指定任意颜色 → 只能得到"系统深色标题栏"，与主题同深浅，但不等于 palette 色值。更老版本无效果。
  - **macOS（最低 10.15，`README.md:98`）**：`NSWindow.appearance = NSAppearanceNameDarkAqua / NSAppearanceNameAqua`（10.14+）可以让单个窗口的标题栏、标题文字、交通灯按钮跟随应用明暗，保留原生外观；**不能**直接指定 palette 色值，要精确颜色得用"透明标题栏 + 窗口背景色"的技巧（风险较高，不建议）。macOS 的系统深色标题栏与我们的 `#262a32` 已很接近。
  - **Linux**：标题栏通常由窗口管理器/合成器绘制（SSD），X11/EWMH 与 XDG 都**没有**按窗口设置标题栏颜色或明暗的标准协议；`_GTK_THEME_VARIANT` 这个 X11 属性只在部分环境（GNOME/mutter X11 下的 GTK 主题装饰）被响应，不是标准，openbox/KWin 与 Wayland 会话（JUCE 8.0.9 无 Wayland 后端，走 XWayland）都不能保证。要么保持系统标题栏（跟随 WM 主题），要么在 Linux 上改回 JUCE 自绘标题栏——后者会失去当初换原生标题栏的全部理由（`native-window-and-audio-settings.md` §1）。
- **推荐方案**：做一个 standalone 侧的轻量模块（形状沿用 `TrayIcon_*`：每个平台一个实现文件），由纯函数根据当前 palette 算出 `{浅/深, 标题栏色, 文字色, 边框色}`（可单测），在窗口句柄存在后调用平台 API 应用，并在主题变化时重新应用。Windows 11 精确三色、Windows 10 仅深浅开关、macOS 切窗口 appearance、Linux 保持系统标题栏。不新增设置项，不改窗口布局，不碰插件宿主窗口。
- **决策（Q1–Q7，§8）**：全部按推荐项确认——始终跟随当前生效 palette；Windows 11 精确三色 + Windows 10 仅深浅开关；颜色取 `windowTop` / `primaryText` / `border`；macOS 只切 `NSWindow.appearance`；Linux 保持系统标题栏；主窗口先行、顺带修复「跟随系统」实时刷新，对话框上色后续按 M5 方案 A 补齐（形式调研与采用结论见 §5.4）；不加设置项。设计见 `docs/desgin/2027-01-02-titlebar-theme.md`。
- **对话框上色（§5.4，M5 方案 A 已实现）**：字体对话框在 standalone 中用 `LaunchOptions::create()` 后先经 `StandaloneHooks::applyWindowTitleBar` 应用样式，再 `enterModalState()` 显示（避开首帧闪系统色）；Audio/MIDI 设置对话框由 JUCE 内部同步创建，可在 `showAudioSettingsDialog()` 前后比较 `Desktop` 顶层组件拿到新 `DialogWindow*`（`SettingsComponent` 是 private，复刻不可行）；两者均复用主窗口的样式函数。插件 wrapper 内的字体对话框保持系统标题栏。
- **验证边界**：harness 不创建窗口 peer（`vgm_app_test` 无法截图系统标题栏），平台调用只能靠真实窗口人工验证；纯函数（配色选择、对比度、COLORREF 转换）可进 `vgm_core_test`/`vgm_ui_test`。本机是 Windows 11，Windows 路径可实测；macOS / Linux 仍只有 CI 编译覆盖。

## 1. 需求与范围

用户需求（要点）：

- 目前 standalone 标题栏是系统标题栏，切换 VGM Toybox 主题时它不跟着变；例如操作系统为浅色主题、应用主题选深色时，系统标题栏仍然是白色，显得突兀。
- 希望标题栏能和应用主题协调。

本次调研范围：

- 梳理 standalone 窗口当前的原生标题栏实现、主题的生效与传播链路、各系统标题栏的绘制方式与可用的应用级控制 API。
- 分析"标题栏随应用主题"在三平台上的可行性、实现位置、触发链路、风险与验证方式。
- 列出需要讨论的决策问题（§8），**本轮不改代码**。

明确不涉及 / 待确认：

- VST3 / AU / AAX 插件窗口由宿主 DAW 绘制和管理，本应用不控制，也不应尝试控制。
- 托盘右键菜单、系统文件选择框、原生消息框属于系统 UI，不在范围内。
- 是否覆盖我们自己的 `Audio/MIDI Settings` 与 `Choose Font` 对话框（它们是独立 native 标题栏窗口，见 §2.3、Q6），待确认。
- 是否新增"标题栏跟随主题"设置开关（§8 Q7）。

## 2. 现状走查

### 2.1 窗口与原生标题栏

- standalone 主窗口是 `ToyboxFilterWindow : juce::StandaloneFilterWindow`（`plugin/Source/Standalone/StandaloneApp.cpp:70`），`StandaloneFilterWindow` 继承 `DocumentWindow`。
- `createWindow()`（`StandaloneApp.cpp:335`）在构造窗口后调用：
  - `window->setUsingNativeTitleBar (true)`（`:363`）
  - `window->setTitleBarButtonsRequired (juce::DocumentWindow::allButtons, false)`（`:367`）
- 之后 `initialise()` 调用 `mainWindow->setVisible (true)`（`StandaloneApp.cpp:269`）；窗口上桌面后才有 peer（`getWindowHandle()` 非空）。
- 原生标题栏下，标题栏和边框是系统的非客户区，`DocumentWindow::getTitleBarHeight()` 返回 0，编辑器拿到的是整个客户区（`docs/desgin/native-window-and-audio-settings.md` §2.1），所以改标题栏颜色**不影响我们的布局和绘制**。
- 取原生窗口句柄的方式是 `juce::Component::getWindowHandle()`（`juce_Component.cpp:393-399`，返回 `peer->getNativeHandle()`）：
  - Windows：`HWND`（`juce_gui_basics/native/juce_Windowing_windows.cpp:1496`）
  - macOS：`NSView*`（`juce_gui_basics/native/juce_NSViewComponentPeer_mac.mm:335`），`[view window]` 即 `NSWindow*`
  - Linux：X11 `Window`（`juce_gui_basics/native/juce_Windowing_linux.cpp:96-98`）
- JUCE 自身不对标题栏做任何明暗设置：
  - Windows 只对无边框窗口调用 `DwmExtendFrameIntoClientArea`（`juce_Windowing_windows.cpp:2456`），全 `modules/` 无 `DwmSetWindowAttribute`。
  - macOS 把内容视图强制成 Aqua（`juce_NSViewComponentPeer_mac.mm:265` `[view setAppearance: ...Aqua]`），但**没有**设置 `NSWindow` 的 appearance；窗口标题栏仍跟随系统外观。

### 2.2 主题配色与传播链路

- 两套调色板：`kLight`（`plugin/Source/ui/Theme.cpp:24`）与 `kDark`（`:97`）；`palette()` 按 `currentTheme` 选一套（`:156-159`）。与本需求相关的角色（`Theme.h:36,39-40`）：
  - `window` / `windowTop` / `windowBottom`：浅色 `#f2f2f7` / `#f9f9fc` / `#ecedf2`（`Theme.cpp:26-28`），深色 `#21252b` / `#262a32` / `#1a1e24`（`:99-101`）。
  - `primaryText`：浅 `#1d1d1f`（`:32`），深 `#abb2bf`（`:105`）。
  - `border`：浅 `#d7d7dd`（`:34`），深 `#181a1f`（`:107`）。
  - 编辑器窗口背景是 `windowTop → windowBottom` 的竖向渐变（`PluginEditor.cpp:408-410`），内容顶部紧接标题栏。
- 主题模式：`SettingsStore::ThemeMode { light, dark, followSystem }`（`SettingsStore.h:61`），键 `theme.mode`（`SettingsStore.cpp:25`）；默认、空值与非法值均为 `light`（`SettingsStore.cpp:1142-1156`，重置也写 light，`:1115`）；`followSystem` 通过 `theme::systemTheme()` 取 `juce::Desktop::getInstance().isDarkModeActive()`（`Theme.cpp:171-174`）。
- 生效与触发：
  - 编辑器构造时 `applyPalette()`（`PluginEditor.cpp:59`；函数体 `:267-271` 做 `theme::setTheme(paletteFor(getThemeMode()))` + `lookAndFeel.refresh()`）。
  - 编辑器监听 `SettingsStore`（`PluginEditor.cpp:252`），任何设置广播进入 `changeListenerCallback()`（`:307`），其中调用 `applyPalette()`（`:314`），再 `sendLookAndFeelChange()` / 重绘。
  - 存储模式 → 调色板的映射 `paletteFor()` 目前是 `PluginEditor.cpp:34-48` 的匿名 namespace 函数。
  - 所有主题入口（Appearance 页 `setThemeMode`，`SettingsOverlay.cpp:289`；菜单 `MainMenu.h:366`）都写 `SettingsStore` 并广播，所以只要挂到 store 广播或 `applyPalette()` 上，就能覆盖全部切换路径。
- 层级提示：编辑器（共享静态库 `VGMToybox`）拥有"当前 palette"；主窗口在 standalone 目标 `VGMToybox_Standalone`（`plugin/CMakeLists.txt:332-350`）里创建，standalone 应用类目前**没有**监听 `SettingsStore`。所以"谁在主题变化时通知主窗口"需要一个明确的连接点（§5.2）。
- 另一个现存缺口：**"跟随系统"不是实时跟随**。`applyPalette()` 只在构造与设置广播时调用，全仓没有注册 `Desktop::addDarkModeSettingListener`；运行期间系统切换浅/深色后，应用内容不会变化，直到重启或有任意设置变更。JUCE 8.0.9 提供了该监听接口（`juce_Desktop.h:188-209`），三平台都实现了系统明暗检测与通知（Windows `juce_Windowing_windows.cpp:854`、macOS `juce_Windowing_mac.mm:304`、Linux XSettings `juce_Windowing_linux.cpp:655-695`）。这一点与"标题栏跟随谁"直接相关（§6 第 5 条、§8 Q6）。

### 2.3 还有哪些带原生标题栏的窗口

| 窗口 | 来源 | 是否本次范围内 |
|---|---|---|
| standalone 主窗口 | `StandaloneApp.cpp:335-372` | **是**（核心需求） |
| Audio/MIDI 设置对话框 | JUCE `StandalonePluginHolder::showAudioSettingsDialog()`，`juce_audio_plugin_client/Standalone/juce_StandaloneFilterWindow.h:284-317`，`useNativeTitleBar = true`（`:313`） | 待定（Q6） |
| 字体选择对话框 `Choose Font` | `AppearanceSettingsPage` 的 `DialogWindow::LaunchOptions`，`SettingsOverlay.cpp:317-325`，`useNativeTitleBar = true`（`:323`）；standalone 与插件里都有 | 待定（Q6） |
| Settings / About / Export / Message 覆盖层 | 编辑器子组件，无原生标题栏 | 否 |
| 文件选择器 / 托盘菜单 | 系统原生组件/菜单 | 否 |

### 2.4 既有设计决定（将被本次需求改写）

`docs/desgin/native-window-and-audio-settings.md` §4 第 1 条（`:175`）当时明确写着：

> **标题栏颜色跟系统，不跟 Theme。** JUCE 8.0.9 从不调用 `DwmSetWindowAttribute`……**决定不改**——一旦按 Theme 强制，系统设置就对标题栏失效，等于又把窗口管理拿回来一半。如果以后要改，位置在拿到 peer 之后、`#if JUCE_WINDOWS` 里调一次 Dwm 即可，代价是上面那句话。

本次需求就是重新评估这个取舍：保留原生标题栏（窗口管理仍归系统），但给它的**颜色**加一层应用控制。落地后必须同步改写该条，同时把三平台差异记进去，否则两份文档会互相冲突（规则：过时文档及时更新）。

## 3. 各平台标题栏机制差异

### 3.0 总览

| 维度 | Windows 10（1809+） | Windows 11（22000+） | macOS（10.15+） | Linux X11 / XWayland |
|---|---|---|---|---|
| 谁绘制标题栏 | DWM（非客户区） | DWM（非客户区） | AppKit（`NSWindow`） | 窗口管理器/合成器（SSD；本应用不使用 CSD） |
| 应用层 API | `DwmSetWindowAttribute` | `DwmSetWindowAttribute` | `NSWindow.appearance` | 无标准 API |
| 指定任意底色 | 否（只有系统深/浅标题栏） | **是**（标题栏/文字/边框三色） | 否（仅系统浅/深外观）；精确色需透明标题栏技巧 | 否 |
| 保留系统窗口能力（贴靠/最大化/系统菜单/阴影/交通灯/全屏） | 是 | 是 | 是 | 是（只要保持原生） |
| 运行中切换 | 可（改属性并强制非客户区重绘，需实测确认） | 可（同上） | 可（立即） | 取决于 WM，不可控 |
| 与系统"跟随系统"的关系 | 显式设置后即按应用值，不再随 OS | 同左；自定义色优先于深色标志与强调色 | 显式 appearance 覆盖系统；`nil` 恢复跟随 | 由 WM 决定 |

### 3.1 Windows（DWM）

**机制**：原生标题栏是非客户区，由 DWM 绘制。Win32 应用必须调用 `DwmSetWindowAttribute(HWND, attribute, &value, sizeof value)` 才会得到深色标题栏（Microsoft："出于向后兼容，Windows 默认给 Win32 应用浅色标题栏"）。

可用属性：

| 属性 | 值 | 类型 | 效果 | 官方最低版本 |
|---|---|---|---|---|
| `DWMWA_USE_IMMERSIVE_DARK_MODE` | 20 | `BOOL` | `TRUE` 强制深色框架/标题栏与浅色文字，`FALSE` 强制浅色 | Windows 11 build 22000（文档）；Windows 10 1809+ 是社区普遍做法：build 18985+ 用 20，17763–18984 用 **19**，文档未列 |
| `DWMWA_BORDER_COLOR` | 34 | `COLORREF` | 窗口 1px 边框色；`DWMWA_COLOR_DEFAULT (0xFFFFFFFF)` 恢复系统默认，`DWMWA_COLOR_NONE (0xFFFFFFFE)` 不画边框 | Windows 11 build 22000 |
| `DWMWA_CAPTION_COLOR` | 35 | `COLORREF` | 标题栏底色；`DWMWA_COLOR_DEFAULT` 恢复系统默认 | Windows 11 build 22000 |
| `DWMWA_TEXT_COLOR` | 36 | `COLORREF` | 标题文字色；`DWMWA_COLOR_DEFAULT` 恢复系统默认 | Windows 11 build 22000 |

要点与坑：

1. **`COLORREF` 是 `0x00BBGGRR`**，不是 JUCE 的 `0xAARRGGBB`；必须显式转换（如 `#262a32` → `0x00322A26`），并给纯函数加单测。
2. `DWMWA_CAPTION_COLOR` 与 `DWMWA_USE_IMMERSIVE_DARK_MODE` 没有依赖关系，且 caption 颜色优先级更高（Microsoft Q&A 实测）；但一起设置深色标志能保证标题文字/按钮在深色底上的默认对比度，且 `DWMWA_TEXT_COLOR` 可以显式指定文字色。
3. **运行时切换**：只调用 `DwmSetWindowAttribute` 后 DWM 不保证立刻重绘非客户区（社区与 Microsoft Q&A 报告需触发一次重算）。稳妥做法是随后调用
   `SetWindowPos(hwnd, nullptr, 0, 0, 0, 0, SWP_FRAMECHANGED | SWP_NOMOVE | SWP_NOSIZE | SWP_NOZORDER | SWP_NOACTIVATE)`
   （必要时也可 `WM_NCACTIVATE`，作为实测后的备选）。首次应用放在 `setVisible(true)` 之后、句柄已存在时。
4. **旧版本降级**：对无法识别的属性 `DwmSetWindowAttribute` 返回失败 HRESULT，直接忽略即可；`20` 失败后再试 `19`（Windows 10 1809–1903）。Windows 10 上 34/35/36 全部无效，只剩深/浅开关 → 深色标题栏是系统自带的深色（近黑/深灰）、文字自动变浅，**不等于**我们的 `#262a32`。
5. **高对比度主题**：Windows 辅助功能的高对比度主题启用时，应跳过自定义颜色（或写 `DWMWA_COLOR_DEFAULT` 恢复系统默认），否则可能让标题文字/按钮失去可读性。用 `SystemParametersInfo(SPI_GETHIGHCONTRAST, ...)` 判断。
6. **个人化设置冲突**：设置 `DWMWA_CAPTION_COLOR` 后，会覆盖 Windows"在标题栏和窗口边框上显示强调色"的个人化设置（该设置本来就只对部分应用生效）。这是"应用主题优先"的必然代价，写进文档。
7. **非活动窗口、标题按钮对比度**：`DWMWA_BORDER_COLOR` 文档明确要求应用自行处理激活/非激活状态；标题栏按钮（最小化/最大化/关闭）字形对比度通常由 DWM 自动处理，但我们的颜色（浅 `#f9f9fc` / 深 `#262a32`，与系统默认非常接近）仍需在实机上分别看浅/深、激活/非激活。
8. **链接与头文件**：需要 `<dwmapi.h>` 与 `dwmapi` 库。JUCE 的 `juce_gui_basics.cpp` 在 MSVC 下 `#pragma comment(lib, "dwmapi.lib")`，但 standalone 自己的平台文件应显式 `target_link_libraries(VGMToybox_Standalone PRIVATE dwmapi)`，不依赖 pragma。旧 SDK 可能没有 34–36 常量，用 `#ifndef` 兜底。
9. **能保留什么**：原生标题栏的一切——Windows 11 贴靠布局、最大化、Alt+Space 系统菜单、阴影、DPI 缩放。

### 3.2 macOS（AppKit / NSWindow）

**机制**：macOS 的标题栏是 `NSWindow` 的框架视图，由 AppKit 按窗口的 `effectiveAppearance` 绘制（内容视图也可覆盖）。默认跟随系统明暗；可以**按窗口**设置 `NSWindow.appearance`：

```objc
NSWindow* nsWindow = [(NSView*) window.getWindowHandle() window];
[nsWindow setAppearance: [NSAppearance appearanceNamed: dark ? NSAppearanceNameDarkAqua
                                                            : NSAppearanceNameAqua]];
```

- `NSAppearanceNameAqua` / `NSAppearanceNameDarkAqua` 自 macOS 10.14 起可用；本仓库最低 macOS 10.15（`README.md:98`），满足。
- 这是 Apple 官方文档支持的做法（可赋给 `NSAppearance` 到 app、window 或 view）；窗口标题栏、标题文字、交通灯按钮、附着的 sheet 会跟随，原生阴影、全屏、双击标题栏缩放都不受影响。`appearance = nil` 恢复跟随系统。
- JUCE 已经把内容视图强制为 Aqua（`juce_NSViewComponentPeer_mac.mm:265`），我们的内容全部是 JUCE 自绘（颜色来自 `theme::`），所以给 `NSWindow` 设置 appearance **不会**影响 JUCE 绘制的内容，也不会被 JUCE 反向覆盖（我们设置的是 window 级，不是 view 级）。原生弹出菜单/对话框属于其他窗口，行为另行确认。
- **精确匹配 palette 色值（不建议）**：`titlebarAppearsTransparent = YES` + `window.backgroundColor = 主题色` 可以让标题栏区域显示窗口背景色，但会失去标准标题栏材质/分隔感，并需自行处理激活/非激活变暗、高对比度、全屏标签栏、sheet 等；标题文字/按钮颜色仍要靠 appearance。收益只是把系统深灰换成 `#262a32`，不值得引入这些不确定项。
- **限制**：macOS 没有公开的"给标准标题栏刷任意颜色"API（`NSThemeFrame` 私有 API 不能用）；若要 100% 精确色只能走上面的透明技巧或自绘标题栏（自绘还会失去系统窗口行为）。
- 实现落点：standalone 目标里新增 `.mm` 文件（类似 `TrayIcon_mac.mm`，`plugin/CMakeLists.txt:344`）；CI 在 macOS 15 上编译。`vgm_app_test` 无 peer，行为无法自动断言。

### 3.3 Linux（X11 / XWayland）

- JUCE 8.0.9 的 Linux 后端只有 X11（无 Wayland 后端；Wayland 会话下通过 XWayland 运行），窗口装饰由窗口管理器/合成器负责（SSD，server-side decorations）。标题栏的外观完全由 WM 主题（GTK 主题、KDE 配色、openbox 主题等）决定。
- X11/EWMH/XDG 没有"按窗口设置标题栏颜色或明暗"的标准协议；窗口管理器没有义务读取应用提供的提示。
- `_GTK_THEME_VARIANT`：GTK 应用在 X11 窗口上设置该属性（UTF8_STRING `"dark"` / `"light"`）来请求 GTK 主题变体；在 GNOME/mutter（X11）上社区实践表明它会影响 SSD 窗口的标题栏变体（如 Ubuntu Yaru 的深色标题栏）。但它不是标准：openbox/KWin 等不看它，依赖 GTK 主题装饰的 WM 才会响应；Wayland 会话下多数无效（社区报告 GNOME Wayland 上无效）。而且它只能选深/浅变体，不能指定色值。若实现，只能作为 best-effort，且当前 WSL + openbox 的验证环境无法验证（openbox 用自身主题，会忽略该属性）。
- **自绘标题栏的替代路线**：`setUsingNativeTitleBar(false)` 让 JUCE 画标题栏，颜色完全可控，但会失去当初切换到原生标题栏换来的系统能力（拖标题栏吸附半屏、Alt+Space、系统菜单、窗口阴影、系统拖拽循环等，`native-window-and-audio-settings.md` §1 有完整清单）。仅在 Linux 上单独退回自绘还会造成跨平台窗口行为不一致，**不推荐**。
- 结论：Linux 推荐保持系统标题栏不动，明确记录"标题栏随 WM 主题，不随应用主题"的限制；是否附加 `_GTK_THEME_VARIANT` 尽力而为的提示作为 Q5 选项。

## 4. 可行性评估

| 目标 | Windows 11 22000+ | Windows 10 1809+ | macOS 10.15+ | Linux（保持原生） |
|---|---|---|---|---|
| 标题栏明暗随应用主题 | 可行（属性 20 + 35/36） | 可行（属性 20/19，仅系统深浅标题栏） | 可行（`NSWindow.appearance`） | 不可保证（WM 主题决定） |
| 标题栏底色精确等于 palette | **可行**（`DWMWA_CAPTION_COLOR`） | 不可（只能系统深色标题栏） | 仅 hack（透明标题栏 + 背景色，不建议） | 不可 |
| 保留原生窗口管理能力 | 是 | 是 | 是 | 是 |
| 切换主题立即生效 | 可行（需 `SWP_FRAMECHANGED` 强制重绘，实测确认） | 同左 | 可行（立即） | 否 |
| 自动化验证 | 纯函数单测 + 人工实机 | 同左 | CI 仅编译；人工实机 | 同左（若做属性，需特定桌面环境） |

**可行性结论**：核心诉求"应用深色时标题栏不是白色"在 Windows（Win10 1809+）与 macOS 上可以稳定实现且不牺牲原生窗口特性；Windows 11 上能做到与调色板精确一致；Windows 10 上退化为系统深色标题栏；Linux 无法在保持原生标题栏的前提下保证，只能接受系统标题栏或采用自绘标题栏。

## 5. 推荐实现方案（已确认；详细设计见 `docs/desgin/2027-01-02-titlebar-theme.md`）

### 5.1 标题栏颜色取值

候选直接复用现有 palette 角色，避免新增专用字段（规则 §7：如需新字段走四步并同步两套主题；这里不需要新色相）：

| 候选底色 | 浅色主题 | 深色主题 | `primaryText` 对比度（浅/深） | 说明 |
|---|---|---|---|---|
| `windowTop`（**推荐**） | `#f9f9fc` | `#262a32` | **16.02 : 1 / 6.75 : 1** | 与编辑器内容顶部渐变起点（`PluginEditor.cpp:408-410`）无缝衔接 |
| `window` | `#f2f2f7` | `#21252b` | 15.08 : 1 / 7.22 : 1 | 应用的基础背景色，与系统默认标题栏更接近 |

- 文字色：`primaryText`（两种候选底色上均远超 WCAG AA 4.5:1，也超过 AAA 的 7:1 除深色 `windowTop` 的 6.75 外——仍满足 AA 且远超图形 3:1）。
- 边框色：`border`（浅 `#d7d7dd`、深 `#181a1f`，与 `windowTop` 的对比度 1.36 / 1.21，是低对比细线，符合边框语义）；也可以不设、保留系统默认。
- `darkChrome` 来自当前 palette 的 `theme::Id`（或 `theme::current() == theme::Id::dark`），不靠亮度反推，避免歧义。
- 每个平台用同一份 `TitleBarStyle`（`darkChrome` + `caption` / `text` / `border`），各平台只负责把需要的字段翻成自己的 API。Windows 10 只用 `darkChrome`；macOS 只用 `darkChrome`；Windows 11/Linux 可选属性用色值。

### 5.2 模块与接口

放在 standalone 侧，沿用 `TrayIcon` 的分平台文件模式（`plugin/CMakeLists.txt:342-350`）：

| 文件 | 内容 |
|---|---|
| `plugin/Source/Standalone/TitleBar.h` / `TitleBar.cpp` | 纯逻辑：`titleBarStyleFor(const theme::Palette&)`、`colorRefFor(juce::Colour)`（Windows 字节序转换，可跨平台单测）；平台无关入口 `applyTitleBarTheme(juce::Component& window)` 的声明 |
| `plugin/Source/Standalone/TitleBar_windows.cpp` | `DwmSetWindowAttribute` + `SetWindowPos(SWP_FRAMECHANGED)`；属性 20→19 回退；高对比度跳过；`DWMWA_COLOR_DEFAULT` 复位 |
| `plugin/Source/Standalone/TitleBar_mac.mm` | `NSWindow` 的 `appearance` 切换（`Aqua` / `DarkAqua`） |
| `plugin/Source/Standalone/TitleBar_linux.cpp` | 默认 no-op；若采用 Q5 的 best-effort，仅尝试 `_GTK_THEME_VARIANT` |

接口草案：

```cpp
namespace toybox::standalone
{
struct TitleBarStyle
{
    bool darkChrome = false;        // Windows 20/19 与 macOS appearance 用
    juce::Colour caption;           // Windows 11 DWMWA_CAPTION_COLOR
    juce::Colour text;              // Windows 11 DWMWA_TEXT_COLOR
    juce::Colour border;            // Windows 11 DWMWA_BORDER_COLOR
};

// 纯函数：由当前 palette 决定标题栏样式（可在 vgm_ui_test 断言）
TitleBarStyle titleBarStyleFor (const ui::theme::Palette& palette, ui::theme::Id id);

// Windows 的 COLORREF 是 0x00BBGGRR；纯函数并单测（如 #262a32 -> 0x00322A26）
std::uint32_t colorRefFor (juce::Colour colour);

// 平台实现；peer 未创建（getWindowHandle() 为空）时安全返回；仅消息线程调用
void applyTitleBarStyle (juce::Component& window, const TitleBarStyle& style);
}
```

- 触发时机：
  1. 首次：`StandaloneApp::initialise()` 在 `mainWindow->setVisible(true)` 之后调用一次（此时 peer 已存在）。
  2. 主题变化：不能让 standalone 再实现一份 `ThemeMode → palette` 的映射（`paletteFor()` 目前在 `PluginEditor.cpp:34-48` 匿名 namespace，规则 §13 要求单一来源）。推荐在现有 `StandaloneHooks`（`StandaloneHooks.h`，编辑器与 standalone 之间的运行时能力表）里加一个"调色板已应用"回调（例如 `std::function<void()> paletteApplied;` 或 `applyWindowChrome`），由 `ToyboxAudioProcessorEditor::applyPalette()`（`PluginEditor.cpp:267-271`）在 `theme::setTheme()` 之后调用；standalone 填的这个 lambda 把当前 `theme::palette()`/`theme::current()` 传给 `applyTitleBarStyle`。hook 在窗口构造前安装（`StandaloneApp.cpp:345-348`），所以构造期第一次 `applyPalette()` 也能到达（此时 `mainWindow` 尚为空，回调可暂存，等窗口创建并显示后再统一应用）。插件 wrapper 不填该 hook，`applyPalette()` 里判空即可。
  3. 备选：standalone 直接监听 `SettingsStore` 广播，但要同时把 `paletteFor()` 提到共享位置并注意与编辑器监听器的先后顺序（ChangeBroadcaster 按注册顺序回调），不如 hook 直接。
- 平台实现要点见 §3.1–§3.3。Linux 文件必须存在（返回 no-op），保持三平台 `#if` 形状与 `TrayIcon_*` 一致。
- 不改的东西：不新增设置键/设置页行（除非 Q7 选加开关）；不改编辑器布局；不改后端/音频；不触碰插件 wrapper 的宿主窗口；不修改 JUCE 源码。

### 5.3 可维护性与规范

- 样式决策只在一个纯函数里，平台文件只做 API 调用；颜色全部取自 `theme::`（规则 §7），没有新字面量颜色。
- 单测：`UiButtonTest`（或 `TrackScopeTest` 同级的 `vgm_ui_test`）可直接调用 `titleBarStyleFor()` / `colorRefFor()` 断言两套主题的 `darkChrome`、颜色角色、文字对比度与 COLORREF 字节序；CMake 需把 `TitleBar.cpp` 加入测试目标源列表。
- 注释写"为什么"：Windows 10 属性编号回退、COLORREF 字节序、`SWP_FRAMECHANGED` 重绘、macOS 仅 appearance 不刷色、Linux 无协议。
- 文档同步：实现时改写 `docs/desgin/native-window-and-audio-settings.md` §4 第 1 条并新增一小节说明实现与平台差异（或另建设计文档）；`docs/desgin/settings-and-theme-design.md` 若提到标题栏跟系统也需核对。

### 5.4 对话框上色的形式调研（Q6 后续项）

**范围**：应用里带原生标题栏的对话框只有两个（§2.3）：`Choose Font`（字体选择）与 `Audio/MIDI Settings`（音频/MIDI 设置）。主窗口方案落地后，如果应用主题与系统主题相反，这两个对话框的标题栏仍会反色。按 Q6 决策主窗口先行；**M5 按方案 A（仅 standalone，插件内字体对话框保持系统标题栏）实现**，采用结论见本节末尾。

**共用前提（源码已确认）**

- 两者都是 `juce::DialogWindow`（`DocumentWindow` 子类），`useNativeTitleBar = true`，标题栏是原生系统标题栏，因此和主窗口共用同一个 `TitleBarStyle` 与平台实现（DWM 属性 / `NSWindow.appearance`）。
- 两者都通过 `juce::DialogWindow::LaunchOptions` 创建：
  - `launchAsync()` 同步执行 `create()` + `enterModalState(true, nullptr, true)` 并返回 `DialogWindow*`（`juce_DialogWindow.cpp:125-130`）；
  - `DefaultDialogWindow` 构造时 `setUsingNativeTitleBar (options.useNativeTitleBar)`（`juce_DialogWindow.cpp:103`），`TopLevelWindow` 构造即 `addToDesktop`（`juce_TopLevelWindow.cpp:47`），所以 `create()`/`launchAsync()` 返回时 peer 已存在、`getWindowHandle()` 可用；
  - `enterModalState()` 内才 `setVisible (true)`（`juce_Component.cpp:1485`）。
- 两者都是模态（`enterModalState`）；对话框打开期间主窗口被阻塞，用户不能在应用里切换主题，因此打开时应用一次即可。唯一会变化的情况是 `followSystem` 下 OS 自己切换明暗——此时 `StandaloneApp::applyTitleBar()` 在 palette 变化时遍历 `Desktop` 顶层组件，对所有已打开的 `juce::DialogWindow` 一并重新应用样式（M5 已实现）。
- macOS 还可以用 `NSApp.appearance` 在应用级统一外观，但 Windows 没有对应的进程级标题栏默认值（未公开的 `uxtheme!SetPreferredAppMode` 只影响部分控件/菜单，不保证 DWM 标题栏），不能作为跨平台主方案；逐窗口应用与 Q4 的 per-window `NSWindow.appearance` 一致。

**可行形式对比**

| 形式 | 字体对话框 | Audio/MIDI 对话框 | 评价 |
|---|---|---|---|
| **A. 捕获 `launchAsync()` 返回的 `DialogWindow*`** | 可行：`SettingsOverlay.cpp:317-325` 目前丢弃返回值，改成持有返回的 `DialogWindow*` 后立即 `applyTitleBarStyle` | 不可直接用（`showAudioSettingsDialog()` 不返回指针） | 最简单、无脆弱假设；仅适用于我们控制 `LaunchOptions` 的字体对话框 |
| **A1. 字体对话框改用 `create()` → 应用样式 → `enterModalState()`** | 可行：`LaunchOptions::create()` 公开且不显示窗口（`juce_DialogWindow.h:152`）；先应用 DWM 属性，再 `dialog->enterModalState(true, nullptr, true)` 显示 | — | 比 A 多一步，但标题栏属性在首次显示前就生效，**避免打开瞬间闪一帧系统标题栏**；等价于把 `launchAsync()` 的两步拆开（`juce_DialogWindow.cpp:125-130`） |
| **B. 调用前后比较 `Desktop` 顶层组件，找到新出现的 `DialogWindow*`** | 不需要 | 可行：`StandaloneHooks::showAudioSettings`（`StandaloneApp.cpp:445`）目前只调 `holder.showAudioSettingsDialog()`；改为先记录 `Desktop::getInstance()` 的顶层组件集合，调用后再取差集，找到唯一新增的 `juce::DialogWindow*` 立即应用（`Desktop::getNumComponents()/getComponent(i)`，`juce_Desktop.h:242-251`） | 不复制 JUCE 内部装配逻辑，对 JUCE 升级较稳健；依赖"`launchAsync()` 同步创建并显示"这一实现细节（已在 8.0.9 源码确认），找不到就静默跳过；属性在显示后才设置，可能有一帧系统色 |
| **C. 复刻 JUCE 的 `showAudioSettingsDialog()` 自行构造 `DialogWindow`** | — | **不可行**：`SettingsComponent` 位于 `StandalonePluginHolder` 的 `private:` 段（`juce_StandaloneFilterWindow.h:443` 起 private，类定义在 `:463`），外部无法访问；除非复制 JUCE 私有对话框内容或修改 JUCE，维护成本高 | 此前调研误记为 public；核对源码后排除，不采用 |
| **D. 对话框改回 JUCE 自绘标题栏（`useNativeTitleBar=false`）** | 一行改动 | 需要 C 的复刻或改 JUCE（C 不可行） | 与主窗口的系统原生标题栏不一致，失去原生对话框窗口管理；不采用 |
| **E. 应用级外观（macOS `NSApp.appearance`）** | 覆盖 | 覆盖 | 只对 macOS 有效，解决不了 Windows；还会顺带影响原生菜单/警告框外观，并与主窗口 per-window 机制并存两套；不作主方案 |

**归属与复用（方案 A，已采用）**

- 样式仍由同一个 `titleBarStyleFor()` 产生，平台入口仍接受任意 `juce::Component`（有原生句柄即可），没有为对话框新增样式规则。
- 平台代码保持在 standalone 目标（`TitleBar_*` 只编进 `VGMToybox_Standalone`）：
  - `StandaloneHooks` 新增 `std::function<void (juce::Component&)> applyWindowTitleBar`，由 standalone 填入 `applyTitleBarStyle(window, titleBarStyleFor(theme::palette(), theme::current()))`，`clear()` 同步清空。字体对话框（共享 UI，`SettingsOverlay.cpp`）通过该钩子上色；插件 wrapper 表为空 → 插件内的字体对话框保持系统标题栏（**方案 A**，用户确认）。
  - Audio/MIDI 对话框只在 standalone 中存在；其 `showAudioSettings` 钩子的 lambda 改为调用 `StandaloneApp::showThemedAudioSettingsDialog()`：先记录 `Desktop` 顶层组件，调用 `holder.showAudioSettingsDialog()` 后取差集，找到新增的 `juce::DialogWindow` 并立即应用。
- 另一条备选（**方案 B，未采用**）：把 `TitleBar` 平台实现移入共享库 `VGMToybox`，让插件里的字体对话框也跟随主题；代价是 `.mm`/DWM 代码与 `dwmapi` 进入插件二进制、命名空间 `standalone` 需要改名或迁移，本次为保持 standalone 边界不做。

**采用结论（M5，方案 A，2027-01-02 实施）**

- 字体对话框用 **A1**：`SettingsOverlay.cpp` 的 `AppearanceSettingsPage::chooseFont()` 改为 `options.create()` → 若 `StandaloneHooks::applyWindowTitleBar` 存在则调用 → `window->enterModalState (true, nullptr, true)`；与 `launchAsync()` 等价，但标题栏在首帧显示前已着色。
- Audio/MIDI 对话框用 **B**：`StandaloneHooks::showAudioSettings` 改为 `StandaloneApp::showThemedAudioSettingsDialog(holder)`，在 `holder.showAudioSettingsDialog()` 前后对 `Desktop` 顶层组件取差集，找到新增 `juce::DialogWindow` 后立即调用同一平台入口；C 不可行已从表中改为排除。
- 已打开的对话框在主题变化时也刷新：`StandaloneApp::applyTitleBar()` 更新主窗口后遍历 `Desktop` 顶层组件，对所有 `juce::DialogWindow` 重新应用样式（覆盖 `followSystem` 下模态对话框打开时 OS 切换明暗）。
- 插件 wrapper 内的字体对话框保持系统标题栏（方案 A）；平台代码仍只编进 `VGMToybox_Standalone`，无新增文件/CMake 变更。
- 验证边界不变：对话框的原生标题栏同样不在 `vgm_app_test` 的客户区截图里，只能真窗口人工确认（字体对话框从 Appearance 页打开；Audio/MIDI 对话框从 Settings > Audio 打开）。

## 6. 风险、边界与验证限制

1. **harness 看不到系统标题栏**：`vgm_app_test` 不创建 peer（`native-window-and-audio-settings.md` §3.3），`shot` 只能拍客户区，无法自动断言标题栏颜色。自动测试只能覆盖纯函数；平台调用需真实 standalone 窗口人工检查（不按项目规则在自动化里启动 GUI）。
2. **Windows 运行时即时重绘**：改属性后 DWM 可能不立刻重绘非客户区；用 `SetWindowPos(...SWP_FRAMECHANGED...)` 解决，但不同 Windows 版本行为可能有差异，需要用户在 Win11 实机确认"切主题后标题栏立即变化、无需最大化/还原或重新激活"；若不即时，再补 `WM_NCACTIVATE` 或延后重绘。
3. **Windows 10 vs 11**：Win10 只能做到系统深/浅标题栏，不能精确配色；`DWMWA_USE_IMMERSIVE_DARK_MODE` 在 Win10 的可用性官方文档未承诺，需要 `HRESULT` 失败回退；Win10 旧于 1809 无效果，保持浅色标题栏（与当前行为一致）。
4. **高对比度 / 非活动 / 强调色**：高对比度模式下必须保留系统绘制；自定义 caption 色覆盖"在标题栏显示强调色"；非活动窗口是否需要不同颜色（`DWMWA_BORDER_COLOR` 文档要求应用自行处理激活态）需要设计决定——推荐先让 DWM 默认处理 caption 非活动态，不额外维护激活/非活动两套色。
5. **"跟随系统"不实时（现存问题，已按 Q6 纳入本次 M3）**：若标题栏按当前 palette 驱动，而 OS 在运行中切换明暗，应用内容与标题栏都会保持旧主题直到重启/设置变更；若只在显式主题时覆盖、跟随系统时不设属性，则标题栏会随 OS 变而内容不随，反而更不一致。用 `Desktop::addDarkModeSettingListener` 让 `followSystem` 在 OS 切换时实时重算 palette（`PluginEditor` 实现 `juce::DarkModeSettingListener`，模式为 `followSystem` 时调 `applyPalette()` 并触发标题栏同步，详见设计文档 §3.5）。
6. **其它 native 标题栏窗口（已由 M5 方案 A 处理）**：`Audio/MIDI Settings` 对话框（`juce_StandaloneFilterWindow.h:313`）与 standalone 的字体对话框（`SettingsOverlay.cpp`）在 M5 中已跟随应用主题：字体对话框在首次显示前经 `applyWindowTitleBar` 钩子应用；音频对话框由 `showThemedAudioSettingsDialog()` 对 `Desktop` 顶层组件取差集找到新 `DialogWindow` 后立即应用；主题变化时已打开的 `DialogWindow` 由 `applyTitleBar()` 一并刷新。插件 wrapper 内的字体对话框按方案 A 保持系统标题栏（有意为之，平台代码不进入共享库）。
7. **macOS 未实测**：本机是 Windows 11，macOS 只能依赖 CI 编译与后续人工验证；`NSWindow.appearance` 是官方 API、风险低，但交通灯/标题文字/全屏/Sheet 的实际观感需要真机确认。
8. **Linux 限制**：保持原生则无解；`_GTK_THEME_VARIANT` 不可靠（非标准、WM 各异、Wayland 常无效），不能承诺效果。WSL/openbox 也无法验证 GTK 主题装饰的行为。
9. **主窗口重建 / peer 重建**：目前只在初始显示与主题变化时应用；如果未来出现窗口 peer 重建（如切换标题栏样式、某些平台显示变更），需要重新应用（可记在设计文档里）。

## 7. 测试与验收计划（草案）

**自动化（可执行）**

- `vgm_ui_test`：`titleBarStyleFor()` 对两套主题的断言：
  - `darkChrome` 分别为 `false` / `true`；
  - `caption` / `text` / `border` 等于选定的 palette 角色；
  - `contrastRatio(text, caption) >= 4.5`（建议同时断言具体值 16.02 / 6.75 或至少 ≥ 7）；
  - 与 `theme::current()` 一致地随 `setTheme()` 切换（注意测试结束恢复 light，沿用现有 `checkScopePalette` 做法）。
- `colorRefFor()`：`#262a32` → `0x00322A26`、`#f9f9fc` → `0x00FCF9F9`、`#1d1d1f` → `0x001F1D1D`（钉住 `0x00BBGGRR`，防止 R/B 反写）。
- 现有 66 项 `ctest` 应无回归（不改设置键/文案/布局时不需要新 harness 脚本）；CMake 把 `TitleBar.cpp` 加入 `vgm_ui_test` 源列表，并把平台实现加入 `VGMToybox_Standalone`（`plugin/CMakeLists.txt:332-350`），CI 在 Windows x64/arm64、macOS、Linux 编译通过。
- 不新增 GUI 自动化；`vgm_app_test` 无法拍系统标题栏，不写"假通过"的像素断言。

**人工验收清单（真实窗口）**

| 平台 | 检查项 |
|---|---|
| Windows 11（本机） | ① 浅色 OS + 应用深色 → 标题栏深色 `#262a32`、标题文字 `#abb2bf`、边框 `#181a1f`，与内容顶部无缝；② 深色 OS + 应用浅色 → 浅色 `#f9f9fc`、文字 `#1d1d1f`；③ 切换主题后**立即**变化（不最大化/还原）；④ 最大化/还原/最小化后颜色保持；⑤ 激活/非激活状态标题栏可读；⑥ 高对比度模式下不被破坏；⑦ 贴靠、Alt+Space、阴影仍正常 |
| Windows 10（如可得） | 应用深色 → 系统深色标题栏、浅色 → 浅色标题栏；属性失败无崩溃、旧系统保持默认 |
| macOS（需真机/用户） | 浅色 OS + 深色应用 → 深色标题栏 + 浅色标题文字/交通灯；反向同理；全屏、Sheet、最小化正常 |
| Linux | 保持现状不变；若实现 `_GTK_THEME_VARIANT`，仅在 GNOME/X11 等已知响应环境记录结果，并在文档标明"尽力而为" |

**文档**

- 实现后更新 `docs/desgin/native-window-and-audio-settings.md` §4 第 1 条（改为新决定与平台差异）；若新增设计文档则附链接；本调研文档状态改为已确认/已实现并补实测记录。

**实现后验证记录（2027-01-02）**

- `vgm_ui_test`：`checkTitleBarStyle()` 通过（两套主题 `darkChrome` 与三色映射、16.02 / 6.75 对比度、`colorRefFor` 的 `#262a32 → 0x00322A26` / `#f9f9fc → 0x00FCF9F9` / `#1d1d1f → 0x001F1D1D` 与 alpha 忽略）。
- 增量构建与干净构建：`uv run --project tools toybox-build --test --no-deploy` 均通过，`ctest` **66/66**（主窗口干净构建 4m28s；M5 对话框改动后再做干净构建 4m35s，亦 66/66）；两次 `vgm_chip_test` 均 1472 OK / 0 FAIL；颜色字面量自检（除 `Theme.cpp` 外）为空；`git diff --check` 为空。
- 未执行/待补：真实 standalone 窗口的 Windows 11 人工清单（主窗口与 M5 两个对话框；自动化不启动 GUI，避免占用桌面）——待用户实测后在设计文档 §6.4 补记录；macOS / Linux 实机观感（分支尚未推送，CI 编译未跑）。

## 8. 决策记录（Q1–Q7，2027-01-02 已确认）

> 用户于 2027-01-02 确认：Q1–Q5、Q7 按推荐项；Q6 按推荐项，并补充"先调研对话框上色的形式"（见 §5.4）。以下保留原选项与影响作为决策依据。

**Q1 标题栏由谁驱动？** —— **决策：A（推荐）**
- A（**推荐**）：始终跟随**当前生效的 palette**（浅/深）。即"跟随系统"模式下，当前 palette 就是系统明暗对应的那套，标题栏也按它设置。应用内颜色与标题栏永远一致。
- B：只在用户显式选择浅色/深色时覆盖标题栏；"跟随系统"时不设任何 DWM 属性/appearance，让系统标题栏自己跟随 OS（标题栏会实时跟 OS，但应用内容目前不会实时跟，见 Q6）。

**Q2 Windows 上做到什么程度？** —— **决策：A（推荐）**
- A（**推荐**）：Windows 11 22000+ 用 `DWMWA_CAPTION_COLOR/TEXT_COLOR/BORDER_COLOR` 精确匹配 palette（`darkChrome` + 三色）；Windows 10 1809+ 只用 `DWMWA_USE_IMMERSIVE_DARK_MODE`（精确色值不可用，退化为系统深色/浅色标题栏）；更旧或调用失败保持现状；高对比度主题时跳过。代价：覆盖 Windows"在标题栏显示强调色"个人化设置。
- B：所有 Windows 都只用深/浅开关（最保守；Win11 上也只得到系统深色标题栏，不与 palette 精确一致）。
- C：Windows 只做 Win11 精确配色，Win10 完全不处理。

**Q3 标题栏底色/文字/边框取哪些 palette 角色？** —— **决策：A（推荐，含 `border`）**
- A（**推荐**）：底色 `windowTop`，文字 `primaryText`，边框 `border`（与内容顶部渐变无缝，对比度 16.02 / 6.75）。
- B：底色改为 `window`（`#f2f2f7` / `#21252b`，更接近系统默认标题栏），文字仍 `primaryText`。
- C：在 `Palette` 新增专用 `titleBar` / `titleBarText` / `titleBarBorder` 字段并走四步法（将来想单独调标题栏色时更灵活，但要维护两套主题的新角色）。

**Q4 macOS 采用哪种做法？** —— **决策：A（推荐）**
- A（**推荐**）：只切 `NSWindow.appearance`（`Aqua` / `DarkAqua`），使用系统原生深色/浅色标题栏；保留交通灯、全屏、Sheet、高对比度/减弱透明等系统适配；与 palette 只有轻微明暗差异。
- B：追求与 palette 精确一致——再加 `titlebarAppearsTransparent` + `window.backgroundColor` 着色并自行处理激活/非激活/全屏；复杂度与视觉风险明显更高。
- C：macOS 暂不处理（只做 Windows）。

**Q5 Linux 如何处理？** —— **决策：A（推荐）**
- A（**推荐**）：保持系统标题栏，不做任何修改；在设计文档/README 记录"Linux 下标题栏跟随窗口管理器主题，不随应用主题"的限制。
- B：在 A 基础上额外设置 X11 `_GTK_THEME_VARIANT`（best-effort；部分 GNOME/X11 环境可能变色，其余忽略，Wayland 多数无效）；不承诺效果。
- C：Linux 上切回 JUCE 自绘标题栏（颜色完全可控，但失去原生 WM 交互，且与其它平台外观/行为不一致）——不推荐。

**Q6 联动范围：对话框与"跟随系统"实时刷新？** —— **决策：按推荐 + 先调研对话框上色形式**
- (a) **主窗口先行**：当时只做 standalone 主窗口；`Choose Font` 与 `Audio/MIDI Settings` 对话框上色作为后续里程碑（M5），形式调研见 §5.4（字体对话框 A1、音频对话框 B；M5 已于 2027-01-02 按方案 A 实现，见 §5.4 采用结论）。
- (b) **一并修复「跟随系统」实时刷新**：用 `Desktop::addDarkModeSettingListener`（JUCE 8.0.9 `juce_Desktop.h:188-209`）在 OS 明暗变化时重新 `applyPalette()` 并同步标题栏（设计文档 M3）。

**Q7 要不要设置项开关？** —— **决策：A（推荐）**
- A（**推荐**）：不新增设置项，标题栏自动跟随主题（用户若不喜欢可在 Q2 选择保守方案，或以后再加）。实现最简，无需新文案键/设置页行。
- B：在 Appearance 页新增"标题栏跟随主题"开关（默认开），给极少数希望保留系统标题栏（包括 Windows 强调色）的用户退路；需要新设置键、文案（en/zh）、设置页行与测试。

## 9. 下一步

1. ~~用户回复 Q1–Q7~~ **已完成**（见 §8 决策记录）；对话框上色形式见 §5.4。
2. ~~把结论回写到本文并编写设计文档~~ **已完成**：结论在本节上方，设计文档为 `docs/desgin/2027-01-02-titlebar-theme.md`（含 D1–D10、模块/文件清单、平台调用时机与失败降级、测试与验收、M0–M5 里程碑）；已获确认并开工。
3. ~~按设计编码~~ **已完成 M1–M5 自动部分**：M1 纯函数与单测（`0f48b17`）→ M2 平台实现与 standalone 接线 → M3 跟随系统实时刷新（M2/M3 同提交 `8dcbd97`）→ M4 自动回归与文档同步 → M5 对话框标题栏方案 A（`8925d20`）；增量与干净构建均 `ctest` 66/66。**待办**：真实窗口人工核对主窗口与两个对话框的标题栏及 `followSystem`（本机 Windows 11；macOS/Linux 依赖 CI 编译与后续真机确认），结果补入设计文档 §6.4。

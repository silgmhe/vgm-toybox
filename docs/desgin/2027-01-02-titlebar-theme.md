# 原生标题栏跟随应用主题：设计

> 日期：2027-01-02
> 分支：`feature/optimisation`（基线 `master` `c723bff`；实现提交 `0f48b17`、`8dcbd97`、`8925d20`）
> 调研：`docs/research/2027-01-02-titlebar-theme.md`（Q1–Q7 已确认；平台机制、对话框上色形式见其 §3 与 §5.4）
> 关联：`docs/desgin/native-window-and-audio-settings.md` §4 第 1 条（已被本次实现改写）、`docs/desgin/settings-and-theme-design.md`、`.codebuddy/rules/code-quality.md`
> 原型：无（本功能不改变客户区 UI，无布局/控件变化；颜色取值见 §4.1，由实机标题栏人工确认）
> 状态：**代码与文档完成，待实机人工验收**（M0–M5 代码与自动验证完成；真实窗口人工清单待用户实测）
> 本轮基线（实测）：实现前 `ctest --test-dir build -N` 共 **66 项**；实现后增量构建与干净构建均 `ctest` **66/66**（干净构建主窗口 4m28s、M5 对话框 4m35s）；`vgm_chip_test` 1472 OK / 0 FAIL；`vgm_ui_test` 新增标题栏样式断言通过；颜色字面量自检为空；`git diff --check` 为空；详见 §6.4（真实窗口人工结果待补）

## 0. 结论先行

standalone 主窗口的系统原生标题栏（保留贴靠、最大化、系统菜单、阴影等全部系统能力）改为跟随**当前生效的 `theme::` 调色板**：Windows 11（22000+）精确设置标题栏底色/文字/边框三色 + 深色标志；Windows 10（1809+）只用深/浅开关（系统深色标题栏，无精确色）；macOS 用 `NSWindow.appearance`（`Aqua` / `DarkAqua`）切换系统原生深浅标题栏；Linux 保持系统标题栏不动（无跨窗口管理器协议，设为已知限制）。同时修复现存缺口：`followSystem` 模式下 OS 切换浅/深色时，通过 `Desktop::DarkModeSettingListener` 实时刷新 palette 与标题栏。

- **单一来源**：样式只由纯函数 `titleBarStyleFor(palette, id)` 计算（`darkChrome = id == dark`；`caption = windowTop`、`text = primaryText`、`border = border`），平台文件只做 API 调用；主题来源仍是 `SettingsStore` + `PluginEditor::paletteFor()`，不新增第二份 `ThemeMode → palette` 映射。通过在 `StandaloneHooks` 增加 `paletteApplied` 回调，由编辑器 `applyPalette()` 通知 standalone 应用标题栏（`StandaloneApp` 在上桌面后首次应用，并在主题未变时跳过平台调用，避免每次设置广播都触发 `SWP_FRAMECHANGED`）。
- **平台归属**：新增 `plugin/Source/Standalone/TitleBar.{h,cpp}` 与 `TitleBar_windows.cpp` / `TitleBar_mac.mm` / `TitleBar_linux.cpp`，只编进 `VGMToybox_Standalone`，沿用 `TrayIcon_*` 的每平台一文件模式；不触碰插件 wrapper（窗口归宿主）、不把平台代码塞进共享库。
- **不做**：不新增设置项、文案键、设置页行（Q7-A）；不设置圆角/Mica/backdrop；不做激活/非激活双色；不改标题文字；Linux 不做 `_GTK_THEME_VARIANT` 也不改自绘标题栏（Q5-A）；不从 macOS 透明标题栏 hack 追求精确色值（Q4-A）。
- **对话框**（`Choose Font`、`Audio/MIDI Settings`）按 M5 方案 A 已实现（§3.6）：standalone 中字体对话框在首次显示前经 `StandaloneHooks::applyWindowTitleBar` 应用样式（`create()` → 钩子 → `enterModalState()`），Audio/MIDI 对话框在 `showAudioSettings` 钩子里用 `Desktop` 顶层组件差集找到新 `DialogWindow*` 立即应用，主题变化时已打开的对话框一并刷新；插件 wrapper 的字体对话框保持系统标题栏。均复用同一套 `TitleBarStyle` 与平台入口。

## 1. 目标与非目标

### 目标

1. standalone 主窗口的系统标题栏与应用当前生效的主题（浅色/深色）一致：应用深色时标题栏不再保持系统浅色（以及 Windows 上默认浅色的情况）。
2. Windows 11 上标题栏底色、标题文字色、边框色与 palette 完全一致；Windows 10 上至少同明暗；macOS 上标题栏/标题文字/交通灯与系统原生深色或浅色外观一致。
3. 切换主题（Appearance 页、Theme 菜单、`followSystem` 下的系统切换）后标题栏**立即**更新；保留系统原生标题栏的全部窗口管理行为。
4. 颜色仍全部来自 `theme::`（规则 §7），没有字面量颜色；纯映射与 COLORREF 转换可单测。

### 非目标

- 不改插件 wrapper（VST3 / AU / AAX）：窗口由宿主 DAW 拥有，标题栏不可控也不应控。
- 不改托盘菜单、系统文件选择框、原生消息框。
- 不改窗口布局、客户区绘制、标题文字（仍是应用名 `VGMToybox`）、窗口按钮集合（`allButtons`）、窗口样式标志（`setUsingNativeTitleBar(true)` 保持）。
- 插件 wrapper 里的字体选择对话框保持系统标题栏（M5 方案 A；平台代码不进入共享库）；Audio/MIDI 设置对话框只存在于 standalone，已纳入（§3.6）。
- 不新增设置页开关/设置键/文案键（Q7-A）。
- 不改 Linux 的窗口装饰路线；不改 macOS 的 `NSApp.appearance`（保持按窗口设置）。
- 不修改 JUCE 源码；不引入平台库以外的新依赖（Windows 仅用系统 `dwmapi`）。

## 2. 决策记录

调研 §8 的 Q1–Q7 结论落为以下设计决策：

| # | 决策 | 内容与理由 |
|---|---|---|
| **D1** | 标题栏跟随当前生效 palette（Q1） | 始终以当前生效的 `theme::current()` / `theme::palette()` 驱动标题栏，包括 `followSystem`（此时 palette 即系统明暗对应的那套）。应用内颜色与标题栏永远一致；配套在 D6 修复 `followSystem` 的实时刷新 |
| **D2** | Windows 分级策略（Q2） | Windows 11（build 22000+）：`DWMWA_USE_IMMERSIVE_DARK_MODE`(20) + `DWMWA_CAPTION_COLOR`(35) + `DWMWA_TEXT_COLOR`(36) + `DWMWA_BORDER_COLOR`(34)，精确匹配 palette；Windows 10（1809+）：仅属性 20（失败回退 19）做深浅开关，34–36 失败静默忽略（系统深浅标题栏，无精确色）；更旧系统调用失败即保持系统默认。高对比度启用时复位为系统默认并跳过（§3.4）。代价：覆盖 Windows「在标题栏显示强调色」个人化设置，写入 `native-window-and-audio-settings.md` |
| **D3** | 标题栏配色角色（Q3） | `caption = palette.windowTop`、`text = palette.primaryText`、`border = palette.border`、`darkChrome = (id == theme::Id::dark)`；不新增 `Palette` 字段。`windowTop` 与编辑器内容顶部渐变起点一致（`PluginEditor.cpp:408-410`），文字对比度浅 16.02:1 / 深 6.75:1 均远超 4.5:1 |
| **D4** | macOS 只切 appearance（Q4） | `[nsWindow setAppearance:[NSAppearance appearanceNamed: style.darkChrome ? NSAppearanceNameDarkAqua : NSAppearanceNameAqua]]`；不做 `titlebarAppearsTransparent` + `backgroundColor` 精确色 hack；不改 `NSApp.appearance`（全局）。JUCE 内容视图已被强制 Aqua（`juce_NSViewComponentPeer_mac.mm:265`），我们改的是 window 级，不影响 JUCE 自绘内容 |
| **D5** | Linux 保持系统标题栏（Q5） | 不做任何平台调用（`TitleBar_linux.cpp` 为空实现）；不设置 `_GTK_THEME_VARIANT`（非标准、仅部分 X11 环境有效、Wayland 不可靠），不自绘标题栏。在 `native-window-and-audio-settings.md` 记录「Linux 下标题栏跟随窗口管理器主题，不随应用主题」的限制 |
| **D6** | 联动与实时刷新（Q6） | 主窗口先交付；字体选择与 Audio/MIDI 设置对话框在 M5 按方案 A 补齐（D10）。同时修复 `followSystem` 实时刷新：`ToyboxAudioProcessorEditor` 实现 `juce::DarkModeSettingListener`，OS 明暗切换时若模式为 `followSystem` 且生效主题变化，重新 `applyPalette()` 并刷新界面；`applyPalette()` 里的 `paletteApplied` 回调同步更新标题栏（含已打开的对话框，见 D10） |
| **D7** | 不加设置项开关（Q7） | 不新增设置键、设置页行、文案键；标题栏自动跟随主题。喜欢系统默认标题栏/强调色的用户暂无退路，后续需要再加 |
| **D8** | 接线与单一来源 | `StandaloneHooks` 新增 `std::function<void()> paletteApplied`，在 `ToyboxAudioProcessorEditor::applyPalette()`（`PluginEditor.cpp:267-271`）于 `theme::setTheme()` 之后调用；standalone 的 lambda 读取 `theme::current()`/`theme::palette()` 并应用标题栏（在 `mainWindow` 尚未赋值或句柄未就绪时返回，由 `initialise()` 的首次调用兜底）。不在 standalone 侧复制 `ThemeMode → palette` 映射；缓存上次应用的主题 id，仅在生效主题真的变化时调用平台 API，避免设置广播（如拖滑块）触发多余的 `SetWindowPos` |
| **D9** | 模块归属与测试位置 | 新增 `plugin/Source/Standalone/TitleBar.h`、`TitleBar.cpp`（纯函数）+ `TitleBar_windows.cpp` / `TitleBar_mac.mm` / `TitleBar_linux.cpp`（平台实现），只加入 `VGMToybox_Standalone`；`TitleBar.cpp` 另加入 `vgm_ui_test` 源列表供单测直接调用。平台入口 `applyTitleBarStyle(juce::Component&, const TitleBarStyle&)` 接受任何有 peer 的窗口（M5 对话框直接复用） |
| **D10** | 对话框标题栏（M5，方案 A） | 只处理 standalone：字体选择与 Audio/MIDI 设置对话框都沿用 `titleBarStyleFor()`/`applyTitleBarStyle()`；插件 wrapper 里的字体对话框保持系统标题栏（用户确认方案 A，平台代码不进入共享库）。`StandaloneHooks` 增加 `std::function<void (juce::Component&)> applyWindowTitleBar`；字体对话框在 `SettingsOverlay.cpp` 用 `LaunchOptions::create()` → 调该钩子 → `enterModalState(true, nullptr, true)`（等价于 `launchAsync()` 两步，先上色再显示，避免首帧闪系统色）；音频对话框在 `StandaloneApp::showThemedAudioSettingsDialog()` 中于 `holder.showAudioSettingsDialog()` 前后比较 `Desktop` 顶层组件，找到新增 `DialogWindow*` 后立即应用（JUCE 的 `SettingsComponent` 是 private，不能复刻其装配；调用在同一消息回合内返回，下一帧合成前已设置属性）；`applyTitleBar()` 在主题变化时还遍历 `Desktop` 把样式重新应用到所有已打开的 `juce::DialogWindow`，覆盖 `followSystem` 下对话框打开期间 OS 切换明暗。不新增文件、不改 CMake/平台实现 |

## 3. 架构设计

### 3.1 纯样式与数据流

```
SettingsStore theme.mode / OS dark-mode 变化
        │ (ChangeListener / Desktop::DarkModeSettingListener)
        ▼
ToyboxAudioProcessorEditor::applyPalette()            [PluginEditor.cpp:267-271]
  1. theme::setTheme(paletteFor(store.getThemeMode()))
  2. lookAndFeel.refresh()
  3. standalone::hooks().paletteApplied()  ───────────► StandaloneApp::applyTitleBar()
                                                           │ if mainWindow && getWindowHandle()
                                                           │ if theme::current() != lastTitleBarTheme
                                                           ▼
                                    titleBarStyleFor(theme::palette(), theme::current())  [TitleBar.cpp, 纯函数]
                                                           │ TitleBarStyle { darkChrome, caption, text, border }
                                                           ▼
                                    applyTitleBarStyle(*mainWindow, style)  [TitleBar_{windows,mac,linux}]
```

- `TitleBarStyle`、`titleBarStyleFor()`、`colorRefFor()` 为纯函数/纯数据，不依赖窗口、单例或设置存储；`applyTitleBarStyle()` 只在平台文件中定义。
- 平台入口的契约：消息线程调用；`window.getWindowHandle() == nullptr` 时安全返回；不抛异常（Win32 失败码忽略）；不修改传入的窗口状态（位置/大小/激活/Z 序）。

### 3.2 新增与修改文件

| 文件 | 改动 |
|---|---|
| `plugin/Source/Standalone/TitleBar.h`（新增） | `struct TitleBarStyle { bool darkChrome = false; juce::Colour caption, text, border; };`；声明 `titleBarStyleFor(const ui::theme::Palette&, ui::theme::Id)`、`colorRefFor(juce::Colour)`、`applyTitleBarStyle(juce::Component&, const TitleBarStyle&)` |
| `plugin/Source/Standalone/TitleBar.cpp`（新增） | 实现 `titleBarStyleFor()`（§4.1 映射）与 `colorRefFor()`（`r \| g<<8 \| b<<16`，忽略 alpha，钉住 `0x00BBGGRR`）；不含平台代码 |
| `plugin/Source/Standalone/TitleBar_windows.cpp`（新增） | Win32 `DwmSetWindowAttribute` + `SetWindowPos(SWP_FRAMECHANGED…)`；属性常量本地命名（20 / 19 / 34 / 35 / 36 / `0xFFFFFFFF`）；高对比度检测；`HRESULT` 检查；文件内不设平台 `#if`，由 `plugin/CMakeLists.txt` 按平台选择源文件 |
| `plugin/Source/Standalone/TitleBar_mac.mm`（新增） | `NSWindow` appearance 切换（`Aqua` / `DarkAqua`）；由 `plugin/CMakeLists.txt` 按平台选择源文件，文件内不设平台 `#if` |
| `plugin/Source/Standalone/TitleBar_linux.cpp`（新增） | 空实现（注释说明：窗口装饰由 WM 绘制，无标准协议；文件内不设平台 `#if`，由 `plugin/CMakeLists.txt` 的 `else()` 分支选入） |
| `plugin/Source/Standalone/StandaloneHooks.h`（修改） | 新增 `std::function<void (void)> paletteApplied;` 与 `std::function<void (juce::Component&)> applyWindowTitleBar;`（M5）字段、注释、`clear()` 中对应赋空（沿用现有的 typed 空 function 写法，避免 clang 空花括号二义）；`namespace juce { class Component; }` 前置声明 |
| `plugin/Source/Standalone/StandaloneApp.cpp`（修改） | include `Standalone/TitleBar.h` 与 `ui/Theme.h`；`installHooks` 设 `paletteApplied`、`applyWindowTitleBar`，并把 `showAudioSettings` 改为 `showThemedAudioSettingsDialog(holder)`；`initialise()` 在 `mainWindow->setVisible(true)` 之后调用 `applyTitleBar()`；私有 `applyTitleBarToWindow()` / `applyTitleBar()`（含已打开 `DialogWindow` 遍历）/ `showThemedAudioSettingsDialog()`（Desktop 顶层组件差集）与缓存字段 `lastTitleBarTheme` / `titleBarApplied` |
| `plugin/Source/PluginEditor.h`（修改） | 继承列表增加 `private juce::DarkModeSettingListener`；声明 `void darkModeSettingChanged (void) override;` |
| `plugin/Source/PluginEditor.cpp`（修改） | include `Standalone/StandaloneHooks.h`；`applyPalette()` 末尾调用 `paletteApplied` 回调（判空）；构造时 `Desktop::getInstance().addDarkModeSettingListener (this)`（与 `SettingsStore::addChangeListener` 同处），析构时 `removeDarkModeSettingListener (this)`；实现 `darkModeSettingChanged()`（§3.5） |
| `plugin/CMakeLists.txt`（修改） | `VGMToybox_Standalone` 源列表加 `TitleBar.cpp`，并在 `if(APPLE)/elseif(WIN32)/else()` 的标题栏分支加入 `TitleBar_mac.mm` / `TitleBar_windows.cpp` / `TitleBar_linux.cpp`（与 `TrayIcon_*.cpp` 同处）；`if(WIN32)` 给 `VGMToybox_Standalone` 链 `dwmapi`；`vgm_ui_test` 源列表加 `Source/Standalone/TitleBar.cpp` |
| `plugin/Tests/UiButtonTest.cpp`（修改） | 新增 `checkTitleBarStyle()` 并在 `main` 调用（§6） |
| `plugin/Source/ui/SettingsOverlay.cpp`（修改，M5） | `AppearanceSettingsPage::chooseFont()`：`options.launchAsync()` 改为 `options.create()` → 若 `applyWindowTitleBar` 钩子存在则调用 → `window->enterModalState (true, nullptr, true)`；插件 wrapper 无钩子，行为与原来一致 |
| `docs/desgin/native-window-and-audio-settings.md`（修改） | §4 第 1 条改写为本次决定与平台差异（含 M5 对话框已纳入）、Linux 限制写入并链接本文 |
| `docs/research/2027-01-02-titlebar-theme.md`（修改） | 状态更新为已实现、§5.4 改写为采用方案与 private `SettingsComponent` 更正、§7 补验证记录 |

**接口草图**（具体注释在实现时按规则写"为什么"）：

```cpp
namespace toybox::standalone
{
struct TitleBarStyle
{
    bool darkChrome = false;
    juce::Colour caption;
    juce::Colour text;
    juce::Colour border;
};

TitleBarStyle titleBarStyleFor (const ui::theme::Palette& palette, ui::theme::Id id);
std::uint32_t colorRefFor (juce::Colour colour);

// Defined per platform (TitleBar_windows.cpp / TitleBar_mac.mm / TitleBar_linux.cpp).
void applyTitleBarStyle (juce::Component& window, const TitleBarStyle& style);
}
```

```cpp
// TitleBar.cpp
TitleBarStyle titleBarStyleFor (const ui::theme::Palette& palette, ui::theme::Id id)
{
    return TitleBarStyle { id == ui::theme::Id::dark, palette.windowTop,
                           palette.primaryText, palette.border };
}

std::uint32_t colorRefFor (juce::Colour colour)
{
    // COLORREF is 0x00BBGGRR; JUCE stores ARGB and DWM wants opaque colours.
    return (std::uint32_t) colour.getRed ()
         | ((std::uint32_t) colour.getGreen () << 8)
         | ((std::uint32_t) colour.getBlue () << 16);
}
```

### 3.3 触发时机与单一来源（D1、D8）

- **首次应用**：`StandaloneApp::initialise()` 中 `mainWindow = juce::rawToUniquePtr (createWindow())` 后，窗口构造期间编辑器构造已调用 `applyPalette()`；此时 `mainWindow` 尚未赋值，`paletteApplied` 回调里的 `applyTitleBar()` 直接返回。随后 `mainWindow->setVisible (true)`（`:269`）之后调用 `applyTitleBar()`，peer/句柄就绪，按 `theme::current()` 应用一次。
- **主题变化**：`SettingsStore` 每次广播 → `ToyboxAudioProcessorEditor::changeListenerCallback()` → `applyPalette()` → `paletteApplied` 回调 → `StandaloneApp::applyTitleBar()`。覆盖 Appearance 页按钮、Theme 菜单、`followSystem` 下的 OS 明暗切换（经 §3.5）以及任何会改变生效主题的设置路径。
- **去重**：`applyTitleBar()` 先检查 `mainWindow == nullptr || mainWindow->getWindowHandle () == nullptr`（未上桌面）就返回且不记缓存；再用 `theme::current()` 与 `lastTitleBarTheme` 比较，相同直接返回；只有不同才更新缓存并调 `applyTitleBarStyle()`。这样非主题的设置广播（滑块、勾选等）不会反复 `SetWindowPos(SWP_FRAMECHANGED)`。
- **不在 standalone 复制映射**：`paletteFor(ThemeMode)` 仍只有 `PluginEditor.cpp:34-48` 一份（规则 §13）。`paletteApplied` 在 `applyPalette()` 里 `theme::setTheme()` 之后调用，standalone 读到的 `theme::current()` / `theme::palette()` 已是本次生效的那套。插件 wrapper 未填 hook，`paletteApplied == nullptr`，无任何行为。
- **生命周期**：`paletteApplied` 捕获 `this`（应用对象，活全程）；`shutdown()` 里 `mainWindow` 先销毁（编辑器随之析构，不再回调），随后 `hooks().clear()` 一并清空新字段（`Hooks::clear()` 紧挨字段定义，第三个 hook 不会漏清）。`titleBarApplied` 的初始值 `false` 确保启动时即使默认主题是 light 也会应用一次。
- **为什么不用 standalone 自己的 SettingsStore 监听**：`ChangeBroadcaster` 按注册顺序回调，编辑器监听器先于 standalone 监听器注册时才能读到新 palette；靠顺序是隐式不变量。走 `applyPalette()` 回调则时机确定且天然只覆盖"palette 真的被放入"的时刻。

### 3.4 平台实现细节

#### Windows（`TitleBar_windows.cpp`）

```cpp
// 本地命名常量，不依赖 SDK 枚举版本（旧 SDK 也能编译）：
// kImmersiveDarkMode = 20, kImmersiveDarkModeLegacy = 19 (Win10 1809-1903),
// kBorderColor = 34, kCaptionColor = 35, kTextColor = 36, kColorDefault = 0xFFFFFFFF

void applyTitleBarStyle (juce::Component& window, const TitleBarStyle& style)
{
    auto* hwnd = static_cast<HWND> (window.getWindowHandle ());

    if (hwnd == nullptr)
    {
        return;
    }

    if (highContrastEnabled ())
    {
        // High contrast themes draw their own caption; take our colours back off.
        setColor (hwnd, kBorderColor, kColorDefault);
        setColor (hwnd, kCaptionColor, kColorDefault);
        setColor (hwnd, kTextColor, kColorDefault);
        setDarkMode (hwnd, FALSE);   // 20, fallback 19
        refreshFrame (hwnd);
        return;
    }

    const BOOL dark = style.darkChrome ? TRUE : FALSE;
    setDarkMode (hwnd, dark);        // 20；FAILED 时试 19，仍失败则忽略

    // Windows 11 (22000+) only; Win10 returns failure and keeps the dark/light caption.
    setColor (hwnd, kCaptionColor, (COLORREF) colorRefFor (style.caption));
    setColor (hwnd, kTextColor, (COLORREF) colorRefFor (style.text));
    setColor (hwnd, kBorderColor, (COLORREF) colorRefFor (style.border));

    refreshFrame (hwnd);
}
```

- `setDarkMode(hwnd, BOOL)`：`DwmSetWindowAttribute(hwnd, 20, &value, sizeof value)`，`FAILED(hr)` 再试属性 `19`；再失败忽略（更老系统保持默认浅色标题栏）。
- `setColor(hwnd, attribute, COLORREF)`：`DwmSetWindowAttribute`，失败忽略（Win10 没有 34–36）。
- `refreshFrame(hwnd)`：`SetWindowPos(hwnd, nullptr, 0, 0, 0, 0, SWP_FRAMECHANGED | SWP_NOMOVE | SWP_NOSIZE | SWP_NOZORDER | SWP_NOACTIVATE)`，让 DWM 立即重绘非客户区（不移动、不改尺寸、不改 Z 序与激活态）。若实测切换后仍不刷新，再补 `SendMessage(hwnd, WM_NCACTIVATE, ...)` 的恢复（记入实现记录，不预先加）。
- `highContrastEnabled()`：`SystemParametersInfoW(SPI_GETHIGHCONTRAST, sizeof(HIGHCONTRASTW), &info, 0)` 且 `info.dwFlags & HCF_HIGHCONTRASTON`；为真时写 `DWMWA_COLOR_DEFAULT` 并关闭深色标志，把标题栏交还系统。已知残留：高对比度在运行中打开且期间没有任何 palette 应用时，标题栏会短暂保留旧颜色直到下次主题变化；不为此新增 `WM_SETTINGCHANGE` 监听。
- 头文件：`<windows.h>`、`<dwmapi.h>`；链接 `dwmapi`（CMake 显式 `target_link_libraries(VGMToybox_Standalone PRIVATE dwmapi)`，不依赖 JUCE 的 `#pragma comment`）。
- 已知限制（写入文档）：Windows 10 只能得到系统深/浅标题栏，无法指定 palette 色值；覆盖 Windows 个人化的「在标题栏显示强调色」；标题文字/标题按钮的对比度由 DWM 自动选择（颜色接近系统默认值，实机核对）；非活动窗口交给 DWM 默认处理，不做激活/非激活两套色。

#### macOS（`TitleBar_mac.mm`）

```objc
void applyTitleBarStyle (juce::Component& window, const TitleBarStyle& style)
{
    NSView* view = static_cast<NSView*> (window.getWindowHandle ());
    NSWindow* nsWindow = view != nil ? [view window] : nil;

    if (nsWindow == nil)
    {
        return;
    }

    NSString* name = style.darkChrome ? NSAppearanceNameDarkAqua : NSAppearanceNameAqua;
    [nsWindow setAppearance: [NSAppearance appearanceNamed: name]];
}
```

- 仅用 `NSAppearanceNameAqua` / `NSAppearanceNameDarkAqua`（macOS 10.14+；本仓库最低 10.15，`README.md:98`），窗口标题栏、标题文字、交通灯与附着 Sheet 跟随；不设 `titlebarAppearsTransparent`、不设 `NSApp.appearance`、不改 `NSWindowStyleMask`。系统深色标题栏与 `#262a32` 仅轻微明暗差异（Q4-A 已接受）。
- JUCE 内容视图被强制 Aqua（`juce_NSViewComponentPeer_mac.mm:265`），改 window appearance 不影响 JUCE 自绘内容；窗口阴影、全屏、双击缩放、交通灯位置保持原生。
- 最小粒度到 window；只设置 appearance 不设置 `titlebarAppearsTransparent`，因此不处理激活/非激活双色（系统负责）。

#### Linux（`TitleBar_linux.cpp`）

- 空函数体 + 注释（窗口装饰由 WM/合成器按自己的主题绘制，无标准协议让客户端按窗口设色；调研 §3.3）。不做 `xprop`/`_GTK_THEME_VARIANT`，不切换到 JUCE 自绘标题栏。

### 3.5 「跟随系统」实时刷新（D6）

**现状**（`PluginEditor.cpp`）：`applyPalette()` 只在构造（`:59`）和 `SettingsStore` 广播（`:314`）时调用；未注册 `Desktop::addDarkModeSettingListener`，OS 运行中切换浅/深色后应用保持旧主题直到重启/设置变更。

**改动**：

- `PluginEditor.h`：`class ToyboxAudioProcessorEditor : public AudioProcessorEditor, private Timer, private ChangeListener, private juce::DarkModeSettingListener, public FileDragAndDropTarget`，声明 `void darkModeSettingChanged (void) override;`。
- 构造：`juce::Desktop::getInstance().addDarkModeSettingListener (this);`（紧挨 `SettingsStore::getInstance().addChangeListener (this);`，`PluginEditor.cpp:252`）。
- 析构：`juce::Desktop::getInstance().removeDarkModeSettingListener (this);`（紧挨 `removeChangeListener (this);`，`:258`）。
- 回调：

```cpp
void ToyboxAudioProcessorEditor::darkModeSettingChanged (void)
{
    if (settings::SettingsStore::getInstance().getThemeMode()
        != settings::SettingsStore::ThemeMode::followSystem)
    {
        return;
    }

    if (theme::systemTheme() == theme::current())
    {
        return;
    }

    applyPalette();          // 同步 palette 与 standalone 标题栏（经 paletteApplied）
    sendLookAndFeelChange(); // 重新应用所有 setColour 缓存
    updateStatusLine();      // 状态行颜色（与 changeListenerCallback 的尾部一致）
    repaint();
}
```

- 只做主题相关的刷新（不重跑语言/菜单重建）；如果恰好同时有设置广播，重复调用是幂等的（`sendLookAndFeelChange`/`repaint` 代价可接受，且主题 id 相同不会重复平台调用）。
- 回调在消息线程执行（JUCE 三平台检测器：Windows `WH_CALLWNDPROC` 钩子内同步派发 `Desktop::darkModeChanged()`，`juce_Windowing_windows.cpp:810-834`；macOS/Linux 同样在 UI 事件路径）。若 Windows 上同步刷新在嵌套消息循环中表现异常，再改为 `MessageManager::callAsync` + `SafePointer`（实现验证项，不预先复杂化）。

### 3.6 对话框标题栏（M5，方案 A，已实现）

- **范围**：只做 standalone——`Choose Font` 对话框（`AppearanceSettingsPage::chooseFont()`，`SettingsOverlay.cpp:296-337`）与 `Audio/MIDI Settings` 对话框（`StandalonePluginHolder::showAudioSettingsDialog()`）。插件 wrapper 里的 `Choose Font` 对话框保持系统标题栏（方案 A：平台代码不进入共享库）。
- **字体对话框**（首次显示前应用）：
  ```cpp
  auto* window = options.create ();                    // 创建窗口与 peer，不显示
  if (auto& table = toybox::standalone::hooks(); table.applyWindowTitleBar != nullptr)
  {
      table.applyWindowTitleBar (*window);
  }
  window->enterModalState (true, nullptr, true);       // 与 DialogWindow::LaunchOptions::launchAsync() 的后两步一致
  ```
  `create()` + `enterModalState(true, nullptr, true)` 与 `launchAsync()` 等价（`juce_DialogWindow.cpp:125-130` 即 `create()` + `enterModalState()`），拆开是为了在首帧显示前设置标题栏，避免闪现系统色。释放语义（`deleteWhenDismissed = true`）不变。
- **Audio/MIDI 对话框**：JUCE 在 `showAudioSettingsDialog()` 内部同步创建并显示 `DialogWindow`，且 `SettingsComponent` 位于 `StandalonePluginHolder` 的 `private:` 段（`juce_StandaloneFilterWindow.h:443` 起），外部既拿不到返回值也无法复刻装配。`StandaloneApp::showThemedAudioSettingsDialog(holder)` 在调用前快照 `Desktop::getInstance()` 的顶层组件，调用后遍历新增组件、`dynamic_cast<juce::DialogWindow*>` 命中后立即调用 `applyTitleBarToWindow()`。`showAudioSettings` 钩子改为指向该函数。调用在同一个消息回合内返回，属性在下一帧合成前已设置；找不到新增窗口时静默跳过、不崩溃。
- **已打开对话框跟随主题变化**：`applyTitleBar()` 在主窗口样式更新后遍历 `Desktop` 顶层组件，对所有 `juce::DialogWindow*` 重新应用当前样式。模态对话框阻塞应用内操作，但 `followSystem` 下 OS 仍可能切换明暗——此时主窗口与已打开的对话框一起更新，而不是等重新打开。
- **共用入口**：`applyTitleBarToWindow(juce::Component&)` 统一调用 `applyTitleBarStyle(window, titleBarStyleFor(theme::palette(), theme::current()))`；`applyWindowTitleBar` 钩子也指向它。没有新的样式规则、文件或 CMake 改动。

## 4. 行为规格

### 4.1 标题栏样式（两套主题）

| 主题 | `darkChrome` | `caption`（`windowTop`） | `text`（`primaryText`） | `border`（`border`） | `text` 对 `caption` 对比度（WCAG） |
|---|---|---|---|---|---|
| light | `false` | `#f9f9fc` | `#1d1d1f` | `#d7d7dd` | 16.02 : 1 |
| dark | `true` | `#262a32` | `#abb2bf` | `#181a1f` | 6.75 : 1 |

- 颜色值来自 `Theme.cpp:26-34`（light）与 `:99-107`（dark）的既有角色；`caption` 与编辑器背景渐变顶部一致（`PluginEditor.cpp:408-410`），标题栏与内容顶边无缝。
- Windows 11 上三色直接使用；Windows 10 上只有 `darkChrome` 生效；macOS 只有 `darkChrome` 映射到系统 appearance；边框色在 Windows 11 用 `DWMWA_BORDER_COLOR`，macOS/Linux 无对应调用。
- 所有颜色不透明（`Palette` 中这些角色 alpha 为 0xFF）。

### 4.2 状态与降级

| 场景 | 行为 |
|---|---|
| 启动（浅/深/跟随系统） | 窗口显示后按生效 palette 应用一次；浅色/深色标题栏与应用内容一致 |
| 用户切换浅 ↔ 深（设置页或菜单） | `applyPalette()` → 回调 → 立即更新标题栏（Windows 调属性 + `SWP_FRAMECHANGED`；macOS 改 appearance） |
| `followSystem` 且 OS 切换浅 ↔ 深 | `darkModeSettingChanged()` 生效主题改变 → 刷新客户区与标题栏（本次新增） |
| 显式浅/深模式，OS 切换浅/深 | `darkModeSettingChanged()` 因不是 `followSystem` 提前返回；标题栏与内容都不变 |
| 窗口隐藏到托盘 / 恢复显示 | 不重建 peer，属性保留；`getWindowHandle()` 仍有效，无需重应用 |
| 最大化 / 还原 / 最小化 | 由系统保持非客户区样式（实机核对） |
| 非主题设置变化（滑块、勾选等） | `applyPalette()` 会调用回调，但 `theme::current()` 未变 → `applyTitleBar()` 提前返回，不触发 `SWP_FRAMECHANGED` |
| 窗口句柄尚不存在（构造期间、首次显示前） | `applyTitleBar()` 返回，不写缓存；`initialise()` 显示后统一应用 |
| Windows 11 属性调用失败（如旧系统不支持 34–36） | 忽略失败；属性 20（或 19）仍生效；更旧系统保持系统默认浅色标题栏 |
| Windows 高对比度启用 | 复位颜色为系统默认、关闭深色标志并跳过自定义；高对比度主题绘制标题栏 |
| macOS 视图/窗口指针为空或非主线程取不到 | 安全返回，不崩溃 |
| Linux | 全部为空操作，行为与改动前完全一致；标题栏随 WM 主题 |
| 插件 wrapper（VST3 / AU / AAX） | 不填 `paletteApplied` / `applyWindowTitleBar`，不调用任何标题栏 API；窗口/标题栏归宿主；插件内字体对话框保持系统标题栏（方案 A） |
| standalone 字体选择对话框（M5） | 打开前按当前 palette 应用样式（首帧即是主题色）；浅/深一致；关闭后正常释放；模态期间不可切主题 |
| standalone Audio/MIDI 设置对话框（M5） | 打开后同一消息回合内按当前 palette 应用样式；浅/深一致；关闭后正常释放；找不到新增窗口时保持系统标题栏、不崩溃 |
| `followSystem` 下对话框打开时 OS 切换明暗 | `applyTitleBar()` 遍历 `Desktop` 的 `DialogWindow`，已打开的字体/音频对话框与主窗口一起刷新 |
| 插件内字体选择对话框 | 不填 `applyWindowTitleBar` 钩子 → 保持系统标题栏（方案 A） |

### 4.3 客户区与布局

- 不改任何客户区布局、尺寸、绘制、文案；`DocumentWindow::getTitleBarHeight()` 仍为 0（原生标题栏），编辑器仍占用整个客户区。
- 无新组件 id、无新设置键、无新文案键、不改变现有 `theme::` 角色与调色板色值。

## 5. 里程碑与验收

### 5.1 一次交付阶段（本功能）

| 里程碑 | 内容 | 可数验收 | 状态 |
|---|---|---|---|
| **M0** 调研、决策与设计 | `docs/research/2027-01-02-titlebar-theme.md`（Q1–Q7 决策、平台差异、对话框形式调研 §5.4）与本文（D1–D9、里程碑） | 两份文档写入并经用户确认；Q1–Q7 全部有书面结论；`git diff --check` 为空 | **完成**（调研、Q1–Q7 与本文已确认；文档提交 `3b307da`） |
| **M1** 纯样式函数与单测 | `Standalone/TitleBar.{h,cpp}` 的 `titleBarStyleFor()` / `colorRefFor()`；`UiButtonTest` 新增断言；`TitleBar.cpp` 加入 `vgm_ui_test` | `vgm_ui_test` 断言：两套主题的 `darkChrome`、`caption == windowTop`、`text == primaryText`、`border == border`、`contrastRatio(text, caption) >= 4.5`（并核对 16.02 / 6.75 量级）；`colorRefFor` 在 `#262a32` → `0x00322A26`、`#f9f9fc` → `0x00FCF9F9`、`#1d1d1f` → `0x001F1D1D` 上字节序正确；全量 `ctest` 66/66 不回归 | **完成**（`0f48b17`；`vgm_ui_test` 新增 `checkTitleBarStyle()` 全部通过；`ctest` 66/66） |
| **M2** 三平台实现与 standalone 接线 | `TitleBar_windows.cpp` / `TitleBar_mac.mm` / `TitleBar_linux.cpp`；`StandaloneHooks::paletteApplied`；`StandaloneApp` 首次应用与主题变化应用 + 缓存去重；`PluginEditor::applyPalette()` 调回调；CMake 源列表、`dwmapi` 链接 | 三平台 CI 编译通过（Windows x64/arm64、macOS、Linux）；`hooks().clear()` 清空新字段；插件 wrapper 无调用路径；本机 Windows 11 实测切浅/深主题后标题栏立即变化（详见 §6 人工清单）；Linux 行为不变 | **完成（自动部分）**（代码提交 `8dcbd97`，Windows 增量与干净构建均通过、`ctest` 66/66；`StandaloneApp.cpp` 在 `juce_IncludeModuleHeaders.h` 后 `#undef Component`/`Point`，避免其宏把 `juce::Component` 改写成 `juce::juce::Component`；macOS/Linux 需 CI 编译验证，分支尚未推送；Windows 11 真实窗口人工清单见 §6.2，待用户实测） |
| **M3** 跟随系统实时刷新 | `PluginEditor` 继承/注册/注销 `juce::DarkModeSettingListener`；`darkModeSettingChanged()` 仅在 `followSystem` 且生效主题变化时刷新 palette、look-and-feel、状态行与标题栏 | 代码路径覆盖 `followSystem` 切换 OS 明暗：应用内容与标题栏同时更新；显式模式不受 OS 切换影响；析构后无悬空监听；全量 `ctest` 通过（本项无自动化 harness，靠代码审查与人工验证并记录） | **完成（自动部分）**（代码提交 `8dcbd97`；编译通过、`ctest` 66/66；监听注册/注销与 `followSystem` 门控在 `PluginEditor.cpp`；实机切换效果见 §6.2，待用户实测） |
| **M4** 全量回归与文档同步 | 增量 + 干净构建与全量测试；颜色字面量自检；改写 `docs/desgin/native-window-and-audio-settings.md` §4 第 1 条并补 Linux 限制；更新调研文档状态与实测记录 | `uv run --project tools toybox-build --test --no-deploy` 通过且 `ctest` **66/66**；干净构建复跑通过；颜色字面量自检（除 `Theme.cpp` 外无 `Colour (0x`/非 `transparentBlack` 的 `Colours::`）为空；`git diff --check` 为空；人工清单在 Windows 11 全部通过并写入记录；两份文档与代码一致 | **自动部分完成**（干净构建通过、`ctest` 66/66、`vgm_chip_test` 1472 OK / 0 FAIL、颜色自检与 `git diff --check` 为空；`native-window-and-audio-settings.md` §4 第 1 条、README 中/英、调研与设计文档已同步；真实窗口人工清单（§6.2）待用户实测后补记录） |
| **M5** 对话框标题栏（方案 A） | 字体选择对话框与 Audio/MIDI 设置对话框应用同一 `TitleBarStyle`（§3.6）；`StandaloneHooks::applyWindowTitleBar`；`SettingsOverlay` 的 `create()` → 钩子 → `enterModalState()`；`StandaloneApp` 的 Desktop 差集与已打开对话框刷新；插件内字体对话框保持系统标题栏 | 确认方案 A 后实现；两个对话框在 standalone 浅/深主题下标题栏匹配、无首帧系统色、反复开关不崩溃；主窗口与现有 66 项 `ctest` 不回归；颜色自检为空 | **完成（自动部分）**（代码提交 `8925d20`；增量构建约 3 分钟与干净构建 4m35s 均 `ctest` 66/66、`vgm_chip_test` 1472 OK / 0 FAIL、颜色自检与 `git diff --check` 为空；真实对话框人工核对见 §6.2，待用户实测后补记录；macOS/Linux 仍仅 CI 编译覆盖） |

### 5.2 长期覆盖目标

- 所有由本应用拥有、使用原生标题栏的窗口（主窗口 + 两个对话框）都跟随应用主题；新增此类窗口时只需调用同一个 `applyTitleBarStyle()`，不新增样式规则。
- Windows 10 → Windows 11 的能力差异、Linux 的不可控性有书面记录；未来若 JUCE 支持 Wayland/Wayland 装饰协议或 Windows 提供更细粒度接口，再评估更新，不预先引入平台 hack。

## 6. 测试与验证计划

### 6.1 自动化

- **单元测试**（`plugin/Tests/UiButtonTest.cpp`，新增 `checkTitleBarStyle()`，随 `vgm_ui_test` 运行）：
  - `titleBarStyleFor(theme::palette(), theme::Id::light/dark)`：`darkChrome` 为 `false`/`true`；`caption`/`text`/`border` 分别等于当前 palette 的 `windowTop`/`primaryText`/`border`；`theme::contrastRatio(style.text, style.caption) >= 4.5`；核对与 §4.1 表一致的数值（带小容差或直接按调色板色值断言）。
  - `colorRefFor(juce::Colour(0xff262a32)) == 0x00322A26u`、`colorRefFor(juce::Colour(0xfff9f9fc)) == 0x00FCF9F9u`、`colorRefFor(juce::Colour(0xff1d1d1f)) == 0x001F1D1Du`（钉住 `0x00BBGGRR`，防止 R/B 颠倒）；验证 alpha 被忽略。
  - 测试结束不改变调色板状态（使用显式 `Palette` 参数或恢复 `theme::setTheme(light)`）。
- **不新增 harness 脚本**：`vgm_app_test` 不创建窗口 peer，无法看到/截图系统标题栏；平台调用写不出有意义的自动断言（规则 §7.5：界面用眼睛）。`followSystem` 实时刷新依赖 `Desktop` 的系统通知，harness 无法触发。
- **构建覆盖**：CI 在 Windows x64/arm64、macOS 15、Ubuntu 上编译 `TitleBar_*` 与 `vgm_ui_test`；`uv run --project tools toybox-build --test --no-deploy` 本地执行全部 `ctest`（66 项）与 `vgm_chip_test`。

### 6.2 人工验收清单（真实 standalone 窗口）

| 平台 | 检查项 |
|---|---|
| Windows 11（本机） | ① 浅色 OS + 应用深色 → 标题栏 `#262a32`、标题文字 `#abb2bf`、边框 `#181a1f`，与内容顶部无缝；② 深色 OS + 应用浅色 → 标题栏 `#f9f9fc`、文字 `#1d1d1f`；③ 设置页/菜单切换主题后**立即**变化（不最大化/还原/重新激活）；④ 最大化/还原/最小化后颜色保持；⑤ 激活/非激活状态标题文字与按钮可读；⑥ 开启高对比度主题后标题栏交还系统、不破坏可读性；⑦ 贴靠、Alt+Space 菜单、阴影正常；⑧ `followSystem` 下在系统设置切换应用/系统深色时内容与标题栏同步变化；⑨ 拖设置滑块（`windowMs`、滚轮步进等）不引起标题栏闪烁 |
| Windows 10（如可得） | 深色应用 → 系统深色标题栏；浅色应用 → 浅色标题栏；无崩溃；旧系统保持默认 |
| macOS（需真机） | 浅色 OS + 深色应用 → 深色标题栏、浅色标题文字与交通灯；反向同理；全屏、Sheet、最小化、双击标题栏正常；`followSystem` 下 OS 切换同步 |
| Linux | 标题栏外观不变（WM 主题决定）；应用正常启动与切换主题不崩溃；记录已知限制 |
| standalone 设置对话框（M5） | ① Settings > Appearance > Choose Font：浅/深应用主题下标题栏分别匹配（浅 `#f9f9fc` / 深 `#262a32` 等）、打开瞬间不闪白；② Settings > Audio > Audio/MIDI Settings 按钮：标题栏匹配、无崩溃、反复打开/关闭正常；③ `followSystem` 下在对话框（模态）打开时切换系统明暗：主窗口与对话框标题栏一起刷新；④ 高对比度主题下交还系统默认；⑤ 插件 wrapper 内的 Choose Font 仍为系统标题栏（方案 A） |

### 6.3 静态与文档检查

- 颜色字面量自检：`grep -rnP "Colour \(0x|Colours::(?!transparentBlack)" plugin/Source --include=*.cpp --include=*.h | grep -v Theme.cpp` 无输出。
- `git diff --check` 为空；平台代码遵守全花括号等 C++ 规范。
- 文档同步：`native-window-and-audio-settings.md` §4 第 1 条不再写"决定不改"，改为新行为、平台差异、Linux 限制与对话框 M5 状态；调研文档状态回写。

### 6.4 实现与验证记录（2027-01-02）

- **增量构建**：M1 后、M2/M3 后与 M5 后分别运行 `uv run --project tools toybox-build --test --no-deploy`，均 `ctest` 66/66 通过（每次约 3 分钟）。
- **干净构建**：删除 `build/` 后运行 `uv run --project tools toybox-build --test --no-deploy`，主窗口实现退出码 0、`ctest` 66/66（4m28s）；M5 对话框实现再跑一次退出码 0、`ctest` 66/66（4m35s）；两次 `vgm_chip_test` 均 1472 OK / 0 FAIL。
- **单测**：`vgm_ui_test` 的 `checkTitleBarStyle()` 通过（两套主题 `darkChrome`/三色映射、16.02 / 6.75 对比度、`colorRefFor` 三组精确值与 alpha 忽略）。
- **静态检查**：颜色字面量自检（除 `Theme.cpp` 外）无命中；`git diff --check` 为空。
- **尚未验证 / 边界**：真实 standalone 窗口（主窗口与 M5 两个对话框）的 Windows 11 人工清单（§6.2）未执行（按项目规则不在自动化中启动 GUI），待用户实测后把结果补在这里；macOS / Linux 的真实窗口行为只有 CI 编译覆盖（分支尚未推送，CI 未跑）。

## 7. 风险与对策

1. **Windows 运行时不重绘 / 闪烁**：只改属性后 DWM 可能不立即重绘非客户区；用 `SetWindowPos(...SWP_FRAMECHANGED...)` 解决；主题 id 缓存避免设置广播反复触发。若实测仍不立即变化，按调研 §6.2 再补 `WM_NCACTIVATE`。这是 M2 实机检查的首要项。
2. **Windows 版本差异**：Windows 10 上 34–36 不支持（失败忽略）、属性 19/20 的可用性依赖 build；全部按 `HRESULT` 回退，不写死 OS 版本判断（避免清单/兼容性歧义）；高对比度复位为系统默认。
3. **覆盖强调色个人化与系统媒体**：自定义 caption 色覆盖 Windows「在标题栏显示强调色」；只影响本应用窗口，用户可在 Q7 确认过没有设置开关；写入设计/文档。标题栏按钮对比度靠 DWM 自动选择，颜色接近系统默认，实机核对。
4. **macOS 只能编译不能本机实测**：`NSWindow.appearance` 为 Apple 官方 API、风险低；真机观感（交通灯、全屏、Sheet、高对比度）依赖用户/CI 后续确认；代码保持最小（只设 appearance）。
5. **Linux 限制未变**：保持系统标题栏，无跨 WM 协议；文档明确说明，不做不可靠的 `_GTK_THEME_VARIANT`/自绘切换。
6. **"跟随系统"监听的生命周期与时机**：编辑器析构时先注销 `DarkModeSettingListener`；回调内只做主题相关刷新；可能需要 `MessageManager::callAsync` 规避 Windows 钩子内同步刷新，实现时按实测决定。若 JUCE 在某个平台未实现检测器，`Desktop::darkModeSettingChanged` 不会调用，退化为改动前行为（重启/设置变更后生效），不崩溃。
7. **`paletteApplied` 生命周期与重入**：hook 捕获 `this`（应用对象），`shutdown()` 在窗口销毁后 `hooks().clear()` 清空；编辑器构造期回调时 `mainWindow` 为空直接返回；`mainWindow` 上桌面前的回调不写缓存。
8. **对话框标题栏（M5）的依赖与边界**：音频对话框用 `Desktop` 顶层组件差集找到新 `DialogWindow`，依赖 JUCE `showAudioSettingsDialog()` 同步创建并显示（8.0.9 源码确认：`launchAsync()` = `create()` + `enterModalState()`）；若未来 JUCE 改为异步，差集找不到窗口时静默跳过、对话框退回系统标题栏（不崩溃、功能不受影响）。字体对话框改用 `create()` + `enterModalState()`，同一 JUCE 升级风险集中在一个函数里。插件里的字体对话框按方案 A 保持系统标题栏（有意为之）。
9. **文档冲突**：`native-window-and-audio-settings.md` §4.1 原先明确「决定不改」；已在 M4 改写为本次决定与平台差异，避免两份文档互相矛盾（规则：过时文档及时更新）。

## 8. 实现后需要同步的文档

- `docs/desgin/native-window-and-audio-settings.md`：§4 第 1 条已改写为新决定；实现小节（模块/文件、平台行为、Linux 限制、M5 对话框）已写入并指向本文。
- `docs/research/2027-01-02-titlebar-theme.md`：状态已更新为已确认并实现（含 M5 方案 A），§5.4 已更正 `SettingsComponent` 为 private 并记录采用结论，§7 已补验证记录；真实窗口人工结果待续写。
- `docs/desgin/settings-and-theme-design.md`：当前没有标题栏描述，无需改动（已 grep 确认）。
- README（中/英）：Settings / 设置 段落已补说明 standalone 标题栏及两个设置对话框跟随主题，以及 Linux 下跟随窗口管理器主题的限制。

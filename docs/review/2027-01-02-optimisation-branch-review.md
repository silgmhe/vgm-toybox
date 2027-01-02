# `feature/optimisation` 分支完整代码审查（键盘 32 色配色 + 原生标题栏跟随主题）

> 分支：`feature/optimisation`（HEAD `59b575b`，相对 `master` `c723bff` 共 14 个提交、46 个文件、+4224/−285；其中源码与测试约 900 行，其余为设计/调研文档与原型 HTML）
> 审查日期：2027-01-02
> 对照文档：`docs/research/2027-01-02-keyboard-32-colours.md`、`docs/desgin/2027-01-02-keyboard-colours.md`、`docs/research/2027-01-02-titlebar-theme.md`、`docs/desgin/2027-01-02-titlebar-theme.md`、`docs/desgin/native-window-and-audio-settings.md`、`.codebuddy/rules/code-quality.md`
> 本轮基线（实测）：`ctest --test-dir build --timeout 400 -j 4` **66/66 通过**（19.11 s）；`vgm_ui_test`、`vgm_core_test` 均 `all checks passed`；`vgm_app_test plugin/Tests/scripts/keyboard-colours.txt` `all checks passed`；颜色字面量自检（除 `Theme.cpp` 外无 `Colour (0x` / 非 `transparentBlack` 的 `Colours::`）为空；`git diff --check master...HEAD` 为空；新增源码无 TODO/FIXME。
>
> 结论：**没有发现 P1/P2 功能缺陷。** 颜色解析只有一处来源（`playback/ChannelColors` + `KeyboardPanel::paint()`），可读性下限是可单测的纯函数，标题栏纯样式与平台调用分离，`followSystem` 实时刷新的监听与注销成对，所有颜色来自 `theme::`。发现 **9 个 P3**，集中在黑键修复后的文档残留、里程碑状态未回写、少量过时注释/命名、测试与实现各写一份常量，以及槽位查询语义与覆盖缺口；均不影响当前运行行为。列在 §三，已按 §六 修复并记录在 §七（`e8f3a84`、`0ba0ee1`、`c431806`、`5792561`）。

## 一、审查范围与方法

1. 逐文件读 `git diff c723bff..59b575b`：核心是 `playback/ChannelColors.{h,cpp}`、`ui/Theme.{h,cpp}`、`ui/KeyboardRowPaint.{h,cpp}`、`ui/ContentSlot.{h,cpp}`、`ui/SettingsOverlay.{h,cpp}`、`ui/OscilloscopePanel.{h,cpp}`、`playback/TrackScope.{h,cpp}`、`settings/SettingsStore.{h,cpp}`、`settings/SettingsDefaults.h`、`Standalone/TitleBar.{h,cpp}` 与 `TitleBar_windows.cpp` / `TitleBar_mac.mm` / `TitleBar_linux.cpp`、`Standalone/StandaloneApp.cpp`、`Standalone/StandaloneHooks.h`、`PluginEditor.{h,cpp}`、`plugin/CMakeLists.txt`；以及 i18n（en / zh-Hans）、测试与 harness 脚本、README（中/英）、调研/设计/备忘文档。
2. 对照两份设计的决策记录（键盘 D1–D8、标题栏 D1–D10）、两份设计的里程碑表、`native-window-and-audio-settings.md` §4 第 1 条与 `code-quality.md` 全文（重点 §1/§2/§4/§5/§6/§7/§10/§13）。
3. 代码依赖的 JUCE 8.0.9 行为直接读源码确认，不凭记忆：
   - `Desktop::darkModeChanged()` 在缓存值更新之后才派发（`juce_Windowing_windows.cpp:826-834`），因此 `darkModeSettingChanged()` 里 `theme::systemTheme() == theme::current()` 读到的已是新值，不会提前返回；
   - `DialogWindow::LaunchOptions::launchAsync()` 就是 `create()` + `enterModalState(true, nullptr, true)`（`juce_DialogWindow.cpp:125-130`），`chooseFont()` 的拆分等价；
   - `StandalonePluginHolder::showAudioSettingsDialog()` 同步构造 `SettingsComponent` 并调用 `o.launchAsync()`（`juce_StandaloneFilterWindow.h:284-317`），所以 `Desktop` 顶层组件差集在同一次调用内能拿到新 `DialogWindow*`；
   - `ComboBox::changeItemText()` 只改 item 文本、不改当前显示（`juce_ComboBox.cpp:142-148`），两个设置页在 `refreshLanguage()` 里调 `refresh()` 重选是必要的。
4. 实跑：`ctest --test-dir build --timeout 400 -j 4`（66/66，19.11 s）；`vgm_ui_test` / `vgm_core_test` 直接运行全通过；`vgm_app_test plugin/Tests/scripts/keyboard-colours.txt` 全通过。
5. 静态自检：颜色字面量 grep（排除 `Theme.cpp`）为空；`git diff --check master...HEAD` 为空；diff 内 TODO/FIXME/XXX 扫描为空。
6. 未做项：本轮不改源码，没有重新干净构建；按项目规则没有启动 GUI 或截屏（界面结论来自已看过并发布过的 `build/shots/keyboard-colours-*.png` 与设置页截图）；原型 `2027-01-02-keyboard-colours-prototype.html` 未逐行审阅（只核了黑键规则相关片段）；macOS / Linux 的 `TitleBar_mac.mm` / `TitleBar_linux.cpp` 本机无法编译（分支尚未推送，CI 未跑）；真实窗口人工清单（标题栏、两个对话框、`followSystem`）仍待用户实测并回填设计 §6.4。

## 二、值得保留的做法

1. **纯重构单独成提交且零行为变化**：`94baf75` 把 `ColorMode` / `kChannelColorCount` / `channelColorSlot()` 抽到 `playback/ChannelColors`，并把 `Palette::scopeColors` / `theme::scopeColor()` 改名为 `channelColors` / `channelColor()`；标题写 `refactor`，没有夹带键盘功能（规则 §9），`TrackScopeTest` 的槽位断言逐条保留。
2. **默认值单一来源**：`settings::color::defaultMode = ColorMode::track` 只在 `SettingsDefaults.h` 定义一次；`colorModeFromString()` 的空/未知回退改为由调用方显式传入（`peak` / `defaultMode` / `zero`），不再靠"表首项恰好是默认"的隐式约定；`PlaybackCoreTest` 钉住默认、四值 round-trip、两设置互不影响、非法文件回退与 reset。
3. **对比度下限写成可测纯函数**：`theme::contrastRatio()` 与 `theme::readableColor()` 只做算术，`UiButtonTest::checkChannelContrast()` 对两套主题 × 32 色 × 六个绘制底面/alpha 逐一断言达标且已达标者原样返回；不透明混色正是为了避免 JUCE `Colour` 的 8 位 alpha 量化导致 0.9 alpha 目标色也达不到 4.5:1（注释与测试都写明了这一点），黑键回归用 `channelColor(3)/(4)` 在深色主题下钉死。
4. **键盘只在一处解析颜色**：`ContentSlot.cpp` 的 `resolveChannelColour()` 是唯一解析点，`family` 先用在线 `channel.channelKind`、未知时回退 `TrackInfo::channelKind`，`chipIndex` 取 `engine.getTracks()[trackIndex].chipIndex`（与示波器同一份）；`paintChannelRow` / `paintWave` / `paintMeter` / `paintKeyboard` 只接收解析后的 `juce::Colour`，不读设置、不查引擎；`paint()` 每帧读取 `keyboard.colorMode`，所以暂停时切换也立即生效（有脚本断言）。
5. **标题栏纯逻辑与平台调用分离**：`TitleBar.{h,cpp}` 只有 `titleBarStyleFor()` 与 `colorRefFor()`，平台文件只做 API 调用，沿用 `TrayIcon_*` 的每平台一文件形状；`darkChrome` 取主题 id 而不是亮度猜测；`colorRefFor()` 的 `0x00BBGGRR` 字节序与忽略 alpha 由单元测试逐值钉住（换错 R/B 仍会得到"看起来合理"的颜色）。
6. **去重与时机都有注释说明原因**：`StandaloneApp::applyTitleBar()` 缓存上次主题 id，避免每次设置广播（如拖滑块）都触发 `SetWindowPos(SWP_FRAMECHANGED)`；show 之前 `mainWindow` 为空时不写缓存，由 `initialise()` 在 `setVisible(true)` 之后补一次；`StandaloneHooks::clear()` 紧邻字段，新增的两个钩子都同步清空。
7. **对话框路径有源码依据**：`chooseFont()` 用 `create()` → 钩子 → `enterModalState()` 与 JUCE `launchAsync()` 等价，且先上色后显示避免首帧闪系统色；`showAudioSettingsDialog()` 不可复刻（`SettingsComponent` 为 private），改在钩子里对 `Desktop` 顶层组件做差集，并在主题变化时遍历已打开的 `DialogWindow` 一并刷新；插件 wrapper 留空钩子，平台代码不进共享库。
8. **注释写"为什么"而非复述代码**：`StandaloneApp.cpp` 头部的 `#undef Component`/`Point`（JUCE 的 `juce_IncludeModuleHeaders.h` 会把 `juce::Component` 改写成 `juce::juce::Component`）、`ContentSlot.cpp:1087-1096` 黑键为何不再压暗 `keyBlack`、`SettingsOverlay.cpp:1440` 为何 `changeItemText` 后要 `refresh()`、`Theme.cpp` 为何不透明混合，都是接手者真正需要的那一句。

## 三、问题清单（全部 P3，已修复，提交见 §七）

| # | 级别 | 位置 | 问题 | 建议 |
|---|---|---|---|---|
| R-1 | P3 文档过时 | `docs/desgin/2027-01-02-keyboard-colours.md:191, 342, 354, 387` | `0cddc33` 删除了黑键压暗规则，D5 表行（`:180`）与 §3.4（`:207`）已更新，但 §3.3 验收条（`:191` 仍写 `channelColor(i).darker(0.22f)` 在 `keyBlack` 上 ≥ 3.0:1）、M1 验收（`:354` "`keyBlack`（3.0，darker 0.22）"）、§4.4（`:342` "黑键压暗效果"）与 §6 核对点（`:387` "黑键压暗不过分"）仍描述旧规则，与 `ContentSlot.cpp:1098` 及 `UiButtonTest` 断言相反 | 四处改为"按下黑键与白键共用 `readableColor(channelColour, keyWhite, 3.0)`，不再压暗、不以 `keyBlack` 为底色"，并注明回归断言 |
| R-2 | P3 里程碑未回写 | `docs/desgin/2027-01-02-keyboard-colours.md:8, 356-358, 365-366`；`docs/research/2027-01-02-keyboard-32-colours.md:6` | §5.2 长期覆盖目标后两行仍是"未开始（M1 建立）"/"未开始（M2/M4 建立）"，而 M1/M2/M4 已完成且有断言；头部状态与 M3/M4 提交列表未含黑键修复 `0cddc33` 与文档同步 `20bc935`（调研状态行同样缺 `0cddc33`） | 回写 §5.2 状态（指向对应断言/测试）并补齐提交号；规则要求每完成一项回写状态表 |
| R-3 | P3 文档与实现不符 | `docs/desgin/2027-01-02-titlebar-theme.md:86-87`；`docs/desgin/2027-01-02-keyboard-colours.md:101` | (a) 标题栏设计 §3.2 写 `TitleBar_windows.cpp` 有"`#if JUCE_WINDOWS` 包裹"、`TitleBar_mac.mm` 有"`#if JUCE_MAC` 或仅随 Apple 目标编译"，实际两个文件都没有平台 `#if`，由 `plugin/CMakeLists.txt:352-361` 按平台选文件；(b) 键盘设计 §3.1 写 `scopeModeFromSpelling()` 未匹配返回 `entries[0].mode`，实现已改为调用方传 `fallback`（`SettingsStore.cpp:1219-1221`），与同文档 D2（`:46`）不一致 | 同步表格与说明，避免读者按描述去找不存在的代码/行为 |
| R-4 | P3 注释过时 | `plugin/Source/Standalone/StandaloneHooks.h:47-50` | `clear()` 注释写 "a third hook added later is added here too"，但本分支已把表扩到 4 个钩子（`paletteApplied`、`applyWindowTitleBar`），序数会误导下一次新增 | 去掉序数，写成 "a hook added later is added here too" |
| R-5 | P3 命名 | `plugin/Source/settings/SettingsStore.cpp:1219-1221, 1242, 1252, 1262` | 枚举拼写解析模板仍叫 `scopeModeFromSpelling`，但它现在也解析两页共用的 `playback::ColorMode`（`keyboard.colorMode` 与 `scope.colorMode`），且 `ColorMode` 已不在 `scope` 命名空间；名字还在说历史而不是职责（规则 §1） | 匿名命名空间内改名为 `modeFromSpelling`（或 `enumFromSpelling`），三处调用同步；表与行为不变 |
| R-6 | P3 测试复述实现 | `plugin/Tests/UiButtonTest.cpp:833, 857-862, 865-869` | `checkChannelContrast()` 自己重建波形窗底色 `card.darker(0.05f)` 和下限/alpha（4.5 / 3.0 / 0.9），实现对应在 `KeyboardRowPaint.cpp:39,51,368,525` 与 `ContentSlot.cpp:1098-1099,1307`；两边各写一份，改动实现底色或 alpha（如波形活动 alpha 0.9→0.7）不会让测试失败（规则 §13、§7.5；`vgm_ui_test` 未编入 `KeyboardRowPaint.cpp`，测试目前无法调用实现函数）。附带：`:865` 断言文案写 "met each floor" 但逻辑是"任一组合达标"，`keptOriginal`（`:866/:869`）与循环内断言重复；`readableColor` 的"目标仍达不到下限则返回目标"分支与 alpha clamp 无断言 | 把下限、alpha 与波形窗底色提成具名常量/函数（放在实现与测试都能包含的头里，如 `Theme.h` 或 `KeyboardRowPaint.h`）供两边共用；顺手改断言文案、删冗余 `keptOriginal`、补一条不可达分支断言 |
| R-7 | P3 查询语义/文档精确性 | `plugin/Source/ui/ContentSlot.cpp:248-262, 1865-1873`；`plugin/Source/ui/ContentSlot.h:123-126`；`docs/desgin/2027-01-02-keyboard-colours.md:144, 398` | `colourSlotForTrack()` 在 `snapshot.channels` 里取"第一个 `trackIndex` 相同的通道"，而 `paint()` 按行解析；当前两个后端都按"一轨一行"构造快照（`LibvgmTrackPlayer.cpp:1346-1382`、`NsfPlayer.cpp` 的 `addChannel`），所以今天等价，但这一前提只写在 `LibvgmTrackPlayer` 注释里，`ContentSlot.h` 的文档写"该轨道解析出的槽位 / no row carries that track"未说明取首个匹配；键盘设计 §3.2 `:144` 与 §7 `:398` 仍描述"同一根整设备轨道的多行共享颜色"，按快照契约实际不会出现 | 文档写明"键盘快照一轨一行，查询取该轨的行"；或把查询改为按行/通道索引（与 `paint()` 一致），同步设计 §3.2/§7 描述 |
| R-8 | P3 测试覆盖缺口 | `plugin/Tests/scripts/keyboard-colours.txt`；`docs/desgin/2027-01-02-keyboard-colours.md:356` | M3 验收写"四模式槽位…（含同轨多行共享、未知 family → -1）"，但脚本只用一轨一通道的 `vrc7_song.nsf`，四模式与暂停切换有断言，`family none → -1` 与 `KeyboardPanel` 回退 `secondaryText` 的路径无断言（`-1` 只在 `TrackScopeTest` 的纯函数测过）；`resolveChannelColour` 在匿名命名空间里，无法直接单测 | 如资产可构造则补脚本断言；否则把 `resolveChannelColour` 提为可传参调用的纯函数加单测，或在设计文档把该验收项改写成实际覆盖范围 |
| R-9 | P3 未命名常量 | `plugin/Source/ui/ContentSlot.cpp:1098-1099, 1307-1310, 1327`；`plugin/Source/ui/KeyboardRowPaint.cpp:39, 51, 368-370, 525` | 可读性下限与透明度以裸字面量散在调用点：`3.0` / `3.0f`（图形下限）、`4.5f`（小字下限）、`0.9f` / `0.30f`（活动填充与光晕 alpha）、`0.35f`（非活动波形）；同文件顶部已有 `kWindowRadius` 等命名度量，设计 §3.3 又有同一张表 | 命名一次（如 `kGraphicContrast`、`kTextContrast`、`kActiveFillAlpha`、`kHaloAlpha`），实现、设计表与 R-6 的测试共享同一组定义 |

已知取舍（不计入问题）：`showThemedAudioSettingsDialog()` 的 `Desktop` 差集依赖 JUCE 同步创建对话框，已对照 8.0.9 源码确认；若升级后改为异步，会静默退回系统标题栏而不崩溃，设计 §7.8 已记录。`darkModeSettingChanged()` 在 Windows 的 `WH_CALLWNDPROC` 钩子内同步执行 `SetWindowPos`，设计 §3.5/§7.6 已列为实机验证项。设计文档中的源码行号（如 `PluginEditor.cpp:267-271`）随改动漂移，按仓库惯例不计。

## 四、与 `code-quality.md` 关键条对照

| 条款 | 评估 | 说明 |
|---|---|---|
| §0 时间是充足的 | 通过 | 先有调研/设计/原型再编码，文档与测试同批交付，没有"先这样"的补丁 |
| §1 名字说明意图 | 基本通过（R-5） | `channelColorSlot` / `readableColor` / `paletteApplied` / `applyWindowTitleBar` 都说明意图；仅 `scopeModeFromSpelling` 留有旧前缀 |
| §2 注释写为什么且只写一次 | 基本通过（R-4） | 关键 quirk（`#undef Component`、黑键不压暗、不透明混色、缓存去重）都有理由；`clear()` 注释的钩子计数过时 |
| §3 高内聚、低耦合 | 通过 | 颜色映射在 `playback/ChannelColors`，对比度与调色板在 `ui/Theme`，键盘绘制只收值；平台代码只在 standalone 目标，经 `StandaloneHooks` 值语义回调接入 |
| §4 可扩展 | 通过 | 加一种颜色模式只需改 `ColorMode` + `kColorItems` 表；新增窗口复用 `applyTitleBarStyle()`；新平台只加一个 `TitleBar_*.cpp` 并改 CMake 一行 |
| §5 不留技术债 | 基本通过 | 孤儿键已删、旧 `scopeColors` 命名已清；R-1/R-2/R-3 是文档残留，R-7 是未写明的快照前提 |
| §6 可测试（纯逻辑可调用） | 基本通过（R-6、R-8） | 槽位映射、对比度、样式映射、COLORREF 都有直接断言；键盘的未知 family 分支与 `resolveChannelColour` 尚未直接可测 |
| §7 颜色走主题 | 通过 | 调色板 32 色两主题各一份、`static_assert` 锁数量；除 `Theme.cpp` 外无颜色字面量（自检为空）；`readableColor` 目标色取自 `primaryText`/`onAccent` |
| §7.5 核心断言、界面用眼睛 | 基本通过（R-6） | 核心全断言、界面靠 `shot`；但对比度测试复述了实现底色/alpha，可能漏报实现改坏的情形 |
| §10 位域/映射跨型号验证 | 通过 | 槽位四种模式在两颗不同芯片（2A03 + VRC7）上由脚本断言；标题栏 `darkChrome` 两主题 + `colorRefFor` 三值 |
| §12 常量从范围推 | 通过 | 无新增固定缓冲；上下限仍来自 `SettingsDefaults.h`；COLORREF 常量按 Win32 定义命名 |
| §13 一份数据一个来源 | 基本通过（R-6、R-9） | 默认值、调色板、槽位、键盘颜色解析、标题栏样式均为单源；残留是测试与实现的底色/下限双写与调用点裸字面量 |
| §8/§9 提交可读、重构不夹带 | 通过 | `94baf75` 纯重构与 `9666f69`/`ea1225d`/`facb95a` 功能分笔；`0cddc33` 行为修复单独提交并附回归断言；提交说明写"为什么" |

## 五、验证记录（2027-01-02 实测）

- `ctest --test-dir build --timeout 400 -j 4`：**66/66 通过**，19.11 s（`app` 24 项、`integration` 35 项、`unit` 5 项，另 2 项无标签）。
- `build/plugin/vgm_ui_test`：`all checks passed`（含 `checkChannelContrast()`、`checkTitleBarStyle()`、`checkScopePalette()` 改名后的断言）。
- `build/plugin/vgm_core_test`：`all checks passed`（含 `channelColorSlot`、`keyboard.colorMode` / `scope.colorMode` 默认与独立性断言）。
- `build/plugin/vgm_app_test plugin/Tests/scripts/keyboard-colours.txt`：`all checks passed`（四模式槽位、暂停切换、重新打开设置页读回）。
- 颜色字面量自检（`Theme.cpp` 之外）：无命中；`git diff --check master...HEAD`：无输出；diff 内 TODO/FIXME：无命中。
- 未做：干净 `build` 重编（本轮不改源码，HEAD `59b575b` 的干净构建由实现阶段记录：`ctest` 66/66、`vgm_chip_test` 1472 OK）；启动 GUI / 截屏 / 实机标题栏；macOS / Linux 编译（需推送触发 CI）；`uv run --project tools pytest`（本分支未改 `tools/`）。

## 六、建议修复顺序

1. **文档与注释批（R-1、R-2、R-3、R-4）**：只改设计文档、调研状态行与注释，零行为风险，一个 `docs(...)` 提交即可（R-4 的注释可与 R-5 合并为 `refactor`/`chore`）。
2. **命名与常量批（R-5、R-9）**：匿名命名空间内模板改名（3 处调用）与具名下下限/alpha 常量；不改运行时行为，单独一个 `refactor(ui)` 或 `refactor(settings)` 提交，完成后跑 `uv run --project tools toybox-build --test --no-deploy`。
3. **测试批（R-6、R-7、R-8）**：先让实现与测试共享底色/下限常量（R-9 的前置），再修正 `UiButtonTest` 断言文案并补不可达分支断言；按决定调整槽位查询或文档，补 `family none → -1` 断言（或降级设计 M3 验收文字）。改完执行全量 `ctest`。
4. 推送 `feature/optimisation` 触发远程 CI 验证 `TitleBar_mac.mm` / `TitleBar_linux.cpp` 编译，并请用户回填设计 §6.4 与调研的实机人工清单；合入 `master` 与重新发布 `dist/` 等用户明确指令（规则：不自行合并）。

## 七、修复记录（2027-01-02）

9 条 P3 全部处理，分 4 个提交（未推送、未合并 master，`dist/` 未重新发布）：

| 条目 | 提交 | 处理内容 |
|---|---|---|
| R-5 | `e8f3a84` | `SettingsStore.cpp` 匿名命名空间的 `scopeModeFromSpelling` 改名 `modeFromSpelling`（声明与 3 处调用），行为不变 |
| R-7、R-8、R-9 | `0ba0ee1` | R-9：`Theme.h` 新增 `kTextContrastFloor` / `kGraphicContrastFloor`，`KeyboardRowPaint.h` 新增 `kActiveFillAlpha` / `kInactiveWaveAlpha` / `kHaloAlpha` 与内联 `waveBackground()`，`ContentSlot.cpp` 与 `KeyboardRowPaint.cpp` 的绘制调用改用这些常量；R-8：`playback/ChannelColors.{h,cpp}` 新增纯函数 `channelColorSlotForChannel()`，`ContentSlot.cpp` 的 `resolveChannelColour()` 只查 `TrackInfo` 并调用它，`TrackScopeTest.cpp` 新增 5 条断言（live kind 优先、未知回退 track kind、两者未知 `family` 为 -1、chip/track/single 仍解析）；R-7：`ContentSlot.h` / `ContentSlot.cpp` 注释写明快照一轨一行、查询按 `trackIndex` 对应唯一一行 |
| R-6 | `c431806` | `UiButtonTest::checkChannelContrast()` 改用 `Theme.h` / `KeyboardRowPaint.h` 的常量与 `keyboard::waveBackground()`，删除重复的 `keptOriginal`，断言文案改为 "at least one colour already met a floor and was left unchanged"，新增"不可达下限返回对比更高的主题墨色"与"alpha 在合成前 clamp 到 0..1"两组断言（每套主题各一次） |
| R-1、R-2、R-3、R-4 | `5792561` | R-1：键盘设计 §3.3 验收、§4.4、M1 验收、§6 核对点四处改为"黑键与白键共用 `readableColor(..., keyWhite, 3.0)`、不压暗"；R-2：回写 §5.2 长期目标状态，标题提交列表补 `0cddc33`/`20bc935`，M3/M5 状态与调研状态行补提交号；R-3：标题栏设计 §3.2 三个平台文件改为"由 CMake 按平台选择，文件内不设平台 `#if`"，键盘设计 §3.1 改述 `modeFromSpelling()` 的显式 `fallback`；R-4：`StandaloneHooks.h` 的 `clear()` 注释去掉 "a third hook" 序数；另补记新函数名、共享常量与一轨一行的设计说明 |
| 审查文档 | 本提交 | 新增本篇；§一–§六保留审查当时记录，§七记录修复 |

与 §六 顺序的差异：文档批放在最后提交，使文档中写下的新函数名/常量名与已落地的代码出现在同一提交里（避免文档先指向尚未存在的符号）。

修复后验证：

- `uv run --project tools toybox-build --test --no-deploy`：增量构建通过，`all registered tests passed`。
- `ctest --test-dir build --timeout 400 -j 4`：**66/66 通过**，19.35 s（app 24、integration 35、unit 5）。
- `vgm_ui_test`：`all checks passed`，新增断言 `unreachable floor` / `alpha is clamped` 各执行 2 次（两套主题）；`vgm_core_test`：`all checks passed`，新增 5 条 `channelColorSlotForChannel` 断言通过；`vgm_app_test plugin/Tests/scripts/keyboard-colours.txt`：`all checks passed`。
- 颜色字面量自检（除 `Theme.cpp` 外）为空；`git diff --check` 为空。
- 未做：干净 `build` 重编（未触动构建配置，增量构建覆盖全部改动文件）；GUI / 截图（R-6 只改测试与常量，绘制几何与颜色值不变）；`uv run --project tools pytest`（未改 `tools/`）；推送 / CI / 合并 master / 重新发布 `dist/`（等用户指令）。

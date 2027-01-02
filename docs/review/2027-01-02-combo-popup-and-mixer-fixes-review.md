# 混音台 feature 修复与下拉框菜单修复后的 Code Review

> 分支：`feature/optimisation`（HEAD `8842d0d`，工作区干净）
> 审查范围：相对 `a1a6a5d` 的整个 feature（37 个文件，+4065/−451）；重点复核上一轮审查修复 `02e2137..5408b2e`（9 个提交）以及下拉框菜单修复 `7acd72e`、`312c653` 与问题记录 `8842d0d`（相对 `02e2137` 共 10 个提交、25 个文件、+932/−542）
> 上一轮审查：`docs/review/2027-01-02-mixer-meters-and-colours-review.md`（R-1..R-9 均已处理）
> 审查日期：2027-01-02
> 对照文档：`docs/desgin/2027-01-02-mixer-meters-and-colours.md`（D1–D13）、`docs/issue/2027-01-02-the-dropdown-menu-that-was-too-tall.md`、`.codebuddy/rules/code-quality.md`
> 本轮基线（实测）：`ctest --test-dir build --timeout 400 -j 4` **68/68 通过**（20.76 s）；`uv run --project tools pytest -q` **61 passed**（5.44 s）；颜色字面量自检（除 `Theme.cpp` 外）无命中；改动源码中 `TODO/FIXME` 无命中；`git diff --check a1a6a5d..HEAD` 报 1 处尾随空行（见 Q-7）。
>
> 结论：上一轮修复与下拉框修复的总体方向正确，**未发现 P1/P2**。发现 **7 个 P3**：一处设置页提示在启动时不走主题次文字色（实测像素可验证）；`MeterLevels` 改名后 `ChannelStrip`/`MixerPanel` 里“柱体仍叫 peak”的半截改名；`SettingsRow` 的 `controlMaxWidth` 契约在两种布局里未完全兑现且两列布局仍写死 `26`；数值滑块的文案/提示键在行表里重复了 `NumericSettings` 的 `labelKey`/`tooltipKey`；下拉框弹出规则的测试只锁住 helper、没有断言 LookAndFeel 的真实入口；`clickat` 构造的 MouseEvent 字段与 `wheel` 不一致且坐标是硬编码；三处文档/记录不一致（含设计文档同一页自相矛盾的验收状态与一条会让 `git diff --check` 失败的尾随空行）。另有少量风格细节与两项不新增编号的长期架构观察（§五）。

## 一、审查范围与方法

1. 读 `git diff a1a6a5d..HEAD` 全部源码 diff，并按 `02e2137..HEAD` 单独复核每一轮修复提交：`9d8f4d0`（R-7 重命名）、`cb3b1aa`（R-1 重置等待态）、`5ebd50e`（R-6 语言切换重排）、`bb34b77`（R-8 harness 哨兵）、`830f7f3`（R-4 配色纯函数）、`be88a83`（R-2/R-3 共享行表与数值滑块）、`5408b2e`（文档与 R-9 注释）、`7acd72e`（下拉框行高规则）、`312c653`（Keyboard/Mixer 下拉框高度）、`8842d0d`（issue 文档）。
2. 对照 `code-quality.md` 全文，重点 §1 命名、§2 注释、§3/§4 架构、§5 技术债、§6 可测试、§7 颜色、§7.5 测试分工、§13 单一来源。
3. 关联审查（用户特别要求）：`SettingsOverlay` 全部 12 个设置页与 `SettingsRow` / `setUpNumericSlider` / 布局助手的契约；`PluginEditor` 的 LookAndFeel 构造顺序；`ToyboxLookAndFeel` 与 `SyncedComboBox` 的弹出菜单两条路径；`MixerPanel` / `ChannelStrip` / `ContentSlot` / `MeterPeak` / `MeterScale` 的状态与命名；`AppHarnessTest` 的 `assert engine mixer*` / `clickat` 事件构造；`UiButtonTest` / `PlaybackCoreTest` 的断言对象；三份文档与 README。
4. 实跑：全量 `ctest`、`pytest`、颜色字面量 / TODO / `git diff --check` 自检；`vgm_app_test` 临时脚本与截图做行为探测（临时文件已清理，未入库）。
5. 未做：干净 build 目录重编（本轮不改代码；最后一次代码提交 `312c653` 后已完整构建并测试，`8842d0d` 仅文档）、启动 GUI、重新发布 `dist/`。

## 二、上一轮审查项复核

| 条目 | 结果 | 复核证据 |
|---|---|---|
| R-1 点击后横线被旧柱体重新武装 | **已解决** | `MeterPeak.h` 的 `PeakHold::cleared` / `lastBarLevel` 与 `clearPeakHold(barLevel)`（`plugin/Source/ui/MeterPeak.h:16-43`、`:80-101`）；`MixerPanel.cpp:110-115`、`:219-231` 点击时传当前柱体基线；`checkPeakHold()` 覆盖清除态、衰减不武装、平柱不武装、回升才武装；`mixer-meters.txt:121-133` 点击后连续 tick 断言 `mixerHold == 0` 与 `mixerLine == 0`，再取消静音验证新峰 |
| R-2 设置页两套写法 | **基本解决** | `SettingsRow` / `SettingsRowKind` 提升到 `SettingsOverlay.h:44-72`，五个行工厂与四个共享助手（`SettingsOverlay.cpp:1242-1471`）；Oscilloscope、Keyboard、Mixer 三页共用；其余页面仍手写（见 §五 观察） |
| R-3 数值滑块只抽了一半 | **已解决** | `setUpNumericSlider` 只收组件 id、numeric key、setter（`SettingsOverlay.cpp:1198-1235`）；Keyboard hold/refresh、Fm 三个滑块均已接入；fallback 边界/后缀副本删除；范围/后缀唯一来源 `NumericSettings` |
| R-4 配色公式测试与生产两份 | **已解决** | `ui/MixerStripColour.h::mixerStripColourForSlot()`；`MixerPanel.cpp:458-460` 与 `checkMixerContrast()` 共用，并断言 `-1` 回退 |
| R-5 过时注释/文档 | **大部分解决**，残留见 Q-7 | `ChannelColors.h`、`SettingsStore.*`、`SettingsOverlay.cpp:1118-1120` 的 shared-by 名单已含 mixer；设计文档 `setMeterLevels`/`stripColourFor` 已替换；仍有一处自相矛盾的验收状态与一处计数错误 |
| R-6 Mixer 页语言切换不重排 | **已解决** | `SettingsOverlay.cpp:1704-1708` 在 `getWidth() > 0` 时调用 `resized()` |
| R-7 `MeterLevels` 命名遮蔽 | **部分解决**，残留见 Q-2 | `MeterLevels` 字段改为 `barLeft/barRight` + `holdLeft/holdRight`，`setValues` 形参改 `levels`（`ChannelStrip.h:58-67`、`ChannelStrip.cpp:282-307`）；`ChannelStrip` 自身字段仍叫 `peakL/peakR`，`MixerPanel` 仍有 `masterPeakL/R` |
| R-8 harness 查询语义/断言 | **已解决** | `ContentSlot.cpp:1912-1937` 三查询在非 Mixer 视图返回 `-2`/`0`/`false`，头文件写明；`AppHarnessTest.cpp:1271-1326` 校验下标或 `master`；`mixer-meters.txt:103-114` 断言离开视图后的哨兵 |
| R-9 每 tick 重算颜色 | **按决定记录取舍** | `MixerPanel.cpp:445-447` 注释说明与键盘一致的每 tick 解析、同色 no-op 与 `readableColor` 仅在低于下限时搜索 |

## 三、本轮值得保留的做法

1. **下拉框行高收成一条规则，且说出“为什么”**：`ComboPopup.h:11-19` 的 `comboPopupItemHeight(comboHeight) = max(18, comboHeight - 6)` 同时被 `ToyboxLookAndFeel::getOptionsForComboBoxPopupMenu()`（`ToyboxLookAndFeel.cpp:417-425`）与 `SyncedComboBox::showPopup()`（`SyncedComboBox.cpp:82`）使用；issue 文档把「控件高度 → Label 高度 → 标准行高 → 自动缩字上限 → 菜单宽度留白」的链条与两轮修复写清楚，注释也解释了为什么 32 px 的 Keyboard/Mixer 下拉框在规则统一后仍偏大（`SettingsOverlay.cpp:40-43`、`:1389-1393`）。
2. **状态机与纯几何保持可测**：`PeakHold` 的等待态、`rotaryArcSpan()`、`mixerStripColourForSlot()` 都可直接调用；重命名后 `setValues` 用结构体传四个值，避免参数错序。
3. **单一来源的配色模式与数值表**：`SettingsStore::get/setColorModePreference()` 收掉三个视图的复制访问器（`SettingsStore.cpp:833-847`）；`NumericSettings` 仍是滑块边界/步长/后缀的唯一表。
4. **文档与验证诚实记录**：上一轮每条修复都有提交号、行为变化与实测数字；本轮 `mixer-meters.txt` 对重置、暂停、停止与视图哨兵都有断言；截图脚本已登记为 shot 脚本而非断言测试。
5. **颜色约束未破坏**：新代码无字面量颜色；`meterPeakColour()` 与 `mixerStripColourForSlot()` 全部走 `theme::`；32 色 × 两主题对比度与 `-1` 回退有断言。

## 四、问题清单

| # | 级别 | 位置 | 问题 | 建议 |
|---|---|---|---|---|
| **Q-1** | **P3 视觉/初始化一致性** | `plugin/Source/ui/SettingsOverlay.cpp:1628-1661`（Mixer 页构造末尾 1659-1660）、`:1688-1693`（`lookAndFeelChanged` 设 `hint` 颜色）；关联 `plugin/Source/PluginEditor.cpp:62`、`:210` | **Mixer 设置页的说明段落在启动时使用主文字色，而不是次文字色。** `hint` 是 `WrappedLabel`，靠 `findColour(Label::textColourId)` 取色，颜色只在 `MixerSettingsPage::lookAndFeelChanged()` 里设置；但页面构造结束时只调用 `refreshLanguage()` / `refresh()`，没有调用 `lookAndFeelChanged()`。启动时编辑器的 `setLookAndFeel()`（`PluginEditor.cpp:62`）早于 `addChildComponent(settingsOverlay)`（`:210`），`addChildComponent` 不发送 LookAndFeel 变更（JUCE `juce_Component.cpp:1194-1232`），`showPage` / `refreshFromStore` 也不触发它，于是首次打开前该页面收不到 LnF 回调，文本按 `ToyboxLookAndFeel` 构造时设的 `Label::textColourId = primaryText` 绘制。实测（无头截图，临时脚本已删）：不切主题直接开 Mixer 页，提示段落最暗像素 `(29,29,31)` 等于标题/主文字；先切一次主题再开，最暗像素 `(116,116,122)` 等于 `secondaryText`（浅色 `0xff74747a`）。同文件 `NesSettingsPage`（`:782-783`）与 `AudioSettingsPage`（`:2065-2066`）正是为此在构造末尾显式调用 `lookAndFeelChanged()` | 在 `MixerSettingsPage` 构造末尾 `refresh();` 后调用 `lookAndFeelChanged();`（与 Nes/Audio 页同形），让提示首次出现即用次文字色；也可以把提示颜色放到 `refreshLanguage()` 或页面构造里的显式 `setColour`。改后可用一条“不切主题直接打开 Mixer 页”的截图对比确认 |
| **Q-2** | **P3 命名（R-7 未收尾）** | `plugin/Source/ui/ChannelStrip.h:175-183`；`ChannelStrip.cpp:304-326`、`:707-709`；`MixerPanel.h:169-178`；`MixerPanel.cpp:481-498`、`:789-790` | **“peak” 在两组状态里仍指两个相反的东西。** `MeterLevels` 已改成 `barLeft/barRight`（柱体）与 `holdLeft/holdRight`（保持峰值），`MeterPeak.h` 也把 “peak” 用于保持线（`peakLineShown`、`PeakHold::heldLinear`）；但 `ChannelStrip` 的成员仍把柱体叫 `peakL/peakR`、把保持值叫 `holdL/holdR`，`drawnPeakL/drawnPeakR` 也指柱体；`MixerPanel` 的柱体叫 `masterPeakL/masterPeakR`（以及 `meterLeft/meterRight`），保持值叫 `holdLeft/holdRight`。读 `ChannelStrip::drawMeter` 时 `drawBar(..., peakL, holdL)` 与字段语义正好错位，是 R-7 没做完的部分 | 纯重命名：`ChannelStrip` 的 `peakL/peakR` → `barL/barR`，`drawnPeakL/drawnPeakR` → `drawnBarL/drawnBarR`；`MixerPanel::masterPeakL/R` → `masterBarL/R`。不改行为，提交说明写“R-7 收尾” |
| **Q-3** | **P3 抽象契约/魔数** | `plugin/Source/ui/SettingsOverlay.h:55-71`；`SettingsOverlay.cpp:43`、`:1383-1393`、`:1442-1466` | **`SettingsRow` 的头文件契约与实际布局不完全一致。** 文档说 `controlMaxWidth` 覆盖按 kind 的默认宽度（combo 200、slider/toggle 320），`0 = 该布局的默认`；但 `layoutTwoColumnSettingsRows()` 对 `toggle` 仍写死 `jmin(280, ...)`、对 `comboWithHint` 仍写死 `jmin(200, ...)`，完全忽略 `controlMaxWidth`；同时 builder 总是写入默认值（`comboRow` 200、`sliderRow` 320、`labelledToggleRow` 320），所以 `0 = default` 分支对现有行实际不可达。另一方面 `layoutStackedSettingsRows()` 只处理 caption+control，若将来有人在堆叠页给行加 `hint`，`setUpSettingsRows()` 会把它可见地加进页面但布局从不给它 bounds；最后两列布局仍写死下拉框高度 `26`（`:1445`、`:1466`），新加的具名常量 `kSettingsComboHeight`（`:43`）只在堆叠布局用到 | 让宽度/高度分别由一处按 `row.kind` 的规则得出（例如 `settingsRowControlWidth(row, layout)` / 统一的 `kSettingsComboHeight`），两列布局的 combo/toggle/comboWithHint 都先读 `controlMaxWidth` 再取默认；堆叠布局若不支持 hint，在 `setUpSettingsRows` 或布局开头 `jassert(row.hint == nullptr)`（或明确支持并排版），避免“可见但没 bounds”的静默缺陷 |
| **Q-4** | **P3 单一来源（§13）** | `plugin/Source/settings/NumericSettings.cpp:81-88`；`plugin/Source/ui/SettingsOverlay.cpp:1481`、`:1485-1486`、`:1529`、`:1612`、`:1633-1636`、`:1744-1760` | **数值设置行的 caption / tooltip 键写了两份，且两种写法并存。** `NumericSettings` 每项已带 `labelKey` 与 `tooltipKey`（如 `settings.mixer.peakHold` / `...Tooltip`）；`setUpNumericSlider` 也已经用 `settingKey` 查表。但 Mixer 与 Oscilloscope 的 `sliderRow(...)` 又把同样的字符串各写一遍（`:1633-1636`、`:1744-1760`），Keyboard 的刷新率行（`:1485-1486`）同样重复；而 Keyboard 的 hold 行反而走另一条路（row 里 `captionKey = nullptr`，再在 `refreshLanguage()` 里 `numericSetting("keyboard.noteHoldMs")` 查 `labelKey` 后手动 `setText`，`:1481`、`:1612-1616`）。两处副本若改了一处而漏另一处，页面会显示未翻译键或缺失提示，`PlaybackCoreTest` 只校验 numeric 表本身，不会发现行表引用了旧键 | 加一个从 numeric 表派生文案的 builder（如 `numericSliderRow(settingsKey, slider, caption, componentId, maxWidth, tooltipTarget = nullptr)`），在 builder 内调用 `numericSetting(settingsKey)->labelKey/tooltipKey`；Keyboard hold、Min/Max 等数值行都改走它（Keyboard refresh 行也可复用），页面行表里不再手写这些键。若暂时不改，至少让 Keyboard hold 与 Mixer 行采用同一种写法并加断言/测试检查行键存在 |
| **Q-5** | **P3 测试忠实度** | `plugin/Tests/UiButtonTest.cpp:1089-1101`（`checkComboPopupHeight`）；`plugin/Source/ui/ToyboxLookAndFeel.cpp:417-425`；`plugin/CMakeLists.txt:838-846` | **弹出菜单规则只测了纯 helper，没有测真正让普通 ComboBox 生效的入口；测试注释/用例也停在第二层修复之前。** `checkComboPopupHeight()` 只断言 `comboPopupItemHeight()` 的数值；如果 `ToyboxLookAndFeel::getOptionsForComboBoxPopupMenu()` 被误删、改回用 `label.getHeight()`，或 `.withStandardItemHeight` 丢失，68 个测试都会保持绿色，实际弹出菜单却恢复旧的 30/26 px 大行。JUCE 的 `PopupMenu::Options` 公开 `getStandardItemHeight()`（`juce_PopupMenu.h:636`），可以直接断言。另外测试注释与用例仍把 `32/30` 当作设置页下拉框高度（“The Settings selectors (32/28/26/24 px)”），但 `312c653` 之后堆叠页下拉框已居中到 26 px；`checkComboPopupHeight` 没有覆盖 `SyncedComboBox` 路径（其 `showPopup` 较难无窗口断言，可保留源码共享 helper 的方式） | 在 `vgm_ui_test` 中直接构造 `ToyboxLookAndFeel` 与一个设定高度的 `juce::ComboBox`，调用 `getOptionsForComboBoxPopupMenu(box, label)` 断言 `getStandardItemHeight() == comboPopupItemHeight(box.getHeight())`（至少覆盖 26/28/24 和下限 16）。当前 `vgm_ui_test` 未编译 `ToyboxLookAndFeel.cpp`/`UiFont.cpp`，需要在 `plugin/CMakeLists.txt:838-846` 给 `vgm_ui_test` 补上这两个源文件（或把该选项计算纳入了已链接的纯 helper，仍然从 LookAndFeel 入口调用它）；同时修正注释里的设置页高度清单，把 32 的用例标为“规则边界”而非当前设置页控件 |
| **Q-6** | **P3 harness 事件保真度 / 测试脆性** | `plugin/Tests/AppHarnessTest.cpp:626-631`（与 `:558-562` 的 `wheel` 对比）；`plugin/Tests/scripts/mixer-meters.txt:123` | ㈠ `commandClickAt()` 构造 `juce::MouseEvent` 时 `eventComponent = nullptr`、`originator = target`，与同文件 `commandWheel()` 的 `target, target` 不一致（沿用了 `hover` 的写法）。`ChannelStrip::mouseDown()` 只读 `getPosition()` 所以当前能通过；但 `MouseEvent::getPosition()` 文档写明坐标相对 `eventComponent`，任何后续 hit-test 处理者若调用 `getEventRelativeTo()`、`getScreenPosition()` 或检查事件组件，拿到的就是无效事件。㈡ `clickat mixer.track.2 10 100` 在脚本里硬编码点击点：当前正好落在 `meterBounds`（x 6..21、列的 y 范围），但控件布局一变就会点到别处或点空，断言失败的原因不再指向行为 | `clickat` 与 `wheel` 一样传 `target, target`（或统一一个共享的鼠标事件工厂，避免三处各写一份）。`mixer-meters.txt:123` 至少在旁注说明该坐标落在 meter 的哪个范围，或给 harness 增加以 meter 命中区为目标的查询/命中测试，让脚本不必依赖绝对坐标 |
| **Q-7** | **P3 文档/记录一致性** | `docs/desgin/2027-01-02-mixer-meters-and-colours.md:349`（对比 `:8`、`:320`）；`docs/issue/2027-01-02-the-dropdown-menu-that-was-too-tall.md:5`、`:26`；`docs/review/2027-01-02-mixer-meters-and-colours-review.md`（文件末尾第 120 行空行） | ㈠ 设计文档第 8 行与 M5 行已写“真实窗口已由用户确认”，第 349 行验证段落仍写“真实窗口（Standalone）的手感/观感验收待用户确认”，同一文档里两套结论。㈡ 新 issue 文档两处写“设置页 9 个下拉框”，实际 `SettingsOverlay.h` 有 10 个 `juce::ComboBox` 成员（`rateBox`、`startNote`、`middleC`、`colorBox`×3 三个页面、`columnsBox`、`triggerBox`、`mutedDisplayBox`、`languageBox`）。㈢ 上一轮 review 文档末尾多一个空行，`git diff --check a1a6a5d..HEAD` 报 `docs/review/2027-01-02-mixer-meters-and-colours-review.md:120: new blank line at EOF.`，与验证记录里“`git diff --check` 为空”和设计 §12 的自述不符 | 删掉/改写第 349 行的待确认句使其与 `:8`、`:320` 一致；issue 文档两处 `9` 改为 `10`；去掉 review 文档末尾多余空行并让 `git diff --check a1a6a5d..HEAD` 真正为空，之后在文档里引用验证结果时保持一致 |

## 五、关联文件与长期架构观察（不新增编号）

1. **`SettingsOverlay` 的页面扩展方式现在是半迁移状态**：`SettingsOverlay.cpp` 仍有 2833 行、`SettingsOverlay.h` 739 行，12 个页面里只有 Oscilloscope、Keyboard、Mixer 三页用 `SettingsRow`；Nes、Vgm、Export、Fm、Appearance、General、Language、Midi、Audio 仍各自手写 `resized()`/`refreshLanguage()`。这不是本轮引入的债务，且新行表确实让前三页只需管一张表；后续新增页面建议只走表驱动，或再按页面几何类型把 `SettingsRow` 扩展到这些页面，避免第四次出现“同一文件两套写法”。
2. **`MixerPanel` 的每轨状态是并行数组**：`strips`、`meterLeft`、`meterRight`、`holdLeft`、`holdRight`、`trackSlots` 都按 `tracks.size()` 各自 assign；新增保持线时已经需要同步 `holdLeft/Right` 的 assign 与点击回调的 `index` 捕获。若以后每轨还要加状态，建议收成一个 `std::vector<TrackMeterState>`，`rebuildStrips()` 一次分配，查询函数也只读一个数组；这是与键盘行状态同类的所有权收拢，不急于本轮做。
3. **风格小项**：新增的 `if (getWidth() > 0)` / `resized();`（`SettingsOverlay.cpp:1705-1707`，以及复制的 `:1897-1899`）与本文件及仓库的 `getWidth ()` / `resized ()` 空格风格不一致；`CommandClickAt` 里的 `ModifierKeys()` 等间距也与相邻命令风格略异。属于格式化级 nit，不与行为变更混在同一提交即可。
4. **值得确认但未证明是缺陷的边界**：`onPeakHoldReset` 以点击时刻的 `meterLeft/Right[index]` 为重新武装基线，而紧接着 `refreshValues()` 重算的柱体是 `max(engine 瞬时峰值, 旧柱 × 衰减)`；如果点击时该轨仍在发声且下一次读到的瞬时峰值高于点击时柱体，`cleared` 等待态会立刻被当作“新峰值”重新武装。按 D2“柱体回升超过重置时刻电平才重新武装”的文字这是自洽的，且当前测试夹具（先静音再点击）不会触发；如果产品期望“点击后必须等新一次起音”而不是“电平高于点击时的显示值”，需要一次真实回放/麦克风电平波动下的确认再决定是否调整语义。

## 六、与 `code-quality.md` 关键条对照

| 条款 | 评估 | 说明 |
|---|---|---|
| §0 时间充足、返工不是 | 基本通过 | 纯逻辑、主题色、harness、截图分工都在；剩 Q-1 的启动视觉差异与 Q-7 的文档残留是“没在写的时候顺手对齐”的小账，应现在清掉 |
| §1 名字说明意图 | 部分（Q-2） | `PeakHold`、`barLeft/barRight`、`rotaryArcSpan`、`mixerStripColourForSlot` 清楚；但 `ChannelStrip`/`MixerPanel` 的柱体字段仍叫 `peak*`，与 `hold*` 反义 |
| §2 注释写为什么且只写一次 | 基本通过 | `ComboPopup.h` 与 `SettingsOverlay.cpp:40-43` 解释了下拉框高度如何传到弹出字号/行高；`MeterPeak.h` 解释了 1.5 px/0.68/ε；Q-7 有一处设计文档的旧结论与 review 注释残留 |
| §3 高内聚、低耦合 | 通过 | 状态机/几何/配色纯函数在独立 header；`MixerPanel` 只读 store 与 engine，`ChannelStrip` 只收值并回传点击；待优化的是并行数组（§五观察） |
| §4 可扩展 | 部分（Q-3、Q-4） | `kPages[]`、`kColorItems`、`NumericSettings` 表驱动到位；行表只覆盖 3 页，且 `controlMaxWidth` 对 `toggle`/`comboWithHint` 不生效；数值行文案键重复 |
| §5 不留技术债 | 部分（Q-3、Q-7） | 没有 TODO/FIXME；但 `SettingsRow` 声明与实现不一致、文档旧结论与尾随空行应顺手清 |
| §6 可测试 | 部分（Q-5、Q-6） | `PeakHold`/`rotaryArcSpan`/`mixerStripColourForSlot` 都有生产函数断言；下拉框规则只测 helper，点击事件构造与坐标是 harness 的弱约定 |
| §7 颜色走主题 | 通过 | 新代码无字面量颜色；`theme::meterPeakColour()` 复用已有角色色；`mixerStripColourForSlot()` 统一校正；两主题 × 32 色断言覆盖 |
| §7.5 核心断言、界面用眼睛 | 基本通过（Q-1、Q-5） | 核心状态机/几何有单测，界面有 shot 脚本且截图已看；启动时提示色与弹出菜单观感仍靠人眼，可补断言/截图对比 |
| §9 重构不夹带行为 | 通过 | `9d8f4d0`、`830f7f3`、`bb34b77`、`be88a83` 是纯重命名/抽取；`312c653` 是独立 fix 并在标题中说明；但 `be88a83` 里仍可留意不要让行表迁移顺手改行为 |
| §13 一份数据一个来源 | 部分（Q-4、Q-7） | 32 色/行高/配色模式已收拢；数值行的 `labelKey`/`tooltipKey` 有第二份；问题记录里的下拉框数量是第二份事实 |

## 七、验证记录（2027-01-02 实测）

- `ctest --test-dir build --timeout 400 -j 4`：**68/68 通过**（app 26、integration 35、unit 5，总 20.76 s；最后一次代码提交 `312c653` 后构建，`8842d0d` 仅新增文档）。
- `uv run --project tools pytest -q`：**61 passed**（5.44 s）。
- 颜色字面量自检（`grep -rnE "Colour \(0x|Colours::(?!transparentBlack)" plugin/Source --include=*.cpp | grep -v Theme.cpp`）：无命中；改动源码 TODO/FIXME：无命中；工作树干净。
- `git diff --check a1a6a5d..HEAD`：**非空**，报 `docs/review/2027-01-02-mixer-meters-and-colours-review.md:120: new blank line at EOF.`（Q-7）。
- Q-1 行为探测（临时无头 harness 脚本，位于 `~/.codebuddy_agent_tmp/`，截图在 `build/shots/` 临时文件，均已删除）：

```
# 启动即打开（不切主题）
load plugin/Tests/assets/vrc7_song.nsf → menu invoke view.mixer → settings mixer → shot
# 先切换一次主题再打开
menu invoke theme.dark → menu invoke theme.light → 同一路径 → shot
```

  - 启动即打开：提示段落（x 585..1120, y 473..502）最暗像素 `(29, 29, 31)`，与栏目标题的最暗像素相同 = `primaryText`；
  - 先切主题：同区域最暗像素 `(116, 116, 122)` = `secondaryText`（`0xff74747a`）。
  - 说明：`MixerSettingsPage::lookAndFeelChanged()` 只在收到 LnF 变更时运行；启动路径没有触发它，确认 Q-1。
- 源码行数/数量核对：`SettingsOverlay.h` 中 `juce::ComboBox` 成员共 10 个（`401, 436, 441, 443, 473, 507, 513, 515, 527, 632`）；`plugin/Source/ui/SettingsOverlay.cpp` 2833 行、`SettingsOverlay.h` 739 行。
- 上一轮修复复核：见 §二；`MixerPanel.h` 的 `masterPeakL/masterPeakR`、`ChannelStrip.h:175-183` 的 `peakL/peakR/drawnPeakL/drawnPeakR` 为实际残留（Q-2）。

## 八、建议处理顺序

1. **小修批（可合一个 fix 提交或拆两个）**：Q-1 在 `MixerSettingsPage` 构造末尾调用 `lookAndFeelChanged()`；Q-7 清设计文档旧句、issue 计数与 review 尾随空行。完成后重跑无头截图（含“启动直接开 Mixer 页”）与 `git diff --check`。
2. **纯重命名 refactor**：Q-2 收尾 `ChannelStrip`/`MixerPanel` 的柱体字段命名，不改行为。
3. **设置行表收口 refactor**：Q-3、Q-4 让 `SettingsRow` 的宽度/高度契约真正由一处决定，并给数值行加 `numericSliderRow` 派生 `labelKey`/`tooltipKey`；保持控件 id/几何/文案逐项等价，重跑 `settings-shot.txt`、`mixer-meters-shot.txt`、`keyboard-colours-shot.txt`、`oscilloscope-shots.txt` 与截图对比。
4. **测试加固**：Q-5 给 `vgm_ui_test` 补 `ToyboxLookAndFeel`（或等价入口）的弹出选项断言并修注释；Q-6 修 `clickat` 的事件组件字段与硬编码坐标说明。
5. 每批完成后 `uv run --project tools toybox-build --test --no-deploy`（全量 `ctest`）；推送、合并 `master` 与重新发布 `dist/` 等用户明确指令，且优先在干净构建上复核。

## 九、修复记录

7 条全部处理，每批只做一件事并按规则拆提交；最终工作区干净，`uv run --project tools toybox-build --test --no-deploy` 全量 **ctest 68/68 通过**。

| 条目 | 提交 | 处理内容 |
|---|---|---|
| Q-3、Q-4 | `c7446db` | 新增 `settingsRowWidth()` 作为两种布局唯一的按 kind 默认宽度规则，两列布局的 combo/toggle/comboWithHint 都先读 `controlMaxWidth`，组合框高度统一用 `kSettingsComboHeight`；堆叠布局 `jassert (row.hint == nullptr)` 标明不支持逐行 hint；新增 `numericSliderRow()` 从 `NumericSettings` 派生 `labelKey`/`tooltipKey`，Keyboard/Mixer/Oscilloscope 的数值行全部改用它，Keyboard hold 的手动 `numericSetting` 查找删除，不再使用的 `sliderRow()` 一并删除；`SettingsRow` 文档不再重复列出宽度数字 |
| Q-1 | `7456f70` | `MixerSettingsPage` 构造末尾调用 `lookAndFeelChanged()`，并注明窗口 LnF 变更早于页面加入组件树；启动时（不切主题）提示最暗像素由 `(29,29,31)` 变为 `(116,116,122)`（= `secondaryText`） |
| Q-2 | `f41d902` | `ChannelStrip` 的 `peakL/peakR`、`drawnPeakL/drawnPeakR` 改为 `barL/barR`、`drawnBarL/drawnBarR`；`MixerPanel` 的 `masterPeakL/R` 改为 `masterBarL/R`；纯重命名，无行为变化 |
| Q-5 | `d5a1fb1` | `vgm_ui_test` 增加 `ToyboxLookAndFeel.cpp`、`UiFont.cpp`、`SettingsStore.cpp`、`NumericSettings.cpp`；`checkComboPopupHeight()` 直接断言 `getOptionsForComboBoxPopupMenu()` 返回的 `getStandardItemHeight()` 对 28/26/24 px 下拉框等于紧凑规则值，并修正注释里的设置页高度清单（30/32 保留为规则边界） |
| Q-6 | `82b5aed` | `commandClickAt()` 的 `MouseEvent` 改为 `target, target`（与 `commandWheel` 一致）；`mixer-meters.txt` 注明点击点 `(10, 100)` 落在 meter 列与 y 范围的依据 |
| Q-7 | `9cfeb68` | 设计文档第 349 行改为已由用户确认；issue 文档两处下拉框数量 `9` 改为 `10`；删除上一轮 review 文档末尾空行，`git diff --check a1a6a5d..HEAD` 恢复为空 |
| 本篇 | 本提交 | 回写 §九、提交号与验证结果 |

验证：

- 最终 `uv run --project tools toybox-build --test --no-deploy`：**ctest 68/68 通过**；`vgm_ui_test` 的 `checkComboPopupHeight()` 新断言（LookAndFeel 对 28/26/24 px 的 `getStandardItemHeight()`）通过。
- 截图回归（最终构建的 `build/plugin/vgm_app_test.exe`）：`settings-shot.txt`、`mixer-meters-shot.txt`、`keyboard-colours-shot.txt`、`oscilloscope-shots.txt` 均 `all checks passed`；查看 `settings-mixer-dark.png`、`settings-keyboard-dark.png`，控件位置与宽度和本次修复前一致、无裁切。
- Q-1 启动探测（最终构建、临时脚本已删）：不切主题直接打开 Settings → Mixer，提示段落最暗像素 `(116,116,122)`，与切主题后的次文字色一致。
- 自检：颜色字面量（除 `Theme.cpp`）无命中；改动源码 TODO/FIXME 无命中；`git diff --check a1a6a5d..HEAD` 无输出；工作区干净。
- `tools/` 未改，未重跑 `pytest`（审查时为 61 passed）；`dist/` 未重新发布（`--no-deploy`）。

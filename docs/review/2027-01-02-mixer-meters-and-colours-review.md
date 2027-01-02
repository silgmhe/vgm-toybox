# 混音台峰值保持线、32 色轨道配色与中心起始声像弧 feature 完整代码审查

> 分支：`feature/optimisation`（HEAD `02e2137`，相对 `a1a6a5d` 共 5 个提交、30 个文件、+3306/−82；其中实现/测试/文档 `6476b9a`、`40cd602`、`5552f17`、`02e2137`，另有设计文档 `68cf118`）
> 审查日期：2027-01-02
> 对照文档：`docs/desgin/2027-01-02-mixer-meters-and-colours.md`（D1–D13）、`docs/desgin/2027-01-02-mixer-meters-and-colours-prototype.html`、`.codebuddy/rules/code-quality.md`
> 本轮基线（实测）：工作区干净；`ctest --test-dir build --timeout 400 -j 4` **68/68 通过**（28.21 s）；`uv run --project tools pytest -q` **61 passed**；颜色字面量自检（除 `Theme.cpp` 外）无命中；新增源码无 TODO/FIXME；`git diff --check a1a6a5d..HEAD` 为空。
>
> 结论：**纯逻辑、主题色、设置数据层与 harness 查询的整体形状是对的**，核心算术都可单测、颜色都走 `theme::`、事件全部来自 store/引擎而不是第二份状态。发现 **1 个 P2 功能缺陷**（点击电平表"重置归零"在一个 tick 后被旧柱体电平重新当作新峰值，横线立刻回来，与 D4/用户决定/README 的"直接归零、直到下一次新峰值"相悖；现有 harness 断言恰好把这个行为漏过去了）。另有 **8 个 P3**，集中在：设置页表驱动与手写两套写法并存、`setUpNumericSlider` 只抽了一半、色彩公式在测试里被复制、过时注释、语言切换后提示段落不重算高度、命名遮蔽、harness 查询语义不一致和每 tick 重算颜色。

## 一、审查范围与方法

1. 逐文件读 `git diff a1a6a5d..02e2137`：`MeterPeak.h`、`RotaryArc.h`、`Theme.{h,cpp}`、`ToyboxLookAndFeel.{h,cpp}`、`ChannelStrip.{h,cpp}`、`MixerPanel.{h,cpp}`、`ContentSlot.{h,cpp}`、`SettingsOverlay.{h,cpp}`、`SettingsDefaults.h`、`NumericSettings.cpp`、`SettingsStore.{h,cpp}`、i18n（en / zh-Hans）、`AppHarnessTest.cpp`、`UiButtonTest.cpp`、`PlaybackCoreTest.cpp`、`mixer-meters.txt` / `mixer-meters-shot.txt`、`CMakeLists.txt`、设计与 README。
2. 对照设计文档 D1–D13、§4–§9 的不变量与验收标准；对照 `code-quality.md` 全文（重点 §1 命名、§2 注释、§3/§4 架构、§5 技术债、§6 可测试、§7 颜色、§7.5 测试分工、§9 重构不夹带、§12 常量、§13 单一来源）。
3. 实跑：全量 `ctest`（68/68）与 `pytest`（61 passed）；颜色/TODO/whitespace 自检（见上）。
4. 行为探测：用 `build/plugin/vgm_app_test.exe` 跑一个临时脚本（点击电平表后多 tick 观察 `mixerHold`/`mixerLine`），证实 R-1（输出见 §五）。
5. 关联审查（用户特别要求）：`SettingsOverlay.{h,cpp}` 全部设置页、`SettingsStore` 注释与配色/数值偏好访问器、`ContentSlot` harness 查询约定、`AppHarnessTest` 的 `assert engine ...` 与 `clickat`、`MeterScale` / `ChannelColors` 的复用边界。
6. 界面：本轮查看了 `build/shots/settings-mixer-dark.png`（Mixer 设置页）、`mixer-meters-dark-lines.png`、`mixer-meters-light-track.png`；其余 `mixer-meters-*.png` 为交付阶段已查看的截图。未启动 GUI。
7. 未做：干净 build 目录重编（本轮不改代码）；重新发布 `dist/`。

## 二、值得保留的做法

1. **纯逻辑与绘制分离、且测试调用的是生产函数**：`ui/MeterPeak.h` 的 `PeakHold` / `advancePeakHold` / `peakLineShown` / `isOverZeroDb` 与 `ui/RotaryArc.h` 的 `rotaryArcSpan` 都是 header-only 可传参函数；"线是否显示"由 `peakLineShown()` 单点回答，绘制（`ChannelStrip::drawMeter`）与 harness（`MixerPanel::peakLineShownFor`）共用同一个答案。
2. **时间用真实毫秒，状态按 tick 推进**：`MixerPanel` 用 `juce::Time::getMillisecondCounterHiRes()` 的 `elapsedMs` 推进 `PeakHold`，与 10–60 Hz 的 `keyboard.refreshHz` 无关；`checkPeakHold()` 断言了"新峰、保持、跨界扣时、步长无关（1×200 ms vs 10×20 ms）、不压到柱下、归零、警示阈值"，`checkRotaryArc()` 断言居中无弧/左右延伸/端点/关闭属性。设计 §4.1 的行为顺序逐条有断言。
3. **状态所有权清晰**：`PeakHold` 在 `MixerPanel`；`ChannelStrip` 不认识设置与引擎，只收 `MeterLevels` 结构体（四值分组避免参数错序）并回传点击；`refreshValues()` 每 tick 从 `SettingsStore` 读三项设置，与键盘每帧读配色同模式，改设置立即生效；暂停/停止/换歌/重建条带都归零（换歌在 `rebuildStrips()` 与 `meterLeft/Right.assign` 同处）。
4. **主题约束**：`theme::meterPeakColour()` 复用 `primaryText`/`meterHigh`/`track`/`readableColor`，不新增 Palette 字段；`stripColour` 只做一次 `readableColor(raw, track(), kGraphicContrastFloor)`；`checkMixerContrast()` 覆盖两主题 × 32 色，且验证"已达标颜色不改动"；新代码无字面量颜色。
5. **设置数据层沿用既有单一来源**：`SettingsDefaults.h::mixer` 提供边界/步长/默认；`NumericSettings` 两行带 `" ms"` / `" dB/s"` 后缀；`mixer.colorMode` 复用 `kColorModeNames` / `modeFromSpelling()`（`PlaybackCoreTest` 断言默认、三设置独立、round-trip、非法值回退 `settings::color::defaultMode`、越界 clamp、`resetToDefaults`）；9 个文案键双语言对称且被键完整性测试覆盖；`kPages[]` 新增一行即完成侧边栏/页面栈/语言同步注册。
6. **默认行为与既有控件隔离**：`rotaryArcFromCentreProperty` 是 opt-in 组件属性，只给 `panKnob` 设置，`SyncGroup::offsetKnob` 与其它旋钮不受影响；Master 不调用 `setStripColour()`，保持 accent；`setStripColour()` 同色 no-op，`lookAndFeelChanged()` 重新应用已存颜色；`ChannelStrip` 组件 id（`mixer.track.N`、`mixer.pan.N`、`mixer.gain.N`、`mixer.master.*`）规则统一。
7. **harness 与截图分工**：`engine mixerSlot/mixerHold/mixerLine` 读面板自己解析出的值而不是在测试里重算；`clickat <id> <x> <y>` 走真实 `mouseDown`；`mixer-meters-shot.txt` 已登记进 `_toybox_shot_scripts`（ctest 不再把截图脚本当断言测试跑）；核心断言在 `vgm_ui_test` / `vgm_core_test`。
8. **提交与文档**：`docs → logic → UI/settings → tests → docs/README` 顺序清楚；设计文档含 D1–D13、里程碑表与长期覆盖目标，并在实现后回写了提交号与验证数字。

## 三、问题清单

| # | 级别 | 位置 | 问题 | 建议 |
|---|---|---|---|---|
| **R-1** | **P2 功能缺陷** | `MixerPanel.cpp:219-231`（点击重置）、`110-115`（Master 同路径）、`438-442` / `484-488`（`advancePeakHold`）；测试 `mixer-meters.txt:121-123` | **点击电平表"归零"后，下一个 tick 保持线立刻回来。** 重置把 `holdLeft/holdRight` 设为 `{}` 后立刻调用 `refreshValues()`；`refreshValues()` 里 `advancePeakHold({}, meterLeft[i], …)` 把**仍在衰减的旧柱体电平** `meterLeft[i]` 当作"新峰值"：`heldLinear = meterLeft[i]` 且 `holdRemainingMs = holdMs`。当前 tick 因 `held == bar` 线暂不显示（所以立即断言 `mixerLine == 0` 会过），但下一 tick 柱体按 `decayPeak` 衰减后 `held > bar`，`peakLineShown()` 变真，横线以点击时的柱高重新出现并再保持 1 s。实测：`clickat` 后 `mixerLine.2 == 0`，一次 `tick` 后 `mixerHold.2 = 0.0867`、`mixerLine.2 == 1`，再 tick 仍为 `1`（探测命令见 §五）。这与设计 D4/§0/§4.3"保持值立即清 0…重置后横线随即消失，直到下一次新峰值"、用户明确要求"重置方式我建议直接重置为 0 即可"以及 README "clicking a meter … clear it to zero" 都矛盾；Master 同样受影响。现有 `mixer-meters.txt:123` 只断言 `mixerHold.2 != 0.1290`（`!=` 某个旧观测值），且注释与设计 §9.2 把行为写成"落到当前柱"——这处口径冲突在实现里被按"当前柱"落了下来 | 需要让"重置"与"新峰值"在状态机里可区分：例如给 `PeakHold` 增加 `cleared`/`armed` 这类标记，重置后 `held = 0` 且**不**把未回升的旧柱体当新峰值（柱体不再上升时保持 0、线不画；柱体出现新的上冲/更高峰值后才重新武装）；或由 `MixerPanel` 保存重置时刻的柱体基线，只在柱体超过基线时再调用 `advancePeakHold`。同时修掉 `refreshValues()` 末尾"重置后立刻 re-seed"的路径（Master 同改）。测试改为断言语义而非观测值：点击后 `mixerHold.* == 0`，再 `tick` 数次（静音衰减期间）`mixerLine.*` 一直为 0；有新的更高信号时才变 1。若产品最终想保留"回落到当前柱"，则必须改 D4/§0/§4.3、README、设置页 hint 与测试注释，并明确这不是"归零" |
| R-2 | P3 架构/可维护性（用户指出） | `SettingsOverlay.cpp:1496-1612`（Mixer 页）、`1233-1492`（Keyboard 页）、`1643-1670` + `SettingsOverlay.h:466-486`（Oscilloscope 的 `Row` 表） | **设置页存在两套并存的写法，表驱动只落地了一页。** Oscilloscope 用 `Row`/`RowKind` 表驱动 `resized()` 与 `refreshLanguage()`，但 `Row` 是 `OscilloscopeSettingsPage` 的私有嵌套类型、只覆盖布局与重选文案（`refresh()` 仍逐行手写 11 个 `setValue/setToggleState`，构造里的信号接线也仍是手写）；新加的 `MixerSettingsPage` 反而照抄了 `KeyboardSettingsPage` 的过程式布局（caption 18 + gap 4 + 行 32 + 行间 12 重复出现三轮），于是同一个文件里"加一行设置"在 Oscilloscope 是改表、在 Mixer/Keyboard/Fm/Nes/Vgm/Export 是改构造函数 + `resized()` + `refresh()` + `refreshLanguage()` 四张清单。关联的 `SettingsStore.cpp:436-466` 也把 `scope/keyboard/mixer` 三个配色键的 getter/setter 复制了三遍 | 把 `Row`/`RowKind` 提升为页面共享的行描述（如 `SettingsRow` + 一个共享的 `setUpRows/resizeRows/relabelRows` 助手，移到 `SettingsOverlay.h` 或新的 `SettingsPageRows.h`），先把版式相同的 **Mixer 与 Keyboard** 迁到同一张表（几何、控件 id、文案逐项等价，由 `mixer-meters.txt` 和截图回归），再按页面逐个迁移 Fm/Nes/Vgm/Export；Appearance/General/Language/Audio 这类几何各异的页面保留手写。`SettingsStore` 内可抽 `colorModeForKey(const char* key)` / `setColorModeForKey(const char*, ColorMode)` 私有助手，让第四个视图不再复制一对访问器 |
| R-3 | P3 重复/第二来源 | `SettingsOverlay.cpp:1188-1230`（`setUpNumericSlider`）、`1326-1364`（Keyboard 的 `refreshHz`）、`1944-1965`（Fm 的 `setUpSlider`）、`719-760` / `926-1020`（Nes / Export） | **数值滑块助手只抽了一半，且调用点重复了设置表里的边界与后缀。** `setUpNumericSlider` 现在被 Mixer 与 Oscilloscope 共用，但 Keyboard 的 `refreshSlider` 仍完整手写同一套范围/suffix/`textFromValueFunction`/`valueFromTextFunction`；Fm 的 `setUpSlider` 是第三种实现（用 `setTextValueSuffix` 而不是 `textFromValueFunction`，且带成员函数指针 setter）；Nes / Export / Midi 各自第四种写法。另一方面，Mixer 与 Oscilloscope 每个调用点都把 `min/max/suffix` 再写一遍作为 fallback（如 `" ms"`、`" dB/s"` 既在 `NumericSettings.cpp:81-88`，又在 `SettingsOverlay.cpp:1514-1535`），构成同一事实的两个来源 | 让 `setUpNumericSlider` 只接受 `(owner, slider, componentId, settingKey, setter)`：`numericSetting(key)` 缺失时 `jassert` 并在调用前由测试保证表项完整（`PlaybackCoreTest` 已经逐项检查），去掉三个 fallback 参数与重复文字；键盘 `refreshSlider`/`holdSlider`、Nes、Export、Midi 均可接入（Fm 的 `fm.note` 例外，保留自定义音名解析，但可复用同一 helper 的通用部分）。顺手把 helper 文档改成"唯一的 numeric slider 构建处"，避免下一个人再复制第五份 |
| R-4 | P3 可测试性/单一来源 | `MixerPanel.cpp:446-456`、`UiButtonTest.cpp:1015-1058`（`checkMixerContrast`）、设计 §5.1/§5.4 | **轨道配色的生产公式与测试各写一份。** 生产侧在 `refreshValues()` 内联计算 `channelColorSlot(...)` → `slot < 0 ? secondaryText : channelColor(slot)` → `readableColor(raw, track(), kGraphicContrastFloor)`；`checkMixerContrast` 没有调用任何生产函数，而是照抄了 `theme::readableColor(theme::channelColor(i), track, floor)` 再断言。若以后生产侧换底面（`track()` → 条背景）、改 alpha 或换回退色，单测仍会绿，而实际条带的对比度可能掉到 3:1 以下。设计 §5.1 甚至画了 `stripColourFor(mode, track, trackIndex)` 伪代码，但代码里没有这个函数 | 抽出纯函数（放 `ui/ChannelStrip.cpp` 附近或 `playback/ChannelColors` / `Theme` 的合适位置；输入 `ColorMode`、`ChannelFamily`、`chipIndex`、`trackIndex`，返回 `juce::Colour`），`MixerPanel` 与 `checkMixerContrast` 都调用它；测试遍历全部模式/槽位/两主题并断言实际返回值满足 floor，同时覆盖 `slot < 0` 回退分支。让"生产路径"成为被断言的对象 |
| R-5 | P3 注释/文档过时 | `SettingsStore.cpp:1235`；`SettingsStore.h:273-277`、`470-473`；`SettingsOverlay.cpp:1115`；设计文档 `:8`、`:66`、`:128`、`:138`、`:319`；`README.md:177`、`README.zh-CN.md:141` | 加入了第三个配色设置后，多处"共享说明"没更新：`kColorModeNames` 注释写"Shared by the oscilloscope (`scope.colorMode`) and the keyboard (`keyboard.colorMode`)"；`getKeyboardColorMode` 文档只写"Independent of `scope.colorMode`"；`kColorItems` 注释写"shared by the Keyboard and Oscilloscope pages"；`storeNumericPreference` 注释写"Shared by the oscilloscope sliders and the keyboard refresh rate"（现在还有 Mixer/Fm）。设计文档里：状态行仍写"真实窗口人工验收待用户"；§4.4/§5.4/§12 引用了从未存在的 `setMeterLevels`，§5.4 说 `setStripColour()` 自己 `repaint()`（实际靠 `Slider::setColour` → `colourChanged()`），§5.1/M2 写的 `stripColourFor` 在代码里不存在；D4/§0/§4.3 的"重置后横线随即消失，直到下一次新峰值"与 §9.2 的"落到当前柱"互相矛盾（见 R-1）。README 的"clear it to zero"也受 R-1 影响 | 随 R-1 一起统一设计与 README 的重置口径；把上述四处"shared by A and B"类注释改为"各视图的 `*.colorMode` 共用（scope / keyboard / mixer）"等与实际一致的表述；删掉/替换设计文档里对 `setMeterLevels`、`stripColourFor` 与 `repaint()` 的过时描述，状态行补上"已由用户确认"。§13 的教训正是：注释里的名单是第二份事实，迟早漏掉第三项 |
| R-6 | P3 界面/一致性 | `SettingsOverlay.cpp:1598-1612`（`MixerSettingsPage::refreshLanguage`）对比 `1927-1930`（`OscilloscopeSettingsPage::refreshLanguage`） | Mixer 设置页的说明是 `WrappedLabel`，高度在 `resized()` 里用 `wrappedHeight(hint.getText(), …)` 按当前语言实测；但 `refreshLanguage()` 只 `setText` + `refresh()` + `repaint()`，没有像 Oscilloscope 页那样在 `getWidth() > 0` 时重新 `resized()`。`ViewStack` 对隐藏页面保留旧 bounds，`Component::setBounds()` 在尺寸未变时不会再次触发 `resized()`，因此切换到更长译文（或自定义语言包）后从 Language 页回来，提示段落可能沿用旧高度而被裁掉（反过来则是多出空白）。现有 `mixer-meters-shot.txt` 只拍了英文默认页，没有覆盖语言切换 | 在 `MixerSettingsPage::refreshLanguage()` 末尾、`repaint()` 之前加 `if (getWidth() > 0) { resized(); }`（与 Oscilloscope 页同形，并注明"wrapped hint heights depend on their translated text"）；可以在 `mixer-meters.txt` 或语言脚本里加一个"切到中文再回到 Mixer 页，hint 可见且底部不超界"的检查（若 harness 能读到 bounds） |
| R-7 | P3 命名/可读性 | `ChannelStrip.h:58-67`（`MeterLevels`）、`ChannelStrip.cpp:282-321`（参数 `meter`）、`MixerPanel.cpp:458`、`490` | ㈠ `MeterLevels` 把**柱体电平**叫 `peakLeft/peakRight`，把**峰值保持值**叫 `holdLeft/holdRight`；而本 feature 的术语里 "peak" 正是被保持的最高峰值（`PeakHold`、`PeakHold::heldLinear`、`peakLineShown`），读结构体时两个词的含义与实际相反。㈡ `ChannelStrip::setValues(…, const MeterLevels& meter, …)` 的形参名 `meter` 遮蔽了命名空间 `toybox::ui::meter`，而函数体下方正用 `meter::isOverZeroDb(...)`（`:319-320`）；它能编译只是因为限定名前的查找忽略变量，对读者/工具都是陷阱。`MixerPanel::refreshValues()` 里局部变量 `ChannelStrip::MeterLevels meter;`（`:458`）与同函数上方的 `meter::advancePeakHold` 也有同样的重名观感 | `MeterLevels` 字段改为 `barLeft/barRight/holdLeft/holdRight`（与 `drawMeter` 的 `bar` 称呼一致），调用点同步；`setValues` 形参改 `levels`，`MixerPanel` 的局部改为 `levels`/`masterLevels`。纯重命名，无行为变化 |
| R-8 | P3 harness 语义/断言 | `ContentSlot.cpp:1912-1930`；`ContentSlot.h:130-139`；`mixer-meters.txt:121-123`；`AppHarnessTest.cpp:1287-1297` | ㈠ 同属"harness 查询混音器状态"，`mixerColourSlotForTrack()` 在非 Mixer 视图返回 `-2` 哨兵（并有脚本断言），`mixerPeakHold()` / `mixerPeakLineShown()` 却不看当前视图：离开 Mixer 页后仍返回隐藏面板的最后状态，且"非当前视图 / 无此轨道 / 无保持值"都返回 `0`/`false`，无法区分；与 `keyboardWindow()` 的哨兵约定不一致。㈡ `mixer-meters.txt:123` 的 `assert engine mixerHold.2 != 0.1290` 是对一个旧观测值的负断言（规则 §12：断言不能只写观测到的现状），既没有固定"重置后应为 0"也没有覆盖后面的 tick，正是它让 R-1 漏过。㈢ `assert engine mixerSlot.<arg>` 用 `arg.getIntValue()`（`AppHarnessTest.cpp:1290-1293`），`mixerSlot.master` 会静默解析成轨道 0，而 `mixerHold`/`mixerLine` 认识 `master` | 三处查询与 `keyboardColourSlotForTrack`/`keyboardWindow` 对齐（至少文档写明哪些有视图哨兵；最好在非 Mixer 视图统一返回"不可用"哨兵/值），或在 `ContentSlot.h` 注释里明确差异理由；`mixer-meters.txt` 改为按 R-1 的语义断言（`== 0` 且多 tick 保持 0）；`AppHarnessTest` 对 `mixerSlot` 的非数字参数（或 `master`）明确拒绝/返回 `-2`，并在帮助文本里写清合法下标 |
| R-9 | P3 性能/一致性（低优先） | `MixerPanel.cpp:446-456` | **每 tick 对每条轨道重算一次颜色与可读性校正。** `refreshValues()` 在 10–60 Hz 的每个 tick 对每轨调用 `channelColorSlot()` + `theme::readableColor()`；对低于 3:1 的颜色，`readableColor()` 要做最多 24 次二分，每次 `contrastRatio()` 含 6 次 gamma `pow`。`ChannelStrip::setStripColour()` 已经用同色 no-op 挡住了重绘，但计算本身仍在空闲时反复发生。键盘视图目前也是每帧解析，因此这不是回归，只是新代码复制了同一成本模型 | 可选：在 `MixerPanel` 缓存每轨的 `(colorMode, theme 指针/Id, slot, trackColour)`，仅当配色模式、主题或轨道列表变化时重算；至少可在 `!playing` 且无变化时跳过。若决定不做，建议在 `refreshValues()` 注释里说明这是与键盘一致的取舍，避免下一个人误以为是疏忽 |

## 四、与 `code-quality.md` 关键条对照

| 条款 | 评估 | 说明 |
|---|---|---|
| §0 时间是充足的 | 通过 | 独立原型 + 设计 D1–D13 + 两种主题/四种配色截图 + 单测/脚本三层验证；但 R-1 是"设计与测试口径不一致被放过"，属于欠账，需当场还 |
| §1 名字说明意图 | 基本通过（R-7） | `PeakHold`/`heldLinear`/`holdRemainingMs`/`rotaryArcSpan`/`MeterLevels` 名字清楚；`peak`/`hold` 在结构体里反义命名、形参 `meter` 遮蔽命名空间 |
| §2 注释写为什么且只写一次 | 基本通过（R-5） | "为什么 1.5 px / 0.68"、"时间按真实毫秒"、"线不跟随通道色"都有理由注释；四处 shared-by 名单与设计/README 的几条描述过时 |
| §3 高内聚、低耦合 | 通过 | 状态机/几何在独立 header；`MixerPanel` 读设置与引擎，`ChannelStrip` 只收值并回传点击；UI 无芯片名（只经 `chips::familyOf` 与共享 `channelColorSlot`） |
| §4 可扩展 | 部分（R-2、R-3） | `kPages[]`/`kColorItems`/`NumericSettings` 表驱动到位；但设置页的"行"只有 Oscilloscope 一份私有表，Mixer 新页走了手写路线；数值滑块助手仅覆盖 2/7 个页面 |
| §5 不留技术债 | 部分（R-3、R-5） | 没有留 TODO；但半提取的 `setUpNumericSlider` 与过时注释是当场该清的小债，且 `Keyboard` 的重复段正是未来漏改点 |
| §6 可测试 | 部分（R-4、R-8） | 状态机、几何、线可见性都有生产函数断言；轨道配色公式只在测试里被重新拼出来，面板层重置路径只有 harness 且断言过弱 |
| §7 颜色走主题 | 通过 | 新颜色全部来自 `theme::`，无新 Palette 字段；`meterPeakColour` 单点；颜色字面量自检为空；两主题 × 32 色对比度有断言 |
| §7.5 核心断言、界面用眼睛 | 基本通过 | 核心有 `checkPeakHold`/`checkRotaryArc`/`checkMixerContrast`；界面有 `mixer-meters-shot.txt` 并已登记为 shot 脚本、截图已查看；但 R-1 的交互状态在截图上不可见、脚本断言未盯住 |
| §9 重构不夹带行为 | 通过 | 文档/实现/测试分提交；`40cd602` 内把示波器 `setUpSlider` 改为共享 `setUpNumericSlider` 是等价抽取（标题为 feat 且同一 feature 内，可在提交说明中点出） |
| §10 跨型号验证 | 通过（复用映射） | 没有新增位域/掩码；`mixer-meters.txt` 在 2A03 + VRC7 两种芯片上验证 `family/chip/single/track` 四种槽位，单测覆盖 32 色 |
| §12 常量从范围推 | 通过 | `PeakHold` 无固定缓冲；步长/边界全部来自 `SettingsDefaults.h::mixer`；线宽/透明度/ε 都在 `MeterPeak.h` 具名并由测试锁定；仅 R-8 的 `!= 0.1290` 是观测值断言 |
| §13 一份数据一个来源 | 部分（R-1、R-3、R-4、R-5） | `mixer.colorMode` 键/默认/选项表单源；但 `setUpNumericSlider` 的 fallback 与表重复、配色公式测试与生产两份、注释里的 shared-by 名单是第二份事实 |

## 五、验证记录（2027-01-02 实测）

- `ctest --test-dir build --timeout 400 -j 4`：**68/68 通过**（app 26、integration 35、unit 5，总 28.21 s）。
- `uv run --project tools pytest -q`：**61 passed**（6.80 s）。
- 颜色字面量自检（`plugin/Source/**/*.cpp`，排除 `Theme.cpp`）：无命中；`git diff --check a1a6a5d..HEAD`：无输出；新增/修改源码 `TODO/FIXME` 扫描：无命中；审查开始时工作区干净。
- R-1 复现（临时 harness 脚本，位于 `~/.codebuddy_agent_tmp/`，未入库）：

```
load plugin/Tests/assets/vrc7_song.nsf
menu invoke view.mixer
engine play
host 0.2 playing
tick
click mixer.track.2.mute
host 0.3 playing
tick
assert engine mixerLine.2 == 1        # OK
clickat mixer.track.2 10 100
assert engine mixerLine.2 == 0        # OK（同一 tick 内 held==bar）
tick
assert engine mixerHold.2 == 0        # FAIL: was 0.0867
assert engine mixerLine.2 == 0        # FAIL: was 1
tick
assert engine mixerLine.2 == 0        # FAIL: was 1
```

- 截图查看：`build/shots/settings-mixer-dark.png`（Mixer 页三行与提示完整、无裁切）、`mixer-meters-dark-lines.png`（静音轨与 Master 的峰值线可见）、`mixer-meters-light-track.png`（浅色推子填充、左/中/右声相弧正确）。

## 六、建议修复顺序

1. **功能修复（R-1，P2）**：改重置语义（`PeakHold`/`MixerPanel`，Master 同步），更新 `mixer-meters.txt` 断言与设计 D4/§9.2/§0/§4.3、README、设置页 hint 口径；单独提交 `fix(mixer)`。修复前先用临时脚本让新断言红一次，再改实现转绿（规则 §13.4）。
2. **小修批（R-5、R-6、R-7、R-8）**：过时注释与设计/README 同步；Mixer 页 `refreshLanguage()` 补 `resized()`；`MeterLevels`/形参重命名（纯重命名，不改行为）；harness 哨兵与断言加固（`mixerHold == 0` 多 tick、`mixerSlot.master` 处理）。可拆为 `docs(...)`、`fix(settings,mixer)`、`refactor(mixer)`、`test(harness)` 数个提交。
3. **结构批（R-4、R-3、R-2）**：按规则 §9 单独 `refactor`，不夹带行为变更——先 R-4 抽 `mixerStripColour()` 纯函数并让测试改调生产函数；再 R-3 收拢数值滑块到唯一 helper 并去掉 fallback 重复；最后 R-2 把 `Row` 提升为共享页面行表、先迁 Mixer + Keyboard 并保持控件 id/几何/文案逐项等价，再由 `mixer-meters.txt`、`oscilloscope-settings.txt` 与截图回归确认。`SettingsStore` 的三份配色键可作 R-2 的随行项或单独提交。
4. **可选 R-9**：按需加颜色缓存，或在 `refreshValues()` 注释说明与键盘一致的取舍。
5. 每批完成后 `uv run --project tools toybox-build --test --no-deploy`（增量构建 + 全量 `ctest`）并在改动 `tools/` 时跑 `pytest`，随后在本篇 §七 回写提交号、改动与验证数字。推送、合并 `master` 与重新发布 `dist/` 仍等用户明确指令。

## 七、修复记录（2027-01-02）

9 条全部处理（R-9 按建议记录取舍、未加缓存）；每批后经 `uv run --project tools toybox-build --test --no-deploy` 全量验证，最终 **ctest 68/68 通过**。

| 条目 | 提交 | 处理内容 |
|---|---|---|
| 本篇 | 本提交 | 新增 `docs/review/2027-01-02-mixer-meters-and-colours-review.md` |
| R-7 | `9d8f4d0` | `ChannelStrip::MeterLevels` 字段改为 `barLeft/barRight` + `holdLeft/holdRight`（注释说明 peak 指保持峰值）；`setValues` 形参改 `levels`，`MixerPanel` 局部改 `levels`/`masterLevels`，不再遮蔽 `meter::` 命名空间 |
| R-1 | `cb3b1aa` | `PeakHold` 增加 `lastBarLevel` 与 `cleared`，新增 `clearPeakHold(bar)`；点击轨道/Master 电平表进入等待态：衰减或不变的柱体不重新武装，只有柱体回升超过重置时刻电平才产生新峰值。`checkPeakHold` 增加清除态断言；`mixer-meters.txt` 改为点击后 `mixerHold == 0` 且 `mixerLine == 0` 并跨多个 tick，再取消静音验证新峰值恢复横线与保持；设计 §0/D2/D4/§4.1/§4.3/§9.1/§9.2 同步 |
| R-6 | `5ebd50e` | `MixerSettingsPage::refreshLanguage()` 在 `getWidth() > 0` 时调用 `resized()`，按新语言重新测量 `WrappedLabel` 提示高度（与 Oscilloscope 页同形） |
| R-8 | `bb34b77` | `ContentSlot::mixerPeakHold()`/`mixerPeakLineShown()` 在非 Mixer 视图返回 `0`/`false`（与 `mixerColourSlotForTrack()` 的 `-2` 哨兵一致，头文件写明）；`mixer-meters.txt` 增加离开 Mixer 视图的哨兵断言；`AppHarnessTest` 拒绝非数字的 `mixerSlot.*` 及既非下标也非 `master` 的 `mixerHold/Line.*` |
| R-4 | `830f7f3` | 新增 `ui/MixerStripColour.h` 的 `mixerStripColourForSlot(int)`（槽位 → 32 色 / `-1` 回退 `secondaryText` → 对 `track()` 的 `readableColor`）；`MixerPanel` 与 `checkMixerContrast` 共用，单测改为调用生产函数并覆盖 `-1` 回退 |
| R-2、R-3 | `be88a83` | `Row/RowKind` 提升为共享 `SettingsRow/SettingsRowKind`，新增 `comboRow/sliderRow/labelledToggleRow/inlineToggleRow/comboWithHintRow` 工厂与 `setUpSettingsRows`/`relabelSettingsRows`/`layoutStackedSettingsRows`/`layoutTwoColumnSettingsRows`；Oscilloscope、Keyboard、Mixer 共用行表，Mixer/Keyboard 的 `resized()`/`refreshLanguage()` 由表驱动；`setUpNumericSlider` 只接受组件 id、numeric key 与 store setter，范围/后缀只取自 `NumericSettings`（去掉 fallback 副本），Keyboard 的 hold/refresh 与 Fm 的三个滑块并入；`SettingsStore` 三个配色 getter/setter 收进私有 `get/setColorModePreference(key, …)`；相关 shared-by 注释同步 |
| R-5 | 本提交 | 设计文档状态、§4.1/§4.4/§5.1/§5.3/§5.4/§8/§10/§12 与实现同步（`MeterLevels`、`mixerStripColourForSlot`、共享行表/滑块助手、修复提交）；`README.md`/`README.zh-CN.md` 补充"归零后保持隐藏直到新峰值"；M2 不再引用不存在的 `stripColourFor` |
| R-9 | 本提交 | 未加颜色缓存；在 `MixerPanel::refreshValues()` 的颜色解析处注释说明与键盘一致的每 tick 解析取舍（`setStripColour` 同色 no-op，`readableColor` 仅在低于下限时搜索） |

验证：

- `uv run --project tools toybox-build --test --no-deploy`：R-1 修复后 **68/68 通过**（`vgm_ui_test` 的 `checkPeakHold` 新断言、`app.mixer-meters` 的跨 tick/新峰值/视图哨兵断言全过）；完成 R-2/R-3/R-4 结构改动后再次全量构建并 **68/68 通过**。
- 截图回归（用当次构建的 `build/plugin/vgm_app_test.exe`）：重跑 `settings-shot.txt`、`mixer-meters-shot.txt`、`oscilloscope-shots.txt`、`keyboard-colours-shot.txt` 均 `all checks passed`；查看 `settings-mixer-dark.png`、`settings-keyboard-dark.png`、`settings-oscilloscope.png`，三页的行位置、控件宽度与重构前一致，无裁切；`mixer-meters-dark-lines.png` 中静音轨与 Master 的峰值线正常。
- `tools/` 未改，未重跑 `pytest`；最终提交前重新执行颜色字面量自检、`git diff --check` 与工作树检查。


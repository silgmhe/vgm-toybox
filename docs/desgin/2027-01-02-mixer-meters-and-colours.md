# 混音台峰值保持线、32 色轨道配色与中心起始声像弧：设计

> 日期：2027-01-02
> 分支：`feature/optimisation`（HEAD `a1a6a5d`；与 `master` 同点）
> 原型：`docs/desgin/2027-01-02-mixer-meters-and-colours-prototype.html`
> 关联：`docs/desgin/2027-01-01-oscilloscope-panel.md` §4.6（32 色与槽位映射）、`docs/desgin/2027-01-02-keyboard-colours.md`、`docs/desgin/ui-button-design.md`、`docs/desgin/settings-and-theme-design.md`、`.codebuddy/rules/code-quality.md`
> 调研参考：FL Studio 官方手册《电平、混音和削波》《Fruity dB Meter》；Image-Line 论坛 *Adjustable Peak Hold / Decay time for Mixer meters*（该帖明确把混音台电平表上的短横线称为 peak indicators："the small horizontal lines that mark the highest volume levels"，并说明它们目前以固定速度下落）
> 状态：**已实现**（M0–M5 完成：代码提交 `6476b9a`/`40cd602`/`5552f17`，全量 `ctest` **68/68**，`dist/` 已发布；真实窗口验收已由用户确认；审查后修复见 §12 与 `docs/review/2027-01-02-mixer-meters-and-colours-review.md`）
> 本轮基线：`feature/optimisation` `a1a6a5d` 本地 `ctest` **67/67**；`vgm_keyboard_test` 全过；`uv run --project tools pytest` 61 passed。

## 0. 结论先行

1. **电平表峰值保持线（peak hold）**：每根左右声道柱上方各有一条 **1.5 px** 短横线（`peakLineThickness = 1.5f`，`peakLineAlpha = 0.68f`，略透明，避免在柱顶过于抢眼），记录该声道自上次重置以来到达过的最高电平。新峰值到达立刻上移；保持 `mixer.peakHoldMs` 后，以 `mixer.peakFallDbPerSec` 的速率在 dB 域匀速回落；线只画在柱顶之上，低于/等于柱顶时隐藏。时间用真实经过毫秒计算，不按刷新 tick 计数（`keyboard.refreshHz` 是 10–60 Hz 可调）。
2. **超过 0 dB 的警示色——建议做，且不新增颜色、不新增开关**：正常峰值线用 `theme::primaryText()`；保持峰值线性电平 > 1.0（高于 0 dBFS）时改用 `theme::readableColor(theme::meterHigh(), theme::track(), 3.0)`（复用现有"0 dB 及以上"的红色，浅色主题原红色只有 2.6:1，经既有可读性函数压深到 ≥ 3:1；深色 3.06:1 已达标）。阈值固定 0 dBFS，与刻度 `0`、削波定义一致；峰值回落到 0 dB 以下后自动恢复普通颜色。若想先不做，只需去掉这一个分支与对应断言。
3. **重置直接归零**：`停播 / 换歌 / 点击某通道的电平表` 时，该通道的左右保持峰值立即设为 0（不做回坠动画，柱体保留既有衰减规则）；重置后横线随即消失，并且**衰减中的旧柱体不会把线重新顶出来**——只有柱体回升超过重置时刻的电平（新的峰值/瞬态）才重新开始累积。
4. **混音台 32 色配色**：新增独立设置 `mixer.colorMode`，四种模式（`family`/`chip`/`single`/`track`）完全复用 `playback::channelColorSlot()` 与 `theme::channelColor()`，默认同为 `settings::color::defaultMode = track`；设置页新增 **Mixer / 混音器** 子面板（放在 Oscilloscope 之后），包含配色下拉、峰值保持时间与回落速度三项。着色范围为**轨道条的声相弧线、推子填充**；电平柱（槽底与绿/黄/红电平梯度填充）、峰值线、M/S、旋钮面、推子帽、选择器、名称均不跟通道色。**Master 条保持 `theme::accent()`**（母带不是轨道，没有 32 色槽位；原型中可见）。
5. **声像旋钮弧线**：参照 FL Studio，中心（pan = 0）**不画弧**；向左右拧动时，弧线从中心（正上方）向目标方向延伸，左负右正；颜色即该轨道配色。只对声相旋钮生效，`SyncGroup` 的偏移旋钮保持原"从起止点画弧"的行为。纯几何函数 `rotaryArcSpan()` 可单测。
6. **可读性统一**：每条轨道只算一个 `stripColour = theme::readableColor(rawChannelColour, theme::track(), theme::kGraphicContrastFloor)`（3:1），声相弧线与推子填充共用它。`track()` 是两套主题中比轨道条底色更严格（更接近文字色亮度方向）的底面，对 3:1 的校准同时保证弧线在轨道条底色上也达标，且整条轨道的两种零件不会出现两种色值。

## 1. 背景与现状

### 1.1 电平表已有实现

- 数据源：`PlaybackEngine` 每个音频块发布每轨左右声道线性峰值 `TrackState::peakL/peakR`（`PlaybackEngine.cpp:2221-2241`）与主输出峰值 `outputPeakL/R`（`:2284-2292`），UI 通过 `getTrackPeak(track, channel)` / `getOutputPeak(channel)`（`:945-958`）无锁读取；停止时引擎清零（`:2097-2108`）。
- 显示包络：`MixerPanel::refreshValues()`（`MixerPanel.cpp:260-400`）把原始峰值输入 `decayPeak()`（`:44-51`）：立即上冲，按 `kMeterDecay = 0.82`/tick（播放）或 `kMeterStopDecay = 0.55`/tick（停止）衰减；每轨 `meterLeft/meterRight`、主输出 `masterPeakL/R` 各存一份线性值。
- 刻度：`MeterScale.h` 定义 `minDb = -60`、`maxDb = +6`，dB 与位置线性映射；`levelToPosition()` 把线性电平转 0..1，`dbToPosition()` 转 0..1（超过 +6 dB 会钳到 1）。
- 绘制：`ChannelStrip::drawMeter()`（`ChannelStrip.cpp:595-634`）在 `meterBounds` 画两根 6 px 柱（间距 3 px），柱槽 `theme::track()`，填充使用固定色标梯度：`meterLow`（绿）→ `meterMid`（-6 dB，黄）→ `meterHigh`（0 dB 及以上，红）。没有峰值保持线。
- `ChannelStrip::setValues()`（`:266-306`）接收已经衰减过的 `peakL/peakR`；只有柱高变化 > 0.001 时才重绘 `meterBounds.expanded(1)`。

### 1.2 混音台颜色现状

- `ToyboxLookAndFeel::lookAndFeelChanged()` 把 `juce::Slider::trackColourId` 全局设为 `theme::accent()`（`ToyboxLookAndFeel.cpp:93`）。
- `ToyboxLookAndFeel::drawVerticalSlider()`（`:265-310`）用 `trackColourId` 画推子槽内从底部到推子帽的填充；推子帽本身是中性 `controlFace` 渐变。
- `ToyboxLookAndFeel::drawRotarySlider()`（`:312-370`）用 `trackColourId` 画弧，弧从 `rotaryStartAngle`（= `1.25π`）一直画到当前角度，因此声像居中（比例 0.5，角度 `2π` = 顶部）时仍画了半圈弧。
- `ChannelStrip` 构造时设置 `panKnob` 范围 `-1..1`、步长 0.01、双击回 0、旋转范围 `1.25π..2.75π`（`ChannelStrip.cpp:86-99`）；母带条隐藏声相旋钮（`:206`）。
- 32 色共用调色板与 `ColorMode` 已由示波器/键盘共享：`playback/ChannelColors.{h,cpp}`（`channelColorSlot()`、`channelColorSlotForChannel()`）、`theme::channelColor()`、`SettingsDefaults.h` 的 `settings::color::defaultMode = track`、`SettingsStore` 的 `scope.colorMode` / `keyboard.colorMode`。

### 1.3 设置架构现状

- `SettingsOverlay.cpp:2466-2479` 的 `kPages[]` 表驱动侧边栏；现有页面 Appearance、General、Language、MIDI、NES、VGM、Keyboard、Oscilloscope、FM、Export、Audio（后两者 Audio 为 standalone-only）。面板 `kPanelHeight = 660`，侧边栏再加一行仍有余量。
- 颜色模式下拉由共享 `kColorItems` 表与 `setUpEnumCombo/selectEnumCombo/relabelEnumCombo` 助手构建（`SettingsOverlay.cpp:1115-1150`）；`KeyboardSettingsPage`（`:1189-1470`）是新增页面的行版式样本。
- 数值偏好统一走 `SettingsDefaults.h`（范围/默认）+ `NumericSettings.cpp` 表 + `SettingsStore` 读写 + 设置页滑块；文案在 `plugin/assets/i18n/{en,zh-Hans}.lang`。

## 2. 调研：那条横线是什么

- 它是**峰值保持指示线（peak hold / peak indicator）**：柱状电平表显示**当前**（带衰减的）电平，横线显示**最近一段时间到过的最高峰值**。图里 Master 的两根柱上方各有两条橙色短线，正分别对应 L/R 两个声道的历史最大峰值。
- 行为：新峰值更高时横线立即上移；之后保持或缓慢回落（FL 论坛原帖即请求让这些线可配置保持/回落时间，并指出目前以固定速度下落）。它捕捉一闪而过的瞬态（鼓点/起音），方便看增益余量、比较轨道峰值；与 RMS/响度不是一回事。
- FL Studio 官方手册：峰值指示器超过 0 dB 会变成橙色提示削波；*Fruity dB Meter* 页面写明右键可重置峰值保持。Sternberg/Cubase 同样是 "Hold peaks"，点击/右键可重置或关闭保持。
- 落到我们产品上：左右声道各画一条（不是一条跨两柱），默认 0 dBFS 以上警示，时间可配置、重置直接归零（按用户决定）。

## 3. 决策记录

| # | 决策 | 内容与理由 |
|---|---|---|
| **D1** | 峰值线语义 | 每根柱（左/右）独立持有自己的峰值保持线；只显示在柱顶上方严格高于当前柱顶时（同高不画，避免与柱顶/边框混成一条）；峰值线表示电平而非通道身份，**不使用通道色** |
| **D2** | 时间模型 | 以真实毫秒计时（`juce::Time::getMillisecondCounterHiRes()`），不按 tick 计数；播放中柱体包络沿用现有 `decayPeak()`（不改既有柱体衰减），保持线以**当前柱体包络**为输入；新峰值（`current > held`）刷新保持线并重置保持计时；保持结束后在 dB 域按 `fallDbPerSec` 匀速下降；下限到 `meter::minDb`（-60 dB）归 0；始终钳制 `held >= current`。点击/重置后的状态用 `cleared` 标记：只有在柱体回升超过重置时刻的电平时才重新武装（避免衰减中的旧柱体被当成新峰值）；`lastBarLevel` 记录上一次柱体电平用于判定。纯函数放进新头文件 `ui/MeterPeak.h`（与 `MeterScale.h` 同风格，header-only），可直接单测 |
| **D3** | 两个设置项 | 新增 `mixer.peakHoldMs`（0–3000 ms，步长 100，默认 1000 ms，后缀 `" ms"`）与 `mixer.peakFallDbPerSec`（6–120 dB/s，步长 6，默认 24 dB/s，后缀 `" dB/s"`），都进 `SettingsDefaults.h::mixer`、`NumericSettings.cpp` 表与 `SettingsStore`。拆成两个而不是一个，因为"停多久"与"落多快"是两种独立调节；默认 1 s + 24 dB/s（满量程 66 dB 约 2.75 s 落完）。0 ms 表示立即开始回落，不是关闭线 |
| **D4** | 超 0 dB 警示色与重置 | **建议实施警示**：基色在普通情况为 `theme::primaryText()`，保持值线性 > 1.0 时为 `theme::meterPeakColour(true)`（`readableColor(meterHigh(), track(), kGraphicContrastFloor)`）；绘制时统一叠加 `peakLineAlpha = 0.68f`（线高 `peakLineThickness = 1.5f`）——基色按 ≥3:1 选取，半透明合成后的对比度作为辅助标记有意降低，使横线不抢电平柱的视觉重量（警示仍由红色基色、柱体 0 dB 以上红色区与 0 刻度共同表达）。不新增调色板色值、不加开关；0 dBFS 阈值与刻度 0 一致。重置策略按用户决定"直接归零"：点击某通道电平表区域把该通道 L/R 保持值立即清 0，并进入 `cleared` 状态（衰减中的旧柱体不算新峰值，线保持隐藏，直到柱体回升超过重置时刻电平）；停播/暂停（`!engine.isPlaying()`）与换歌/重建条带同样清 0；柱体保留原有快速下落 |
| **D5** | 混音台配色设置 | 新增独立设置 `mixer.colorMode`（默认 `settings::color::defaultMode`，即 `track`），与 `scope.colorMode`/`keyboard.colorMode` 互不影响；四个值的序列化拼写走同一个 `kColorModeNames` 与 `modeFromSpelling()`；混音器设置页下拉复用共享 `kColorItems` 与 `colorMode.*` 选项文案 |
| **D6** | 着色范围 | 仅**轨道条的声相旋钮弧线**与**推子槽填充**使用轨道色；不跟通道色：电平柱槽底与**填充**（电平梯度）、峰值线（中性/警示）、声相旋钮刻线与指针、旋钮面、推子帽、推子槽底、M/S、输出与 MIDI 选择器、名称/类型图标、轨道条背景。理由：电平/削波是通用电平语义，混进通道色会混淆读数；旋钮帽/推子帽是金属材质角色。**原型评审否决过两项扩展**：电平柱整体改用 32 色、以及电平柱槽底淡染 16% 轨道色——前者破坏电平/削波读数并放大小红绿冲突，后者观感偏花、与整条混音台不协调，均不采用 |
| **D7** | 取色来源 | 每条轨道直接调用已有的 `playback::channelColorSlot(mode, chips::familyOf(track.channelKind), track.chipIndex, trackIndex)`；`slot < 0`（`family` 模式下未知 family）回退 `theme::secondaryText()`（与示波器/键盘一致）。`chipIndex`、`trackIndex` 均来自 `engine.getTracks()`，与示波器、键盘同一份 `TrackInfo`。`track` 模式下同一轨恰与键盘/示波器的该轨同色；不新增色表或第二次槽位算法 |
| **D8** | 可读性 | 每条轨道只解析一个 `stripColour = theme::readableColor(raw, theme::track(), theme::kGraphicContrastFloor)`，同时给声相弧线与推子填充。选 `track()` 作为参照底面的理由：浅色主题 `track` 比卡片/轨道条底深、深色主题比卡片浅，是两套主题中对该校准更严格的一侧；满足 3:1 即同时满足轨道条底色。峰值线基色以 `theme::track()` 为背景（D4；显示时再叠加 `peakLineAlpha = 0.68f`）；测试对两套主题 × 32 色断言 `contrastRatio(stripColour, track()) >= 3.0` 以及普通/警示峰值线**基色**对 `track()` ≥3:1 |
| **D9** | Master 条 | 母带条不是轨道：没有声相旋钮，推子填充保持 `theme::accent()`，不参与 32 色槽位，也不受 `mixer.colorMode` 影响（§11 待确认项） |
| **D10** | 声相弧几何 | 在 `ToyboxLookAndFeel::drawRotarySlider()` 增加具名组件属性（如 `rotaryArcFromCentreProperty`）：置真时，弧从中心角度 `(start+end)/2` 画到当前角度；当前比例与 0.5 的差在极小阈值内（居中）不画弧；左负从中心逆时针，右正从中心顺时针；其余部分（旋钮面、顶部刻度、指针、阴影、禁用透明度、弧宽公式）不变。只给 `panKnob` 设该属性，`SyncGroup` 的 `offsetKnob` 保持旧行为。几何计算抽成纯函数 `rotaryArcSpan(proportion, startAngle, endAngle, fromCentre)`（新 `ui/RotaryArc.h`，header-only）供 `vgm_ui_test` 直接断言 |
| **D11** | 混音器设置页 | 新增 `MixerSettingsPage`（标题「混音器 / Mixer」），加入 `kPages[]` 中 **Oscilloscope 之后、FM 之前**（视图相关页面成组）；三行：混音台配色下拉（id `settings.mixer.colorMode`）、峰值保持时间滑块（id `settings.mixer.peakHoldMs`）、峰值回落速度滑块（id `settings.mixer.peakFallDbPerSec`）；沿用 `KeyboardSettingsPage` 的 caption 18 + gap 4 + 行 32 + 行间 12 版式，底部一句说明（峰值线与点击重置/0 dB 警示）。`kPanelHeight = 660` 不变 |
| **D12** | 刷新与状态所有权 | `MixerPanel` 持有每轨 L/R 与 Master L/R 的 `PeakHold` 状态数组；`refreshValues()` 每 tick 从 `SettingsStore` 读取 `mixer.colorMode`/两个峰值设置（与键盘每帧读配色一致，改设置即时生效），用 `MixerPanel` 自己的高精度时钟算 `elapsedMs` 推进状态，再把 `peakL/R` 与 `holdL/R` 一起交给 `ChannelStrip`。`ChannelStrip` 不认识设置或引擎；新增 `setStripColour()`（同色为 no-op，避免每帧重绘子控件）与点击回调 `onPeakHoldReset`；`ChannelStrip::lookAndFeelChanged()` 在主题切换时重新应用已存颜色。`setValues()` 用具名小结构体 `MeterLevels`（`barLeft/barRight` 与 `holdLeft/holdRight`）传四值 |
| **D13** | 测试与验证 | 核心用断言：`MeterPeak` 状态机（保持、dB/s 回落、跨帧不可知/步长无关、新峰重置、下限归零、钳制不低于柱、警示阈值）与线宽/透明度常量、`rotaryArcSpan` 几何、全部 32 色 × 2 主题的 `stripColour` 对比度与峰值线基色对比度、store 默认/独立/round-trip、NumericSettings 边界；界面用 harness 脚本断言设置页与 `engine mixerSlot.<track>`，截图脚本（深/浅 × 四种配色、声相左/中/右、峰值保持线与 >0 dB 警示）人工查看；不做像素断言 |

## 4. 峰值保持线设计

### 4.1 纯状态机（`plugin/Source/ui/MeterPeak.h`）

```cpp
namespace toybox::ui::meter
{
struct PeakHold
{
	float heldLinear = 0.0f;		// 当前保持的线性峰值（0 = 无）
	float holdRemainingMs = 0.0f;	// 保持计时剩余；0 = 可以开始回落
	float lastBarLevel = 0.0f;		// 上一次推进（或重置）时的柱体电平
	bool cleared = false;			// 重置等待态：保持为 0，直到柱体回升超过 lastBarLevel
};

/** 点击/重置后的状态：保持值归零，lastBarLevel 记下当时的柱体电平。 */
PeakHold clearPeakHold (float barLevel);

/** 推进一根柱的峰值保持。currentLevel 是这一步显示的柱体电平（已衰减包络）；
	elapsedMs 是距上次调用的真实毫秒；holdMs/fallDbPerSec 来自 mixer 设置。 */
PeakHold advancePeakHold (PeakHold state, float currentLevel, float elapsedMs,
						  int holdMs, float fallDbPerSec);

/** 保持值是否高于 0 dBFS（线性 > 1.0）。 */
bool isOverZeroDb (float linearLevel);
}
```

峰值线颜色由 `theme::meterPeakColour(bool overZeroDb)` 决定（见 §4.2），不放在 meter 命名空间里，因为它属于主题角色色。

行为顺序（每个声道独立）：

1. `currentLevel = max(0, currentLevel)`，`elapsedMs = max(0, elapsedMs)`；记录 `previousBar = lastBarLevel`，再把 `lastBarLevel = currentLevel`。
2. 若 `cleared`：只有在 `currentLevel > previousBar`（且 > 0）时才把 `cleared` 清掉、`held = currentLevel`、`holdRemainingMs = holdMs` 当作新峰值；否则 `held = 0`、`holdRemainingMs = 0` 返回（衰减中的旧柱体不会重新顶出横线）。
3. 否则若 `currentLevel > state.heldLinear`：`held = currentLevel`，`holdRemainingMs = holdMs`，返回。
4. 否则先消耗保持时间：若 `holdRemainingMs > 0`，用 `elapsedMs` 抵掉剩余；**跨过保持到期点的那部分时间**才用于回落（保证 15 Hz 与 60 Hz 刷新下同一时刻的线高一致）。
5. 回落：`heldDb = 20*log10(held)`，`heldDb -= fallDbPerSec * fallMs / 1000`；`heldDb <= meter::minDb (-60)` 时 `held = 0`，否则 `held = 10^(heldDb/20)`。
6. 最后 `held = max(held, currentLevel)`（柱体回升时线不低于柱；保持线不会出现在柱内部）。
7. 保持计时为 0 且 `held == 0` 时状态自然停在零（不产生额外重绘）。

时间步长无关性作为断言：一次 `advance(…, 200ms)` 与连续 10 次 `advance(…, 20ms)` 的结果在容差内相等。

### 4.2 显示与颜色

- 每根柱单独画线：在对应 `bar` 矩形内，`position = meter::levelToPosition(held)`，`y = bar.getBottom() - position * bar.getHeight()`；线为 `bar.getWidth()` 宽、**1.5 px 高**的圆角矩形，`y` 钳在 `[bar.getTop() + 1, bar.getBottom() - 2]` 内不出框；绘制统一带 **0.68 透明度**（`peakLineThickness = 1.5f`、`peakLineAlpha = 0.68f`，放在 `MeterPeak.h` 供绘制与测试共用）。半透明是为了让横线退到柱体之后、不显得突兀；它仍是辅助读数，不承担唯一警示。
- 仅在 `levelToPosition(held) > levelToPosition(currentBar) + ε` 时绘制（柱顶与线重合时隐藏）。
- 颜色由 `theme::meterPeakColour(bool overZeroDb)` 单点决定基色（避免绘制与测试各写一份），绘制时再 `.withAlpha(peakLineAlpha)`：
  - 普通：`theme::primaryText()`（基色浅色 `#1d1d1f` vs `track #dcdce2` = **12.32:1**；深色 `#abb2bf` vs `#3e4451` = **4.58:1**，均 ≥ 3:1）。
  - 超过 0 dBFS（`heldLinear > 1.0f`）：`theme::readableColor(theme::meterHigh(), theme::track(), theme::kGraphicContrastFloor)`。浅色原红色 `#ff3b30` 对 `track` 仅 **2.60:1**，经既有 `readableColor` 混向主题文字色后基色 ≥ 3:1；深色 `#e06c75` 对 `track` **3.06:1**，原值即达标。半透明叠加后的合成对比度低于基色（普通线约 3.0–5.0:1，警示线约 2.1–2.3:1），这是为"不抢眼"有意接受的取舍；警示同时由红色柱顶区与 0 dB 刻度兜底。
  - 警示只跟随保持线：保持值回落到 ≤ 0 dBFS 后颜色恢复普通色；警示不改变柱体既有红区与任何音频/导出结果。
- 建议：**实施警示**（理由：0 dBFS 是数字音频唯一硬边界，且 `meterHigh` 已是 0 dB 及以上的同一语义红色；无需新颜色、新设置）。若选择"先不做"，保留普通色即可，§9 对应断言删除。

### 4.3 重置语义（用户已确认：直接归 0）

| 触发 | 行为 |
|---|---|
| 点击某通道电平表区域（`meterBounds`） | 该通道左/右 `PeakHold` 立即置为 `clearPeakHold(bar)`（`held = 0`、`cleared = true`，记下当时柱高），下一次绘制横线消失；后续衰减中的柱体不会重新顶出横线，只有柱体回升超过重置时刻电平（新的峰值）才重新武装；Master 同理 |
| 停播/暂停（`!engine.isPlaying()`） | 所有通道保持值每 tick 保持为 0；柱体保留既有 `kMeterStopDecay` 快速下落 |
| 换歌 / 条带重建（`rebuildStrips()`） | 重置全部状态数组（与现有 `meterLeft/Right.assign` 同处） |
| 播放中点击后出现新的峰值 | 点击清零后，柱体回升超过重置时刻电平才重新开始累积；不再回显点击前的旧峰值，也不会因为旧柱体仍在衰减而立刻恢复横线 |

不改变引擎峰值计算、音频路径、导出与通知。拖动进度条/跳转后引擎开始产生新块峰值；如需要把"跳转"也作为显式清零事件，可在实现时接 `PlaybackEngine` 的 seek 入口（见 §11 待确认）。

### 4.4 数据流与警示无关的既有刷新

`engine.getTrackPeak(i, 0/1)` → `MixerPanel::refreshValues()`：`decayPeak` 得到柱体 `meterLeft/Right[i]`（原有逻辑不变）→ `advancePeakHold(hold[i], bar, elapsedMs, holdMs, fallDbPerSec)` 得到 `holdLeft/Right[i]`（暂停/停止时直接清零；点击/重置经 `clearPeakHold(bar)` 进入等待新峰值的状态）→ `ChannelStrip::setValues(..., MeterLevels, ...)` 同时更新柱与保持线；`ChannelStrip` 仅在柱或保持线/警示状态变化超过阈值时 `repaint(meterBounds.expanded(1))`。Master 用同样规则与 `engine.getOutputPeak`。

## 5. 混音台 32 色轨道配色

### 5.1 设置与解析

- 新增 `mixer.colorMode`（`SettingsStore::getMixerColorMode()/setMixerColorMode()`），默认回退 `settings::color::defaultMode`，序列化复用 `kColorModeNames` / `modeFromSpelling()`。`PlaybackCoreTest` 扩展断言：三处配色设置独立、默认均为 `track`、非法值回退共享默认。
- `MixerPanel` 的解析唯一处：先调用 `playback::channelColorSlot()` 得槽位（也供 harness 的 `mixerSlot` 查询），再交给纯函数 `ui/MixerStripColour.h` 的 `mixerStripColourForSlot(slot)`：

```cpp
juce::Colour mixerStripColourForSlot (int slot)
{
    const juce::Colour raw = slot < 0 ? theme::secondaryText() : theme::channelColor (slot);
    return theme::readableColor (raw, theme::track(), theme::kGraphicContrastFloor);
}
```

- `MixerPanel::rebuildStrips()` 时绑定每轨 `TrackInfo`；`refreshValues()` 每 tick 读 `getMixerColorMode()` 并计算每条轨道的槽位与 `stripColour`，调用 `strip->setStripColour(colour)`（内部比较，相同则直接返回，不触发重绘）；Master 不调用，保持 accent。`checkMixerContrast()` 调用同一个 `mixerStripColourForSlot()`（含 `-1` 回退）做 32 色 × 两主题断言，不另写一份公式。
- 不新增第二份颜色算法：`channelColorSlot` 仍是唯一槽位映射；`Theme::readableColor` 仍是唯一可读性校正；`theme::channelColor` 仍是唯一 32 色来源。

### 5.2 着色范围

| 元素 | 颜色 | 说明 |
|---|---|---|
| 轨道声相弧线 | `stripColour`（经 `Slider::trackColourId`） | 居中无弧；§6 |
| 轨道推子槽填充 | `stripColour`（经 `Slider::trackColourId`） | 从底部到推子帽的填充；推子帽仍为中性 `controlFace` 渐变 |
| Master 推子槽填充 | `theme::accent()` | 母带不属于轨道；不随 `mixer.colorMode` |
| 电平柱（槽底 + 填充） | 槽底 `theme::track()`；填充 `meterLow/meterMid/meterHigh` 梯度 | 表示电平/削波，不是通道身份；槽底不加轨道色 |
| 峰值保持线 | `theme::meterPeakColour(overZeroDb)` | 中性/警示；对 `track()` 做 3:1 校正 |
| M/S、选择器、名称、类型图标、旋钮面、推子帽、推子槽底、条背景 | 主题角色色 | 不变 |

### 5.3 对比度与主题

`stripColour` 只用 `theme::readableColor(raw, theme::track(), 3.0)`；两套主题均用 `theme::track()`（浅色 `#dcdce2`、深色 `#3e4451`）。说明：在浅色主题，`primaryText` 比 `track` 暗，压深的色在更亮的卡片/条背景上对比只会更高；在深色主题，`primaryText` 比 `track` 亮，提亮的色在更暗的条背景上同样更高。测试断言：

- 两主题 × 32 色：`contrastRatio(stripColour, track()) >= 3.0 - 1e-6`；
- 普通峰值线 `meterPeakColour(false)` 与警示峰值线 `meterPeakColour(true)` 的**基色**对 `track()` 均 `>= 3.0 - 1e-6`（浅色警示红需经 `readableColor` 校正，深色原红 3.06:1 达标；绘制时叠加 `peakLineAlpha = 0.68f`，合成后对比度不作为 3:1 断言，见 D4）；
- 已达标且无需校正的颜色不被改动。

实现验证（`vgm_ui_test` 实际运行）：`checkPeakHold()` 覆盖新峰/保持/回落/步长无关/跨界扣时/不压到柱下/归零/警示阈值，以及 `clearPeakHold()` 后的等待态（衰减柱体不重新武装、柱体回升才产生新峰值）；`checkRotaryArc()` 覆盖居中无弧、左右延伸、端点与关闭标志；`checkMixerContrast()` 调用生产函数 `mixerStripColourForSlot()` 覆盖两主题 × 32 色与 `-1` 回退、普通/警示基色 ≥3:1 及达标色不被改动。

### 5.4 交互与重绘

`ChannelStrip::setStripColour()` 设置 `panKnob.setColour(Slider::trackColourId, colour)` 与 `gainSlider.setColour(Slider::trackColourId, colour)`；`Slider::setColour()` 触发 `colourChanged()`，滑块自行重绘其 bounds（`ChannelStrip` 不再额外 `repaint()`）。`ChannelStrip::lookAndFeelChanged()` 保留既有 M/S 颜色重设，并重新应用已存 `stripColour`（主题切换后由 `MixerPanel` 下一次 `refreshValues` 用新主题重新解析；在此之前保持旧值不闪烁）。配色模式切换经 `SettingsStore` 广播触发编辑器的 `sendLookAndFeelChange()+repaint()`；4 个模式与 `keyboard.colorMode`/`scope.colorMode` 共用选项文案 `settings.colorMode.*`。

## 6. 声像旋钮中心起始弧

### 6.1 几何

- 旋钮范围 `-1..1`（步长 0.01，双击回 0），旋转起止 `1.25π..2.75π`（共 270°，中心 = 顶部刻度）。
- 当前值 `p ∈ [0,1]`（`sliderPosProportional`）映射到角度 `θ = start + p*(end - start)`；中心 `p_c = 0.5`，`θ_c = (start+end)/2`。
- 中心起始弧：

```cpp
struct RotaryArcSpan { float from = 0.0f; float to = 0.0f; }; // from == to 表示不画

RotaryArcSpan rotaryArcSpan (float proportional, float startAngle, float endAngle,
                             bool fromCentre)
{
    if (! fromCentre)
    {
        return { startAngle, startAngle + proportional * (endAngle - startAngle) };
    }

    const float centre = (startAngle + endAngle) * 0.5f;
    const float angle = startAngle + proportional * (endAngle - startAngle);

    if (std::abs (angle - centre) < 1.0e-4f)
    {
        return { centre, centre };		// 居中：不画弧
    }

    return angle < centre ? RotaryArcSpan { angle, centre } : RotaryArcSpan { centre, angle };
}
```

- 画法：`arc.addCentredArc(cx, cy, r, r, 0, span.from, span.to, true)`，仅当 `span.from != span.to` 时描边；弧宽公式沿用 `jmax(2.0f, radius * 0.24f)`；颜色取 `slider.findColour(Slider::trackColourId)`，禁用时乘以既有 0.5 透明度；指针角度仍用完整 `θ`，顶部中心刻度不变。
- 原型（`2027-01-02-mixer-meters-and-colours-prototype.html`）用 SVG 按相同公式实时画：pan=0 只有顶部刻度与指针无弧；向左/向右拧动时弧从顶部向指针方向延伸；轨道色即 `stripColour`。

### 6.2 控件接线

- `ToyboxLookAndFeel.h` 声明常量 `inline constexpr const char* rotaryArcFromCentreProperty = "toyboxArcFromCentre";`（或等价命名）；`ChannelStrip` 构造 `panKnob` 时设置 `panKnob.getProperties().set(rotaryArcFromCentreProperty, true)`，并保留 `setRotaryParameters` 不变。`SyncGroup` 的 `offsetKnob` 不设该属性，行为不变。
- `vgm_ui_test` 直接调用 `rotaryArcSpan()` 断言：居中（0.5）返回空 span；0.25 返回 `[angle, centre]`；0.75 返回 `[centre, angle]`；端点 0/1 分别从中心到起/止；`fromCentre=false` 保持旧 `[start, angle]`。无需创建窗口。

## 7. 混音器设置页

- 新增类 `MixerSettingsPage`（`SettingsOverlay.h/.cpp`），加入 `kPages[]` 中 `oscilloscope` 之后、`fm` 之前：`{ "mixer", "settings.mixer", &makePage<MixerSettingsPage>, false }`。侧边栏按现有 `CategoryItem` 自动生成本地化标题；`showPage("mixer")` 可直接打开（harness 可测）。
- 版式沿用键盘页结构（`kTwoLineHeadingHeight`/标题行，caption 18 + 4、控件行 32 + 行距 12）：

| 行 | 控件 | 组件 ID | 说明 |
|---|---|---|---|
| 1 | `ComboBox` 混音台配色 | `settings.mixer.colorMode` | 选项表 `kColorItems`（`family`/`chip`/`single`/`track`），选中写 `setMixerColorMode()`；tooltip 说明影响声相弧与推子填充 |
| 2 | `Slider` 峰值保持时间 | `settings.mixer.peakHoldMs` | `numericSetting("mixer.peakHoldMs")` 提供范围/步长/后缀；文本 `"1000 ms"` |
| 3 | `Slider` 峰值回落速度 | `settings.mixer.peakFallDbPerSec` | `"24 dB/s"`；步长 6 |
| 底部 | 说明段落（`WrappedLabel`） | — | 一句话说明横线含义、>0 dB 警示与点击电平表归零 |

- 数值设置（`SettingsDefaults.h::mixer`）：

```cpp
namespace mixer
{
constexpr int minPeakHoldMs = 0;
constexpr int maxPeakHoldMs = 3000;
constexpr int peakHoldStepMs = 100;
constexpr int defaultPeakHoldMs = 1000;

constexpr int minPeakFallDbPerSec = 6;
constexpr int maxPeakFallDbPerSec = 120;
constexpr int peakFallStepDbPerSec = 6;
constexpr int defaultPeakFallDbPerSec = 24;
}
```

`NumericSettings.cpp` 新增两行（key、labelKey、tooltipKey、bounds、suffix `" ms"` / `" dB/s"`）；store 存取与范围钳制遵循现有 numeric 表机制，`refresh()`/`refreshLanguage()` 与键盘页同样实现。`kPanelHeight` 保持 660，侧边栏 12 行在 660 内放得下（实现时用截图复核）。

### 7.1 文案键（建议）

| key | 中文 | English |
|---|---|---|
| `settings.mixer` | 混音器 | Mixer |
| `settings.mixer.explanation` | 混音台的轨道配色与电平表峰值保持。 | Mixer strip colours and the level meter's peak-hold lines. |
| `settings.mixer.colorMode` | 混音台配色 | Mixer colours |
| `settings.mixer.colorModeTooltip` | 声相弧线和推子填充使用的颜色（与示波器、键盘相同的模式）。 | Colour used by the pan arc and the fader fill (the same modes as the oscilloscope and keyboard). |
| `settings.mixer.peakHold` | 峰值保持时间 | Peak hold |
| `settings.mixer.peakHoldTooltip` | 电平表上的峰值横线到达新峰值后停留多久再开始回落（0 ms 表示立即回落）。 | How long a meter's peak line stays on a new peak before it starts to fall (0 ms falls at once). |
| `settings.mixer.peakFall` | 峰值回落速度 | Peak fall speed |
| `settings.mixer.peakFallTooltip` | 峰值横线保持结束后每秒回落的 dB 数。 | How many decibels per second the peak line falls after the hold time ends. |
| `settings.mixer.hint` | 横线记录各声道到达过的最高峰值；超过 0 dBFS 变为警示色，点击电平表可立即归零。 | The line marks each channel's highest peak; it turns to the warning colour above 0 dBFS, and clicking a meter resets it to zero. |

选项标签复用已有 `settings.colorMode.{family,chip,single,track}`；数值后缀 `" ms"` / `" dB/s"`。

## 8. 涉及文件与模块（实现时）

| 文件 | 改动 |
|---|---|
| `plugin/Source/ui/MeterPeak.h`（新） | `PeakHold`（含 `lastBarLevel`/`cleared`）、`clearPeakHold()`、`advancePeakHold()`、`isOverZeroDb()`、`peakLineShown()`、`peakLineEpsilon`；绘制常量 `peakLineThickness = 1.5f`、`peakLineAlpha = 0.68f`；纯逻辑、无 JUCE 窗口依赖 |
| `plugin/Source/ui/RotaryArc.h`（新） | `RotaryArcSpan`、`rotaryArcSpan()` 纯几何 |
| `plugin/Source/ui/MixerStripColour.h`（新） | `mixerStripColourForSlot()`：槽位 → 32 色（`<0` 回退 `secondaryText()`）→ 对 `track()` 的可读性校正；`MixerPanel` 与 `checkMixerContrast()` 共用 |
| `plugin/Source/ui/Theme.{h,cpp}` | 新增 `theme::meterPeakColour(bool overZeroDb)`；不新增 Palette 字段（复用 `primaryText`/`meterHigh`/`track`/`readableColor`） |
| `plugin/Source/ui/ToyboxLookAndFeel.{h,cpp}` | 声明 `rotaryArcFromCentreProperty`；`drawRotarySlider()` 使用 `rotaryArcSpan()`，中心起始时居中无弧 |
| `plugin/Source/ui/ChannelStrip.{h,cpp}` | `MeterLevels`（`barLeft/Right` 与 `holdLeft/Right`）、`setStripColour()`（声相弧 + 推子填充，同色 no-op）、`setValues(..., MeterLevels, dim)`、`drawMeter` 画峰值线（`peakLineShown` + 普通/警示色 + 1.5 px/0.68）、`mouseDown` 命中 `meterBounds` 触发 `onPeakHoldReset`、`lookAndFeelChanged` 重新应用颜色、旋钮属性设置、组件 ID `mixer.track.<i>` / `mixer.pan.<i>` / `mixer.gain.<i>` |
| `plugin/Source/ui/MixerPanel.{h,cpp}` | 每 tick 解析 `mixer.colorMode` 并给轨道条上色（Master 保持 accent）、持有每轨/Master `PeakHold` 与高精度计时、停播/暂停/换歌/点击重置、`colourSlotForTrack()` / `peakHoldFor()` / `peakLineShownFor()` 查询 |
| `plugin/Source/ui/ContentSlot.{h,cpp}` | `mixerColourSlotForTrack()`、`mixerPeakHold()`、`mixerPeakLineShown()` harness 查询 |
| `plugin/Source/settings/SettingsDefaults.h` | `namespace mixer` 两个数值设置边界/默认 + `mixer.colorMode` 默认引用 `color::defaultMode` |
| `plugin/Source/settings/NumericSettings.cpp` | 两行 `mixer.*` 数值表项（key/label/tooltip/bounds/suffix） |
| `plugin/Source/settings/SettingsStore.{h,cpp}` | `kMixerColorModeKey = "mixer.colorMode"` 与 get/set（经私有 `get/setColorModePreference(key, …)`，三处配色设置共用同一实现）；`mixer.peakHoldMs` / `mixer.peakFallDbPerSec` 取值与写入 |
| `plugin/Source/ui/SettingsOverlay.{h,cpp}` | `MixerSettingsPage` 类与 `kPages[]` 一行（Oscilloscope 之后、FM 之前）；共享行描述 `SettingsRow`/`SettingsRowKind` 与 `setUpSettingsRows`/`relabelSettingsRows`/`layoutStackedSettingsRows`/`layoutTwoColumnSettingsRows`（Oscilloscope、Keyboard、Mixer 共用；行工厂 `comboRow`/`sliderRow`/`labelledToggleRow`/`inlineToggleRow`/`comboWithHintRow`）；共享 `setUpNumericSlider()` 助手（Oscilloscope、Keyboard、Mixer、FM 共用，范围/后缀只来自 `NumericSettings`）；复用 `kColorItems`/枚举助手 |
| `plugin/assets/i18n/{en,zh-Hans}.lang` | §7.1 的 9 个键 × 2 语言 |
| `plugin/Tests/AppHarnessTest.cpp` | `engine mixerSlot/mixerHold/mixerLine` 断言与 `clickat <id> <x> <y>` 命令（向绘制命中区发送 mouseDown/Up） |
| `plugin/Tests/UiButtonTest.cpp`、`PlaybackCoreTest.cpp` | `checkPeakHold()`、`checkRotaryArc()`、`checkMixerContrast()`；`mixer.colorMode` / 两个 `mixer.*` 数值设置的默认、独立、回环、钳制与文案键 |
| `plugin/CMakeLists.txt` | `mixer-meters-shot` 加入 `_toybox_shot_scripts`（头文件无需源表改动） |
| `plugin/Tests/scripts/mixer-meters.txt`（新）、`mixer-meters-shot.txt`（新） | harness 行为回归与截图脚本 |
| `docs/desgin/2027-01-02-mixer-meters-and-colours.md` / `…-prototype.html` | 本文档与原型 |

不改：`PlaybackEngine` 的峰值计算与音频路径、`MeterScale.h` 的刻度、示波器/键盘既有布局与设置、导出与 MIDI、其他设置页的控件位置与文案键。

## 9. 测试策略与验收标准

### 9.1 单元测试（纯逻辑，`vgm_ui_test`）

1. `advancePeakHold`：
   - 新峰值上移并重置保持计时；保持期内多步仍不变；
   - 保持到期后，每过 1000 ms 下降 `fallDbPerSec`（容差 0.05 dB），与步长无关（1×200 ms vs 10×20 ms）；
   - 保持期间出现更高峰值重置；低于保持值的柱体不拉低线；
   - 回落到 `minDb` 后归 0；`held >= current` 始终成立；
   - `isOverZeroDb(1.0f) == false`、`isOverZeroDb(1.0001f) == true`；
   - 绘制常量 `peakLineThickness == 1.5f`、`peakLineAlpha == 0.68f`（具名单源，绘制与文档一致）；
   - 停止/重置不是此函数职责，调用方直接把状态设回 `{0, 0}` 或用 `clearPeakHold(bar)`（`MixerPanel` 的调用点有断言或 harness）；`clearPeakHold` 后的 `advancePeakHold` 断言：衰减/不变的柱体保持 `held == 0`、`cleared == true`、`peakLineShown` 为假，柱体回升超过重置电平才产生新峰值并重新武装。
2. `rotaryArcSpan`：居中返回空；左/右方向；端点；`fromCentre=false` 保持原行为。
3. `mixerStripColourForSlot` 与 `theme::meterPeakColour` 对比度：两主题 × 32 色（含 `-1` 回退）的 `mixerStripColourForSlot(slot)` vs `track()` >= 3:1；峰值线**基色**（未叠加透明度）对 `track()`：普通为 `primaryText`（≥3:1）、警示线浅色经校正/深色原值达标均 ≥3:1；半透明叠加后的合成对比度不作为 3:1 断言（D4 的视觉取舍），由截图人工复核。不达标配色被调整、达标颜色保持原值。
4. 设置：`mixer.colorMode` 默认 `track`、与 `scope`/`keyboard` 独立、四值 round-trip、非法值回退；`mixer.peakHoldMs` / `mixer.peakFallDbPerSec` 默认与边界、写入文件、无关设置不串改。

### 9.2 Harness 与截图（界面用眼睛）

- `mixer-meters.txt`：打开设置 → Mixer 页可见三项（text/值：`One colour per channel`、`1000 ms`、`24 dB/s`）→ 设置配色模式后 `assert engine mixerSlot.<track>`（`track` 模式与键盘同轨一致，非混音器视图为 -2）→ 设置保持时间/回落速度读回 → 播放后静音轨道使柱衰减、`engine mixerLine.<track>` 变为 1 → `clickat` 点击电平表后 `mixerLine`/`mixerHold` 立即为 0，随后多个 tick 仍为 0（衰减中的旧柱体不算新峰值），取消静音出现新峰值后重新累积并再次出现横线 → 暂停/停止后 `mixerHold`/`mixerLine` 归 0。
- `mixer-meters-shot.txt`：深/浅主题、四种配色模式、pan 左/中/右、增益差异、峰值保持线（含 Master 超过 0 dBFS 的警示色）与混音器设置页各一张（人工查看，不做像素断言）。基线本地全量 `ctest` 68/68（新增 `app.mixer-meters`）。

## 10. 里程碑

| 里程碑 | 内容 | 可数验收 | 状态 |
|---|---|---|---|
| **M0** 设计文档与原型 | 本文档 + `2027-01-02-mixer-meters-and-colours-prototype.html`（主题/语言、四配色、声相弧、峰值保持与设置页可交互） | 原型在浏览器中正常渲染/交互；设计文档覆盖 D1–D13 与决策 | **完成** |
| **M1** 纯逻辑与设置数据层 | `MeterPeak.h`、`RotaryArc.h`、`Theme::meterPeakColour`、`SettingsDefaults::mixer`、`NumericSettings` 两行、`SettingsStore` 三个新键 | §9.1 的 1–4 全部断言通过；全量 `ctest` 不回归 | **完成**（`6476b9a`；`vgm_ui_test` 新增 `checkPeakHold`/`checkRotaryArc`/`checkMixerContrast` 全过；`PlaybackCoreTest` 新增 mixer 偏好断言全过） |
| **M2** 混音台 32 色与声相弧 | `MixerPanel`（经 `mixerStripColourForSlot`）+ 每 tick 刷新、`ChannelStrip::setStripColour`（声相弧、推子）、`ToyboxLookAndFeel` 中心弧属性、Master 保持 accent | `ctest` 绿；`mixer-meters.txt` 配色/设置断言绿；深/浅 × 四模式截图各项一致；32 色对比度断言全过 | **完成**（`40cd602`+`5552f17`；`mixer-meters.txt` 四种模式槽位断言与 `mixerSlot` 视图哨兵通过；`mixer-meters-shot.txt` 深/浅与四模式截图人工查看：pan 左/中/右、推子填充、Master 强调色；`830f7f3` 抽出纯函数 `mixerStripColourForSlot`） |
| **M3** 峰值保持线与重置 | `MixerPanel` 每轨/Master `PeakHold` 状态与计时、`ChannelStrip` 绘制与重绘阈值、`meterPeakColour` 警示、点击/停播/换歌归零 | §9.1 `advancePeakHold` 全过；harness 重置、警示/普通颜色；截图人工复核保持线位置、左右分线、>0 dB 变红 | **完成**（`40cd602`+`5552f17`；`mixer-meters.txt` 覆盖静音后线出现、`clickat` 点击归零、暂停/停止归零；`mixer-meters-shot.txt` 人工复核 1.5 px/0.68 线的位置与 Master >0 dB 警示色；审查后 `cb3b1aa` 修正点击归零后衰减柱体立刻重新顶出横线的缺陷） |
| **M4** 混音器设置页与文案 | `MixerSettingsPage`、`kPages[]` 新增行、i18n 9 键 × 2 语言、tooltip/说明段落 | `mixer-meters.txt` 页可见/默认/修改断言绿；设置页截图无裁切且长文案在 660 高度内完整显示 | **完成**（`40cd602`+`5552f17`；`settings mixer` 页可见、三项默认值与修改读回通过；截图无裁切，9 键双语由 `PlaybackCoreTest` 断言） |
| **M5** 回归、文档与发布 | 干净构建全量 `ctest`、`vgm_keyboard_test`/`vgm_ui_test`、harness 全套、审查/文档同步、`dist/` 发布 | 全量 `ctest` 通过；截图人工查看；文档与代码/基线一致；`dist/` 更新 | **完成**（`ctest` 68/68；`vgm_keyboard_test`/`vgm_ui_test`/`keyboard-range.txt`/`keyboard-colours.txt`/`mixer-meters.txt` 全过；`toybox-build --test` 发布 `dist/`；真实窗口已由用户确认「效果不错」；审查修复见下） |

### 长期覆盖目标

| 目标 | 保证方式 | 状态 |
|---|---|---|
| 混音台通道色在 32 色 × 两主题下，声相弧线与推子填充始终 ≥ 3:1 可读 | 单元测试遍历 `channelColorSlot` 全槽位（含 chip/track 回绕）与 `readableColor`，主题色值改动即失败 | **完成**（`checkMixerContrast` 每次 `vgm_ui_test` 运行） |
| 峰值保持时间/回落速度与刷新率无关 | `advancePeakHold` 的步长无关断言；修改 `keyboard.refreshHz` 不改变保持/回落测量结果 | **完成**（`checkPeakHold` 的 1×200 ms vs 10×20 ms 断言） |
| 配色/峰值设置只有单一来源 | 三套设置（scope/keyboard/mixer）各自独立键、共用默认常量与选项表；store/设置页/面板读取无分叉，harness 断言 | **完成**（`PlaybackCoreTest` 独立性断言 + `mixer-meters.txt` 设置页与 `engine mixerSlot` 对账） |

## 11. 待确认与实现结论

> 已确认补充：电平柱基色/槽底淡染轨道色两项扩展在原型评审后**均不采用**——电平柱保持固定 `track()` 槽底与绿→黄→红电平梯度，轨道色只用于声相弧线与推子填充（D6）。

1. **>0 dB 警示色**：已按建议实施——普通 `primaryText`，超过 0 dBFS 用 `readableColor(meterHigh, track, 3:1)`（不新增颜色/开关）。
2. **Master 推子颜色**：保持 `theme::accent()`（母带非轨道、不参与 32 色）。
3. **峰值设置拆成两个**：`mixer.peakHoldMs` 与 `mixer.peakFallDbPerSec` 各一个滑块，已按此实现。
4. **重置触发范围**：点击电平表、停播/暂停、换歌均直接归零；**拖动进度条跳转未接归零**（保留默认三处；如需跳转也清线，后续接 `PlaybackEngine` 的 seek 入口并在此补记）。

## 12. 实现记录

| 提交 | 内容 |
|---|---|
| `6476b9a` | M1：`MeterPeak.h` / `RotaryArc.h`、`theme::meterPeakColour`、`settings::mixer` 与三个 store 键、9 个文案键、`PlaybackCoreTest`/`UiButtonTest` 断言 |
| `40cd602` | M2–M4 的界面接线：`ToyboxLookAndFeel` 中心起始弧、`ChannelStrip` 轨道色/峰值线/点击重置、`MixerPanel` 每 tick 配色与 `PeakHold` 状态、`MixerSettingsPage` 与共享 `setUpNumericSlider()` |
| `5552f17` | M5 回归入口：`engine mixerSlot/mixerHold/mixerLine` 查询、`clickat` 命令、`mixer-meters.txt` 与 `mixer-meters-shot.txt`、CMake 截图脚本登记 |
| 本文档与 README 更新 | 设计与使用说明同步（`02e2137`） |
| 审查修复 | `9d8f4d0`（`MeterLevels` 字段/参数命名，R-7）、`cb3b1aa`（点击重置后 `cleared` 等待新峰值，R-1）、`5ebd50e`（Mixer 页语言切换重排，R-6）、`bb34b77`（harness 视图哨兵与参数校验，R-8）、`830f7f3`（`MixerStripColour.h` 纯函数，R-4）、`be88a83`（共享设置行表与数值滑块助手、`SettingsStore` 配色助手，R-2/R-3）；详见 `docs/review/2027-01-02-mixer-meters-and-colours-review.md` §七 |

验证（`toybox-build --test`，含发布 `dist/`）：`ctest` **68/68 通过**；`vgm_ui_test`（含 `checkPeakHold`/`checkRotaryArc`/`checkMixerContrast`）、`vgm_keyboard_test`、`mixer-meters.txt`、`keyboard-range.txt`、`keyboard-colours.txt` 全部 `all checks passed`；`mixer-meters-shot.txt` 全部截图已人工查看（深/浅主题、四种配色、pan 左/中/右、峰值保持线与 Master >0 dB 警示色、混音器设置页）。颜色字面量自检与 `git diff --check` 为空。真实窗口（Standalone）的手感/观感已由用户确认「效果不错」。

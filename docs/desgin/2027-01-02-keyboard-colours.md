# 键盘视图复用示波器 32 色配色：设计

> 日期：2027-01-02
> 分支：`feature/optimisation`（基线 `master` `c723bff`）
> 调研：`docs/research/2027-01-02-keyboard-32-colours.md`（Q1–Q8 已确认）
> 关联：`docs/desgin/2027-01-01-oscilloscope-panel.md` §4.6（32 色与槽位映射）、`docs/desgin/keyboard-view-design.md`、`docs/desgin/keyboard-visual-refinement.md`、`docs/memo/2027-01-01-keyboard-page-shared-32-colours.md`、`.codebuddy/rules/code-quality.md`
> 原型：`docs/desgin/2027-01-02-keyboard-colours-prototype.html`
> 状态：**已实现**（M0–M5 完成；干净构建 `ctest` 66/66，见 §5 与提交 `4ef113c`/`94baf75`/`9666f69`/`ea1225d`/`facb95a`/`0cddc33`/`20bc935`；审查记录见 `docs/review/2027-01-02-optimisation-branch-review.md`）
> 本轮基线（实测）：`master` `c723bff` 的本地 `ctest` **65/65**；实现后干净构建 `ctest` **66/66**（新增 `app.keyboard-colours`）；颜色字面量自检（除 `Theme.cpp` 外无 `Colour (0x` / 非 `transparentBlack` 的 `Colours::`）为空；`git diff --check` 为空。

## 0. 结论先行

键盘视图把每行「之前使用 `theme::accent()` 的通道元素」改为该行的通道色，颜色**完全复用示波器的 32 色主题调色板与槽位映射**（同一套 `ColorMode` + 槽位函数 + `theme::channelColor()`），并新增独立的 `keyboard.colorMode` 设置与键盘设置页下拉框，默认 `track`（每个通道独立颜色），与示波器默认相同。

- **共用而不复制**：`ColorMode`、`channelColorSlot()` 与 `kChannelColorCount` 从 `playback::scope` 抽到 `playback/ChannelColors`；`Palette::scopeColors` / `theme::scopeColor()` 改名为 `channelColors` / `channelColor()`。示波器的 `scopeTile`、`scopeGrid` 不变。这是不改变行为的纯重构，单独提交。
- **数据来源**：`family` 取 `chips::familyOf(channel.channelKind)`，`channelKind` 未知时用同轨的 `TrackInfo::channelKind` 兜底；`chipIndex` 取 `engine.getTracks()[trackIndex].chipIndex`；`trackIndex` 取 `channel.trackIndex`（§3.2）。不修改 `ChipStateSnapshot` 与任何后端。
- **可读性下限（Q5）**：色相与槽位不变，只有落在键盘上对比度不达标时才做**向主题文字色（`primaryText` / `onAccent`）的最小混合**：小号文字（键上/离键音名）**≥ 4.5:1**，非文字图形（波形、按下键、响度条、悬停环、离键箭头）**≥ 3:1**（按各自底色与实际 alpha 合成计算）。由 `theme::contrastRatio()` / `theme::readableColor()` 两个可单测的函数实现。
- **设置**：新增 `keyboard.colorMode`，默认值来自 `SettingsDefaults.h` 的共享常量 `settings::color::defaultMode = ColorMode::track`；键盘设置页在「Middle C is」之后、「Keyboard refresh rate」之前新增下拉框（id `settings.keyboard.colorMode`），六个设置项在现有 660 px 面板内放得下（实测余量见 §4.2，实现后用截图复核）。
- **文案**：选项文案改为中性共享键 `settings.colorMode.*`，示波器「波形配色」与键盘「键盘配色」两个标题各自保留。
- **验证**：新增默认值/设置读写/回退、共享槽位映射、32 色 × 两套主题 × 各表面的对比度断言；harness 断言四个模式在键盘页解析出的槽位；浅/深两套主题 × 四模式截图人工查看。

## 1. 目标与非目标

### 目标

1. 键盘视图中，通道的**波表/采样窗口**（波形）、**按下的钢琴琴键**与**输出信号强度条**使用该通道的颜色，不再统一是蓝色强调色。
2. 配色逻辑与示波器一致：四种模式 `family` / `chip` / `single` / `track`、同一套槽位映射、同一组 32 色。
3. 键盘设置子面板增加「键盘配色」下拉框，选项与示波器波形配色一致，默认同样是「每个通道独立颜色」。
4. 保持浅色/深色两套主题、中/英文与现有布局下都清晰可读；颜色仍全部来自 `theme::`。

### 非目标

- 不改音频路径、混音器增益、静音/独奏规则、MIDI、导出、NSF/VGM 等后端逻辑。
- 不改示波器的现有外观与行为（除 Q1 的共用重命名与设置选项文案键改名外）。
- 不给键盘增加新的交互手势、拖动、冻结或导出能力。
- 不改变键盘页的布局结构（列宽、行高、行顺序、M/S 按钮、图标、组头）；不把颜色作为唯一识别方式。
- 不改示波器的 `scope.colorMode` 设置与它的值；两处设置互相独立。

## 2. 决策记录

Q1–Q8 的讨论结论（调研文档 §8）落为以下设计决策：

| # | 决策 | 内容与理由 |
|---|---|---|
| **D1** | 共用颜色定义与命名（Q1） | `ColorMode`、`kChannelColorCount = 32` 与 `channelColorSlot()` 移到 `plugin/Source/playback/ChannelColors.{h,cpp}`，命名空间 `toybox::playback`；`Palette::scopeColors` → `channelColors`，`theme::scopeColor()` → `theme::channelColor()`；`scopeTile`/`scopeGrid` 保留（示波器表面色）。把 `playback::scope::ColorMode/colorSlot/kScopeColorCount` 从 `TrackScope` 移出并更新全部引用；作为纯重构单独提交，行为零变化。理由：键盘是第二个完整使用者，`scope` 前缀已成为误导；同时让 `SettingsDefaults.h` 可直接引用 `ColorMode` 定义共享默认（见 D2） |
| **D2** | 独立设置与单一默认（Q2） | 新增应用级设置 `keyboard.colorMode`，读写 `getKeyboardColorMode/setKeyboardColorMode`，与 `scope.colorMode` 互不影响；四个值与序列化拼写沿用 `SettingsStore` 现有 `kColorModeNames`（首项 `track`）。默认值收进 `SettingsDefaults.h`：`settings::color::defaultMode = playback::ColorMode::track`，`getScopeColorMode` 与 `getKeyboardColorMode` 的空/非法回退都引用它；测试钉住「表首项 == 默认」。`SettingsDefaults.h` 通过 include `playback/ChannelColors.h` 获得该类型（`ChannelColors.h` 不反向 include 设置头，无循环） |
| **D3** | 键盘取色来源与未知兜底（Q3、Q6） | 每行按 `channelColorSlot(mode, family, chipIndex, trackIndex)` 解析槽位；`family = chips::familyOf(channel.channelKind)`，若为 `none` 且 `trackIndex` 有效，再用 `engine.getTracks()[trackIndex].channelKind` 的 `familyOf()` 补全；`chipIndex` 取 `engine.getTracks()[trackIndex].chipIndex`（`trackIndex` 无效时为 `-1`）；`trackIndex = channel.trackIndex`。槽位 `-1` 时基础色回退 `theme::secondaryText()`（与示波器未知 family 的回退一致），不另用 accent。`track` 模式下共享一根轨道的多行同色（如无法按通道隔离的设备），与示波器/混音器一致 |
| **D4** | 纳入通道色的元素（Q4） | 每行原先使用 `theme::accent()` 的位置全部改为该行通道色：① 波形/采样曲线（描边或填充）；② 波形窗口悬停外环与内环；③ 响度条填充；④ 按下白键/黑键填充；⑤ 键上音名文字与离键圆盘音名文字；⑥ 离键箭头、箭头光晕与离键圆盘的光晕。以下**不跟通道色**：按下键底部亮线与内阴影（按压质感，保持 `theme::onAccent()`/阴影）、键上圆盘底与边框（`keyWhite`/`cardBorder`）、M/S（`mute`/`solo`）、通道名/音高/MOD/`-` 占位（`primaryText`/`secondaryText`）、类型图标（`primaryText(0.75)`）、卡片/琴床/组头（主题角色色）、页面头部平移箭头（页面控件，`accent`） |
| **D5** | 对比度保护（Q5） | 不修改 32 色表，也不为键盘复制色表；只在渲染时按承载底色做可读性下限校正。`theme::contrastRatio(colour, background)` 为 WCAG 相对亮度比；`theme::readableColor(base, background, minRatio, alpha = 1.0)` 若合成后的颜色已达标则原样返回，否则在 `base` 与该底色对比更高的主题角色（`primaryText()` 或 `onAccent()`）之间插值，二分到刚好达标；仍达不到时返回该角色。下限：小号文字（9–11 px 键上/离键音名）对 `keyWhite` **≥ 4.5:1**；非文字图形 **≥ 3:1**（目标、底色与 alpha 见 §3.3 表）。热路径的 `inactive` 波形保持原有 0.35 透明度，不强制下限（非活动图形） |
| **D6** | 键盘设置页与位置（Q7、Q8） | `KeyboardSettingsPage` 在「Middle C is」之后、「Keyboard refresh rate」之前插入第 6 个控件：`ComboBox` id `settings.keyboard.colorMode`；选项顺序与示波器相同（`family`、`chip`、`single`、`track`），选中写 `SettingsStore::setKeyboardColorMode()`；`refresh()` 从 store 选回；`refreshLanguage()` 更新标题与选项文字。沿用现有纵向堆叠版式（caption 18 + gap 4 + 控件行 32 + 行间距 12），不新增说明段落；提示说明放控件 tooltip。新增文案见 §3.6 |
| **D7** | 刷新、重绘与缓存 | 设置改变经 `SettingsStore` 同步广播 → `PluginEditor::changeListenerCallback()` → `sendLookAndFeelChange()` → `KeyboardPanel::lookAndFeelChanged()` 的整页 `repaint()`；`paint()` 每帧从 store 读取 `getKeyboardColorMode()`（不缓存到 `RowSignature`），因此暂停/停止时改配色也立即生效。`WavePathCache` 只缓存几何路径、`ShadowImage` 只用卡片阴影色，均与通道色无关，不清理、不重建；`repaintChangedRows()` 的按列差分不变 |
| **D8** | 选项文案共享 | 示波器现有四个选项键 `settings.oscilloscope.colorMode.{family,chip,single,track}` 重命名为中性共享键 `settings.colorMode.{family,chip,single,track}`（中英文各一份）；两页共用同一 `ColorItem` 表与 `setUpEnumCombo`/`selectEnumCombo`/`relabelEnumCombo` 助手。保留各自标题：`settings.oscilloscope.colorMode`（波形配色 / Waveform colour）与新增 `settings.keyboard.colorMode`（键盘配色 / Keyboard colours）。旧键不保留兼容（应用内文案键，无外部持久化） |

## 3. 架构设计

### 3.1 共用颜色模块与命名迁移（D1）

**新增/调整的文件**

- `plugin/Source/playback/ChannelColors.h`
  ```cpp
  #pragma once
  #include "chips/ChipTypes.h"

  namespace toybox::playback
  {
  /** How many theme colours the channel palette has (Theme::channelColor wraps modulo this). */
  constexpr int kChannelColorCount = 32;

  /** Which source picks a channel's colour. The slot itself is resolved by channelColorSlot(). */
  enum class ColorMode
  {
      family,     // the channel family's fixed slot (0..6)
      chip,       // the chip card entry the track belongs to
      single,     // slot 0 for every channel
      track       // the track's own index
  };

  /** Slot 0..31 for mode, or -1 when the mode has no colour for these arguments (family none).
      chip/track indices wrap modulo kChannelColorCount; negative chip/track fall back to slot 0. */
  int channelColorSlot (ColorMode mode, chips::ChannelFamily family, int chipIndex, int trackIndex);
  }
  ```
- `plugin/Source/playback/ChannelColors.cpp`：从原 `TrackScope.cpp` 移入 `wrapSlot()` 与槽位映射实现（逻辑与 `TrackScope.cpp:404-431` 完全一致，含 `family` 的 7 个槽位、`chip`/`track` 的 `% 32` 回绕与负值回 0、`single` 固定 0、`family none` 返回 -1）。
- `plugin/Source/playback/TrackScope.{h,cpp}`：删除 `kScopeColorCount`、`ColorMode`、`colorSlot` 定义与声明，仅保留示波器自己的 `TriggerMode`、`MutedDisplayMode`、`TraceState`、`TraceOptions`、`Trace`、环与管线函数；如测试/调用需要可 `#include "ChannelColors.h"`。
- `plugin/Source/ui/Theme.h` / `Theme.cpp`：
  - `Palette::scopeColors` → `Palette::channelColors`（仍为末尾字段，两套初始化的同位置改名，不调换顺序）。
  - `theme::scopeColor(int)` → `theme::channelColor(int)`（取模回绕不变：`(((index % 32) + 32) % 32)`）。
  - `Theme.cpp` 顶部 `static_assert` 改为对比 `playback::kChannelColorCount` 与 `std::tuple_size<decltype(Palette::channelColors)>`（`Theme.h` 或 `Theme.cpp` include `playback/ChannelColors.h`）。
  - 更新 `Palette` 注释：32 色是「通道变化色」，示波器与键盘共用；`scopeTile`/`scopeGrid` 仍只用于示波器格子。
  - `scopeTile`/`scopeGrid` 访问器不改名。
- `plugin/Source/settings/SettingsDefaults.h`：include `playback/ChannelColors.h`；新增
  ```cpp
  namespace color
  {
  /** Default colour mode for both the oscilloscope (`scope.colorMode`) and the keyboard
      (`keyboard.colorMode`): one colour per track. One constant for both settings. */
  constexpr playback::ColorMode defaultMode = playback::ColorMode::track;
  }
  ```
- `plugin/Source/settings/SettingsStore.{h,cpp}`：`ColorMode` 改为 `playback::ColorMode`；`toString/colorModeFromString` 签名同上（仍是 static）；`kColorModeNames` 首项保持 `{ ColorMode::track, "track" }`；`modeFromSpelling()` 未匹配时返回调用方传入的 `fallback`（`trigger` / `colorMode` / `mutedDisplay` 分别传 `peak` / `settings::color::defaultMode` / `zero`），不再依赖表首项；测试钉住默认拼写与 `defaultMode` 一致。
- `plugin/Source/ui/OscilloscopePanel.{h,cpp}`：`playback::scope::ColorMode` → `playback::ColorMode`，`colorSlot` → `channelColorSlot`，`theme::scopeColor` → `theme::channelColor`，其余逻辑不变。
- `plugin/Source/ui/SettingsOverlay.{h,cpp}`：`ColorItem::mode` 类型改为 `playback::ColorMode`，表格不变。
- 测试：`TrackScopeTest.cpp`、`PlaybackCoreTest.cpp`、`UiButtonTest.cpp` 中的旧命名同步；`UiButtonTest` 的调色板断言同时改名 `scopeColors` → `channelColors`。

**迁移清单（机械替换，行为不变）**

搜索统计（当前 `master`）：`ColorMode` 79 处 / 9 个文件；`theme::scopeColor` / `kScopeColorCount` / `scopeColors` 22 处 / 6 个文件（调研 §5.1）。除了编译期改名，不改任何映射与色值；提交标题用 `refactor(...)` 且不夹带行为变更（规则 §9）。

### 3.2 键盘行取色解析（D3）

`ContentSlot::KeyboardPanel` 在消息线程绘制，能读 `engine.getTracks()`（`PlaybackEngine.h:308`，与现有 `isTrackMuted/isTrackSoloed` 同一线程契约）。每个 `ChannelState` 解析：

```cpp
struct ResolvedRowColor
{
    int slot = -1;              // 0..31, 或 -1（family none；基础色用 secondaryText）
    juce::Colour base;          // slot >= 0 ? theme::channelColor(slot) : theme::secondaryText()
};

ResolvedRowColor resolveRowColor (ColorMode mode,
                                  const playback::ChannelState& channel,
                                  const std::vector<playback::TrackInfo>& tracks)
{
    const bool hasTrack = channel.trackIndex >= 0
                       && (std::size_t) channel.trackIndex < tracks.size ();

    chips::ChannelFamily family = chips::familyOf (channel.channelKind);
    if (family == chips::ChannelFamily::none && hasTrack)
    {
        family = chips::familyOf (tracks[(std::size_t) channel.trackIndex].channelKind);
    }

    const int chipIndex = hasTrack ? tracks[(std::size_t) channel.trackIndex].chipIndex : -1;
    const int slot = playback::channelColorSlot (mode, family, chipIndex, channel.trackIndex);
    return { slot, slot >= 0 ? theme::channelColor (slot) : theme::secondaryText() };
}
```

要点：

- **实现落点**：family 回退与槽位选择收进 `playback::channelColorSlotForChannel(mode, liveKind, trackKind, chipIndex, trackIndex)`（`playback/ChannelColors.{h,cpp}`），`ContentSlot.cpp` 的 `resolveChannelColour()` 只从 `ChannelState` / `TrackInfo` 取值并映射到 `theme::channelColor()` / `secondaryText()`；live kind 优先、未知回退 track kind、两者皆未知时 `family` 返回 -1 由 `TrackScopeTest` 直接断言。

- **`family`**：优先用 `channel.channelKind`（来自解码器，活性通道更准确），未知时回退到 `TrackInfo::channelKind`（`describeSong` 在枚举轨道时读出，未发声的空行也有值）；仍为 `none` 则槽位 -1。
- **`chipIndex`**：唯一来源是 `TrackInfo::chipIndex`（`SongBackend.h:116-132`），与示波器完全同一份；不按 `chipName` 字符串匹配，不给 `ChannelState` 增加会分叉的副本。
- **`track`**：直接使用 `channel.trackIndex`，不按键盘行号重排；当前两个后端的键盘快照都是「一轨一行」（`LibvgmTrackPlayer.cpp` 的 `captureState` 按轨道归并，`NsfPlayer.cpp` 每通道一条轨道），所以整设备轨道在键盘上显示为一行；`channelColorSlot()` 只认 `trackIndex`，若将来某后端给同一轨发出多行，它们自然同色（与示波器/混音器语义一致）；`trackIndex < 0` 时 `channelColorSlot` 回退槽位 0。
- **时间与频率**：颜色只随设置、主题、快照行身份变化，不随音频帧变化；每帧一次读取 store 与每行一次纯算术，无分配、无锁（`getTracks()` 是消息线程只读引用）。
- **字体/图标**：不因配色改动改变图标、名称或 M/S；颜色始终是附加信息。

### 3.3 可读性下限函数（D5）

放在 `plugin/Source/ui/Theme.h` / `Theme.cpp`，与调色板同处，所有颜色仍只来自主题：

```cpp
/** WCAG 2.x relative-luminance contrast ratio between two opaque colours (1..21). */
double contrastRatio (juce::Colour a, juce::Colour b);

/** `base` if it already meets `minRatio` against `background` when drawn with `alpha`,
    otherwise `base` mixed minimally towards the palette ink (primaryText or onAccent) that
    contrasts more with `background`, evaluated on the final alpha-composited result. */
juce::Colour readableColor (juce::Colour base, juce::Colour background,
                            double minRatio, float alpha = 1.0f);
```

实现约定：

- 相对亮度按 sRGB 线性化公式（分量 ≤ 0.04045 用 `/12.92`，否则 `((c+0.055)/1.055)^2.4`），权重 0.2126/0.7152/0.0722，比值 `(L_hi + 0.05) / (L_lo + 0.05)`。
- 混合目标在 `primaryText()` 与 `onAccent()` 中选与 `background` 对比度更高的一个（两套主题里一个是深字一个是浅字，能覆盖深色键帽 `keyWhite`/`keyBlack` 与浅色键帽两种底色）。
- 混合在 `base` 与目标之间二分/步进（≤ 1/255 的量化误差），以 `alpha` 合成到 `background` 后的颜色计算比值；`base.interpolatedWith (target, t)` 只改变明度与饱和度，保留色相趋势。目标本身是按主题的角色色，不引入第三组硬编码颜色。
- 若目标色在给定 `alpha` 下仍达不到 `minRatio`（例如极低 alpha 的装饰件；这些调用不会走本函数），返回目标色并由调用处保持其既有透明度；测试对实际使用点逐一验证可达。
- 下限、alpha 与波形窗底色各只有一份定义：`theme::kTextContrastFloor` / `theme::kGraphicContrastFloor`（`Theme.h`）与 `keyboard::kActiveFillAlpha` / `keyboard::kInactiveWaveAlpha` / `keyboard::kHaloAlpha` / `keyboard::waveBackground()`（`KeyboardRowPaint.h`），绘制代码与 `UiButtonTest::checkChannelContrast()` 共用，测试不会拿旧底色或旧 alpha 自证通过。

**各绘制点的底色、下限与透明度**（`background` 为绘制该图形时实际看到的底色）：

| 绘制点 | 取色的 base | background | `minRatio` | 绘制 alpha |
|---|---|---|---|---|
| 波形/采样曲线（活动） | 通道色 | 波形窗填充 `theme::card().darker (0.05f)`（`KeyboardRowPaint.cpp:327`） | 3.0 | 0.9 |
| 波形/采样曲线（非活动） | 通道色 | 同上 | 不强制（保持 0.35） | 0.35 |
| 波形窗悬停内环 | 通道色 | 卡片 `theme::card()` | 3.0 | 1.0 |
| 波形窗悬停外环 | 同内环的结果 | `theme::card()` | 装饰（沿用现有 0.30） | 0.30 |
| 响度条填充 | 通道色 | 条槽 `theme::track()` | 3.0（含 0.9 合成） | 0.9 |
| 按下白键填充 | 通道色 | 未按下白键 `theme::keyWhite()` | 3.0 | 1.0 |
| 按下黑键填充 | 通道色（与白键同一基础色，不再压暗 `.darker(0.22f)`） | 未按下白键 `theme::keyWhite()`（黑键位于白键之上；不再以 `keyBlack()` 为底色） | 3.0 | 1.0 |
| 键上音名文字 / 离键圆盘文字 | 通道色 | 圆盘底 `theme::keyWhite()` | 4.5 | 1.0 |
| 离键箭头 | 通道色 | 琴床/键区 `theme::keyWhite()` | 3.0 | 0.9 |
| 离键箭头光晕、圆盘光晕 | 箭头/圆盘的达标色 | `theme::keyBed()`/键区 | 装饰（通道色 0.30 alpha 替代原 `accentGlow`） | 0.30 |

不纳入对比度校正的元素（保持原因）：未按下的白键/黑键、琴床、键与键的 1 px 缝隙、圆盘底与边框、按下键顶部内阴影与底部亮线（`onAccent`，按压质感）、悬停窗边框的透明外环、按压时的整体 1 px 下沉——它们不是通道身份色。

**验收数字**（由 `UiButtonTest` 断言，两套主题各 32 色逐一检查）：

- `theme::channelColor(i)` 在 `keyWhite` 上经 `readableColor(..., 4.5)` 后实际对比度 ≥ 4.5:1；
- 同上在 `track` 上以 0.9 alpha 合成后 ≥ 3.0:1（响度条）；
- 在 `keyWhite` 上作为按下白键/黑键填充 ≥ 3.0:1（黑键与白键共用 `readableColor(channelColour, keyWhite, 3.0)`，不压暗、不以 `keyBlack` 为底色；深色主题下槽位 3/4 原样保留的回归断言见 `UiButtonTest::checkChannelContrast()`）；
- 在 `card` 上作为悬停内环 ≥ 3.0:1；在 `card().darker(0.05f)` 上以 0.9 alpha 合成后 ≥ 3.0:1（活动波形）；
- 原始色值不达标的槽位被调整，达标槽位与 `channelColor(i)` 完全相等（对每套主题断言至少有一项检查保持原值，防止“全部染色”式错误实现）。

### 3.4 绘制层传值（D4）

当前绘制链路：`KeyboardPanel::paint()` → `keyboard::paintChannelRow()`（`KeyboardRowPaint.cpp:56`）→ `paintToggle`、`paintWave`（`:322`）、`paintKeys` 回调 → `paintKeyboard`（`ContentSlot.cpp:984`）、`paintMeter`（`:483`）。改法：

1. `KeyboardRowPaint.h` 的 `paintChannelRow()` 增加一个参数 `juce::Colour channelColour`（该行的 base：槽位 ≥ 0 取 `theme::channelColor(slot)`，否则 `theme::secondaryText()`；由 `KeyboardPanel` 逐行解析后传入，按值传递符合规则 §3）。
2. `paintWave(g, area, channel, cache, hovered, channelColour)`：
   - 曲线：活动时 `readableColor(channelColour, windowBg, 3.0, 0.9f)` 加 0.9 alpha；非活动时保持 `channelColour.withAlpha(0.35f)`；采样填充与阶梯描边的分支共用同一最终颜色。
   - 悬停：`ring = readableColor(channelColour, theme::card(), 3.0f)`；外环 `ring.withAlpha(0.30f)`，内环 `ring`。
   - 窗口底色、玻璃高光、边框（非悬停）、`MOD`/`-` 占位不变。
3. `paintMeter(g, area, channel, channelColour)`：
   - 条槽仍 `theme::track()`；填充改为 `readableColor(channelColour, theme::track(), 3.0f, 0.9f).withAlpha(0.9f)`，仍只在 `level > kSilenceLevel` 时绘制，仍不设阈值分段。
4. 键盘回调：`paintChannelRow` 把 `channelColour` 交给 `paintKeys` 回调；`KeyboardPanel::paint()` 的 lambda 捕获每行颜色传给 `paintKeyboard(g, area, note, bedShadow, channelColour)`。`paintKeyboard` 内：
   - 按下白键与按下黑键共用 `litKey = readableColor(channelColour, theme::keyWhite(), 3.0f)`：黑键不再先 `.darker(0.22f)` 再对 `theme::keyBlack()` 求对比度。原因是暗色主题里 `keyBlack` 是较亮的键面（`#737b89`，比 `keyWhite` 的 `#39404b` 亮），旧规则会把鲜亮的通道色压向 `onAccent`，按下黑键变成接近背景的暗块（如红色 `#e06c75` → `#412c33`）；黑键的形态、1 px 下沉、顶部内阴影、底部亮线与音名圆盘已足以表达「黑键按下」，填色保留通道色本身。回归断言见 `UiButtonTest::checkChannelContrast()`；
   - 按下键填充用上述两色；未按键、琴床、键缝不变；
   - 按下键圆盘底 `keyWhite`、边框 `cardBorder`、顶部内阴影与底部 `onAccent` 亮线保持；圆盘内音名用 `readableColor(channelColour, theme::keyWhite(), 4.5f)`；
   - 离键箭头：`arrowColour = readableColor(channelColour, theme::keyWhite(), 3.0f, 0.9f)`；箭头填充 `arrowColour.withAlpha(0.9f)`；原 `theme::accentGlow()` 光晕改为 `arrowColour.withAlpha(0.30f)`（箭头与圆盘同色）；离键圆盘底/边框保持 `keyWhite`/`cardBorder`，圆盘内文字与键上音名同一 4.5:1 公式；
   - 头部平移箭头（`:903`）不在回调内，保持 `theme::accent()`。
5. `KeyboardRowPaint.h` 的 `paintWave` / `paintMeter` 公共签名相应增加参数（仓库内仅 `KeyboardPanel` 与测试调用，按现有风格保持自由函数可测试）。`paintGroupHeader`、`paintToggle` 不变。
6. 透明度与层次不变：非活动/静音行的规则仍由 `audible`、`channel.active`、`level > kSilenceLevel` 决定，配色不改变状态语义。

> 注：现有 `paintKeyboard` 是 `KeyboardPanel` 的私有成员；如实现时发现 `channelColour` 通过 6 个参数传递不便，可在 `KeyboardRowPaint.h` 引入小值对象 `struct RowColors { juce::Colour channel; }` 或把 `paintKeyboard` 的绘制改为可测的自由函数，但不得复制一份颜色解析。

### 3.5 设置存储（D2）

- `SettingsStore.cpp` 新增键常量 `kKeyboardColorModeKey = "keyboard.colorMode"`（紧邻 `kScopeColorModeKey` 或键盘键块，注释说明是键盘页通道配色）。
- `SettingsStore.h` 新增：
  ```cpp
  playback::ColorMode getKeyboardColorMode (void) const;
  void setKeyboardColorMode (playback::ColorMode mode);
  ```
  放在键盘相关 getter/setter 附近（`getKeyboardRefreshHz` 一带），并注释「只影响键盘视图的绘制颜色，不改声音/混音器」。
- 读写使用与示波器同一组 `toString(playback::ColorMode)` / `colorModeFromString()`（拼写 `track/family/chip/single`，大小写不敏感，空/未知回退 `settings::color::defaultMode` = `track`）；setter 用 `commitStoredChange()` 统一保存、错误串与广播（R-6 已引入，无第二实现）。
- `getScopeColorMode()` / `colorModeFromString()` 改为引用同一 `defaultMode`；`getKeyboardColorMode()` 在 `file == nullptr` 时也返回 `defaultMode`。
- **不**新增 `keyboard.colorMode` 到 `NumericSettings`（枚举项不是数值滑块）；**不**新增兼容旧键迁移。
- 测试（`PlaybackCoreTest`）：
  - 新 store 下 `getScopeColorMode() == getKeyboardColorMode() == settings::color::defaultMode == ColorMode::track`；
  - `colorModeFromString("")`、未知串、大小写变体回退 `track`；`toString` 四值 round-trip；
  - `setKeyboardColorMode` 后只改变键盘值，示波器值保持不变；反之亦然；
  - 写入四个值并重开 settings 文件读回；`resetToDefaults()` 后两者均回 `track`；
  - 文案键完整性检查加入新键、移除旧示波器选项键（`PlaybackCoreTest` 的 i18n 检查）。

### 3.6 键盘设置页与文案（D6、D8）

`KeyboardSettingsPage`（`SettingsOverlay.h:385-411`、`SettingsOverlay.cpp:1102-1330`）：

- 新增成员 `juce::Label colorCaption; juce::ComboBox colorBox;`。
- 构造：`colorCaption` 字号/对齐同其它 caption；`colorBox.setComponentID ("settings.keyboard.colorMode")`，复用示波器页的 `kColorItems`（`ColorItem` 表）与 `setUpEnumCombo` 助手，`onChange` 调用 `setKeyboardColorMode(mode)`，tooltip 文本 `settings.keyboard.colorModeTooltip`。
- 因为 `kColorItems`、`setUpEnumCombo` 目前定义在 `OscilloscopeSettingsPage` 构造所在文件的匿名命名空间（`SettingsOverlay.cpp:1352-1400` 一带），将 `ColorItem` 表与 enum combo 助手提到文件级共用（现在 `setUpEnumCombo` 模板已在 `kColorItems` 附近），键盘页直接使用；不要复制第二张四项表。
- `resized()`：在 `middleC` 行之后、`refreshCaption` 行之前插入：
  ```text
  area.removeFromTop (12);
  colorCaption.setBounds (area.removeFromTop (18));
  area.removeFromTop (4);
  auto colorRow = area.removeFromTop (kFooterHeight);
  colorBox.setBounds (colorRow.removeFromLeft (juce::jmin (200, colorRow.getWidth ())));
  ```
  其余尺寸与行顺序不变。页面高度可行性：设置面板 `kPanelHeight = 660`（`SettingsOverlay.cpp:32`），页面可用高度约 546 px（body）− 64（两行标题）= 482 px；现有占用约 396 px，新行约 66 px，余约 20 px；实现后用中/英文与深/浅主题截图确认无裁切（必要时仅压缩行间距，不改变控件顺序）。
- `refresh()`：`colorBox` 选回 `itemIdForMode (kColorItems, store.getKeyboardColorMode())`。
- `refreshLanguage()`：`colorCaption` 设置 `settings.keyboard.colorMode`，`relabelEnumCombo(colorBox, kColorItems)` 更新四项文本；tooltip 同步。
- `lookAndFeelChanged()` 已 `repaint()`，且控件色来自 LookAndFeel，无需 `setColour`。
- 示波器设置页的 `colorBox` 仍用同一 `kColorItems` 与 `setUpEnumCombo`，但标题仍 `settings.oscilloscope.colorMode`；选项文案改读共享键。

**i18n 键表**（`plugin/assets/i18n/en.lang` 与 `zh-Hans.lang` 同步）：

| 键 | English | 简体中文 | 说明 |
|---|---|---|---|
| `settings.keyboard.colorMode`（新增） | `Keyboard colours` | `键盘配色` | 键盘设置页新行标题 |
| `settings.keyboard.colorModeTooltip`（新增） | `Colours for the waveform window, lit keys and level meter (same modes as the oscilloscope).` | `波形/采样窗口、按下的琴键与响度条使用的颜色（模式与示波器一致）。` | 控件/标题 tooltip；不加说明段落 |
| `settings.colorMode.family`（由 `settings.oscilloscope.colorMode.family` 改名） | `By channel type` | `按通道类型` | 两页共用 |
| `settings.colorMode.chip`（改名） | `By chip` | `按芯片` | 两页共用 |
| `settings.colorMode.single`（改名） | `Single colour` | `单色` | 两页共用 |
| `settings.colorMode.track`（改名） | `One colour per channel` | `每个通道独立颜色` | 两页共用、默认项 |
| `settings.oscilloscope.colorMode`（保留） | `Waveform colour` | `波形配色` | 示波器页标题不变 |

旧四个 `settings.oscilloscope.colorMode.*` 选项键删除；更新 `PlaybackCoreTest` 的文案键清单、`oscilloscope-settings.txt`（若断言了选项文本/索引）、`language.txt` 中涉及的文本断言。

### 3.7 模块与数据流

```
SettingsStore (keyboard.colorMode, scope.colorMode; default settings::color::defaultMode)
        │ 读
        ▼
ContentSlot::KeyboardPanel::paint()
  ├─ engine.getTracks()  ── TrackInfo::chipIndex / channelKind（消息线程只读）
  ├─ channelColorSlot(mode, family, chipIndex, trackIndex)   [playback/ChannelColors]
  ├─ theme::channelColor(slot) / theme::secondaryText()      [ui/Theme]
  └─ 逐行 paintChannelRow(g, row, channel, ..., base)
        ├─ paintWave(..., base)  ── theme::readableColor(base, windowBg/card, 3.0)
        ├─ paintKeyboard(..., base) ── theme::readableColor(base, keyWhite/keyBlack, 3.0/4.5)
        └─ paintMeter(..., base) ── theme::readableColor(base, track, 3.0, 0.9)
```

- 颜色解析只发生在 `KeyboardPanel` 一处；`KeyboardRowPaint`/`paintKeyboard` 不读设置、不查引擎、不重新映射槽位。
- `Theme` 只提供调色板、32 色访问器与对比度/可读性函数，不依赖引擎或设置。
- `ChannelColors` 只包含 `ColorMode`、计数与纯槽位函数，不依赖 UI/设置（`SettingsDefaults.h` 可 include 它）。

### 3.8 刷新、缓存与主题切换（D7）

- **设置即时生效**：`SettingsStore` 的 setter 同步广播；`ToyboxAudioProcessorEditor::changeListenerCallback()`（`PluginEditor.cpp:307-343`）调用 `applyPalette()`、重读语言、`sendLookAndFeelChange()` 与 `repaint()`；`KeyboardPanel::lookAndFeelChanged()`（`ContentSlot.cpp:355-359`）整页 `repaint()`。配色设置变化后下一帧 `paint()` 读新值并重绘全部行（即使播放暂停）。
- **不走 `RowSignature`**：无需因配色模式变化重置 `painted` 差分数组；已有的向量与缓存继续有效。若后续有人把配色模式缓存进 `KeyboardPanel`，必须同步在 `lookAndFeelChanged()` 中更新（注释留在 `paint()` 的读取处）。
- **主题切换**：`theme::channelColor()` 总是从当前 `palette()` 取色；`readableColor()` 同样从当前主题的 `primaryText()/onAccent()` 取目标。缓存（`WavePathCache`、`ShadowImage`）不含通道颜色，切主题时既有 `lookAndFeelChanged` 链路整页重绘即可；不新增缓存失效逻辑。
- **暂停/停止/切页/重载**：通道颜色只依赖设置、主题与行身份；换歌重建行时自然重新解析，无需存储逐行颜色；旧布局/缓存按现有逻辑处理。

## 4. UI / UE 规格

### 4.1 键盘视图（颜色部分）

- **行结构不变**：卡片内从左到右仍是类型图标 + 通道名、M/S、音高、波形窗口、琴键、响度条；行高、列宽、`RowMetrics`（`KeyboardRowLayout.h:21-65`）一律不改。只改变下列五项的原 accent 用色：
  1. 波形窗口内曲线/填充（活动 0.9、非活动 0.35 的既有透明度）；
  2. 波形窗口悬停环（内环 1.0、外环 0.30）；
  3. 按下白键/黑键（含圆盘音名文字）；
  4. 离键箭头、圆盘与光晕（仅当音高超出可见键位且范围提示开启时）；
  5. 响度条填充（轨道底仍 `theme::track()`，不设红黄绿阈值）。
- **默认模式**：`track`（每个通道独立颜色）。预期 `2A03 + VRC6` 等常见多芯片歌曲中每行颜色不同（同一轨道内），模式 `family` 下同类型通道同色（如两个脉冲波同色），`chip` 下同芯片通道同色（联动设备如 YM2610 SSG 跟随主芯片条目），`single` 全部为槽位 0。
- **颜色解析显示**：不新增文字说明或图例；类型图标、通道名、音名仍保留，无障碍与辨识不依赖颜色。
- **未知/空行**：`family none` 且无法补全时使用 `secondaryText`（与示波器一致），不出现强调色；未发声行不点灯、响度条为空，波形区显示既有 `-`（或没有曲线时保持原状）。
- **静音/独奏**：M/S 的颜色/发光不变；被静音的行仍按现有 `audible` 规则置灰/不点亮键，只是波形颜色沿用该行槽位（透明度 0.35）。
- **主题**：浅色与深色各 32 色；切换主题后颜色与对比度校正自动重新计算，无需重开页面。

### 4.2 键盘设置页

- 侧边栏页序不变（键盘仍是第 6 行/`settings.tree 5`）。页面标题与说明不变。
- 在「Middle C is」之后新增：
  ```text
  键盘配色 / Keyboard colours
  [ 每个通道独立颜色 / One colour per channel        ▾ ]
  ```
  下拉框宽度与其它下拉框一致（`jmin(200, rowWidth)`），控件高 26 px（与示波器页下拉框一致，在 32 px 行内居中；弹出菜单行高由统一规则 `ui/ComboPopup.h` 决定），组件 id `settings.keyboard.colorMode`；选项顺序：按通道类型、按芯片、单色、每个通道独立颜色（默认选中最后一项）。
- 不新增提示段落；鼠标悬停标题/下拉框显示 `settings.keyboard.colorModeTooltip`。
- 面板尺寸：不增高，保持 `kPanelWidth=720`、`kPanelHeight=660`；新行占用约 66 px，现有布局余约 20 px。实现后用 `settings-shot` 与中/英、深/浅四张截图确认所有控件无裁切、文字无横向压扁。
- 示波器页的「波形配色」下拉框位置与排版不变，仅选项文案键改为共享键，文本保持中英文原值。

### 4.3 交互原型说明

`docs/desgin/2027-01-02-keyboard-colours-prototype.html` 是单文件、无外部依赖的可交互 UI/UE 原型（仅用于讨论，不属于产品）。它模拟：

- 浅/深主题、中文/英文切换；
- 三个芯片分组（2A03 / VRC6 / VRC7）的钥匙盘行：类型图标、通道名、M/S 开关、音高、波形/采样窗、琴键、响度条；活动、静音、未发声与离键音符的示例行；
- 设置遮罩 → 键盘子页（六个设置行，含新的「键盘配色」下拉框），选择配色模式即时更新后面键盘页；
- 右侧原型控制：主题/语言/配色模式快捷切换、**对比度保护开关**（仅用于对比 §3.3 的效果，不是产品功能：关闭时直接显示原始 32 色，开启时显示 `readableColor()` 校正后的颜色）、打开设置、显示原型色板；
- 波表窗口悬停环、按下键、响度条、离键箭头与音名均使用通道色；显示器/代码中实现的对比度算法与 §3.3 一致；
- URL 参数：`?theme=light|dark`、`?lang=zh|en`、`?color=family|chip|single|track`、`?settings=keyboard`、`?contrast=off`、`?hints=off`（如 `?color=chip&theme=light&settings=keyboard`），便于评审截图；
- 原型页内会写入 `#protoState`（隐藏 JSON，仅用于自动化断言，不属于界面）：当前主题、语言、配色模式、对比度校正开关、每行解析槽位与最终显示颜色。

### 4.4 无障碍与可读性

- 颜色不是唯一信息：类型图标、名称、音高文字与 M/S 字母均保留。
- 可读性用 §3.3 的数学下限而非主观调色；对比度由单元测试和原型开关共同验证；截图用于确认视觉层次与按下键的可辨认性。
- 键盘快捷键/焦点行为不变；新下拉框沿用 `ComboBox` 的标准键盘可达性与焦点框。

## 5. 里程碑与验收

> 状态在实现过程中回写本表；当前基线以 `master` `c723bff` 为准：`ctest` 65/65（实现后 66/66），颜色字面量自检为空，工作区干净。

### 5.1 一次交付阶段（本功能）

| 里程碑 | 内容 | 可数验收 | 状态 |
|---|---|---|---|
| **M0** 调研、决策、设计文档与原型 | 调研文档、本文设计、单文件交互原型（四种模式、主题/语言、设置页键盘子页与对比度开关）及 Q1–Q8 决策记录 | 调研与设计文档落地并经确认；原型在无头 Chrome 中无脚本错误，四模式/两主题/两语言/设置页状态可切换并留下截图评审；Q1–Q8 全部有书面结论（调研 §8、本文 §2） | **完成**（调研、设计、原型已评审确认；决策与文档提交 `4ef113c`；原型无头 Chrome 自检与截图通过） |
| **M1** 共用颜色模块与可读性纯函数（纯重构） | `playback/ChannelColors.{h,cpp}`；`Theme` 的 `channelColors`/`channelColor`、`Palette` 注释与 `static_assert`；`SettingsDefaults::color::defaultMode`；`SettingsStore`/`OscilloscopePanel`/`SettingsOverlay`/测试的命名迁移；`theme::contrastRatio` / `theme::readableColor` 及调色板/对比度断言 | `rg` 不再出现 `playback::scope::ColorMode`/`colorSlot`/`kScopeColorCount`/`scopeColors`/`theme::scopeColor`；纯重构提交不改变任何现有行为；`vgm_ui_test` 新增对比度断言：两套主题 × 32 色对 `keyWhite`（4.5）、`keyWhite` 填充/`card` 悬停/`card().darker(0.05)` 波形（3.0）、`track`（3.0，0.9 alpha）、按下白键/黑键（3.0，以 `keyWhite` 为底色，不再压暗）全部达标，且已达标色保持原值；全量 `ctest` 65/65 不回归；颜色字面量自检为空 | **完成**（`94baf75`；旧名代码中 0 命中；对比度断言覆盖两套主题 × 32 色 × §3.3 的 6 组表面/alpha 组合；构建测试全绿） |
| **M2** 键盘配色设置与默认值 | `keyboard.colorMode` 键与 getter/setter、共享默认常量、枚举表首项绑定默认、`PlaybackCoreTest` 设置断言与 i18n 键清单更新 | `vgm_core_test` 新增 ≥ 8 条断言（两设置默认等于 `settings::color::defaultMode` 且为 `track`；四值 round-trip；空/未知/大小写回退；键盘与示波器设置互不影响；reset to defaults；`PlaybackCoreTest` 文案键完整性含 `settings.keyboard.colorMode`/选项新键且无旧键缺失）；全量 `ctest` 通过 | **完成**（`9666f69`；`PlaybackCoreTest` 新增两项默认共享、键盘/示波器互不影响、四值 round-trip、非法文件回退、reset 与默认拼写断言） |
| **M3** 键盘视图接入通道色与对比度校正 | `KeyboardPanel` 解析槽位并传给 `paintChannelRow`；`paintWave`/`paintMeter`/`paintKeyboard` 按 §3.3 表取色；悬停环、按下键、音名、离键箭头/光晕、响度条全部切换；未知 family/空行回退；不缓存颜色 | `vgm_core_test`/`vgm_ui_test` 槽位与对比度断言全绿；新增 harness 查询（如 `assert engine keyboardSlot.<n>`）验证 `track`/`family`/`chip`/`single` 四模式与设置切换后的实际槽位；`family none → -1` 与 live kind 未知时回退到 `TrackInfo::channelKind` 的规则由 `TrackScopeTest` 的 `channelColorSlotForChannel()` 断言覆盖（键盘快照一轨一行，见 §3.2）；新增 `keyboard-colours-shot.txt` 提供浅/深两主题 × 四模式截图并人工查看（按下键、响度条、波形、离键音符、中/英）；原 `keyboard-shot` 与全量 `ctest` 不回归 | **完成**（`ea1225d`；新增 `keyboardColourSlotForTrack` 与 `assert engine keyboardSlot.<track>`；实际产品截图覆盖深/浅主题与四模式并人工查看；四模式槽位与暂停切换由 `keyboard-colours.txt` 断言；黑键保留通道色修复见 `0cddc33`） |
| **M4** 键盘设置页下拉框与文案 | `KeyboardSettingsPage` 新增行（id `settings.keyboard.colorMode`）、共享 `ColorItem`/enum 助手、共享选项文案键改名、中文/英文标题与 tooltip、`language.txt`/`oscilloscope-settings.txt` 相关断言 | harness 脚本断言 `settings.keyboard.colorMode` 存在且默认选中 `track`，依次切换四种模式并读回/影响键盘页槽位；中/英切换后标题与选项文本正确；`oscilloscope-settings.txt` 选项文本断言仍通过；`settings-shot` 与新增截图确认键盘页六个控件在 660 px 面板内完整、无裁切、无横向压字；全量 `ctest` 通过 | **完成**（`facb95a`；`keyboard-colours.txt` 新增并注册为 `app.keyboard-colours`，`language.txt` 补键盘配色中/英断言；`settings-keyboard` 深/浅、中/英截图确认六行完整；`keyboard-colours-shot.txt` 纳入截图脚本清单） |
| **M5** 全量回归、文档与审查 | 干净构建与全量测试、更新 README/调研与设计文档/备忘、必要时 Code Review 记录 | `uv run --project tools toybox-build --test --no-deploy` 通过且 `ctest` 全绿（基线 65，新增后计数只增不减）；`vgm_chip_test` 1472 OK / 0 FAIL 不回归；`pytest` 若改动 `tools/` 则通过（本功能不改 `tools/`）；颜色字面量自检为空；`docs/research/2027-01-02-keyboard-32-colours.md` 的 Q 与 `docs/memo/2027-01-01-keyboard-page-shared-32-colours.md` 状态更新；README 中键盘/配色描述同步；截图产物已查看 | **完成**（干净构建 `toybox-build --test --no-deploy` 通过；`ctest` 66/66；`vgm_chip_test` 1472 OK / 0 FAIL；颜色字面量自检为空；README 中/英、调研与备忘状态、示波器设计 §4.6 命名说明均已更新；深/浅与中/英键盘页/设置页截图已人工查看；文档与里程碑同步提交 `20bc935`） |

### 5.2 长期覆盖目标

| 目标 | 可数验收 | 状态 |
|---|---|---|
| 主题变化色只有一个来源 | 其他视图（Mixer/未来页面）需要按通道/芯片/类型取色时，直接调用 `playback::channelColorSlot()` + `theme::channelColor()`，不再新建色表；颜色字面量自检持续为 0 命中 | 进行中（本功能建立共用 API） |
| 全部 32 色在键盘所有底面的可读性下限持续成立 | 两套主题 × 32 色 × 各绘制表面（文字 4.5、图形 3.0）的对比度断言每次 `vgm_ui_test` 全绿；若主题色值或键盘表面色改动，测试立即失败 | 进行中（`UiButtonTest::checkChannelContrast()` 每次运行断言；底色与下限常量见 `Theme` / `KeyboardRowPaint`） |
| 键盘配色设置跨入口一致 | 键盘页、设置页下拉框、store、harness 读回四处对同一设置无分叉（`RowSignature`/绘制均从 store 读取）；新增同类设置沿用共享键与助手 | 进行中（`PlaybackCoreTest` 覆盖默认与读写，`keyboard-colours.txt` 覆盖设置页读回与绘制槽位） |

## 6. 测试与验证计划

1. **纯函数/设置**（`vgm_core_test`）：
   - 共享 `channelColorSlot()`：原 `TrackScopeTest.cpp:587-620` 的 21 条断言全部迁移并保留（family 0–6 与 none=-1、single=0、chip 0/31/32/33/-1、track 0/31/32/35/-1）；补键盘侧组合断言（family 取 `TrackFamily` 回退后的值、chipIndex 来自 `TrackInfo`、同 `trackIndex` 两行得到同槽位）。
   - `SettingsDefaults::color::defaultMode == ColorMode::track`；`SettingsStore` 的默认、round-trip、非法/空回退、两设置独立、reset；字符串表首项与默认一致。
   - `PlaybackCoreTest` 的 i18n 键检查更新：新键存在、旧示波器选项键不再出现、中英文键集合仍对齐。
2. **主题颜色与对比度**（`vgm_ui_test`）：
   - `Palette::channelColors` 数量 32、两套主题互异/不透明与回绕（原断言改名保留）。
   - `contrastRatio` 公式对已知黑白值（21:1、1:1）。
   - `readableColor` 对两套主题 × 32 色在每个 §3.3 表列出的 `(background, minRatio, alpha)` 上验证合成后实际对比度达标；同时验证本身已达标者原样返回；未达标者与底色色相不同/明度发生变化而非被替换成目标色（如抽样断言）。
3. **harness（`vgm_app_test`）**：
   - 新增/扩展脚本（如 `keyboard-colours.txt` 或并入 `keyboard-shot.txt` 断言段）：
     - 设置页 `settings.keyboard.colorMode` 打开、默认 `track`、切换四模式并写回 store；
     - 用 `assert engine keyboardSlot.<n>`（读取面板实际解析结果，需在 `KeyboardPanel`/`ContentSlot` 增加公开只读查询，类似 `channelRowCount()`）断言四模式下每行槽位满足 `channelColorSlot`；断言 `family` 下同族同槽、`chip` 下同芯片同槽、`single` 全 0、`track` 按轨道；断言与示波器在同一设置值下同轨同槽（可对照 `scopeSlot.<n>`）；
     - 断言 `keyboard.colorMode` 与 `scope.colorMode` 互不影响；
     - 语言切换后标题/选项文案更新。
   - `language.txt`、`oscilloscope-settings.txt` 的文案键断言同步更新（因为选项键改名）。
4. **界面截图**（`vgm_app_test` 的 `shot`；人工查看，不做像素断言）：
   - `keyboard-shot.txt` 增补或新建脚本：使用仓库既有资产（如 `plugin/Tests/assets/vrc7_song.nsf`、`gym_song.gym`）或合成多轨截图状态，覆盖浅/深主题 × `track`/`family`/`chip`/`single` 四模式；至少一帧含按下键、响度条、波形、离键箭头/圆盘；中/英各一张设置页 `settings-keyboard`。
   - 核对点：按下键与未按键区分、圆盘音名清晰、悬停环/箭头与底色可区分、按下黑键与白键同色且可辨认、长通道名与中文标签不溢出、设置页六行无裁切。
5. **回归**：`uv run --project tools toybox-build --test --no-deploy`、全量 `ctest`、`vgm_chip_test`；颜色字面量自检；`git diff --check`。
6. **不做**：不做像素级颜色断言（规则 §7.5）；不改 `tools/`，无需新增 pytest；不启动带窗口的 GUI（用无头 harness 与 headless Chrome 复核原型）。

## 7. 风险与对策

| 风险 | 对策 |
|---|---|
| 32 色中有低对比色，文字/响度条看不清 | §3.3 数学下限 + 单元测试 + 原型对比度开关；仅对不达标槽位最小改明度，保色相 |
| `ColorMode`/`colorSlot`/`scopeColors` 改名遗漏某处，或改出行为差异 | 机械替换列入 M1；`rg` 检查旧名 0 命中；`TrackScopeTest` 全部映射断言保留；单独 `refactor` 提交先跑全量测试 |
| 默认值出现两个来源（`track` 字面量分散） | `SettingsDefaults::color::defaultMode` 单一定义；`SettingsStore` 两 getter 与解析回退引用它；测试钉住表首项；`SettingsDefaults.h` include `ChannelColors.h`（无循环） |
| 同一轨道多个键盘行同色让用户误以为漏改 | 与示波器/混音器语义一致（`channelColorSlot()` 按 `trackIndex` 取槽）；当前后端的键盘快照一轨一行，不会出现多行同轨；若将来某后端给同一轨发出多行，同色是预期行为，由 `TrackScopeTest` 的 `channelColorSlotForChannel()` 断言覆盖 |
| `family` 在未发声空行上未知导致颜色闪烁/消失 | 用 `TrackInfo::channelKind` 兜底；仍未知时与示波器一致使用 `secondaryText`，不抛错 |
| 键盘设置页加行后 660 px 放不下或英文/中文标签压字 | 估算余量约 20 px；用 `settings-shot` 同法截中/英、深/浅图检查；仅必要时压缩行间距，仍不压字（规则：不无限横向压缩） |
| 每帧重复读取/计算或误清波形缓存导致键盘页变卡 | 每帧每行仅一次纯算术与颜色插值（无分配）；`WavePathCache`/`ShadowImage` 不因配色失效；不新增定时器；沿用 `keyboard.refreshHz` |
| 设置改动只在下次换页才生效 | 依赖既有同步广播→`sendLookAndFeelChange`→`lookAndFeelChanged` 整页重绘链路；在脚本中断言暂停时改设置后的槽位/颜色查询已更新 |
| 设置页与键盘页的文案键不一致或残留旧键 | 共享 `kColorItems` + 共享 `settings.colorMode.*` 键；`PlaybackCoreTest` 键清单与 `language.txt` 覆盖；删除旧键 |
| 主题切换后仍缓存旧颜色 | `paint()` 每次从 `theme::channelColor()` 现取，不缓存颜色到面板；主题广播触发重绘 |

## 8. 实现后需要同步的文档

- 本文状态（`设计完成，原型待评审` → 实现/完成）与 §5 里程碑状态、验收数字。
- `docs/research/2027-01-02-keyboard-32-colours.md`：在 Q1–Q8 回写最终决策与本文链接。
- `docs/memo/2027-01-01-keyboard-page-shared-32-colours.md`：标记该备忘已落地并指向本文（实现后）。
- `docs/desgin/2027-01-01-oscilloscope-panel.md`：§4.6 中 `scopeColors`/`theme::scopeColor`/`colorSlot` 的命名若改，补一行指向共用模块与本文；其它历史决策不改写。
- `README.md` / `README.zh-CN.md`：键盘视图章节补一句「配色设置（四种模式，与示波器相同的 32 色），默认每个通道独立颜色」。
- `docs/desgin/settings-and-theme-design.md`：若后续整理 Theme 颜色角色清单，补记 32 色现在由示波器与键盘共用（不重写历史记录）。

# 键盘视图复用 32 色变化调色板：调研

> 日期：2027-01-02
> 分支：`feature/optimisation`（基于 `master` `c723bff`）
> 关联：`docs/desgin/2027-01-01-oscilloscope-panel.md` §4.6（32 色与 `colorSlot`）、`docs/memo/2027-01-01-keyboard-page-shared-32-colours.md`（复用这份调色板的备忘）、`docs/desgin/keyboard-view-design.md`、`docs/desgin/keyboard-visual-refinement.md`、`docs/desgin/2027-01-02-keyboard-colours.md`（设计）、`docs/desgin/2027-01-02-keyboard-colours-prototype.html`（UI/UE 原型）
> 状态：**调研完成，Q1–Q8 已确认；设计文档与交互原型已产出，待评审；未开工**

## 0. 结论先行

**可行，而且大部分地基已经存在：键盘视图的每个元素都可以复用示波器的 32 色与 `colorSlot()` 映射，不需要改音频、后端或混音器。** 主要工作在四处：把「配色模式 → 颜色槽位」的共用部分从示波器命名中解放出来（或确认继续共用现名）、给键盘加一个 `keyboard.colorMode` 设置与设置页下拉框、把三个指定区域从 `theme::accent()` 改为按行取色，以及处理复用这批颜色后的可读性（对比度）与测试。

关键事实：

- 键盘视图目前把所有「声音状态」都画成强调色 `theme::accent()`：波形曲线（`KeyboardRowPaint.cpp:402,477`）、波形悬停环（`:347,350`）、响度条填充（`:501`）、按下的琴键与黑键（`ContentSlot.cpp:1032-1033`）、键上/离键音名的字色（`ContentSlot.cpp:1097,1270`）、离键箭头与圆盘（`:1243,1270`）。名字、卡片、M/S、组头等使用的是主题角色色，不属于这次要改的范围。
- 示波器已有完整的四模式配色：`playback::scope::ColorMode { family, chip, single, track }`（`TrackScope.h:51-57`）与纯函数 `colorSlot(mode, family, chipIndex, trackIndex)`（`TrackScope.cpp:404-431`），槽位经 `theme::scopeColor(slot)` 按 32 取模回绕取色（`Theme.h:167-174`）；默认是 `track`（每个通道独立颜色，`SettingsStore.cpp:1168-1174`）。映射规则见 §2.3。
- 键盘行数据里已经有 `channelKind`（可算 `ChannelFamily`）与 `trackIndex`，但**没有 `chipIndex`**。`chipIndex` 与示波器同源，就在 `engine.getTracks()[trackIndex].chipIndex`（`SongBackend.h:116-132`、`OscilloscopePanel.cpp:235-242`）。键盘面板本来就通过 `engine.isTrackMuted/isTrackSoloed` 读写轨道状态，用 `getTracks()` 按 `trackIndex` 查 `chipIndex` 即可，不必改 `ChipStateSnapshot` 或任何后端。
- 复用同一组 `(family, chipIndex, trackIndex)` 调用同一个 `colorSlot()`，就能保证**同一设置值下，同一个通道在键盘页与示波器页拿到同一个槽位/颜色**，这正是「配色逻辑和示波器保持一致」的直接含义。
- **需要提前拍板的风险点**：这 32 色是为示波器网格上的波形描边挑选的，直接拿去做文字（键上的音名）、整块填充（按下的琴键）与小条填充（响度条）时，部分颜色在对应底色上的对比度偏低（§5 有实测对比度：深色主题某几色在 `keyWhite` 上低至 1.86:1，条槽上低至 1.74:1）。需要在「完全照搬示波器色值」与「文字/条做对比度保护」之间做选择。
- 另外发现两处需要顺手处理的架构事实：
  1. `ColorMode`、`colorSlot()`、`kScopeColorCount`、`theme::scopeColor()`、`Palette::scopeColors` 都以「scope」命名。键盘成为第二个使用者后，名字会误导读者；是现在抽成共用名，还是保留现名并改注释，需要定（Q1/Q3）。
  2. 示波器 `colorMode` 的默认值目前**没有写进 `SettingsDefaults.h`**，而是靠 `SettingsStore.cpp:1168-1174` 的字符串表首项与空值回退隐式决定。新增键盘配色设置时若不先把这个默认值收成一个来源，就会多出第二份「默认 = track」，违反 §13。由于 `SettingsDefaults.h` 目前无 include，而 `ColorMode` 在 `playback/TrackScope.h`，需要先决定 `ColorMode` 放在哪里（§4.2）。

## 1. 需求与范围

用户需求（原文要点）：

1. 键盘视图里，每个通道的**波表/采样窗口**、**按下的钢琴琴键**、**输出信号强度条**目前都用强调色，太单调；希望能用上示波器那 32 种主题色。
2. **配色逻辑与示波器界面保持一致**（同样的模式、同样的映射）。
3. 设置面板的**键盘子面板**增加一个「键盘配色」下拉框，选项与示波器「波形配色」一样，**默认值也与示波器波形配色的默认选项一致**（即「每个通道独立颜色 / One colour per channel」，`track`）。

本次调研范围：

- 梳理键盘视图当前的用色点、数据可得性、示波器配色实现与共用边界。
- 列出需要在设计阶段确定的决策问题与推荐选项。
- **不包含**：实际编码、设置页/原型视觉稿。按用户要求，先出调研文档并讨论 Q1–Q8。

明确不涉及的：

- 音频路径、混音器增益、静音/独奏规则、MIDI、导出。
- 后端 `chipIndex` 的重新定义（沿用示波器已落地的 `TrackInfo::chipIndex`）。
- 键盘行内的芯片类型图标、分组标题、通道名颜色（它们继续走主题角色色；配色不能成为唯一识别依据）。

## 2. 现状走查

### 2.1 键盘视图的绘制链路

- 键盘视图是 `ContentSlot::KeyboardPanel`（`ContentSlot.cpp:137`），它是 `ContentSlot` 的私有嵌套类；它不拥有自己的设置状态，快照来自 `ContentSlot::refreshChipState()` → `engine.captureChipState(snapshot)`（`ContentSlot.cpp:1908-1958`）。
- `setSnapshot()` → `afterSnapshot()`（`ContentSlot.cpp:214`）更新快照后调用 `relayout()`、`syncScrollBar()`、`repaintChangedRows()`；面板的 `lookAndFeelChanged()` 目前只做 `repaint()`（`ContentSlot.cpp:355-359`），而设置变更会经 `SettingsStore` 广播触发编辑器的 `sendLookAndFeelChange()`（`PluginEditor.cpp:307-343`），所以配色下拉框改动后整页会重绘，不受「按行差分重绘」限制。
- 实际绘制在 `ContentSlot::KeyboardPanel::paint()`（`ContentSlot.cpp:361-462`）里逐行调用 `keyboard::paintChannelRow()`（`ContentSlot.cpp:441-445`）；后者在 `KeyboardRowPaint.cpp:56-151`，依次画卡片、名字/图标、M/S、音高、波形、琴键（回调 `paintKeyboard`，`ContentSlot.cpp:984-1274`）、响度条。
- 行内容布局与行签名在 `KeyboardRowLayout.{h,cpp}`；行签名 `RowSignature` 只记录活动/音高等状态，**不包含颜色/配色模式**（`KeyboardRowLayout.h:97-115`）。波形缓存 `WavePathCache` 只缓存几何路径，不存颜色（`KeyboardRowPaint.h:44-62`），所以换色不需要使缓存失效。

### 2.2 键盘视图当前的强调色使用点

逐项列出现有 `theme::accent()` / 派生色出现在哪里，以及它属于哪类元素：

| 元素 | 现有画法（位置） | 属于 | 本次建议 |
|---|---|---|---|
| 波形/采样曲线（描边或填充） | `accent(active ? 0.9 : 0.35)`（`KeyboardRowPaint.cpp:402,477`） | 通道数据 | **改为通道色** |
| 波形窗口悬停环 | 外环 `accent` 0.30 + 内环 `accent`（`:347,350`） | 交互提示（可拖拽） | 先保留 `accent`（与主题焦点/悬停一致）；见 Q4 |
| 响度条填充 | `accent(0.9)`（`:501`） | 通道数据 | **改为通道色**（对比度见 §5/Q5） |
| 按下白键 | `accent`（`ContentSlot.cpp:1032`） | 通道数据（正在发声） | **改为通道色** |
| 按下黑键 | `accent.darker(0.22)`（`:1033`） | 同上 | **改为通道色 `.darker(0.22)`**（继续沿用现有压暗比例；见 §5） |
| 按下键底部亮线 | `onAccent(0.55)`（`:1057`） | 按压效果 | 先保留 `onAccent`；见 Q4 |
| 键上音名圆盘底色 / 边线 | `keyWhite` / `cardBorder`（`:1087-1091`） | 标签底板 | 不变 |
| 键上音名文字 | `accent`（`:1097`） | 标签 | 改为通道色，或做对比度保护（Q5） |
| 离键箭头光晕/填充 | `accentGlow` + `accent(0.9)`（`:1240-1244`） | 通道音高提示 | 建议改为通道色（与按下的键同一语义），光晕可用主题 `accentGlow` 或通道色透明化（Q4） |
| 离键音名圆盘与文字 | `keyWhite` 底 + `accent` 字（`:1258-1272`） | 标签 | 文字同 Q5 |
| 键盘头部平移箭头 | `accent`（`:903`） | 非通道/页面控件 | 不变 |
| M/S 按钮 | `mute` / `solo` 与发光（`KeyboardRowPaint.cpp:117-118,153-173`） | 轨道操作语义（与混音器一致） | 不变 |
| 行卡片底色/描边、毛玻璃 | `theme::track()` / `cardBorder()`（`KeyboardRowPaint.cpp:78-84`） | 表面 | 不变 |
| 组头 | `primaryText` / `secondaryText`（`KeyboardRowPaint.cpp:37-54`） | 标题 | 不变 |
| 芯片类型图标 | `primaryText(0.75)`（`KeyboardRowPaint.cpp:107-110`） | 身份标识 | 不变（颜色不能是唯一识别方式，图标与文字名保留） |
| 无波形占位 `-` / `MOD` | `secondaryText`（`KeyboardRowPaint.cpp:314-319,371-377`） | 占位 | 不变 |

> 注：以上是当前代码的完整名单；如果最终只希望「曲线 + 按下的键 + 强度条」使用通道色，把表里其余项保留主题色即可，映射逻辑不变。

### 2.3 示波器的 32 色与槽位映射（复用对象）

**调色板**：

- `Palette::scopeColors` 在 `Theme.h:107-114`（两套主题各 32 色），`Theme.cpp:65`（light）与 `:138`（dark）初始化，位置在结构体末尾；`Theme.cpp:10-15` 用 `static_assert` 钉住 `kScopeColorCount == 32`。
- 访问器 `theme::scopeColor(int index)`（`Theme.h:167-174`）负责取模回绕；`Theme.h:107-112` 的注释已写明「将来键盘页可以复用」，备忘 `docs/memo/2027-01-01-keyboard-page-shared-32-colours.md` 也记录了先复用同一组色、不复制第二组。

**模式与映射**（`TrackScope.h:51-57`、`TrackScope.cpp:404-431`，测试在 `TrackScopeTest.cpp:587-620`）：

| `ColorMode` | 槽位 | 边界行为 |
|---|---|---|
| `family` | `ChannelFamily` 枚举顺序减 `pulse`（pulse=0, triangle=1, saw=2, noise=3, fm=4, wavetable=5, pcm=6） | `family == none` 返回 `-1`；示波器面板回退 `secondaryText`（`OscilloscopePanel.cpp:1162-1165`） |
| `chip` | `chipIndex`（来自 `TrackInfo::chipIndex`，按 `SongInfo::chips` 卡片条目编号） | `chipIndex < 0` 取槽位 0；超过 31 回绕 |
| `single` | 固定槽位 0 | — |
| `track` | 轨道索引 `trackIndex`（引擎轨道号） | `trackIndex < 0` 取槽位 0；超过 31 回绕 |

**示波器怎么填参数**（`OscilloscopePanel.cpp:235-242`）：

- `family = chips::familyOf(info.channelKind)`（`TrackInfo.channelKind`）
- `chipIndex = info.chipIndex`（同一份 `getTracks()`）
- `trackIndex = i`（轨道在 `getTracks()` 中的下标）
- 每帧颜色 = `slot >= 0 ? theme::scopeColor(slot) : theme::secondaryText()`（`OscilloscopePanel.cpp:1162-1165`）

**持久化与设置页**：

- 存储键 `scope.colorMode`（`SettingsStore.cpp:52`）；读写 `getScopeColorMode/setScopeColorMode`（`:495-509`）；三个枚举共用 `kColorModeNames` 一张 `{值, 拼写}` 表同时驱动序列化与解析（`:1140-1238`，首个条目即默认值 `track`，非法/空值回退首项）。
- 示波器设置页的三个枚举下拉框共用 `kColorItems` 表与 `setUpEnumCombo` 助手（`SettingsOverlay.cpp:1352-1357,1396,1559-1565`）；选项文案键为 `settings.oscilloscope.colorMode.*`（`en.lang:320-324`，`zh-Hans.lang:316-320`）；页面内对应控件 id `settings.oscilloscope.colorMode`。

### 2.4 键盘视图的数据里能拿到什么

`playback::ChannelState`（`ChipState.h:25-143`）当前字段：

- `channelKind`：来自解码器（`channelFromChip()` 写入，`ChannelFromChip.cpp:46-52`；NSF 各 addChannel 显式传入）；**新生成、尚未发声的空行可能没有**（见下）。
- `trackIndex`：对应引擎轨道下标，已有（用于 M/S），`LibvgmTrackPlayer.cpp:1218`、`NsfPlayer.cpp:1057,1469` 等填写。
- `chipName`：字符串，仅用于显示/导出文件名；**不是稳定的芯片卡片条目号**（同名设备/联动设备会混）。
- **没有 `chipIndex`**。

`TrackInfo`（`SongBackend.h:116-132`）有 `channelKind` 和 `chipIndex`；`LibvgmTrackPlayer` 把快照行与轨道一一对齐：

- 每轨优选一条实际通道状态，或造一条只有名字/`trackIndex` 的空行（`LibvgmTrackPlayer.cpp:1367-1376`）；快照约定「一轨一行」（`:1385-1389`）。
- 空行的 `channelKind` 保持 `unknown`（`ChannelState` 默认值），因此**在芯片第一次发声前，键盘行没有 family 信息**；但 `trackIndex` 仍然有效，`TrackInfo::channelKind` 在 `describeSong` 已从解码器读出（`SongBackend.h:121-126`），可用作 `unknown` 时的补充来源（如果决定这样做）。
- NSF 后端的行与轨道槽位一一对应（`NsfPlayer.cpp:1050-1071,1204-1269,1467-1469`），`channelKind` 都有值。
- 引擎对外暴露 `getTracks()`（`PlaybackEngine.h:308`，**仅消息线程**）；键盘 `paint()` 就在消息线程，与既有的 `engine.isTrackMuted()` 读取处于同一线程契约下。

## 3. 方案要素与落点

### 3.1 槽位怎么算

沿用同一个纯函数，不再为键盘写第二套映射：

```text
slot = colorSlot(keyboard.colorMode, family, chipIndex, trackIndex)
colour = slot >= 0 ? theme::scopeColor(slot) : fallback
family = chips::familyOf(channel.channelKind)  // 空行可考虑用 TrackInfo::channelKind 补
chipIndex = trackIndex 有效 ? engine.getTracks()[trackIndex].chipIndex : -1
trackIndex = channel.trackIndex
```

这样在两种设置取相同值时，同一轨/同一芯片/同一类型在两个视图得到同一个槽位；`single` 都与示波器的「单色」一致（槽位 0）。

需要讨论的边界：

1. **同一轨道对应多个键盘行**：`track` 模式按 `trackIndex` 取色。对于核心无法分通道隔离的设备，`LibvgmTrackPlayer::trackForVoice()` 会返回同一「整设备轨道」的 `trackIndex`（`LibvgmTrackPlayer.cpp:872-902`），键盘上该设备的多个通道行会**共享同一个颜色**。这与示波器（每轨一个格子，只有一种颜色）和混音器（一条轨道）的语义一致；若强行给每个键盘行一个独立槽位，就会出现「键盘的颜色与示波器的同轨颜色不同」，与「配色逻辑一致」相冲突。**建议接受共享**，并在设计文档写明；请确认是否接受（Q3）。
2. **`family` 缺失**：`channelKind == unknown`（未发声的空行、整设备轨道等）时 `familyOf` 返回 `none`，`colorSlot` 返回 `-1`。建议与示波器一致回退到 `theme::secondaryText()`；也可在 `unknown` 时尝试 `tracks[trackIndex].channelKind`（若有值），使未发声的行在按类型模式下也已有颜色（Q6）。
3. **`chipIndex == -1` / `trackIndex == -1`**：`colorSlot` 已统一回退槽位 0，无需在键盘另写分支；但这只应作为异常兜底，测试里要断言正常行拿到的是真实索引。

### 3.2 `chipIndex` 从哪里来

| 方案 | 做法 | 优点 | 缺点/风险 |
|---|---|---|---|
| **A（建议）** | 画之前用 `channel.trackIndex` 查 `engine.getTracks()[trackIndex].chipIndex` | 与示波器读取同一份数据，自动覆盖所有后端（libvgm/NSF/Fake/未来后端）；不改快照结构与任何后端；键盘本就调用引擎接口 | `KeyboardPanel` 多依赖 `engine.getTracks()`（原本已依赖 `isTrackMuted/isTrackSoloed`）；需处理索引越界与 `trackIndex < 0`）；纯行数据不再自包含，需要面板内一层小映射 |
| B | 给 `ChannelState` 增加 `chipIndex`，由各后端/`ChannelFromChip` 填充 | 行数据自包含，看图/测试方便 | 要在每个产出通道的地方重复填（`libvgm` 已有 `TrackInfo`、`NsfPlayer` 各芯片分支、空行），违反「一份数据一个来源」；漏填就是静默错色，需要额外测试守住 |
| C | 在 UI 中按 `chipName` 字符串匹配 `snapshot.chips` | 不改结构 | 同名芯片、两个同型号设备、联动设备（SSG 用父设备名）都会错；示波器已明确「不在 UI 里按名称猜」（设计文档 §4.2/D7），不应开倒车 |

**建议 A**。如果后续发现键盘里存在 `trackIndex < 0` 的真实行（当前没在常规路径上发现；现有 M/S 也是以 `trackIndex >= 0` 为前提），再评估是否补数据；调研阶段不为它修改快照。

### 3.3 绘制层怎么接入

- `keyboard::paintChannelRow()` 当前通过 `channel` 和 `paintKeys` 回调自行取色。最小改法是为每行在 `KeyboardPanel::paint()` 解析出一个 `juce::Colour`（可能为无效 sentinel 或明确 fallback），作为参数传给 `paintChannelRow`；`paintChannelRow` 再传给 `paintWave`、`paintMeter`、`paintKeyboard` 回调。符合规则 §3「跨模块只传值」。
- 也可以给 `paintChannelRow` 传一个小的 `RowColour` 值对象（例如 `channel`, `channelInk`, `hover` 等），避免以后新增元素时再扩参数；最终形状在设计阶段定。本调研不写死签名。
- `paintWave` 内的 `hover` 环与 `MOD`/`-` 占位仍使用主题色；波形曲线使用传入色，透明度规则保持现状（active 0.9 / inactive 0.35）。
- `paintKeyboard` 的按下键、黑键压暗、未按下键、琴床、音名盘都已有参数位置；把 `litKey`/`litBlack`/note 文字色改为传入色（或对比度变体）即可，几何不变。
- `paintMeter` 的轨道底色不变，填充色改为传入色，仍然不设阈值分段（「速度不是响度」，现有注释 `ContentSlot.cpp:1290-1298` 解释了为何不用红黄绿；本次不改该语义）。
- 缓存：`RowPaintCache` 的 `ShadowImage`（卡片/琴床阴影）与配色无关（用 `cardKeyShadow`），更换配色只是重画描边/填充，不需清缓存；`WavePathCache` 只缓存路径，也不需清。
- 重绘：`KeyboardPanel::lookAndFeelChanged()` 已经 `repaint()` 整页；设置变更广播会触发它，所以改下拉框后（即使暂停）立即生效。若实现时把配色模式缓存到面板成员，需要在该回调里刷新；若不缓存、在 `paint()` 每帧从 `SettingsStore` 读一次，也简单且符合示波器每帧读取的先例（`OscilloscopePanel.cpp` 的 `applySettings` 路径）。需在设计时选一种并写清。

### 3.4 设置与设置页

**新增设置**（建议）：

- 存储键：`keyboard.colorMode`（与 `scope.colorMode` 独立；符合「一个视图一个偏好」，用户也要求键盘子面板有自己的下拉框）。`getKeyboardColorMode` / `setKeyboardColorMode`；类型复用同一 `ColorMode`（或 Q1 抽出的共用枚举）。
- 序列化与解析：沿用 `SettingsStore.cpp` 的同一张 `kColorModeNames` 表；非法值/空值回退默认 `track`；写入后走 `commitStoredChange()`（同文件内已有助手）。
- 默认：**`track`（每个通道独立颜色）**，与示波器默认一致。为满足「默认值只有一个来源」：
  - 现状：示波器默认仅隐含在 `kColorModeNames[0] = track` 与 `scopeModeFromSpelling()` 的首项回退中，`SettingsDefaults.h` 的 `scope` 命名空间没有 `defaultColorMode`。
  - 建议在 `SettingsDefaults.h` 定义一个**共享** `defaultColorMode = track`（放 `settings::colour` 或 `settings::keyboard/scope` 二选一，但两处都要指向同一个常量，不能各写一份）；两个 getter 的 fallback、字符串表首项与测试都引用它，并加断言/测试验证「表首项 == 默认值」。
  - 因为 `SettingsDefaults.h` 目前不 include 任何头文件，而 `ColorMode` 定义在 `playback/TrackScope.h`（且 `TrackScope.h` 又 include `SettingsDefaults.h`，会形成循环），要落地这个常量需先把 `ColorMode` 挪到一个小而独立的头文件（例如 `playback/ChannelColourMode.h` 或不依赖其他模块的颜色定义头），让 `SettingsDefaults.h` 与 `TrackScope`/键盘代码都能 include。这是 Q1 的一部分。
- 默认值与示波器的关系：两处的初始值都等于共享默认 `track`；之后用户各改各的，互不影响（Q2 确认）。

**键盘设置页（`KeyboardSettingsPage`，`SettingsOverlay.h:385-411`、`SettingsOverlay.cpp:1102-1330`）**：

- 在现有 5 个控件之外新增第 6 个：`ComboBox`，组件 id `settings.keyboard.colorMode`，四项与示波器一致（`family`/`chip`/`single`/`track`，顺序、文案、映射同 `kColorItems`）。`onChange` 写 `SettingsStore::setKeyboardColorMode()`；`refresh()` 选回当前值；`refreshLanguage()` 更新标签/选项文本；`lookAndFeelChanged()` 已重绘。
- 建议**复用同一张选项表与枚举助手**：目前 `kColorItems` 是 `SettingsOverlay.cpp` 匿名命名空间内的表，建议提成文件内共用（或设置页之间共用），否则第二次手抄四行选项会带来顺序不一致的风险（规则 §4/§13）。
- 版式：当前 `KeyboardSettingsPage::resized()`（`SettingsOverlay.cpp:1267-1306`）是「caption 在上、控件在下」的纵向堆叠。按现有尺寸算，键盘页内容可用高度约为 `660 - 36(padding) - 44(footer) - 34(title) - 64(heading) = 482 px`；现有控件与底部提示占用约 `396 px`，余量约 `86 px`；新增一行（间距 12 + caption 18+4 + 控件 32）约 `66 px`，**理论上 660 px 面板高度内放得下（余约 20 px）**，但需实现后用深/浅与中文/英文截图确认无裁切；若某语言 caption 换行或底部 hint 需要更高，再考虑微调间距或页面布局。位置建议放在「Middle C is」之后、「Keyboard refresh rate」之前（与音高相关设置相邻）；也可放最后，等确认（Q8）。
- 文案：新增 `settings.keyboard.colorMode` 作为该下拉框的标签（候选「键盘配色 / Keyboard colours」，或「键盘颜色 / Keyboard colour」），以及提示 `settings.keyboard.colorModeHint`（若沿用其它页的说明风格）。选项文案目前叫 `settings.oscilloscope.colorMode.*`（「按通道类型 / 按芯片 / 单色 / 每个通道独立颜色」），键盘若直接引用键名会显得归属混乱；建议改为共用文案键（如 `settings.channelColour.*` 或 `settings.colorMode.*`）并同步旧页面与测试，或者不重命名而复用同一组键；这属于 Q7。

## 4. 对比度与可读性核查（实测计算）

`theme::scopeColors` 是为示波器格子（波形描边）设计的，32 色在浅/深两套主题里都彼此可区分，但并未按「背景填充/小号文字」的对比度约束挑选。按 `Theme.cpp` 里的实际色值计算 WCAG 相对亮度对比度（公式：`(L1+0.05)/(L2+0.05)`），用于键盘页各基础色：

| 画到哪 | 主题 | 32 色中最小 | 中位 | 低于 3:1 的个数 | 最差的槽位（按示波器槽位号） |
|---|---|---|---|---|---|
| 键上圆盘/标签底 `keyWhite` | Light | 2.84 | 4.68 | 1 | 18、21、23、8、1 |
| 键上圆盘/标签底 `keyWhite` | Dark | **1.86** | 4.45 | 3 | 19、14、25、22、27 |
| 响度条槽 `track` | Light | **2.08** | 3.42 | 11 | 18、21、23、8、1 |
| 响度条槽 `track` | Dark | **1.74** | 4.16 | 6 | 19、14、25、22、27 |
| 卡片 `card`（波形窗口底约 `card.darker(0.05)`） | Light | 2.84 | 4.68 | 1 | 18、21、23、8、1 |
| 卡片 `card` | Dark | 2.33 | 5.56 | 1 | 19、14、25、22、27 |

作为对照，现行的 `theme::accent()` 对比度：Light 对 `keyWhite` 3.65:1、对 `track` 2.67:1；Dark 对 `keyWhite` 4.42:1、对 `track` 4.13:1。

结论与需要拍板的地方（Q5）：

- **波形曲线**：示波器已经在用同一组色画描边，属于图形而非正文；可原样使用 32 色（active 0.9 / inactive 0.35 的透明度规则不变）。
- **按下的琴键**：整块填充面积大，即使对比度低也能靠「与未按键/琴床的相对形状、1 px 下沉、顶部内阴影、底部亮线」辨认；但 `darker(0.22)` 在浅色主题里会把已经偏深的颜色压得更接近黑键，在深色主题里把浅色压暗后的效果也与现有 accent 不同，需用浅/深各 32 色截图确认。
- **键上/离键音名的小号粗体文字**（9–11 px）：在 `keyWhite` 底上，深色主题槽位 19（`#5854de`）只有 1.86:1，明显低于可读文字；还有少数 < 3–4.5。需要选择处理方式：
  - **A. 原样使用通道色**：最忠于「同一组颜色」，但个别颜色上的音名会很难看清。
  - **B. 只对文字做对比度保护（推荐候选）**：标签底板保持 `keyWhite`，文字颜色由通道色派生一个在 `keyWhite` 上至少达到约定比值（例如 ≥ 4.5:1，向上/向下调明度直到达标，保持色相）的「通道墨色」；在 `Theme` 中提供纯函数（如 `channelInkFor(colour, background)`），可单测各主题 32 色达标。这样既保留通道色相，又保住可读性。
  - **C. 文字直接用 `primaryText` / `secondaryText`，只有填充/键/条用通道色**：最稳，但「键上的字」不再随通道变色，视觉关联弱一些。
- **响度条**：条高约 16 px、宽 96 px，若干通道色在 `track` 槽上对比度低于 3:1（浅色 11/32、深色 6/32）。可接受的选项：沿用通道色并接受；或在条外沿加 1 px 通道色描边/槽边线；或对填充色做同样的对比度保护（让条在槽上更显眼）。需要用户选择。
- **离键箭头/圆盘**：箭头是对比度较低时代替可见琴键的提示，建议随通道色并用描边或光晕保证可见；圆盘文字同样走 Q5 的选项。

## 5. 架构与命名决策

### 5.1 共用映射放哪、叫什么

目前三个名字都带 scope：

- `playback::scope::ColorMode` / `colorSlot()` / `kScopeColorCount`（`TrackScope.h:40,51,220`、`TrackScope.cpp:404-431`）
- `theme::scopeColor(int)`（`Theme.h:167`）
- `Palette::scopeColors[32]`（`Theme.h:114`）

搜索范围（`plugin/Source` + `plugin/Tests`）：`ColorMode` 共 79 处引用、9 个文件；`theme::scopeColor` / `kScopeColorCount` / `scopeColors` 共 22 处引用、6 个文件。`scopeTile`/`scopeGrid` 是示波器专用表面色，不在此列、不需改名。

| 方案 | 内容 | 代价/风险 |
|---|---|---|
| **A（推荐）** | 把 `ColorMode`、映射函数、计数常量抽到独立小头/源（例如 `playback/ChannelColours.{h,cpp}`，名字未定），`scope::ColorMode` 等处全部改为共用名；`theme::scopeColor/Palette::scopeColors` 改为共用名（如 `channelColor` / `channelColors`）或至少改注释。作为纯重构单独提交，不改行为 | 触及 9 个文件约 79 处 + 主题 6 个文件，diff 较大但机械；一次性改完后键盘与示波器共用真实姓名；也顺便让 `SettingsDefaults.h` 能 include 类型化默认值 |
| B | 保留 `playback::scope::*` 与 `theme::scopeColor` 现名，键盘直接 include/调用，只更新注释 | 改动最小；但 `scope` 命名空间给键盘用、`scopeColor` 给键盘取色，读者会疑惑；`SettingsDefaults.h` 仍无法直接引用 `ColorMode` |

建议选 A，理由：键盘不是「顺便」用一次，而是整个视图 32 色都依赖它；规则 §1 要求名字说明是什么，而 `scope` 现在说明的是历史实现而非当前用途。如果不想在本轮做迁移，B 也能工作，只是把命名债留给下一次。无论 A/B，都要在 `Theme.h` 与 `TrackScope.h` 的注释里写清「这份 32 色现在是示波器与键盘共用」并把备忘转正。另见 Q4/Q5 的文字/条对比度辅助函数也要放在同一处（`Theme` 或共用颜色模块），避免散落。

### 5.2 哪一处读设置、哪一处算槽位

- 面板在 `paint()`（或 `refresh` 等价路径）读取一次 `keyboard.colorMode`，然后按行算槽位与颜色。
- 建议把「行 → (family, chipIndex, trackIndex)」的解析留在 `KeyboardPanel` 的私有辅助里（因为它需要 `engine.getTracks()`），把纯映射交给共用的 `colorSlot()`；测试即可通过 `colorSlot` 纯函数 + harness 对面板实际槽位的查询来覆盖。不要复制一份映射到 `KeyboardRowPaint` 里。
- 如果希望像示波器一样给 harness 增加查询，可参考 `assert engine scopeSlot.<n>`（`OscilloscopePanel` 已有 `colourSlotForTrack()`，`OscilloscopePanel.cpp:622-633`）新增类似 `keyboardSlot.<row>`（或按 `trackIndex`）的面板公开只读方法；这会为「按芯片/按通道/单色/按类型」四个模式与设置切换提供脚本断言，而不只靠截图。

## 6. 测试与验证计划（供后续设计细化）

- **核心单测**（`vgm_core_test`）：
  - `keyboard.colorMode` 默认 = `track`（并与 `scope.colorMode` 默认同一个常量）、round-trip（四值）、非法/空字符串回退 `track`、与 `scope.colorMode` 互不影响、reset to defaults 恢复。
  - 共用颜色映射：如果从 `scope` 改名，原有 `colorSlot` 断言全部保留；补键盘取色映射的边界（`family none`、`chipIndex -1`、`trackIndex -1`、超过 32 回绕、同轨多行共享槽位）。
  - 若做 Q5 的对比度保护：纯函数对两套主题 32 色在 `keyWhite`（及需要的 `track`）上达到约定比值；固定断言而非只截图。
- **harness（`vgm_app_test`）**：
  - 键盘设置页：`settings.keyboard.colorMode` 存在、默认选中「每个通道独立颜色」；改为 `chip`/`family`/`single` 后写回 store；关闭后回到键盘页，面板实际槽位随设置变化；中/英文与 `language.txt` 更新；暂停时切换立即重绘对应颜色（通过槽位查询断言，而非像素）。
  - 键盘页脚本：加载含多芯片/多样例的曲子（可复用 `fod_hopeless.nsf` 或带多芯片的 VGM），分别断言每行槽位与 `colorSlot` 期望一致、同设置下与示波器同一轨槽位一致、无轨/总混音降级不影响键盘（键盘本身不降级）。
  - 截图：`keyboard-shot.txt` 扩展为一组截图（浅/深 × 四种模式，至少含按下键、节拍条、波形与离键箭头可见的帧），用眼睛检查对比度、黑键压暗、音名与长通道名/中文标签是否可读；设置页截图确认新行无裁切。
- **回归**：现有 `keyboard-shot`、`settings-shot`、`language.txt`、`oscilloscope-*.txt` 与全量 `ctest` 通过；颜色字面量自检保持为空（所有颜色来自 `theme::`）。
- **未做/不测**：不做像素级颜色断言（规则 §7.5）；不做多主题配色数值的「审美」自动判断，只做对比度数学下限与人工看截图。

## 7. 风险与注意点

1. **对比度**：见 §4，是本次最需要在实现前定的取舍，不能只靠「示波器能用所以键盘也能用」——示波器用 2 px 粗线画波形，键盘还要画 9–11 px 文字与 16 px 高的条。
2. **默认值双来源**：新增 `keyboard.colorMode` 时若不把默认收进 `SettingsDefaults.h`，会出现两处 `track` 字面量/两张表首项；还有 `SettingsDefaults.h` 无法直接引用 `ColorMode` 的 include 依赖问题（§3.4）。
3. **`track` 模式多行同色**：非隔离设备的多个通道行共享同一轨道号（§3.1），这不是 bug，而是与示波器/混音器的一致；若产品预期「键盘每行必须不同色」，需要另立规则并接受跨视图不一致，必须在设计文档写清。
4. **刷新与缓存**：配色改动依赖设置广播→`sendLookAndFeelChange()`→`KeyboardPanel::lookAndFeelChanged()` 的整页重绘；若后续有人把 `lookAndFeelChanged` 改成只按差异重绘或缓存配色模式，必须同步更新（建议把配色模式纳入面板刷新/签名决策或明确注释）。`WavePathCache`/`ShadowImage` 与颜色无关，不要误清缓存导致性能回退（参考 `docs/issue/2026-10-26-keyboard-view-gpu-cost.md`）。
5. **没有第二组 32 色**：必须复用 `Palette::scopeColors`/同一访问器，不要复制创建键盘专属 32 色（备忘与 §13）；`scopeTile/scopeGrid` 仍只给示波器。
6. **可访问性**：颜色不能是唯一识别依据；图标、名称、音高文字、M/S 形状仍保留（现有键盘已如此），配色改动不应删掉这些。
7. **UI 文案宽度**：新下拉框标签按中/英/其它语言检查（项目规则要求按最长翻译估算，面板当前 660 px 余量约 20 px，必要时调整行距或布局）；不要用单行自动压缩把字压扁。

## 8. 待决策问题（请逐条回复选 A/B/… 或补充）

| # | 问题 | 选项与建议 |
|---|---|---|
| **Q1** | `ColorMode`/`colorSlot`/32 色访问器的共用命名 | **A（建议）**：抽到共用颜色模块并改名为通道/键盘通用名，`theme::scopeColor`/`Palette::scopeColors` 同步改名或至少改注释与文档，作为纯重构提交；**B**：保留 `playback::scope::*` 与 `theme::scopeColor`，键盘直接使用并补注释。A 更干净，B 改动最小 |
| **Q2** | 键盘配色设置是否独立于示波器配色 | **A（建议）**：独立 `keyboard.colorMode`，默认同为 `track`，两者互不影响（用户描述是「键盘子面板也加上」）；**B**：两视图共用一个设置（改一处两处都变）。默认值无论哪种都放在 `SettingsDefaults.h` 的共享常量里 |
| **Q3** | `track` 模式下同一轨道多个键盘行共享颜色（无法按通道隔离的设备） | **A（建议）**：接受共享，完全复用示波器 `colorSlot(trackIndex)` 语义；**B**：键盘按「行序号」取色以保证每行不同，但会与示波器同轨颜色不一致 |
| **Q4** | 哪些元素纳入通道色 | 必选：波形曲线、按下琴键（白/黑）、响度条填充。可选请确认：① **波形悬停环**（建议保留 `accent`，表示可拖拽交互）；② **离键箭头/光晕/圆盘**（建议随通道色，因为它代表该通道当前音，但非键盘上的键）；③ **按下键底部亮线与键上音名文字**（见 Q5）；④ 其它（组头、图标、M/S、卡片、平移箭头）是否保持主题色（建议保持） |
| **Q5** | 低对比度颜色如何处理（尤其是音名文字与响度条） | **A**：全部原样使用 32 色，接受个别颜色上的低对比度；**B（建议候选）**：填充/琴键/波形用原色，小号文字（音名）做对比度保护（派生保持色相的「通道墨色」在 `keyWhite` 上达到约定比值，如 ≥4.5:1），响度条视截图再决定是否同样保护或加描边；**C**：文字固定用 `primaryText`/`secondaryText`，仅填充/键/条随通道色。请选择并给出可接受的最低对比度（若选 B/C） |
| **Q6** | `family` 模式下行 `channelKind == unknown` 时的处理 | **A（建议）**：尽量用 `tracks[trackIndex].channelKind` 补全（低成本、未发声的行也有颜色），仍为 `none` 时回退 `theme::secondaryText()`，与示波器一致；**B**：直接回退 `secondaryText()`，不补全；**C**：回退 `theme::accent()`（保持键盘旧观感） |
| **Q7** | 选项文案与文案键 | 标签新增 `settings.keyboard.colorMode`（建议「Keyboard colours / 键盘配色」）。四个选项文字：**A（建议）**：从 `settings.oscilloscope.colorMode.*` 改成共用的新键（如 `settings.channelColour.*`）并同步改示波器页与测试；**B**：键盘直接复用现有的 `settings.oscilloscope.colorMode.*` 键，不重命名；**C**：键盘新建一份自己的四个键（会有内容重复，不推荐） |
| **Q8** | 键盘设置页中下拉框的位置 | **A（建议）**：放在「Middle C is」之后、「Keyboard refresh rate」之前；**B**：放在「Keyboard refresh rate」之后（最靠近底部 hint）；**C**：放在页面最上方（音域设置之前）。如无特别偏好，按 A 并在实现后用截图核对 660 px 面板内的排版 |

附带需确认的一个小点（Q4 的子项）：键盘类型图标当前是 `primaryText(0.75)`，M/S 仍是红/琥珀色；本次是否只改上述彩色元素、让图标保持中性色（建议是），以免颜色过多掩盖图标识别。

### 8.1 已确认决策（2027-01-02）

用户确认：Q1、Q2、Q3、Q4、Q8 按推荐；Q5、Q6、Q7 先听建议再确认，最终按建议执行。设计细节以 `docs/desgin/2027-01-02-keyboard-colours.md` 的 D1–D8 为准，摘要如下：

| # | 最终结论 |
|---|---|
| **Q1** | 共用命名：`ColorMode` / `kChannelColorCount` / `channelColorSlot()` 抽到 `playback/ChannelColors.{h,cpp}`；`Palette::channelColors` + `theme::channelColor()`；`scopeTile`/`scopeGrid` 保留；作为纯重构单独提交 |
| **Q2** | 独立设置 `keyboard.colorMode`，默认与 `scope.colorMode` 同为 `track`；默认值统一来自 `SettingsDefaults.h` 的 `settings::color::defaultMode` |
| **Q3** | `track` 模式复用 `channelColorSlot(trackIndex)`；不能按通道隔离的设备多行共享颜色，与示波器/混音器一致 |
| **Q4** | 每行原先使用 `theme::accent()` 的通道元素全部改为该行通道色：波形曲线、波形窗悬停内外环、按下的白/黑键、键上/离键音名文字与圆盘文字、离键箭头/光晕、响度条填充；M/S、图标、组头、卡片、页面平移箭头与按下键按压质感（`onAccent` 底部亮线/阴影、圆盘底/边框）保持主题角色色 |
| **Q5** | 采用可读性下限（专业 UI 建议）：不改 32 色表，按实际承载底色与 alpha 合成用 `theme::readableColor()` 做最小混合；小号文字（键上/离键音名）≥ **4.5:1**，非文字图形（波形、按下键、响度条、悬停环、离键箭头）≥ **3:1**；非活动/淡化图形维持既有透明度 |
| **Q6** | `family`：先 `familyOf(channel.channelKind)`，`unknown` 时用同轨 `TrackInfo::channelKind` 补全；仍为 `none` 回退 `theme::secondaryText()`（与示波器一致）；`chipIndex` 取 `engine.getTracks()[trackIndex].chipIndex`（不新增 `ChannelState` 字段） |
| **Q7** | 选项文案改为共享键 `settings.colorMode.{family,chip,single,track}`，示波器与键盘共用同一张表与枚举助手；键盘新标题 `settings.keyboard.colorMode`（Keyboard colours / 键盘配色）+ tooltip；示波器标题保持 `settings.oscilloscope.colorMode`（Waveform colour / 波形配色） |
| **Q8** | 下拉框放在「Middle C is」之后、「Keyboard refresh rate」之前；不加说明段落（垂直余量约 20 px），实现后截图复核 |

设计文档与原型已产出：

- 设计：`docs/desgin/2027-01-02-keyboard-colours.md`（含 D1–D8、模块/函数/设置键契约、可读性表、里程碑 M0–M5 与测试计划）
- 原型：`docs/desgin/2027-01-02-keyboard-colours-prototype.html`（无头 Chrome 自检通过：四模式槽位、两主题/两语言、设置页键盘子页、对比度开关与交互；待人工评审）

## 9. 下一步

1. ~~用户回复 Q1–Q8（及 Q4 子项）→ 拍板方案~~ **已完成**（见 §8.1）。
2. ~~更新设计文档与原型~~ **已完成**（`docs/desgin/2027-01-02-keyboard-colours.md` 与 `...prototype.html`）；等待用户评审原型。
3. 评审通过后按设计文档 M1–M5 编码：
   - ① 纯重构（Q1 的共用模块/命名 + `SettingsDefaults.h` 默认值，先保证既有 65 项 `ctest` 不变）；
   - ② `keyboard.colorMode` 存储与单测；
   - ③ 键盘绘制接入通道色与可读性下限（§3.3/§3.4）；
   - ④ 键盘设置页下拉框 + 共享文案键/语言；
   - ⑤ harness 断言与截图核验；
   - ⑥ README / 设计文档 / 备忘状态同步。
4. 按项目规则：每步后跑 `uv run --project tools toybox-build --test --no-deploy`；界面改动用 `vgm_app_test` 截图人工检查（不要启动有窗口的 GUI）。

---

**调研依据**：本次读取了 `ContentSlot.{h,cpp}`、`KeyboardRowPaint.{h,cpp}`、`KeyboardRowLayout.{h,cpp}`、`KeyboardLayout.{h,cpp}`、`Theme.{h,cpp}`、`TrackScope.{h,cpp}`、`OscilloscopePanel.cpp`、`ChipState.h`、`SongBackend.h`、`LibvgmTrackPlayer.cpp`、`NsfPlayer.cpp`、`SettingsDefaults.h`、`SettingsStore.{h,cpp}`、`SettingsOverlay.{h,cpp}`、相关 `en.lang`/`zh-Hans.lang` 及 `docs/desgin/keyboard-view-design.md`/`keyboard-visual-refinement.md`/`2027-01-01-oscilloscope-panel.md`/`docs/memo/2027-01-01-keyboard-page-shared-32-colours.md`。对比度为按 `Theme.cpp` 色值计算的 WCAG 相对亮度比，仅作工程判断依据。

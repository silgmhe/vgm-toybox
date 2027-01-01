# 示波器面板（逐轨实时波形）：调研

> 日期：2027-01-01
> 分支：`feature/oscilloscope-panel`（基于 `master` `3dd0668`，v0.12.0）
> 范围：把内容区的 `Oscilloscope` 占位页（`ContentView::oscilloscope`）做成逐轨实时音频波形面板；界面原型参考 FamiStudio 的示波器视频导出（任务附件截图），参考源码 `reference/FamiStudio`
> 状态：**调研完成，未开工**；设计与决策待确认
> 实测：本地 `build/plugin/vgm_mixer_test.exe` 对 `test_file/VRC7/08 City of Birthday.vgz`（1 s）输出 19 轨 / 2 芯片；逐轨首 0.5 s 电平数据见 §3.6

## 0. 结论先行

**功能可行，而且核心条件已经具备：混音模式下的每一轨在 `PlaybackEngine::mixTracks()` 里本来就被单独渲染成独立缓冲区，示波器只需要在音频线程顺手拷贝到逐轨环形缓冲，不需要新的后端能力、不需要重做分轨混合。**

- **现有基础**
  - `PlaybackEngine::mixTracks()` 在两种分轨路径下都拿到了「一轨一条缓冲」：
    - `multiInstance`（libvgm、FakeBackend）：每轨一个播放器，`player.render()` 逐轨产出（`PlaybackEngine.cpp:2131-2137`）；
    - `inPlaceChannelMix`（NSF）：一次 `renderTracks()` 产出所有轨道的交错缓冲，再拆成逐轨左右声道（`PlaybackEngine.cpp:2088-2110`）。
  - 引擎已经有一个**总混音**示波器环（`captureScope` / `readScope`，`PlaybackEngine.cpp:2325-2394`）：无锁 `std::atomic<float>` 环形缓冲，音频线程写、UI 线程读，测试见 `PlaybackEngineTest.cpp:2562-2584`。它目前**没有 UI 消费**，而且只抓 `buses[0].left` 的最终输出、容量固定 12000 个采样（`PlaybackEngine.h:644-648`、`PlaybackEngine.cpp:1668-1673`）。把它扩展为「逐轨」在模式上是现成的。
  - `ContentView::oscilloscope` 的入口、视图切换、卡片外框和刷新定时器都已存在；当前 `ScopePanel` 只是 10 行占位（`ContentSlot.cpp:1500-1510`）。
- **FamiStudio 的参考方式要拆成两半来看**
  - 它的**视频导出**是离线管线：先为每条通道渲染整首歌的独立 WAV，再逐帧生成元数据，按元数据里的触发点从整段 WAV 中取窗绘制（`VideoFileBase.cs:269-302`、`VideoFileOscilloscope.cs:42-77`）。
  - 它的**实时工具栏示波器**只显示**整首歌混音后的单路波形**（`AudioPlayer.cs:145-147`、`OscilloscopeGenerator.cs`），不是逐轨矩阵。
  - 我们要做的是「**实时 + 逐轨**」，FamiStudio 没有现成的实时逐轨版本。可以借用的是：**网格布局与视觉语言**、**触发对齐算法**（`PeakSpeedTrigger` / `RisingEdgeTrigger`）、**取窗与归一化公式**、**静音轨画平直线**；不能照搬它的离线分轨预计算架构。
- **五个必须在设计阶段定下来的差异点**
  1. **捕获语义**：混音器的推子/静音/独奏/声像是否影响示波器波形（捕获点选在增益前还是增益后、声像前还是后）；
  2. **直流偏移**：部分轨道的静态输出不是 0（既有测试明确写道 2A03 三角波在长度计数器耗尽后停在常数值上，`PlaybackEngineTest.cpp:2100-2101`）；直接以零为中心画会让「静音轨」变成一条偏移的直线；
  3. **混音器关闭的降级**：`renderPlainPlayer()` 只有一个未隔离的播放器（`PlaybackEngine.cpp:1656-1663`、`2067-2077`），此时拿不到逐轨数据，需要明确的降级或提示；
  4. **各轨电平差异大**：实测同一首歌 19 轨里有 11 轨为 0，有声轨 RMS 从 0.0044 到 0.2095（约 47 倍）；固定满幅刻度会让安静轨几乎看不见，逐轨自动归一化又必须防止把底噪放大成「大波浪」；
  5. **主题与刷新率**：FamiStudio 的配色/渐变是写死的深色设计，本项目颜色**只能来自 `theme::`** 且要同时支持浅色/深色；UI 刷新率默认 15 Hz（`SettingsStore.cpp:406-409`），不是 FamiStudio 视频的 50/60 fps。
- **不做的（本次调研范围外，需确认）**：视频编码、逐轨回放/导出、频谱。示波器只是实时界面。

## 1. 需求与界面原型拆解

附件截图（FamiStudio 示波器视频导出的一帧）：

- 画面是 **4 列 × 3 行的等大卡片网格**（12 条通道）。
- 每格左上角：通道类型图标 + 文字标签，格式是「通道名（扩展名/芯片名）」，例如 `FM 2 (VRC7)`、`方波 1 (EPSM)`；
- 每格中央是**彩色、较粗、平滑**的波形曲线；安静/静音的通道保留卡片，画一条**水平直线**（例如截图里的 `FM 2 (VRC7)`、`FM 1 (EPSM)`），不是隐藏；
- 每格背景是深色底加轻微渐变，格与格之间用深色细线分隔；波形纵向居中；
- 画面左下角是作品名/作者，右下角是 FamiStudio 水印——这两项属于视频封面/署名，**我们的面板不需要**，窗口里已有曲目信息卡片。

映射到本项目的界面：

- 示波器是内容区三视图之一（`Mixer / Keyboard / Oscilloscope`，`ContentSlot.h:26-31`、`ContentSlot.cpp:85-90`）。内容区本身是一张卡片，外框、圆角、底色由 `ContentSlot::paint()` 负责（`ContentSlot.cpp:1826-1846`），面板只需画卡片内部；这与 FamiStudio 整帧输出不同。
- 内容区高度受限：`PlayView.cpp:103-135` 给曲目信息卡、芯片卡、走带分配空间后，内容区至少 `ContentSlot::minHeight = 170`。因此布局要能适应窄/矮尺寸并处理轨道多于一屏的情况（纵向滚动），不能假设 16:9 全画幅。
- 需要同时支持主题的浅色与深色两套调色板（`Theme.h` 的 `Palette`）；FamiStudio 截图只能作为排版与图层关系的参考，具体颜色必须落在 `theme::`。

## 2. FamiStudio 参考实现

### 2.1 两条互不相同的管线

| 管线 | 入口 | 数据来源 | 显示对象 |
|---|---|---|---|
| 实时工具栏 | `AudioPlayer::AudioBufferFillCallback`（`AudioPlayer.cs:145-147`）→ `OscilloscopeGenerator.AddSamples` | 正在播放的块（整首歌混音） | 单路示波器（工具栏控件 `Oscilloscope.cs:17-55`） |
| 视频导出 | `VideoFileBase::InitializeEncoder`（`VideoFileBase.cs:204-370`）→ `VideoFileOscilloscope.Save`（`VideoFileOscilloscope.cs:8-87`） | 每通道离线渲染整首歌的 WAV + 逐帧 metadata | 多格示波器画面（附件截图） |

### 2.2 视频导出的数据准备

- 只为 `ChannelMask` 选中的通道创建 `VideoChannelState`，标签取 `channel.NameWithExpansion`（`VideoFileBase.cs:242-261`）。
- **每条通道单独跑一次整曲渲染**：`new WavPlayer(..., 1L << state.songChannelIndex, threadIndex).GetSongSamples(...)`（`VideoFileBase.cs:269-287`）；立体声再降成单声道；随后建立该通道的 `PeakSpeedTrigger`，并记录该通道的 `maxAbsSamples`。
- 各通道的显示幅度按**全曲最大峰值**做相对缩放，再开平方压缩差距：

  ```csharp
  oscScale = sqrt(globalMaxAbsSample / maxAbsSamples[i]) * (32768.0f / globalMaxAbsSample);
  ```

  （`VideoFileBase.cs:298-302`；全曲无信号的通道 `oscScale = 1.0`。）
- 逐帧 metadata（`VideoMetadataPlayer`，`VideoFileBase.cs:658-724`）记录每帧起始采样偏移 `wavOffset`、该帧可用的仿真触发值（无则 `TRIGGER_NONE`）、音符/乐器信息；视频取窗以帧为步进：`oscFrameWindowSize = SampleRate / FPS`，展示窗 `oscRenderWindowSize = oscFrameWindowSize * OscWindow`（`VideoFileBase.cs:367-368`，`OscWindow` 默认 2，`Project.cs:2825`）。

### 2.3 取窗、触发与幅度

`VideoFileBase.UpdateOscilloscope`（`VideoFileBase.cs:43-106`）的规则：

1. 新触发点 `newTrigger`：
   - 仿真给出（`>= 0`）：换算为全曲绝对采样位置；
   - `TRIGGER_NONE`（`-2`）：用 `PeakSpeedTrigger` 在当前帧的 `oscFrameWindowSize` 范围内分析波形找触发（`OscilloscopeTriggers.cs:85-127`）；
   - 没找到：沿用上一帧的 `lastTrigger`（`state.lastTrigger`），避免画面乱跳；
   - `TRIGGER_HOLD`（`-1`）：等待有效触发，保持上一触发点（`NesApu.cs:235-236`）。
2. 展示窗以触发点为中心：`start = trigger - oscRenderWindowSize / 2`，取 `oscRenderWindowSize` 个采样；越界按 0（`VideoFileBase.cs:93-99`）。
3. 归一化坐标：`x = i / (N - 1)`，`y = clamp(samp / 32768.0f * oscScale, -1, 1)`（`:97-98`）。
4. 渲染：对每格做变换 `(0, 格高/2, 格宽, -格高/2)`，用 `DrawNiceSmoothLine(geometry, color, thickness)` 画平滑粗线（`VideoFileOscilloscope.cs:63-65`；该平滑线实现见 `GLGraphicsBase.cs:2302+`，只被示波器/钢琴卷帘视频用）。
5. 实时生成器（单路工具栏）用同一套思路，但窗口等于当前块长、幅度固定 `SampleScale = 1.9`、样本环 16384，`|sample| > 1024` 才认为有非零数据，否则画水平直线（`OscilloscopeGenerator.cs:12`、`:34-35`、`:165-186`；`Oscilloscope.cs:27-43`）。

**触发算法**（`OscilloscopeTriggers.cs`）：

- `RisingEdgeTrigger`（`:65-83`）：从当前块起点找「由 `<= 0` 变为 `> 0`」的上升过零点；
- `PeakSpeedTrigger`（`:85-127`）：在每个过零点之后找下一个正峰值，按「到峰值时间最短」选择一个作为触发点（基于 SidWizPlus 的思路），对稳定波形显示更稳。
- 实时生成器默认使用 `PeakSpeedTrigger`（`OscilloscopeGenerator.cs:40`），环形缓冲检测失败时退回当前块起点（`:136-144`）。
- 这些触发都是**对实际输出采样**做纯波形分析；仿真触发只是 FamiStudio 对 NES APU 及扩展芯片的额外优化，不是必需条件。我们的 `ITrackPlayer` 接口没有提供逐通道相位触发（`SongBackend.h:183-290`），所以波形分析触发是后端无关的可行方案。

### 2.4 视频版布局、颜色与可调参数

- 列数/行数：`numCols = min(OscColumns, 通道数)`，`numRows = ceil(通道数 / numCols)`，每格等宽等高（`VideoFileOscilloscope.cs:13-20`）；
- 每格：深色渐变底、波形、左上角图标 + 名称（`:38`、`:57-74`）；网格分隔线 `:79-84`；
- 颜色模式（`OscilloscopeColorType`，`VideoFileOscilloscope.cs:90-108`）：`None` / `Instruments` / `Channel`，默认 `Instruments`；按音符事件取色并向后延伸到下一个音符，再进行 5 帧平滑混合（`VideoFileBase.cs:108-202`）。颜色具体来自 FamiStudio 工程的乐器/通道颜色，**我们这边没有等价的逐音符颜色数据**；
- 导出对话框参数（`ExportDialog.cs:478-481`）：
  - 列数 1..5；未设置时默认 `max(1, ceil(有效通道数 / 8))`（`VideoFileBase.cs` 的 `VideoExportSettings.OscNumColumns`）；
  - 示波器窗口长度 `OscWindow` 1..4 帧（60 Hz 下 16.7–66.7 ms，默认 2 帧 ≈ 33.3 ms）；
  - 线宽 `OscThickness` 2..10，步长 2；
  - 颜色模式 3 种。

**对 FamiStudio 的结论**：它的实时路径是单路、视频路径是离线逐轨。附件截图是后者；我们把它变成实时逐轨矩阵，必须自己解决实时数据抓取、逐轨增益/直流处理与 UI 刷新，而视觉规则和触发算法可以直接借鉴。

## 3. 我们的现状与可复用件

### 3.1 视图入口与占位面板

| 位置 | 现状 |
|---|---|
| `ContentSlot.h:26-31`、`ContentSlot.cpp:85-90` | `ContentView::oscilloscope` 已是合法视图，视图 id `"oscilloscope"`，文案键 `view.oscilloscope`，菜单/快捷键/持久化都走 `contentViews()` 表 |
| `ContentSlot.cpp:1500-1510` | `ScopePanel` 是嵌套的占位组件，只画一行 `visualiser.scopePlaceholder` 文本 |
| `ContentSlot.cpp:1547-1551`、`1571-1594` | 构造时创建并 `addChildComponent`；`setView()` 只切换可见性；`setStateCaptureWanted(view == keyboard)` 只给键盘页开状态捕获 |
| `ContentSlot.cpp:1787-1798`、`1863-1878`、`1880-1926` | `refresh()` 与 `timerCallback()` 分别被无头 harness 和定时器调用，最后都落到 `refreshChipState()`；新面板需要自己的刷新路径并同时从这两处驱动（headless harness 没有消息循环） |
| `ContentSlot.cpp:1800-1805`、`1807-1824`、`1848-1861` | 语言切换、换歌、尺寸变化钩子都已就位 |
| `plugin/assets/i18n/en.lang:222`、`zh-Hans.lang:218` | `view.oscilloscope` 文案存在 |
| `ContentSlot.cpp:1507` 与 `plugin/assets/i18n/*.lang` | **小缺口**：`visualiser.scopePlaceholder` 在语言文件里没有定义；另有未使用的 `visualiser.scopeIdle`（`en.lang:232`、`zh-Hans.lang:228`）。实现时应清理/替换占位键，不要留下无定义的文案键 |

### 3.2 逐轨音频在哪里产生

`PlaybackEngine::mixTracks()`（`PlaybackEngine.cpp:2079-2186`）是唯一同时看到**每一轨独立信号**的地方：

| 构建模式 | 条件 | 每轨信号来源 | 能否做逐轨示波器 |
|---|---|---|---|
| `multiInstance` | 混音开，后端隔离方式为多实例（libvgm、FakeBackend） | `player.render()` 写入 `mixLeft/mixRight`（`:2131-2137`） | 能，在循环里捕获 |
| `inPlaceChannelMix` | 混音开，后端为 NSF 的单遍模式 | `renderTracks()` 交错缓冲拆成 `inPlaceLeft/Right`（`:2088-2110`） | 能，在循环里捕获 |
| 混音关闭（plain player） | `mixerEnabled == false` | `renderPlainPlayer()` 只渲染一个全混播放器（`:2067-2077`） | **不能**，无逐轨隔离 |
| 单轨/不可隔离轨道 | `SilentTrackPlayer` 或设备级轨道 | 仍有轨道与播放器（`SongBackend.h:323-335`），输出为静音或整设备 | 能（显示静音或整设备信号） |

细节：

- 分轨隔离由 `applyTrackIsolationTo()` 在构建/重建时设置（`PlaybackEngine.cpp:1242-1245`、`1368`），libvgm 的静音掩码在 `LibvgmMuteIsolation.h`；轨道元数据来自 `ISongInstance::getTracks()`（`SongBackend.h:84-125`）。
- 轨道数不合并、由歌曲实际通道数决定（`docs/desgin/mixer-milestones.md` 开放问题已定）。一首 VRC7 测试曲就有 19 轨（见 §3.6）。
- 每轨在混音循环内依次经过：`srcL/srcR` → 静音/独奏判断 → `gain` → 声像系数 `gainL/gainR` → 目标输出总线（主总线或直出总线）→ 更新峰值表（`PlaybackEngine.cpp:2146-2184`）。**这一轨的原始缓冲和增益后的样本在同一循环里都可得**，捕获点可以在这条链上选。
- `rendered <= 0` 时当前代码只把峰值清零并 `continue`（`:2139-2144`）；逐轨环缓冲若在 `continue` 前没有补零，就会保留上一块的旧波形，形成「静音轨还在显示旧波形」的假象。设计时必须处理。
- 实时契约（`SongBackend.h:34-44`、`PlaybackEngine.h:54-60`）：`render()` 内**不加锁、不分配、不记录日志**。逐轨示波器的环缓冲必须在安装/重建歌曲时（消息线程、持锁）分配，捕获时只做原子写。

### 3.3 现有的总混音示波器环

`PlaybackEngine` 里已经有一条总混音 tap，可作为实现模式的直接参考：

| 项 | 现状 | 位置 |
|---|---|---|
| 缓冲 | `std::array<std::atomic<float>, 12000> scopeSamples` + `std::atomic<uint32_t> scopeWrite` | `PlaybackEngine.h:644-648` |
| 写入 | 每个音频块末尾（在 DC blocker 与输出音量之后）写 `buses[0].left` | `PlaybackEngine.cpp:1668-1673`、`2325-2341` |
| 读取 | `readScope(dest, maxSamples)` 从最新样本向前复制最多 12000 个 | `PlaybackEngine.cpp:2375-2394` |
| 门控 | **无**，只要渲染就写入；按 bus 0 左声道；固定 12000 个采样，不随采样率变化 | — |
| 消费者 | 只有测试 `PlaybackEngineTest.cpp:2562-2584`；UI 没有使用 | grep 结果 |

结论：它是「无锁环 + 音频写 / 消息线程读」的现成样板，但**不能直接作为逐轨数据源**：只有一个环、只取最终主总线左声道、容量与采样率无关（48 kHz 下 250 ms，192 kHz 下只剩 62.5 ms）。逐轨示波器需要一条按轨、按采样率推导容量的独立通路。

### 3.4 轨道名称、图标与主题

- 轨道显示信息来自 `playback::TrackInfo`（`SongBackend.h:84-125`）：`name`、`groupName`、`channelKind`、`sourceDeviceType`；单位置/多芯片分组已经在 mixer、键盘页使用。
- 类型图标可以复用 `chips::familyOf(ChannelKind)`（`ChipTypes.h:427`、`ChannelGlyphs.h:15-26`）与 `drawChannelGlyph()`；`ChannelFamily` 目前 7 类：`pulse / triangle / saw / noise / fm / wavetable / pcm`，天然适合作为逐轨配色的一级分类。
- 混音器通道条已经示范了「图标 + 名称」的排版（`ChannelStrip.cpp:578-582`）。
- **主题硬约束**：项目规则要求任何颜色都来自 `theme::`，禁止组件里出现字面量颜色；新增颜色要走 `Theme.h` 的 `Palette` 字段 → `Theme.cpp` 的 `kLight`/`kDark` 两份初始化（同位置）→ 访问器 → 使用处（`.codebuddy/rules/code-quality.md §7`）。FamiStudio 的深色底、彩色波形、网格线不能照抄色值，需要在现有调色板里新增示波器专用角色（卡片底、网格线、各颜色族的波形线等），并验证浅色/深色两套对比度。

### 3.5 刷新与 UI 线程

- `ContentSlot` 的定时器频率来自 `SettingsStore::getRefreshHz()`：默认 15 Hz，允许 10–60 Hz（`SettingsDefaults.h:298-300`、`SettingsStore.cpp:406-421`），注释写明它原本是「Keyboard page's redraw rate」（`SettingsStore.cpp:45`），但 `ContentSlot` 用它刷新整个内容区。
- 无头 harness（`vgm_app_test`）不跑 `Timer`，`refresh()` 必须能独立驱动示波器刷新（与 `refreshChipState()` 同一模式，见 `ContentSlot.cpp:1794-1797`、`ContentSlot.h:144-153` 的注释）。
- 面板绘制用 JUCE `Graphics`；现有示波器原型没有 UI 组件可抄，但 `KeyboardRowPaint`/`ChannelStrip` 的「只重绘变化区域、颜色即取即用」可以沿用。
- 测试框架：`vgm_app_test` 脚本支持 `load / menu invoke view.oscilloscope / engine play / host ... / tick / assert / shot`（`Tests/scripts/keyboard-shot.txt`、`Tests/AppHarnessTest.cpp`）；截图产物在 `build/shots/`。按规则 §7.5，UI 验证靠断言结构与看截图，不做像素断言。

### 3.6 实测数据（说明问题的数字）

本地现有 `build/plugin/vgm_mixer_test.exe` 对 `test_file/VRC7/08 City of Birthday.vgz` 运行 1 s：

- 19 轨 / 2 芯片：VRC7 14 轨（`FM 1..9`、`Ch 10..14`）+ NES APU 5 轨（`Square 1/2`、`Triangle`、`Noise`、`DPCM`）；
- 首 0.5 s 逐轨电平：有声轨 RMS 0.0044（Square 1）～ 0.2095（DPCM），峰值 0.019～0.674；**19 轨中有 11 轨 RMS 为 0.0000**；
- 渲染开销对比：20 块混音模式 14.2 ms vs plain 模式 3.6 ms（19 轨，约 3.9 倍）。这说明逐轨渲染本身已占主要成本，**额外拷贝环形缓冲的量级相对很小**（每轨每采样一次合并与一次原子写，19 轨 @ 44.1 kHz ≈ 84 万次/秒）。
- 同一测试文件的 `[7]` 还提示 `libvgm re-warms after a seek`（seek 后电平会短暂变化）；示波器在 seek 后需要清空/重置历史，避免把旧歌或旧位置的波形接着画。

## 4. 可行方案与关键取舍

### 4.1 数据通路：在 `mixTracks` 里逐轨捕获（推荐）

- 在 `PlaybackEngine` 维护**每轨一个无锁环形缓冲**（`std::atomic<float>` 数组 + 写位置），在 `installSong()` / `rebuildPlayers()` 时按当前轨道数与采样率分配，音频线程只做写入。
- 捕获点放在 `mixTracks()` 已拿到 `srcL/srcR` 之后、逐轨循环内部：这样**两种隔离路径（多实例和 in-place）走同一段代码**，不需要改任何后端，也不破坏 `ITrackPlayer` 契约。
- 不在 `render()` 里分配；`rendered <= 0` 时向该轨环补零，保证时间轴连续；暂停/停止/seek/换歌时重置或清空状态（把「上一位置残留」清掉）。
- 用 `setTrackScopeWanted(bool)`（或类似）门控：只有示波器视图可见或测试需要时才逐轨写入，避免隐藏页面也付出拷贝开销；总混音的既有环是否继续常开可在设计中一起决定。
- 读侧暴露按轨读取接口（例如 `readTrackScope(trackIndex, dest, maxSamples)`），与现有 `readScope` 同构。参考 FamiStudio 用独立线程做触发与几何计算是为了视频导出/音频解耦；我们 UI 以 10–60 Hz 轮询，每帧读取若干轨并做触发检测的计算量很小，放在 UI/消息线程即可，且更便于单测（触发与取窗写成纯函数）。
- 需要仔细处理的边界：采样率变化（`prepare`/重建时环容量随 `outputSampleRate()` 换算）、host block size（环必须大于 `maxBlockSize + 展示窗 + 触发搜索窗`）、轨道数变化、UI 读取与音频写入并发（沿用现有原子环的「最多一帧接缝」或加序号校验，见 §4.8）。
- **不建议**的替代方案：让后端 `ITrackPlayer` 暴露原始波形（重复已有渲染、破坏后端无关性）；或从 `SongReplayer` 取解码器示意波形（那是键盘页的合成形状，不是「实时音频波形」）。

### 4.2 捕获语义：增益/静音/独奏/声像

候选捕获点（都在 `PlaybackEngine.cpp:2146-2182` 的同一循环里）：

| 方案 | 捕获内容 | 效果 |
|---|---|---|
| A. 前级（隔离输出，增益前） | `srcL/srcR` | 永远显示轨道自身信号；推子/静音/独奏/声像都不影响波形 |
| B. 增益后、声像前 | `src * gain * mute/solo 系数` | 推子与静音/独奏反映在波形和卡片「是否有声」上；声像不影响单条曲线 |
| C. 声像后 / 总线混合前 | `l = srcL*gainL`, `r = srcR*gainR` 再合并 | 最接近「实际进入总线的声音」，但硬声像会改变单轨卡片上的幅度甚至一侧消失 |

倾向：**B**（增益后、声像前、静音/独奏后），理由是：

- 这与混音器峰值表的口径一致：峰值表也是按 `gain * mute/solo` 后的样本计算（`PlaybackEngine.cpp:2164-2184`）；
- 符合此前 M3 里程碑写下的验收意图：「静音轨波形/频谱归零」（`docs/desgin/mixer-milestones.md:197-201`）；
- 单轨卡片是单条曲线，声像已经是立体声分配问题，放进去会让「关掉声像」看起来像「信号变小」，与示波器读幅度相冲突。

但要注意这与 FamiStudio 不同：FamiStudio 的逐通道波形来自通道隔离输出，不经过 song mixer 的推子；视频里通道是否出现由 `ChannelMask` 决定。**本项需要确认**（见 §6 Q1）。

### 4.3 直流偏移（DC）

- 已经确认不是假设：`PlaybackEngineTest.cpp:2100-2101` 注释写「一个静音的通道若停在常数上，用 rms 会被读成有声音，2A03 的三角波在长度计数器耗尽时正是如此」；测试因此用去均值的 `acRms` 判断可听性。
- 逐轨原始信号直接以 0 为中心绘制时，这类轨道会显示成**偏移中心线的水平直线**；推子改变时偏移量也跟着变，画面容易误读为「有信号」。
- 可行处理：
  1. **显示层去均值**：取窗后减去该窗（或该轨最近窗口）的均值再画。纯函数、无状态、可单测，不改音频；对低频不足一个周期的窗口会改变绝对形状，但能让静态偏移回到中心；
  2. **每轨直流估计 / 一阶高通**：更平滑，但要维护逐轨状态并在 seek 时复位；放在显示侧也会让「显示波形」与「实际输出」不完全一致；
  3. **不处理**：最简单，但静音轨会出现偏移直线，与截图「静音轨是居中水平线」的视觉目标不符。
- 倾向：第一版用**显示层去均值**并写清其只影响绘制，不进入音频路径；若要作为最终交互形态，需在设计中确认取均值窗口的长度与更新方式。

### 4.4 触发与取窗

- **触发算法**：把 `PeakSpeedTrigger` 和/或 `RisingEdgeTrigger` 移植成 C++ 纯函数（基于 `std::span<const float>`，不依赖窗口/单例），默认用 `PeakSpeedTrigger`；没有触发（静音、噪声、极低频）时沿用上一触发点或退回窗口末端，不能随机跳变。
- **历史数据的范围**：实时条件下没有「全曲 WAV」，每次只拿到最近环形内容。UI 从环里复制「展示窗 + 搜索窗」数据，在搜索窗内找触发，再以该点为中心取展示窗；因此**环长度要 ≥ 搜索窗 + 展示窗 + 最大块长**，设计时由采样率和最大 block 推导（规则 §12：固定缓冲大小从取值范围推，不从某次观测值推；现有 `kScopeSamples = 12000` 就是反例）。
- **窗口长度**：FamiStudio 默认 2 帧（60 Hz 下 ≈ 33.3 ms）；旧 M3 计划里提过 ~100 ms。以 33 ms 为默认更接近附件截图（能看清一到几个周期），同时可考虑未来做成用户可调（1–4 帧对应的 16.7–66.7 ms，或直接毫秒）。是否本迭代暴露设置见 §6。
- **时间基准**：应使用时间（毫秒/秒）换算到当前 `outputSampleRate()`，不要写死采样数；这样 44.1 / 48 / 96 kHz 下窗口长度一致。
- **Hold 状态**：每轨在 UI 侧保留 `lastTrigger`（或等价的绝对样本序号），触发丢失时不要立刻跳回随机位置；seek/换歌/采样率变化时清空全部触发状态。
- **静音轨**：FamiStudio 画居中直线；我方有 DC 的轨道经 §4.3 后也应落成居中直线。

### 4.5 幅度缩放

FamiStudio 的两套做法不能直接搬到实时逐轨：

- 实时工具栏固定 `SampleScale = 1.9`（满幅约 1.9 倍再夹到 ±1）；
- 视频导出用离线整曲 `maxAbsSamples` 计算 `oscScale`（§2.2），实时没有「全曲最大值」。

我们的实测（§3.6）：同一首 19 轨的歌，有声轨 RMS 从 0.0044 到 0.2095，另有 11 轨为 0。若用固定 ±1 满幅刻度，安静轨几乎是一条线；若每帧按当前窗口峰值归一化，画面会随音符/包络忽大忽小，难以比较；若把静音时的噪声也放大，会画出虚假的大波形。

可选方案：

| 方案 | 优点 | 风险 |
|---|---|---|
| 固定满幅（类似 SampleScale） | 幅度诚实、各轨可直接比较 | 安静轨不可见；需要用户放大看 |
| 逐轨运行峰值 / 衰减峰值归一化（带静音门限） | 各轨都看得清，接近 FamiStudio 视频的「每格都饱满」观感 | 门限/衰减参数需标定；过门限的底噪会被放大；峰值不再有绝对意义 |
| 相对全局/全曲的离线预计算 | 与视频导出完全一致 | 实时不可得（除非预先扫描整首歌，成本高且对 seek 不实时） |

倾向：**逐轨自动归一化 + 静音门限 + 平滑衰减**（例如只有当轨道近期峰值超过门限才按归一化画，静音时画直线），但这改变「看到的幅度」，需要确认（§6 Q2）。若希望保留幅度语义，可另给一个「固定刻度」选项（后续设置项）。

### 4.6 颜色方案

- FamiStudio 的 `Instruments / Channel / None` 三模式依赖其工程内的乐器/通道颜色；我们的歌曲来自 VGM/NSF/S98/GYM 等格式，没有统一的逐音符乐器配色，所以**不能照搬 `Instruments` 模式**。
- 我们已有 `chips::ChannelFamily`（7 类：pulse / triangle / saw / noise / fm / wavetable / pcm）。按通道家族分配波形颜色既稳定又与图标分类一致，可作为 FamiStudio「按通道着色」的等价物；也可以先用单一强调色以最小化调色板改动。
- 无论哪种，都必须按规则 §7 的四步走 `Theme.h` / `Theme.cpp`（`kLight`、`kDark` 同位置初始化）新增/确认颜色角色，并在 `OscilloscopePanel::paint()` 里现取现用；格子背景、分隔线同理，不能出现字面量颜色。提交前用规则给出的 `Select-String` 自检排除 `Theme.cpp` 外的字面量颜色。
- 别的角色：卡片内部底色、格子渐变、分隔线、标签文字、图标色、静音居中直线。哪些沿用现有 `card / keyBed / border / primaryText / secondaryText`，哪些新增，留给设计文档按对比度决定。

### 4.7 布局、标签与降级

- **网格**：与截图一致的等大卡片网格；列数可按面板宽度/高度和轨道数自动计算（也可参考 FamiStudio 给一个 1..5 列或默认 `ceil(n/8)` 的规则）。轨道很多时（VGM 可多芯片几十轨）需要纵向滚动；明确最小格尺寸与滚动条（使用 `theme::scrollBarThumb/Track`），避免文字挤压。标题格式建议 `name (groupName)`（如 `FM 1 (VRC7)`），信息全在 `TrackInfo`；长名称截断/省略号策略需要定。
- **图标**：每格左上角 `drawChannelGlyph(chips::familyOf(channelKind))`；`channelKind == unknown`（整设备轨）时如何显示需定（`ChannelFamily::none`）。
- **空状态**：
  - 未加载歌曲：显示空态文字（可复用/改写 `visualiser.scopeIdle` 之类文案）；
  - 有歌曲但无轨道：显示无轨道提示；
  - **混音器关闭**（plain player）：没有逐轨数据。可选降级：整块显示提示「开启混音器以查看逐轨波形」，同时用现有 `readScope` 画单路总波形；或只显示提示。二者都需要明确（§6 Q5）；
  - 有轨道但当前静音/无信号：保留卡片画居中直线（与 FamiStudio 一致），不要隐藏卡片导致布局抖动。
- **暂停/停止/seek**：暂停时音频线程不渲染，环里保留最后一帧；需要决定是保留最后一帧还是画直线。按「示波器显示实时音频」语义倾向停止/暂停时回到居中直线或显示「未播放」，seek 后清空重来；至少在设计中要统一，不能留在实现时临时决定。

### 4.8 刷新率、性能与一致性

- **刷新率**：内容区当前使用 `ui.refreshHz`（默认 15，范围 10–60，`SettingsStore.cpp:406-421`）。15 Hz 下触发对齐仍能让波形相位稳定，但波形帧率明显低于参考视频的 50/60 fps；若接近视频观感，需要更高的刷新率。选项：复用现有设置（零新增 UI，但默认值偏低）；为示波器单独设刷新率（默认 30 或 60）；或仅在示波器可见时提高定时器频率（与「用户设置的刷新率」语义冲突，需说明）。留给设计确认（§6 Q4）。
- **渲染成本**：每格把展示窗按像素列简化（同列取 min/max 或直接按列采样），可以显著减少路径顶点；用 `juce::Path` + 抗锯齿描边（FamiStudio 的 `DrawNiceSmoothLine` 可理解为带法线扩展的粗折线，JUCE 的圆角折线描边观感等价）。每帧只重绘示波器面板，不牵连其他卡片；避免在 `paint()` 里做大规模堆分配。
- **采集成本**：逐轨拷贝发生在 `mixTracks()` 内，每轨每采样一次合并（L/R→mono）和一次原子写；按 §3.6 的 19 轨示例，它远小于已有的逐轨渲染成本。隐藏时用 wanted 标志关闭即可。仍应在设计里给出 19 轨、以及一个高轨数样本（如多芯片 VGM）下的 CPU 测量目标，避免「音频线程变慢导致爆音」的回归。
- **读写一致性**：现有 `readScope` 采用每样本原子写、UI 直接读并接受最多一帧接缝；逐轨可以沿用同一模式。如果触发检测对「接缝」非常敏感（可能在非法位置判出触发点），可加每轨序号或双缓冲快照；这是实现细节，设计时应定下「最多允许一帧瑕疵」还是「必须一致」的验收标准。
- **容量推导**：环容量必须按 `max(outputSampleRate * 历史秒数, 最大块 + 搜索窗 + 展示窗)` 推导并在 `prepare`/重建时更新；不能在音频线程扩容。轨道数 × 环容量决定内存（例如 48 kHz、每轨 0.35 s ≈ 16800 个 float ≈ 65 KB/轨，64 轨约 4.2 MB），可接受但要有上限/测量。

### 4.9 核查过的可复用与不可复用清单

| 现有件 | 能否复用 | 说明 |
|---|---|---|
| `PlaybackEngine::mixTracks()` 逐轨缓冲 | 复用（在循环内捕获） | 两种隔离模式统一入口，无需后端改动 |
| `captureScope` / `readScope` 原子环模式 | 复用模式 | 逐轨需新建按轨环与接口；总混音环保留给降级或未来总览 |
| `TrackInfo` / `ChannelKind` / `drawChannelGlyph` / `ChannelFamily` | 复用 | 名称、图标、潜在配色分类 |
| `Theme` 的 `kLight`/`kDark`/`Palette` 机制 | 复用并扩充 | 需加示波器颜色角色，同时支持两套主题 |
| `ContentSlot` 视图切换与 `refresh`/`timerCallback` 双入口 | 复用并接新面板 | 注意 headless harness 不跑 Timer |
| `visualiser.scopeIdle` 等文案键 | 可复用/重命名 | `scopePlaceholder` 缺定义，需清理 |
| FamiStudio 的 `WavPlayer` 整曲逐轨离线预计算 | 不复用 | 实时不可得、且本项目无 FamiStudio 工程概念 |
| FamiStudio 的仿真相位触发（`NesApu.GetChannelTrigger`） | 不复用 | 我们后端端口没有对应契约；用波形分析触发 |
| FamiStudio 的乐器取色 | 不复用 | 无对应数据；用 `ChannelFamily` 或主题色 |
| `PlaybackEngine` 总混音 `readScope` | 仅作降级/参考 | 只抓 bus 0 左声道、固定 12000 采样 |

## 5. 验证思路（供设计阶段写里程碑）

按规则 §7.5「核心逻辑必须有单测，界面靠断言 + 截图」：

1. **纯逻辑单测**（无窗口、无单例）：
   - 触发检测：正弦、方波、静音、直流偏移、噪声、极低频（周期大于帧）下的 `PeakSpeed`/`RisingEdge` 行为；
   - 取窗：以触发点为中心取 N 点、越界行为、环形回绕；
   - 幅度归一化：峰值/门限/衰减；显示去均值：静音常数轨道→居中直线、正常 AC 信号均值不动。
2. **引擎测试（FakeBackend 即可）**：
   - `FakeBackend` 提供 3 轨 220/440/660 Hz、各 0.25 幅度的正弦（`FakeBackend.cpp:18-21`、`:152-154`），适合断言「每轨环里只有本轨频率」、增益/静音/独奏是否按选定的捕获语义生效；
   - 通过 `vgm_core_test`/`PlaybackEngineTest` 风格驱动 `render()` 后调用按轨读取接口，断言在不同轨道读到不同信号、静音轨为直线、块大小/采样率变化后容量仍覆盖展示窗；
   - 真实后端集成：用 `test_file/VRC7/08 City of Birthday.vgz`（19 轨、多静音轨）和 `test_file/nsf` 的样本验证 in-place（NSF）与多实例（libvgm）两条路径；并在 `vgm_mixer_test` 增加逐轨示波器抽查（可沿用其打印/断言风格）。
3. **UI harness**：
   - 增加类似 `channelRowCount()` 的可查询量（如当前示波器轨道卡片数），供脚本断言 `menu invoke view.oscilloscope` 后有正确数量的卡片、无歌曲/混音关闭时有正确空态；
   - 用 `vgm_app_test` 脚本（参考 `plugin/Tests/scripts/keyboard-shot.txt`）执行 `load → menu invoke view.oscilloscope → engine play → host 推进 → tick → shot build/shots/oscilloscope.png`，**人工看截图**确认网格、标签、颜色、波形与浅/深色主题；不做像素断言。
4. **性能与实时性**：
   - 用 `vgm_mixer_test` 已有 `[5] render cost` 对比加装示波器捕获前后的每块耗时（以及 `starvedBlocks`），覆盖 19 轨样本和一个高轨数样本；
   - 单元测试断言在 `render()` 期间没有新增分配（已有 `vgm_app_test`/`AllocProbe` 与实时契约测试可参考）。
5. **既有测试同步**：如果扩展/重构 `readScope`、`captureScope` 或 `ContentSlot` 的刷新路径，必须同步更新 `PlaybackEngineTest.cpp:2562-2584`、`Tests/scripts/window-basics.txt` 等现有期望（记忆规则：改动引擎行为同步改测试期望）。

## 6. 待确认问题

| # | 问题 | 选项 | 建议 |
|---|---|---|---|
| **Q1** | 示波器是否受混音器的增益/静音/独奏/声像影响？ | A 前级原始信号；B 增益 + 静音/独奏后、声像前；C 声像后合并 | **B**：与混音器峰值表和旧 M3「静音轨归零」一致 |
| **Q2** | 每轨幅度如何缩放？ | 固定满幅；逐轨自动归一化 + 门限/衰减 | **逐轨自动归一化 + 静音门限**（接近参考观感）；如要幅度诚实可留「固定刻度」后续设置 |
| **Q3** | 展示窗长度与触发是否暴露给用户？ | 固定默认；设置项；面板内控件 | 第一版固定 ~33 ms（2 帧 @60 Hz）+ `PeakSpeedTrigger` 自动，后续需要再加设置 |
| **Q4** | 刷新率怎么定？ | 沿用 `ui.refreshHz`（默认 15）；为示波器增加独立刷新率；提高可见时频率 | 建议为示波器提供至少 30 Hz 的刷新能力（默认值待定），并说明与现有设置的语义关系 |
| **Q5** | 关闭混音器（plain player）时显示什么？ | 单路总波形 + 提示；只显示提示；自动开启混音器 | **显示提示 + 可用 `readScope` 画单路总波形**（不自动改用户的混音器开关） |
| **Q6** | 颜色方案 | 按 `ChannelFamily` 分配色；单一强调色；其他 | 先按 `ChannelFamily`（7 色，来自 `theme::`）更接近截图；成本高时可先单色 |
| **Q7** | 布局与标签细节 | 自动列数 + 纵向滚动；固定列数；标签格式 | 自动列数 + 纵向滚动；标签 `name (groupName)`，超出省略 |
| **Q8** | 暂停/停止/seek 的画面 | 保留最后帧；回到居中直线；显示「未播放」 | 停止/seek 清空回直线，暂停保留最后一帧或回直线需确认 |
| **Q9** | 是否包含导出/录屏（视频或图片）？ | 本迭代不做；后续再做 | 本次只做实时面板；附件截图作为视觉原型，不作为导出需求 |
| **Q10** | 直流偏移处理方式 | 显示层去均值；每轨直流估计/高通；不处理 | 第一版显示层去均值，确认后写入设计 |

**下一步**：确认以上问题后，在 `docs/desgin/` 写设计文档（包含模块划分、数据结构、颜色四步、里程碑表与可数验收），然后再开编码。

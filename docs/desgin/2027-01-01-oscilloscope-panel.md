# 示波器面板（逐轨实时波形）：架构设计与里程碑

> 日期：2027-01-01
> 分支：`feature/oscilloscope-panel`（基于 `master` `3dd0668`，v0.12.0）
> 关联调研：`docs/research/2027-01-01-oscilloscope-panel.md`
> UI/UE 原型：`docs/desgin/2027-01-01-oscilloscope-panel-prototype.html`（单文件，浏览器直接打开，不参与产品构建）
> 状态：**完成**（M0–M5 完成；代码审查记录见 `docs/review/2027-01-01-oscilloscope-panel-review.md`）
> 基线（v0.12.0，`3dd0668` 已验证）：`vgm_chip_test` 1472 OK / 0 FAIL；`ctest` Windows 60 / Linux 59 / macOS 59；`uv run --project tools pytest` 49 passed；语料覆盖 VGM/VGZ、NSF、S98、DRO、GYM

## 1. 目标与非目标

**目标**

1. 把 `ContentView::oscilloscope` 的占位面板（`ContentSlot.cpp:1500-1510`）替换为**逐轨实时音频波形**：每条混音轨道一张卡片，显示该轨当前信号，布局与视觉参考 FamiStudio 示波器视频导出的多格样式。
2. 数据来自实际混音渲染结果，不画示意波形：
   - 覆盖 `multiInstance`（libvgm、FakeBackend）与 `inPlaceChannelMix`（NSF）两种分轨路径；
   - 捕获语义与混音器一致：推子、静音、独奏生效，声像不改变单轨曲线（见 D2）；
   - 音频输出保持不变（逐样本不改输出结果）。
3. 波形稳定可读：按实际采样做触发对齐（峰值速度触发），显示层去除直流偏移，逐轨自适应幅度并保留静音平直线。
4. 有明确的空态、降级与生命周期：未载入歌曲、无轨道、混音器关闭、暂停/停止/seek、换歌、采样率变化、不同主题。
5. 新增代码遵循项目规则：核心算术/映射/布局写成纯函数并单测；音频线程零锁零分配；颜色只来自 `theme::`；加一轨关注点只改一处。

**非目标（本轮不做）**

- 视频/PNG 导出、录屏（原型只参考 FamiStudio 视频的视觉语言）；
- 频谱/FFT；
- 在示波器卡片上新增增益/声像/Mute/Solo 控件（这些操作仍在 Mixer 与 Chips 卡片，示波器只显示结果，原型里可以演示，但正式界面不加）；
- 每轨冻结/放大/拖动/重排；
- 新增后端 API 或改动隔离实现；
- 在示波器页暴露窗口长度、触发方式、归一化开关等高级设置（原型提供对照，生产首版用固定默认，长期目标另列）；
- 改变 `readScope` / `captureScope` 的既有行为（仅作为混音器关闭时的降级数据源）。

## 2. 关键决策

| # | 决策 | 结论 | 主要理由 |
|---|---|---|---|
| D1 | 数据来源与边界 | 在 `PlaybackEngine::mixTracks()` 逐轨循环内捕获单声道样本到每轨无锁环形缓冲；后端与 `ITrackPlayer` 接口不变 | 两种隔离路径在这里都已得到逐轨 `srcL/srcR`；不需要后端重复隔离，也保持后端无关 |
| D2 | 捕获的增益/静音/声像语义 | **增益、静音、独奏生效，声像之前**；单声道 `(srcL + srcR) * 0.5f` | 与混音器峰值表口径一致（`PlaybackEngine.cpp:2146-2184`）；沿用旧 M3 验收「静音轨归零」；单轨曲线不应被声像衰减 |
| D3 | 逐轨环与时间基准 | 每轨一个 `ScopeRing`；容量按采样率与最大块长推导；`setTrackScopeWanted` 门控；重置用 generation 通知 UI | 实时契约：音频线程零锁零分配；窗口与容量随时间基准而非固定样本数（避免现有 `12000` 固定环的问题） |
| D4 | 展示窗与触发 | 展示窗默认 **33 ms**，设置页可调 **10–100 ms**（滑块，带 `ms` 单位）；触发方式可选 **峰值速度（默认）/ 上升沿 / 关闭**，关闭时直接显示最近 W 个样本、不做对齐。三种模式已确认，不再增加下降沿/冻结 | FamiStudio 视频导出与实时工具栏都以实际样本做分析触发；本项目的 `ITrackPlayer` 没有统一相位触发接口，波形分析是唯一后端无关方案；窗口与触发作为示波器设置暴露 |
| D5 | 去直流 | **显示层设置** `scope.removeDc`（默认开）：只影响绘制，窗口均值从绘制样本中减去；不改捕获、不改音频路径、不影响混音器；卡片右上角**不放按钮**，只在示波器设置页切换 | 既有测试确认 2A03 三角波静音时停在常数上（`PlaybackEngineTest.cpp:2100-2101`）；与混音器音频 DC blocker 语义不同，必须分开命名与归属 |
| D6 | 幅度缩放 | 设置 `scope.normalise`（默认**关**）：关 = 固定刻度（满幅 ±1.0 映射到绘制区 ±1，再 clamp，默认）；开 = 逐轨自动归一化（窗口 AC 峰值经时间常数 0.45 s 衰减平滑，按 `0.86 / max(smoothedPeak, 0.010)` 缩放）；只在设置页切换，不在卡片右上角放按钮 | 用户决定默认关闭，默认看到的是真实电平；需要逐轨放大时在设置页开启（实测同曲 19 轨中有 11 轨为 0、有声轨 RMS 从 0.0044 到 0.2095，固定刻度下安静轨几乎是一条线） |
| D7 | 配色 | 每个主题提供 **32 个变化色**（`Palette::scopeColors[32]`），示波器四种模式都从这里取色：**按通道类型 / 按芯片 / 单色 / 每个通道独立颜色**，默认 **每个通道独立颜色**（`track`）；超过 32 组循环取模；`chip` 模式分组数恒等于声音芯片卡片条目数（两个同型号芯片算两组；联动设备跟随主芯片条目，已确认）；格子底/边框新增 `scopeTile` / `scopeGrid`；禁用字面量颜色 | 用户决定：与声音芯片卡片同步（卡片有几个芯片就有几组）；`ChannelFamily` 已有单一映射（`ChipTypes.h:427`）；32 色也可供以后键盘页复用（见备忘录） |
| D8 | 网格布局 | 设置 `scope.columns`：默认**自动**（按最小格宽 220 px 求最大列数并限 5 列，再按 `rows = ceil(n / maxCols)`、`cols = ceil(n / rows)` 平衡：宽面板 12 轨 → 4×3、19 轨 → 5×4），也可显式选 1–5 列；行高不足最小 108 px 时纵向滚动；标签 `name (groupName)`，溢出省略 | 接近参考的等大网格且避免最后一行过度残缺；窄窗口/多轨仍可用 |
| D9 | 降级与状态 | 混音器关闭或无逐轨数据时：顶部提示条 + 单张「总混音」卡片（复用现有 `readScope`）；未载入/无轨道显示空态；**暂停冻结最后一帧，停止/seek 清空并回到居中平直线**；进入示波器页才开启捕获 | 混音器关闭时只有一个未隔离播放器（`PlaybackEngine.cpp:1656-1663`、`2067-2077`），不能假装有逐轨数据；不自动改用户混音器开关 |
| D10 | 刷新率 | **拆分并改名刷新率**：现有 `ui.refreshHz` 改为 `keyboard.refreshHz`（getter/setter 一并改名 `getKeyboardRefreshHz` / `setKeyboardRefreshHz`；默认 15 Hz，范围 10–60），文案明确为「键盘刷新率」；新增示波器设置 `scope.refreshHz`（默认 **30 Hz**，范围 10–60）；`ContentSlot` 定时器按当前视图选频率：示波器可见时用 `scope.refreshHz` 驱动 `refreshScope()`，键盘可见时用 `keyboard.refreshHz` 驱动 `refreshChipState()`。**不保留旧 key 的兼容读取**（开发阶段无外部用户，避免技术债） | 用户决定：名称优化、不留旧名称；示波器设置页单独调整自己的刷新率；一个语义只对应一个 key |
| D11 | 设置子页与齿轮入口 | 设置面板新增 `OscilloscopeSettingsPage`，页面 id `oscilloscope`，位于 `SettingsOverlay` 的 `kPages` 表；示波器卡片标题行**右上角只放一个齿轮设置按钮**（新增 `IconButton::Icon::settings`），点击经 `PlayView`/`ContentSlot` 回调调用 `editor.showSettingsPage("oscilloscope")` 自动打开并跳到该页；标题栏不再显示 meta 文本 | 与混音器卡片头部按钮风格一致；`showSettingsPage` 已存在（`PluginEditor.cpp:917-925`），新页按表驱动只需一行注册 |
| D12 | 混音器相关控件不进入示波器界面 | 混音器开关（`setMixerEnabled`）与音频去直流（`setDcBlockEnabled`）**不在示波器卡片或示波器设置页出现**；混音器独有开关只留在混音器卡片。示波器只保留自己的显示设置（去直流显示、归一化等） | 用户决定；避免同一引擎状态在示波器卡片上出现第二个控制点或语义混淆（音频 DC blocker vs 显示去均值） |

### 2.1 捕获公式与位置

`mixTracks()` 现有逐轨循环已经计算 `srcL`、`srcR`、静音/独奏、`gain`、`pan`、目标总线与峰值（`PlaybackEngine.cpp:2079-2186`）。捕获只在这段循环内增加一条旁路：

```
effectiveGain = (state.mute || (anySolo && !state.solo)) ? 0 : state.gain
if (trackScopeWanted):
    if (rendered > 0):
        for i in [0, rendered):
            ring[t].write ((srcL[i] + srcR[i]) * effectiveGain * 0.5f)
    ring[t].writeSilence (usable - rendered)   // 含 rendered <= 0 的分支
```

- 输出路径的 `gainL/gainR`、总线求和与峰值表公式保持不变；现有混音求和与电平断言必须继续通过（数值不变）。
- `rendered <= 0` 的现有分支只清峰值并 `continue`；对示波器环要补 `usable` 个零，否则静音/空播放器会保留旧波形。
- 芯片静音通过后端让该轨输出为 0，自然落在同一捕获公式里，无需 UI 特判。
- 混音模式关闭时 `mixTracks()` 不运行，逐轨环无数据，UI 走 D9 降级。

### 2.2 窗口、触发与显示管线

纯函数管线（放在 `playback/TrackScope`，不依赖窗口）：

```
windowMs = scope.windowMs                    // 10–100 ms，默认 33 ms
W = round(outputSampleRate * windowMs / 1000) // 44.1 kHz、33 ms ≈ 1455
history = readTrackScope(track, 3 * W)       // 最近 3W 个单声道样本（含当前最新）
if history.count < W: 平直线
trigger = scope.trigger                      // peak（默认）/ rising / off
  ├─ peak 或 rising: 在 history 的最近半窗 [2W, 2.5W) 找触发点 T
  │    ├─ 找到: 记录本轨 lastTriggerSample = 该点的绝对样本序号
  │    ├─ 没找到且 lastTriggerSample 的展示窗仍完整落在 history 内: 沿用
  │    └─ 否则: 取最近 W 个样本，不做触发对齐
  └─ off: 直接取最近 W 个样本，不做触发对齐与保持
窗口样本 = history[T - W/2, T + W/2)
mean = 窗口均值
acPeak = max |窗口样本 - mean|
smoothedPeak = max(acPeak, smoothedPeak * exp(-dt / 0.45 s))   // 始终更新，切换归一化不跳变
if acPeak < 0.0005:                          // 视为静音/常量直流
    flatY = scope.removeDc ? 0 : clamp(mean * 1.0, -1, 1)
else if scope.normalise:
    scale = 0.86 / max(smoothedPeak, 0.010)
else:
    scale = 1.0                              // 固定刻度：满幅 ±1.0 映射到绘制区 ±1
drawn = scope.removeDc ? (sample - mean) : sample
y = clamp(drawn * scale, -1, 1)
```

- **为什么搜索最近半窗**：展示窗以触发点为中心，中心必须落在 `[W/2, 3W - W/2]` 才能完整落在 3W 历史里；如果从历史最早处开始扫描，会让画面长期显示「约 2W 之前」的数据，正好跨过音符切换点而出现旧音符/新音符混在一起的楔形。限定 `[2W, 2.5W)` 后，展示窗跨度仍为 W，右端距最新样本不超过 W/2，画面贴近当前时刻且相位稳定（原型已验证这一点）。
- `detectPeakSpeedTrigger` 移植 FamiStudio 的 `PeakSpeedTrigger`（`reference/FamiStudio/FamiStudio/Source/Utils/OscilloscopeTriggers.cs:85-127`）：在每个上升过零点后的正半周里找峰值，按峰值最大且到过零点距离最短选择；`detectRisingEdgeTrigger` 取上升过零点。两者都是纯函数，按 `scope.trigger` 选择。
- `dt` 是上次刷新以来的秒数（面板用 `juce::Time::getMillisecondCounterHiRes()` 或 `Time::getCurrentTime()` 计），用于峰值衰减；暂停/停止/换歌/seek 时重置 `TraceState`。
- 去均值（`scope.removeDc`）与归一化（`scope.normalise`）都只影响绘制：不修改 ring 中原始样本，也不进入音频路径；两者是示波器设置，不是卡片按钮（D5/D6/D12）。
- `scope.*` 默认值与范围只在 `settings/SettingsDefaults.h` 定义；`TrackScope` 的纯函数通过 `TraceOptions` 接收这些值，不直接读 `SettingsStore`。
- 固定默认常量（时间常数、幅度填充比、静音门限、最小全幅峰值、最小历史秒数等）作为**具名常量**集中在 `TrackScope.h`，不要散落在 `OscilloscopePanel.cpp` 或测试里。

### 2.3 环容量推导

`ringCapacityFor(sampleRate, maxBlockSize)` 由取值范围推（必须覆盖设置允许的最大窗口，而不是默认 33 ms），不按观测样本数推：

```
Wmax = ceil(sampleRate * scope::maxWindowMs / 1000)   // maxWindowMs = 100 ms
needed = maxBlockSize + 3 * Wmax + 1                  // 一次完整读取窗口 + 一个最大块
capacity = nextPowerOfTwo(max(ceil(sampleRate * 0.3 s), needed))
```

- 44.1 kHz / 512 块：`needed = 512 + 13231 + 1 = 13744` → **16384** 个 float/轨（64 KB，19 轨约 1.2 MB），可容纳 3×100 ms 历史与一个块。
- 48 kHz：16384（341 ms）；96 kHz：32768；192 kHz：65536。容量随采样率增长以保证 100 ms 窗口下仍有足够历史。
- 容量必须 ≥ `读取窗口 3W + 一个最大块`，这样 UI 拷贝期间写线程最多前进一个块，不会覆盖正在复制的区间（单写者/多读者可无锁）。
- 既有总混音 `kScopeSamples = 12000` 不动（`PlaybackEngine.h:644-648`），它只服务 D9 降级；100 ms 窗口在 192 kHz 时 3W 超过 12000，降级路径按可用样本截断（正常 44.1/48/96 kHz 下足够）。

## 3. 架构总览

```
消息线程 / UI                                            音频线程（engine lock try-lock 内）
──────────────────────────────────────────────          ─────────────────────────────────────
SettingsStore (scope.* + ui.refreshHz)                    PlaybackEngine::render()
  ▲                │                                       ├─ mixTracks()
  │ 写/读          ▼                                       │    for each track:
OscilloscopeSettingsPage ← showSettingsPage("oscilloscope") │      srcL/srcR ──► 输出混音/峰值（不变）
  ▲ 齿轮按钮（卡片右上角唯一按钮）                           │      └─ wanted ? ring[t].write(mono*gain)
  │                                                        │             else 不写
OscilloscopePanel::refresh()（由 ContentSlot 定时器驱动）  │
  ├─ engine.getTracks() / getChips()                      └─ captureScope() 总混音（既有，降级用）
  ├─ engine.readTrackScope(i, hist, 3W)                      ✓ 无锁、无分配、无日志
  ├─ scope::computeTrace(..., TraceOptions{trigger,removeDc,normalise})  ← 纯函数
  └─ scope::colorSlot(...) → theme::scopeColor(slot) → paint()
```

关键不变量：

- **一个数据源**：逐轨样本只从 `mixTracks()` 的 `srcL/srcR` 取；面板不自己渲染/合成，不从键盘页波形推导。示波器设置只来自 `SettingsStore` 的 `scope.*`（不复制到本地缓存字段以外的地方）。
- **轨道数来源唯一**：`engine.getTracks()`（`SongBackend.h:278`）与逐轨环在 `installSong()` 同一处按同一份 `trackLayout` 大小建立；不维护第二份"示波器轨道表"。芯片分组同样来自 `getChips()` 与 `TrackInfo.chipIndex` 一份归属。
- **纯逻辑与绘制分离**：触发、取窗、去均值、归一化、颜色槽位、网格布局都是可传参调用的纯函数；`OscilloscopePanel` 只把数据、设置和主题变成绘制路径，不在 `paint()` 里做算术决策。
- **音频线程契约不变**：环在消息线程（持锁）分配/重置；音频线程只写原子数组。`render()` 中没有新增锁、分配、日志、字符串或异常。
- **设置入口单一**：卡片右上角只有齿轮按钮，不复制混音器开关/音频去直流按钮（D11/D12）。

## 4. 模块设计

### 4.1 `plugin/Source/playback/TrackScope.{h,cpp}`（新增）

纯 C++17（不依赖 JUCE 窗口；可用 `<atomic>`、`<vector>`、`<cstdint>`、`<cmath>`），供引擎、UI 与单测共用。

**常量**：时间常数（0.45 s）、幅度填充比（0.86）、静音门限（0.0005）、最小全幅峰值（0.010）、固定刻度（1.0）、最小历史秒数、`kScopeColorCount = 32` 等；窗口与刷新率的范围/默认值只在 `settings/SettingsDefaults.h`（`scope::minWindowMs/maxWindowMs/defaultWindowMs` 等），`ringCapacityFor` 使用其中的 `maxWindowMs`，不复制一份 100。

**`ScopeRing`**（一个轨道的无锁环）：

- 构造时给定容量（`ringCapacityFor` 的结果），消息线程分配；`reset()` 将写计数归零并使旧数据不可见（不必清内存，读取按写计数截断）。
- 音频线程：`write(const float* samples, size_t count)`、`writeSilence(size_t count)`，不分配、不加锁；底层为 `std::unique_ptr<std::atomic<float>[]>` 与 `std::atomic<uint64_t> written`（写入样本后用 release 更新写计数；读端 acquire 读取，复制期间写端最多前进一个 `maxBlockSize`，容量已保证不覆盖）。
- 读线程：`readLatest(float* dest, int maxSamples, uint64_t* endSample) const` 复制最近 `min(maxSamples, written, capacity)` 个样本并按时间顺序写入 `dest`；末尾样本绝对序号通过 `endSample` 返回，供触发保持使用。接口形状与现有 `readScope` 类比（`PlaybackEngine.cpp:2375-2394`）。

**触发纯函数**：

- `int detectPeakSpeedTrigger (const float* samples, int begin, int end)`：在 `[begin, end)` 上按 FamiStudio 算法找触发索引，找不到返回 -1；
- `int detectRisingEdgeTrigger (const float* samples, int begin, int end)`：上升过零点，找不到返回 -1；
- `enum class TriggerMode { peak, rising, off }`；输入是 float 样本，阈值语义与 FamiStudio 的 zero crossing 一致（>0 为正半周）。

**显示管线纯函数**：

- `struct TraceState { double smoothedPeak = 0.0; bool hasTrigger = false; uint64_t lastTriggerSample = 0; };`
- `struct TraceOptions { TriggerMode trigger; bool removeDc; bool normalise; };`
- `Trace computeTrace (const float* history, int historyCount, uint64_t historyEndSample, int windowSamples, double dtSeconds, TraceState& state, const TraceOptions& options)`：
  - 返回 `{ flat, flatY, startIndex, count, mean, scale }`；
  - 调用方按 `y(i) = options.removeDc ? clamp((history[startIndex + i] - mean) * scale, -1, 1) : clamp(history[startIndex + i] * scale, -1, 1)` 取几何；`flat == true` 时调用方画 `y = flatY` 的水平线（`removeDc` 开为 0，关为 `clamp(mean, -1, 1)`）；
  - 触发模式、触发保持、无触发/关闭触发退化、静音阈值、时间常数、归一化开关与固定刻度、clamp 都在这里；**单测直接调用这些函数，不依赖窗口、引擎或 `SettingsStore`**。
- 纯颜色槽位：`int colorSlot (ColorMode mode, chips::ChannelFamily family, int chipIndex, int trackIndex)`（通常返回 `0..31`，面板只做 `theme::scopeColor(slot)`；`family` 模式的 `ChannelFamily::none` 返回 `-1`，面板改用 `secondaryText`，不查调色板）；映射规则见 §4.6。

### 4.2 `plugin/Source/playback/PlaybackEngine.{h,cpp}`（修改）

新增消息线程/读接口（名字可在实现时微调，语义固定）：

```cpp
void setTrackScopeWanted (bool wanted);        // 消息线程；false→true 时清空并从下一块开始采集
bool isTrackScopeWanted (void) const;
bool hasTrackScopes (void) const;              // 逐轨环可用（mixer 开且播放器逐轨）
uint32_t getTrackScopeGeneration (void) const; // 换歌/重建/重置时自增，UI 据此清显示状态
int readTrackScope (size_t trackIndex, float* dest, int maxSamples,
                    uint64_t* endSample = nullptr) const; // 返回复制的样本数
```

- **分配与重置**：
  - `installSong()`（`PlaybackEngine.cpp:1252-1318`）在设置 `trackLayout`/`tracks` 后重建 `std::vector<ScopeRing>`（容量 `ringCapacityFor(sampleRate, maxBlockSize)`），自增 generation；`rebuildPlayers()`（`:1325-1376`）最终走 `installSong()`，所以 `prepare()` 中采样率或块大小变化后的重建自动更新容量；
  - `resetState()`、`stop()`、`setPositionSecondsLocked()` / `seekAllPlayersTo()` 重置所有环并自增 generation；`setTrackScopeWanted(false→true)` 在持锁下重置，确保从别的视图切回示波器不显示旧历史；`setMixerEnabled()` 触发的重建同样更新；
  - `TrackState` 不动；逐轨环单独放在 engine 成员（避免每个轨道对象持有音频缓冲的模糊所有权）。
- **采集**：在 `mixTracks()` 两种路径汇合后的逐轨循环内（`PlaybackEngine.cpp:2116-2185`）写，位置如 §2.1。`effectiveGain` 提取为局部变量，同时用于输出 `gainL/gainR` 与捕获；输出公式逐项保持原样。`trackScopeWanted` 用 `memory_order_relaxed` 每块读一次缓存在局部，不在内循环反复读原子。
- **能力判断**：`hasTrackScopes()` 返回逐轨播放器存在且 `mixerEnabled`、`trackLayout` 非空；它来自 `installSong()` 的构建事实（`perTrack || inPlace`），不猜。
- 现有 `captureScope()` / `readScope()` 保持原状，继续供 Mixer 关闭/不支持隔离时的总混音降级；本功能不把逐轨数据塞进 `readScope`。
- 实时性验证：`render()` 仍只做算术+原子写；`vgm_app_test` 的 `AllocProbe`/现有 starved blocks 断言不回归。

### 4.3 `plugin/Source/ui/ScopeLayout.{h,cpp}`（新增，纯布局）

- 只依赖整型矩形/尺寸结构（或 `juce::Rectangle<int>` 但函数可无窗口调用；若用 JUCE 类型需额外链接，首选纯 POD：`struct GridCell { int x, y, w, h; }`）。
- `computeScopeGrid (int width, int height, int trackCount, int columnOverride = 0)` 返回 `{ columns, rows, tileHeight, contentHeight, cells }`：
  - `gap = 8`，`minTileWidth = 220`，`minTileHeight = 108`；
  - 自动：`maxCols = clamp((width + gap) / (minTileWidth + gap), 1, 5)`（再与 `trackCount` 取小）；`rows = ceil(trackCount / maxCols)`；`cols = ceil(trackCount / rows)`（列数由行数反推，最后一行尽量满）；
  - 高度：`tileHeight = max(minTileHeight, (height - (rows - 1) * gap) / rows)`；`contentHeight = rows * tileHeight + (rows - 1) * gap`；超出 `height` 时由 `Viewport` 纵向滚动；
  - 有 `columnOverride`（来自 `scope.columns`：0 = 自动，1–5 固定列数；超出 `trackCount` 时 clamp 到 `trackCount`）时 `cols = clamp(override, 1, trackCount)`，其余同上；
- 该文件被 `vgm_ui_test` 的纯函数测试覆盖（`Tests/UiButtonTest.cpp` 新增 `checkScopeLayout()`）；不依赖主题绘制。

### 4.4 `plugin/Source/ui/OscilloscopePanel.{h,cpp}`（新增，替代 ContentSlot 里的占位）

`ContentSlot.cpp:1500-1510` 的嵌套 `ScopePanel` 删除，改由独立类负责。职责：

- 持有 `PlaybackEngine&`、每轨显示状态（`scope::TraceState`、归一化后的绘制路径点）、历史 scratch 缓冲（在 `resized`/`songChanged`/采样率变化时按最大需要分配）、本帧元信息（轨道列表/芯片分组/是否降级）。
- `refresh()`（由 ContentSlot 的刷新路径在可见时调用）：
  1. 读取示波器设置（`scope.columns`、`windowMs`、`trigger`、`colorMode`、`removeDc`、`normalise`），构成 `TraceOptions` 与布局参数；设置变更后下次刷新即生效；
  2. 若 `engine.getTrackScopeGeneration()` 与上次不同：清所有 `TraceState`，按新轨道数/采样率准备 scratch 与缓存 `outputSampleRate`；
  3. 读取 `engine.getTracks()` / `engine.getChips()` 更新标签、图标、颜色槽位（换歌或重建后刷新）；
  4. 若 `!hasTrackScopes()` 或 `!engine.isMixerEnabled()`：进入降级模式，读 `engine.readScope` 走同一纯函数管线生成单张总混音轨迹；否则逐轨 `readTrackScope` + `computeTrace`；
  5. 记录需要重绘的区域（`repaint()`；轨道多时可按帧整块重绘，30 帧 × 数十轨在预算内，不需要过度微管理）。
- `paint()`：
  - 卡片内布局：内边距 12 px；标题行高 28 px，标题 `view.oscilloscope`（13 px bold，`primaryText`）在左；**右上角只有一个齿轮设置按钮**（`IconButton`，新 `IconButton::Icon::settings`，`secondaryText` 图标/stroke，不显示标题旁的 meta 文本）；组件 id `oscilloscope.settings`，tooltip 用 i18n `oscilloscope.settingsTooltip`；
  - 设置按钮点击调用面板的 `std::function<void()> onOpenSettings`（由 `ContentSlot` → `PlayView` → `PluginEditor::showSettingsPage("oscilloscope")` 接线）；面板本身不认识 `SettingsOverlay`/编辑器；
  - **不放混音器开关、音频去直流按钮、归一化按钮**；齿轮是标题行唯一按钮（D12）；
  - 降级提示条（如有）：高 28 px，`scopeTile` 圆角 6 px + `scopeGrid` 细边，`secondaryText` 11 px；
  - 网格：按 `computeScopeGrid(..., scope.columns)` 放置；每个格子绘制圆角 8 px，底色 `scopeTile` 向 `scopeGrid` 的轻微渐变（顶部→底部，底部混入约 25%），1 px `scopeGrid` 边框；分隔/留白露出卡片底色；
  - 每格：左上角 15 px 图标（`drawChannelGlyph(chips::familyOf(channelKind))`，`secondaryText`；`family==none` 不画）+ `name`（`primaryText` 11.5 px）+ ` (groupName)`（`secondaryText`）；绘制区域左右内缩 10 px、顶部让出 28 px 给标签、底部 10 px；中心一条极淡的水平参考线（`scopeGrid` 半透明）；
  - 曲线：用 `juce::Path` 以 2.0 px 圆头/圆角描边；颜色由 `scope::colorSlot(scope.colorMode, ...)` 得到槽位后取 `theme::scopeColor(slot)`（映射见 §4.6）；静音/静止轨画水平直线（同色 0.85 alpha）；曲线振幅被限制在绘制区 ±`0.86` 内（固定刻度时按 `scale = 1.0`）；
  - 滚动：轨道超出一屏时 `Viewport` 纵向滚动，滚动条使用主题现有 `scrollBarThumb/Track`；轨道格随窗口宽高实时重排。
- 空态：未载入歌曲 → 居中 `visualiser.scopeNoSong`；有歌曲无轨道 → `visualiser.scopeNoTracks`；均为 `secondaryText`。
- 降级模式：顶部提示条 `visualiser.scopeMixerOff`；下方一张占满宽度的「总混音」卡片，标签 `visualiser.scopeMixLabel`，颜色用 `theme::accent()`，数据来自 `readScope` + 同一触发/去均值/归一化管线。
- 生命周期：`refreshLanguage()` 更新标题/tooltip/文案并重绘；`songChanged()` 清状态；外部（ContentSlot）负责 `setTrackScopeWanted` 与 `resized`。
- 测试可查询：`int trackCardCount() const`（当前显示的卡片数：逐轨模式为轨道数，降级为 1，空态 0）、`bool isFallback() const`，以及设置按钮的组件 id `oscilloscope.settings`，供 `vgm_app_test`（沿用 `channelRowCount()` 的先例，`ContentSlot.h:96-107`）和脚本定位。

### 4.5 `plugin/Source/ui/ContentSlot.{h,cpp}`（修改）

- 删除嵌套 `ScopePanel`（`ContentSlot.cpp:1500-1510`），改用 `std::unique_ptr<OscilloscopePanel> scopePanel`，创建/添加/显隐逻辑同现有（`:1547-1582`）。
- 新增 `std::function<void()> onOpenSettings`：`scopePanel->onOpenSettings` 转发到 `PlayView::onOpenScopeSettings`，`PluginEditor` 接到 `showSettingsPage("oscilloscope")`（与 `settingsOverlay` 现有回调同一形状，`PluginEditor.cpp:205-213`）。
- `setView()`：`engine.setTrackScopeWanted(view == ContentView::oscilloscope)`；切到示波器时标记面板重置（或在 `refresh()` 里由 generation 自动处理）；同时按当前视图重设定时器频率（见下）。`~ContentSlot()` 里 `setTrackScopeWanted(false)`。
- **刷新率拆分与重命名**：`ContentSlot` 的刷新定时器按当前视图选择频率——键盘可见时用 `keyboard.refreshHz`（原 `ui.refreshHz` 改名，默认 15）驱动 `refreshChipState()`；示波器可见时用 `scope.refreshHz`（默认 30）驱动 `refreshScope()`；其余视图可停掉或保持 `keyboard.refreshHz`，但不应在 15 Hz 的空转中重复刷新示波器。每次 tick 检查两个设置与视图，变化时 `startTimerHz(wanted)`。不新增第二个定时器；`ui.refreshHz` → `keyboard.refreshHz` 的改名覆盖 `SettingsStore` key、getter/setter 以及设置页的读写，旧 key 不读不迁移。
- `refreshScope()`：与 `refreshChipState()` 对称，由 `refresh()`（无头 harness 路径）与 `timerCallback()` 共同调用；仅当 `current == oscilloscope && scopePanel->isVisible()` 时工作，不可见时关闭 wanted；可见时打开 wanted 并调用 `scopePanel->refresh()`；若当前视图不是示波器则直接返回（避免在 15 Hz 的其他页上刷新示波器）。
- `refreshLanguage()`/`songChanged()`/`resized()` 转发给 `scopePanel`；`ContentSlot::paint()` 保持给非 mixer 面板画卡片外框；`scopePanel` 的 bounds 仍用 `inner`（`:1856-1860`）。
- 去掉旧占位文案 `visualiser.scopePlaceholder` 的绘制（注意该键当前在语言文件中**没有定义**，见调研）。

### 4.6 `plugin/Source/ui/Theme.{h,cpp}`（修改）

按规则 §7 的四步，在 `Palette` **末尾**追加（两份初始化列表同位置追加，避免初始化错位）：

| 字段 | Light | Dark | 角色 |
|---|---|---|---|
| `scopeTile` | `0xfff3f4f8` | `0xff252a33` | 示波器格子底；永远比 `card` 深一档（凹进去的显示窗） |
| `scopeGrid` | `0xffdde0e8` | `0xff161a21` | 格子边框/分隔与参考线（深色主题比格子更深） |
| `scopeColors` | `std::array<juce::Colour, 32>`，32 个浅色主题色 | `std::array<juce::Colour, 32>`，32 个深色主题色 | 所有示波器曲线的颜色来源；索引 `0..31`；两种主题各 32 个 |

- `Theme.h` 增加 `<array>` 与 `std::array<juce::Colour, 32> scopeColors` 字段，并加访问器：

  ```cpp
  inline juce::Colour scopeColor (int index)
  {
      const auto& colours = palette().scopeColors;
      const int n = (int) colours.size();
      return colours[(std::size_t) (((index % n) + n) % n)];
  }
  ```
  以及 `scopeTile()` / `scopeGrid()` 访问器。
- **32 色的约束**：每套主题 32 个互不相同、在 `scopeTile` 上清晰可辨的颜色；相邻槽位的色相/明度差异明显（循环使用时相邻轨道不撞色）；具体色值在两个初始化列表中各写一组（不进面板，不在绘制处出现 `Colour(0x...)`）。第一版色值在更新原型时一并定稿并同步到 `Theme.cpp`；原型 `PALETTES.light/dark.scopeColors` 与 `Theme.cpp` 必须逐项一致。
- **颜色槽位映射**（`scope.colorMode`，由纯函数 `scope::colorSlot` 决定，面板只查 `theme::scopeColor(slot)`）：

  | 模式 | 取值 | 槽位 |
  |---|---|---|
  | `family`（按通道类型） | `pulse` / `triangle` / `saw` / `noise` / `fm` / `wavetable` / `pcm` | 固定 `0..6`（与 `ChannelFamily` 顺序一致）；`ChannelFamily::none` 不取槽位，用 `secondaryText` |
  | `chip`（按芯片） | `engine.getChips()` 的第 i 个芯片卡片条目 | `i % 32`；**芯片卡片有几项就几组** |
  | `single`（单色） | 所有轨道 | `0` |
  | `track`（每个通道独立颜色，默认） | `engine.getTracks()` 的第 t 条轨道 | `t % 32` |
  超过 32 组/32 轨按 `% 32` 循环。
- **芯片分组的来源**：`chips` 卡片条目与轨道归属必须来自同一份构建结果。设计上给 `TrackInfo` 增加 `chipIndex`（轨道与芯片列表在同一次 `describeSong` / 后端构建中产生，填 `[0, chips.size())`；联动设备如 YM2610 的 SSG、OPL4 的 YMF262 跟随其主芯片卡片条目），颜色模式、芯片卡片与测试读同一个字段；不在 UI 里按名称字符串猜。`chip` 模式因此组数恒等于 `engine.getChips().size()`。
- 颜色不是唯一分类依据：每条曲线始终伴随通道类型图标与文字标签（无障碍）。
- 32 色未来可供键盘页复用，见 `docs/memo/2027-01-01-keyboard-page-shared-32-colours.md`。
- 提交前按规则自检：除 `Theme.cpp` 外不出现 `Colour(0x...)`/`Colours::xxx` 字面量（`transparentBlack` 除外）。

### 4.7 文案键与清理

在 `plugin/assets/i18n/en.lang` 与 `zh-Hans.lang` 同步新增（`language.txt` 覆盖菜单 `view.oscilloscope` 已有）：

| key | en | zh-Hans |
|---|---|---|
| `visualiser.scopeNoSong` | `No song is loaded.` | `未载入歌曲。` |
| `visualiser.scopeNoTracks` | `This song has no tracks to display.` | `这首歌没有可显示的轨道。` |
| `visualiser.scopeMixerOff` | `Mixer is off — showing the combined waveform only. Turn the mixer on to see one trace per track.` | `混音器已关闭 — 仅显示总混音波形。开启混音器后可查看逐轨波形。` |
| `visualiser.scopeMixLabel` | `Mix` | `总混音` |
| `oscilloscope.settingsTooltip` | `Oscilloscope settings` | `示波器设置` |
| `settings.oscilloscope` | `Oscilloscope` | `示波器` |
| `settings.oscilloscope.explanation` | `How the oscilloscope draws each track and how fast it refreshes.` | `示波器的绘制方式与刷新速度。` |
| `settings.oscilloscope.columns` | `Columns` | `屏幕列数` |
| `settings.oscilloscope.columnsAuto` | `Auto` | `自动` |
| `settings.oscilloscope.windowMs` | `Display window` | `展示窗口长度` |
| `settings.oscilloscope.trigger` | `Trigger` | `触发方式` |
| `settings.oscilloscope.trigger.peak` / `.rising` / `.off` | `Peak speed` / `Rising edge` / `Off` | `峰值` / `上升沿` / `关闭` |
| `settings.oscilloscope.colorMode` | `Waveform colour` | `波形配色` |
| `settings.oscilloscope.colorMode.family` / `.chip` / `.single` / `.track` | `By channel type` / `By chip` / `Single colour` / `One colour per channel` | `按通道类型` / `按芯片` / `单色` / `每个通道独立颜色` |
| `settings.oscilloscope.refreshHz` | `Oscilloscope refresh rate` | `示波器刷新率` |
| `settings.oscilloscope.refreshHzTooltip` | `How many times a second the oscilloscope redraws.` | `示波器每秒重绘的次数。` |
| `settings.oscilloscope.removeDc` | `Remove DC offset (display)` | `去直流（显示）` |
| `settings.oscilloscope.removeDcHint` | `Display only. This does not change the audio or the mixer.` | `仅影响显示，不改变声音，也不影响混音器。` |
| `settings.oscilloscope.normalise` | `Normalise amplitude` | `幅度归一化` |
| `settings.oscilloscope.normaliseHint` | `Scale each track so its waveform fills the tile. Off uses a fixed full-scale view.` | `逐轨放大波形以便看清；关闭时按固定满幅刻度显示。` |

- 旧键 `settings.keyboard.refreshHz` / `settings.keyboard.refreshHzTooltip` 的文案改为明确指向键盘视图（例如 `Keyboard refresh rate` / `Keyboard refresh rate: how many times a second the keyboard redraws` / `键盘刷新率` / `键盘刷新率：键盘视图每秒重绘的次数`）；存储 key 同步从 `ui.refreshHz` 改名为 `keyboard.refreshHz`（getter/setter 改名），开发阶段无外部用户，不留旧 key 兼容读取。
- 移除第一版拟在标题栏显示的 `visualiser.scopeTrackCount` / `visualiser.scopeSummary`（标题栏不再显示 meta）。
- 清理未定义/不再使用的旧键：代码里 `visualiser.scopePlaceholder` 引用删除（当前 `.lang` 本就没有它）；`visualiser.scopeIdle` 若最终无引用则从 `en.lang:232` / `zh-Hans.lang:228` 一并删除。不要留"无定义文案键"。

### 4.8 `plugin/CMakeLists.txt` 与测试来源

- 新增 `Source/playback/TrackScope.cpp`、`Source/ui/ScopeLayout.cpp`、`Source/ui/OscilloscopePanel.cpp`（若 ScopeLayout 头文件内联则无需 cpp）到 `VGMToybox` 的 `target_sources`；`TrackScope.cpp` 同时加到单独编译 `PlaybackEngine.cpp` 的 `vgm_mixer_test`、`vgm_core_test` 源列表（`vgm_app_test` 链接 `VGMToybox`，自动带上）；实现时用 grep 确认所有列出 `Source/playback/PlaybackEngine.cpp` 的目标，避免链接缺符号。`OscilloscopeSettingsPage` 留在 `SettingsOverlay.{h,cpp}`（与其它设置页同一文件，无需新 target 源）。
- 新单测：
  - `Tests/TrackScopeTest.cpp`：纯函数 + 环（可被 `vgm_core_test` 的 `main` 调用，或并入 `Tests/PlaybackCoreTest.cpp` 的一个 `[10]` 段；测试入口按现有习惯保留在 console 测试）；覆盖三种触发模式、`removeDc` 开/关、`normalise` 开/关（含固定刻度）、静音常量偏移 `flatY`、颜色槽位映射；
  - `Tests/PlaybackCoreTest.cpp`：FakeBackend 段增加逐轨示波器集成检查（3 个不同频率轨道、静音/增益/声部语义、generation 重置、容量含最大 100 ms 窗口）；`[9]` settings store 段增加 `scope.*` 默认值/round-trip/clamp、枚举非法值回退；
  - `Tests/UiButtonTest.cpp`：`checkScopeLayout()` 纯布局断言（12 轨→4×3、19 轨→5×4、窄宽、override 1–5、滚动高度）及 32 色数量/两套主题访问；
  - `Tests/AppHarnessTest.cpp` + 脚本：
    - `Tests/scripts/oscilloscope-basic.txt`：菜单切页、`scopeTrackCount == 19`（VRC7 测试曲）、点击 `oscilloscope.settings` 断言设置页打开并停在 `settings.page.oscilloscope`、`shot` 产物供人工查看；
    - `Tests/scripts/oscilloscope-settings.txt`：通过 `settings oscilloscope` 打开页面，依次改 `settings.oscilloscope.columns/.windowMs/.trigger/.colorMode/.refreshHz/.removeDc/.normalise`，关闭后断言面板布局/行为随设置变化与持久化；
    - `Tests/scripts/oscilloscope-states.txt`：混音器关闭降级、空态、芯片静音后平直、暂停/停止/seek、25 轨滚动（配合 M4）。
- 既有测试同步：全部现有 `vgm_mixer_test` / `vgm_core_test` / `vgm_chip_test` / `ctest` 继续通过；现有 `readScope` 测试（`PlaybackEngineTest.cpp:2562-2584`）保持；`settings.keyboard.refreshHz` 只改文案不改 key。

### 4.9 设置存储：`SettingsDefaults.h` / `SettingsStore` / `NumericSettings.cpp`

所有示波器偏好属于**应用级设置**（`SettingsStore` 写入 `settings.xml`），不放进 `SessionState`（那是歌曲/工程的 `mixerEnabled`、`dcBlockEnabled` 等状态）。默认/范围只在 `SettingsDefaults.h` 的 `namespace scope` 定义；数值项的标签/单位进入 `NumericSettings.cpp` 的 `numericSettings()` 表（`windowMs` 带 `" ms"` 后缀，`refreshHz` 带 `" Hz"` 后缀），避免设置页与读取处各写一份范围。

| key（`SettingsStore`） | 类型 | 默认 | 取值/范围 | 说明 |
|---|---|---|---|---|
| `keyboard.refreshHz` | int | `15` | `10..60`，步长 1 | 原 `ui.refreshHz` 改名（getter/setter：`getKeyboardRefreshHz` / `setKeyboardRefreshHz`）；仅键盘视图的刷新率；可一并注册进 `numericSettings` 表带 `" Hz"` 后缀 |
| `scope.columns` | int | `0`（自动） | `0` 自动；`1..5` 固定列数 | `0` 与显式列数都用整数存，非法值 clamp/回退 `0` |
| `scope.windowMs` | int | `33` | `10..100`，步长 1 | 数值设置表，标签 `settings.oscilloscope.windowMs`，后缀 `" ms"` |
| `scope.trigger` | enum/字符串 | `peak` | `peak` / `rising` / `off` | 字符串持久化便于阅读，非法值回退 `peak` |
| `scope.colorMode` | enum/字符串 | `track` | `family` / `chip` / `single` / `track` | 非法值回退 `track`（每个通道独立颜色） |
| `scope.refreshHz` | int | `30` | `10..60`，步长 1 | 数值设置表，后缀 `" Hz"`；仅示波器可见时生效 |
| `scope.removeDc` | bool | `true` | 开/关 | 仅显示层去均值（D5），不触碰音频 |
| `scope.normalise` | bool | `false` | 开/关 | 逐轨自动归一化 / 固定刻度（D6，默认固定刻度） |

- 刷新率设置：现有 `ui.refreshHz` → `keyboard.refreshHz` 的改名覆盖 `SettingsStore.cpp` 的 key 与 getter/setter（`getRefreshHz`/`setRefreshHz` → `getKeyboardRefreshHz`/`setKeyboardRefreshHz`）、`SettingsOverlay` 的 `KeyboardSettingsPage` 及 `ContentSlot` 调用处；无旧 key 兼容分支。
- `SettingsStore` 的 setter 做范围限制与非法值回退；读取处（`OscilloscopePanel::refresh`、`ContentSlot` 定时器）通过 getter 读取，不直接读文件键。设置面板改动后下一次 `refresh()` 即生效；关闭设置遮罩后回到示波器即可看到新配置，无需重启。

### 4.10 示波器设置页与齿轮入口接线

- 在 `SettingsOverlay.cpp` 的 `kPages` 表加一行（放在 `keyboard` 之后）：

  ```cpp
  { "oscilloscope", "settings.oscilloscope", &makePage<OscilloscopeSettingsPage>, false },
  ```
- `OscilloscopeSettingsPage`（`SettingsOverlay.h/.cpp`，与 `KeyboardSettingsPage` / `FmSettingsPage` 同一模式）：
  - `getViewId()` 返回 `"settings-oscilloscope"`；`getViewName()` 返回 `i18n::tr("settings.oscilloscope")`；`refresh()`/`paint()`/`resized()`/`lookAndFeelChanged()`/`refreshLanguage()`；
  - 控件与组件 id（供 `vgm_app_test` 定位）：`ComboBox` 列数 `settings.oscilloscope.columns`（`自动` + `1..5`）；`Slider` 展示窗口 `settings.oscilloscope.windowMs`（数值框带 ` ms`）；`ComboBox` 触发 `settings.oscilloscope.trigger`（峰值/上升沿/关闭）；`ComboBox` 配色 `settings.oscilloscope.colorMode`（四模式）；`Slider` 刷新率 `settings.oscilloscope.refreshHz`（带 ` Hz`）；`ToggleButton` 去直流 `settings.oscilloscope.removeDc`（旁附 `removeDcHint`）；`ToggleButton` 幅度归一化 `settings.oscilloscope.normalise`（旁附 `normaliseHint`）；
  - `refresh()` 从 `SettingsStore` 读值；每个控件的回调写回 store；`lookAndFeelChanged()` 重新着色（参照现有页的 `colourSliderTextBox`）；heading 用 `paintHeading`；较长说明按 `WrappedLabel`/两行标题规范处理，避免压缩字形。
- **齿轮按钮与打开路径**：
  - `IconButton::Icon` 增加 `settings`（齿轮图形加入 `Icons.cpp` 图标绘制/或相应图标资源），`OscilloscopePanel` 标题行右侧创建该按钮，组件 id `oscilloscope.settings`，tooltip/accessible name = `oscilloscope.settingsTooltip`；
  - 点击 → `OscilloscopePanel::onOpenSettings()` → `ContentSlot::onOpenSettings()` → `PlayView` 转发回调 → `PluginEditor::showSettingsPage("oscilloscope")`；`showSettingsPage` 已有（`PluginEditor.cpp:917-925`），它先 `showSettings()` 再调 `settingsOverlay.showPage(pageId)`，`showPage` 按 `kPages` 的 id 匹配并切换页面（`SettingsOverlay.cpp:2099-2120`），无需改 `SettingsOverlay` 的打开 API；
  - 打开设置面板时是全窗口遮罩：示波器面板在下面停止被看见；关闭后下一次刷新读新设置并重绘。示波器页**没有**任何混音器/去直流/归一化按钮（D12），标题栏右侧只有齿轮。

## 5. UI/UE 规格与原型说明

**单文件原型**：`docs/desgin/2027-01-01-oscilloscope-panel-prototype.html`（已按本轮 D4–D12 同步，并通过无头浏览器交互/配色/直流/布局断言与截图查看）

**产品界面规格（2027-01-01 第二轮决策后）**

- 示波器卡片：
  - 标题行左侧：`view.oscilloscope`；**右侧只有一个齿轮设置按钮**（`oscilloscope.settings`），点击打开 Settings 遮罩并跳到 `oscilloscope` 页；
  - 不显示轨道数/窗口等常驻 meta 文本，不显示混音器开关、音频去直流、归一化按钮（D11/D12）；
  - 卡片正文：网格、提示条、空态、降级总混音卡片同 §4.4；颜色按 `scope.colorMode` 的四种模式取 32 色之一。
- 示波器设置页（`settings.oscilloscope`）从上到下：
  1. 屏幕列数：自动 / 1 / 2 / 3 / 4 / 5；
  2. 展示窗口长度：10–100 ms 滑块，数值框带 `ms` 单位，默认 33 ms；
  3. 触发方式：峰值（默认）/ 上升沿 / 关闭；
  4. 波形配色：每个通道独立颜色（默认）/ 按通道类型 / 按芯片 / 单色；
  5. 示波器刷新率：10–60 Hz 滑块，带 `Hz` 单位，默认 30 Hz；
  6. 去直流（显示）：开/关，默认开；附「仅影响显示，不改变声音，也不影响混音器」提示；
  7. 幅度归一化：开/关，默认关；附固定满幅刻度说明。
- 默认值：深/浅色跟随主题设置；列数自动；窗口 33 ms；触发峰值；配色每个通道独立颜色；示波器刷新率 30 Hz；显示去直流开；归一化关（固定刻度）。
- 32 色：两套主题各 32 个变化色，所有示波器模式的颜色只来自这 32 个（`scope::colorSlot` → `theme::scopeColor`）；具体色值在更新原型时与 `Theme.cpp` 一起定稿。

**原型的角色与同步完成状态**

- 原型仅用于讨论 UI/UE，不属于正式界面；右侧「原型控制」不属于产品，已精简为只保留演示歌曲、界面主题、界面语言、混音器模拟开关四项外部状态控制，不再重复示波器设置。
- 本轮已同步：齿轮按钮 + 设置遮罩/示波器设置页 mock（七个设置行，含 `ms`/`Hz` 单位与默认值；其它设置页在原型中为占位说明）；标题栏去掉 meta 文案；32 色 × 两套主题 × 四种模式（通道类型/芯片/单色/每通道独立）；默认刷新率 30 Hz；窗口默认 33 ms；`normalise=off` 固定 ±1.0；`removeDc=off` 时静音直流轨显示偏移线；保留 12/11/25 轨、空态、混音器关闭降级与走带交互。
- 原型内可交互的产品行为：齿轮打开设置并跳到示波器页、设置页参数即时保存并在关闭后生效、菜单视图/主题切换、芯片静音勾选、走带播放/暂停/停止/回开头/seek。URL 参数（`?theme=light`、`?color=chip`、`?settings=oscilloscope`、`?dc=off`、`?norm=fixed`、`?t=2.4`、`?song=ensemble` 等）方便评审截图。

## 6. 里程碑与验收

> 状态在本表回写；基线为 v0.12.0（`3dd0668`）。

### 6.1 一次交付阶段（本功能）

| 里程碑 | 内容 | 可数验收 | 状态 |
|---|---|---|---|
| **M0** 调研、设计、UI/UE 原型与两轮决策 | 调研文档、设计文档、单文件交互原型、第二轮决策回写（D1–D12） | 调研/设计/原型 3 个文档落地；D1–D12 逐项有结论；原型已同步齿轮 + 设置遮罩 + 32 色四模式 + 新默认值，并通过无头浏览器交互/颜色/直流/布局断言与截图查看 | **完成**（原型与文档已确认并作为实现依据） |
| **M1** 引擎逐轨采集与核心纯函数 | `TrackScope` 环/触发/显示管线/颜色槽位、engine API、`TrackInfo.chipIndex` 归属、`mixTracks` 捕获、CMake、纯函数与 FakeBackend 测试 | 新增 `TrackScope` 断言 ≥ 28 条（三种触发模式、取窗保持、`removeDc` 开/关、`normalise` 开/关含固定刻度、静音偏移线、容量含 100 ms 最大窗口、环回绕、generation、四种颜色槽位）全绿；FakeBackend 3 轨频率隔离 + 增益/静音/独奏语义断言 ≥ 5 条全绿；NSF 与 libvgm 资产断言 `chipIndex` 合法且分组数等于 `getChips().size()`；`vgm_mixer_test` 原有输出电平与求和断言不回归；`render()` 无新增分配（AllocProbe/starvedBlocks 0） | **完成**（`TrackScopeTest.cpp` 纯函数 + FakeBackend 集成；真实后端抽测 VRC7/GYM/NSF/minimal 均通过） |
| **M2** 示波器面板、32 色主题与齿轮入口 | `OscilloscopePanel`、`ScopeLayout`、`Theme` 的 `scopeTile`/`scopeGrid`/`scopeColors[32]`、`ContentSlot` 接入、标题栏齿轮按钮（仅存在与外观；打开动作在 M3）与占位清理 | `vgm_ui_test` 布局纯函数断言 ≥ 8 条（12 轨→4×3、19 轨→5×4、窄宽、滚动、override 1–5）与调色板断言 ≥ 4 条（两套主题各 32 色、索引回绕、槽位映射）全绿；`vgm_app_test` 脚本 `oscilloscope-basic.txt` 断言空态/轨道卡片数/自动列数/齿轮存在/混音器关闭降级 ≥ 6 条全绿；`build/shots/` 输出浅色/深色/窄窗口/降级截图并经人工查看；旧占位与无定义文案引用消失；颜色字面量自检输出为空 | **完成**（`oscilloscope-basic.txt` 用仓库资产 `vrc7_song.nsf`（11 轨、4 列）以进 CI；四种配色截图随 M3 设置页落地后补；`oscilloscope-shots.txt` 已入手工截图清单） |
| **M3** 示波器设置页、持久化与选项生效 | `scope.*` 与 `keyboard.refreshHz` 设置键/默认值/校验、`NumericSettings` 表项、`OscilloscopeSettingsPage` 注册、齿轮→`showSettingsPage("oscilloscope")`、`ContentSlot` 按视图切换刷新率、选项接入面板 | `vgm_core_test` 设置项断言 ≥ 12 条（7+1 个键的默认值/round-trip/边界 clamp/非法枚举报错回退、`keyboard.refreshHz` 改名）全绿；`oscilloscope-settings.txt` 断言 ≥ 10 条（齿轮按钮打开设置遮罩且当前页为 `settings.page.oscilloscope`；七个控件可改并写入/读回；关闭后列数/窗口/触发/配色/去直流/归一化均改变面板结果）；`numericSettings` 含带 ` ms`/` Hz` 后缀的项；en/zh 文案无未定义键 | **完成**（`vgm_core_test` 20+ 条设置与文案断言；`oscilloscope-settings.txt` 39 条断言全绿；设置页与四色截图人工查看；`showPage` 同时同步侧边栏选中项） |
| **M4** 状态、降级与交互打磨 | 混音器关闭/不支持隔离降级、空态、暂停/停止/seek、芯片静音、滚动与响应式、i18n、按 D4–D12 同步原型并重验交互 | `oscilloscope-states.txt` 断言 ≥ 8 条（空态、混音器关闭提示+1 卡片、芯片静音后对应轨平直、暂停/停止/恢复、seek 清空、自动列数）；窄窗口（如 900×700）与 25 轨截图人工确认可滚动无截断；原型第二轮快照（齿轮+设置页+4 配色/32 色）人工查看并通过 ≥ 20 条交互断言；`uv run --project tools pytest` 不回归 | **完成**（`oscilloscope-states.txt` 21 条断言全绿；`language.txt` 补充示波器设置页中/英切换断言；700×600 窄窗与本地 19 轨 VRC7 截图已查看；原型第二轮快照此前已通过 30 条无头断言与截图；`tools pytest` 49 passed） |
| **M5** 总验证、审查与文档回写 | 干净构建全量回归、Code Review 与修复、文档状态与里程碑回写 | 干净构建 + 全量 `ctest` 通过（基线 Windows 60 → 新增测试后的数量）；`vgm_chip_test` 全绿且总 OK 数 ≥ 1472；`tools pytest` 49 passed 不降；完成一次 Code Review 记录与所有必修项；本文档状态表与调研结论更新 | **完成**（删除 `build/` 后干净构建通过；`ctest` 63/63、68.5 s；`vgm_chip_test` 1472 OK / 0 FAIL；`tools pytest` 50 passed；Code Review 记录 2 个 P2 + 10 个 P3 全部处理/记录，含工具链 SDK bin 路径修复） |

### 6.2 长期覆盖目标（不在本次交付）

| 目标 | 说明 | 状态 |
|---|---|---|
| 示波器视频/图片导出 | 参考 FamiStudio 的离线逐轨导出与编码 | 未开始 |
| 频谱 / FFT 视图 | 旧 M3 搁置项；本功能为其留出每轨无锁数据通路 | 未开始 |
| 键盘页颜色变化 | 复用示波器的 32 色主题调色板，见 `docs/memo/2027-01-01-keyboard-page-shared-32-colours.md` | 未开始 |
| 每轨冻结/放大/独奏查看 | 交互增强 | 未开始 |

## 7. 测试与验证计划

1. **纯函数（无窗口/无引擎）**：`ScopeRing`（容量按 `maxWindowMs=100` 推导、写入/静音、回绕、`readLatest` 截断、reset 后不可见旧数据）；`detectPeakSpeedTrigger` / `detectRisingEdgeTrigger`（周期正弦、方波、静音、无过零、极低频、噪声），直接断言索引/无触发返回值；`computeTrace`（窗口居中、触发保持、`trigger=off` 不保持、`removeDc` 开/关、`normalise` 开/关与固定刻度 ±1.0、静音常量 `flatY`、峰值衰减、缩放与 clamp）；`scope::colorSlot`（family/chip/single/track 四种映射与 `% 32` 回绕）；`computeScopeGrid`（12→4×3、19→5×4、窄宽、override 1–5、滚动高度）。
2. **引擎集成（FakeBackend）**：`PlaybackCoreTest` 现有 FakeBackend 3 轨（220/440/660 Hz、幅度 0.25，`FakeBackend.cpp:18-21`、`152-154`）：
   - 逐轨 `readTrackScope` 各自只含对应频率（可用零交叉计数/主频断言）；
   - 增益 0.5 → 样本幅度减半；静音/独奏 → 静音轨为全 0（D2）；
   - `setTrackScopeWanted(false)` 不写环，再开启/换歌/seek 后 generation 自增、旧数据不可见；
   - 采样率/块长变化（prepare 重建）后容量在 100 ms 最大窗口下仍 ≥ 3W+maxBlock；
   - `render()` 期间 `getStarvedBlocks()` 不增加；
   - 真实后端（libvgm/NSF）每轨 `chipIndex` 落在 `[0, getChips().size())`，且分组数 == 芯片卡片条目数。
3. **真实后端集成**：`vgm_mixer_test` 增加一段逐轨示波器抽查（打印/断言至少 1 首歌的轨道数、静音轨为 0、各轨 RMS 与示波器捕获一致）；NSF（`inPlaceChannelMix`）用 `test_file/nsf` 样本断言逐轨非空；VRC7 19 轨样本用于 UI 脚本的卡片数断言。
4. **设置存储与设置页**：`PlaybackCoreTest` `[9]` 段断言 `keyboard.refreshHz` 与 `scope.columns/windowMs/trigger/colorMode/refreshHz/removeDc/normalise` 的默认值、写入/读回、边界 clamp、非法枚举回退；`NumericSettings` 含 `scope.windowMs`（" ms"）、`scope.refreshHz`（" Hz"）与 `keyboard.refreshHz`（" Hz"）；`vgm_app_test` 的 `settings oscilloscope` 打开页面并逐项修改，组件 id `settings.oscilloscope.*` 全部存在，关闭后回到示波器页生效。
5. **UI harness（无头）**：`vgm_app_test` 脚本 `oscilloscope-basic.txt` / `oscilloscope-settings.txt` / `oscilloscope-states.txt`：
   - 用 `menu invoke view.oscilloscope` 切页，`engine play` + `host` 推进后断言 `scopeTrackCount`、降级/空态、芯片静音后的平直状态；
   - 点击 `oscilloscope.settings` 断言 `settings.page.oscilloscope` 可见；改七项设置后断言控件值与关闭后的布局/显示行为；
   - `shot build/shots/oscilloscope-light.png` / `oscilloscope-dark.png` / `oscilloscope-mixer-off.png` / 四种配色截图，**真的查看图片**确认布局、颜色、文字截断（规则 §7.5：不做像素断言）；
   - `language.txt` 增加新文案键/语言切换后的标题断言。
6. **性能**：`vgm_mixer_test` 的 `[5] render cost` 已在 19 轨 VRC7 样本上对比开启/关闭逐轨捕获（20 块 × 512 样本，44.1 kHz）：混音基线约 15 ms，三次测得差值 +1.2 ms（+8.1%）、+1.4 ms（+8.5%）、−0.3 ms（噪声内），`starvedBlocks` 始终 0。20 块样本太短，噪声与差值同量级，因此只断言 `starvedBlocks == 0`；按最坏 +1.4 ms 计约占 0.23 s 音频实时预算的 0.6%。设计预期的 `< 2%` 未被稳定测得，实测数字与讨论见 `docs/review/2027-01-01-oscilloscope-panel-review.md` §5。面板每帧每轨至多复制 3W 个 float 并以每像素至多 2 点描边，30 Hz 下远小于混音渲染。

## 8. 风险与对策

| 风险 | 影响 | 对策 |
|---|---|---|
| 逐轨捕获改变混音输出/浮点结果 | 音频回归、现有 dB 断言失败 | `effectiveGain` 复用同一变量，不改 `gainL/gainR` 公式；测试锁定现有输出与求和 dB；捕获只在旁路写入 |
| UI 读环时音频写入造成撕裂 | 一帧波形接缝 | 容量 ≥ 3W+maxBlock + acquire/release 写计数；触发状态按快照 `endSample` 更新；验收允许最多一帧接缝且不影响音频 |
| 采样率很高时内存增大 | 多轨宿主占用 | 容量按 `maxWindowMs=100` 推导并纳入测试（44.1/48 kHz 为 16384 float/轨，192 kHz 为 65536）；记录 192 kHz × 64 轨约 16 MB 的上界，可在后续加全局上限 |
| 直流偏移/归一化把静音或底噪放大 | 假波形 | 静音门限 `kSilenceAcPeak`、最小全幅峰值 `0.010`、去均值与衰减常数、固定刻度 ±1.0 的纯函数单测；`removeDc`/`normalise` 只进显示路径 |
| 32 色在两套主题上的可区分度不足或循环撞色 | 多条轨道看起来同色 | 32 色由主题固定维护（两套各 32 个），按色相/明度交错排序；截图检查浅/深主题与四种模式；颜色不是唯一辨识手段（图标 + 文字标签始终在位）；槽位映射纯函数单测 `% 32` 回绕 |
| 按芯片分组的归属与芯片卡片不同步 | 颜色组数或归属错、重复同名芯片混淆 | `TrackInfo.chipIndex` 由后端在构建轨道与芯片列表时同一次填写；单测断言 `chipIndex` 范围与组数 == `getChips().size()`；联动设备跟随主芯片条目需在 §9 确认 |
| 示波器设置键/默认值分散或非法值 | 行为不一致、旧偏好失效 | 所有 `scope.*` 与 `keyboard.refreshHz` 默认/范围只在 `SettingsDefaults.h`；数值项进 `NumericSettings` 表；`SettingsStore` setter 统一 clamp/回退；旧 `ui.refreshHz` 改名后不保留兼容读取（开发阶段无外部用户） |
| 低刷新率下观感偏卡 | 与 FamiStudio 视频 60 fps 差距 | 示波器已有独立 `scope.refreshHz`（默认 30，可到 60）；原型同步后按实际观感评审默认值 |
| 过多轨道/窄窗口布局溢出或截断 | UI 难看、不可读 | 纯布局函数 + 滚动 + 省略号；`vgm_app_test` 窄宽/25 轨截图人工查看 |
| 颜色字面量/主题不同步 | 规则 §7 缺陷 | 四步法只改 `Theme`；提交前运行规则自检 grep 并检查两份初始化同位置；`scopeColors` 在 `kLight`/`kDark` 同位置追加 |
| 忘记清理占位与文案键 | 死代码/空文案 | M2/M3/M4 验收含 `scopePlaceholder` 移除、`scopeIdle` 清理、语言文件键完整性检查 |
| 设置页与示波器之间的时效/显示错位 | 改完设置看不到效果或仍用旧值 | 设置遮罩关闭后 `ContentSlot` 下一次 `refresh()` 从 store 读取；`oscilloscope-settings.txt` 断言关闭后列数/窗口/触发/配色/刷新率/去直流/归一化生效 |

## 9. 已确认与剩余确认项

第二轮讨论已确认并写入 D4、D5、D6、D7、D8、D10、D11、D12：
- 触发方式只有「峰值（默认）/ 上升沿 / 关闭」，不增加下降沿或冻结；
- 按芯片分组与芯片卡片条目数一致：同型号重复芯片分两组，联动设备跟随主芯片条目同组同色；
- 单色用槽位 0，通道类型用槽位 0–6，超过 32 组/轨按 `% 32` 循环；每主题 32 色具体色值在同步原型时定稿并写入 `Theme.cpp`；
- 原 `ui.refreshHz` 连同 getter/setter 改名为 `keyboard.refreshHz`（`getKeyboardRefreshHz`/`setKeyboardRefreshHz`），不保留旧 key 兼容读取。

**剩余仅一项待确认（Q3）**：标题栏「只读信息」指的是上一版原型标题右侧那行灰字摘要 `12 轨 · 33.3 ms · 峰值触发`（从设计数据里拼出来的只读文本，不是输入框，也不是某个功能按钮）。你之前说“右上角应该只有一个设置按钮”，所以当前设计把整行摘要也去掉了，标题栏只留左侧标题 + 右侧齿轮。若希望保留这行只读摘要（放在齿轮左侧或标题旁），告知即可改回；不加也能从设置页与卡片数量看到等效信息。

**原型同步**：本轮已按 D4–D12 更新 `docs/desgin/2027-01-01-oscilloscope-panel-prototype.html`（齿轮 + 设置遮罩/示波器子页 mock、无标题 meta、32 色 × 四配色模式、窗口 10–100 ms 默认 33 ms、示波器刷新率默认 30 Hz、归一化固定 ±1.0、去直流仅显示设置），并用无头 Chrome 跑过 30 条交互/颜色/直流/布局断言、查看深/浅主题、设置页、25 轨与空态截图；键盘页 32 色备忘录已建 `docs/memo/2027-01-01-keyboard-page-shared-32-colours.md`。实现已按本设计与原型落地（M1–M5 完成，审查记录见 `docs/review/2027-01-01-oscilloscope-panel-review.md`）。

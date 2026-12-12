# YMF271（OPX）：48 个槽行，按槽静音

> 2026-12-08。上一版把「一个 group = 一条通道」，sync 1 的两条声部因此挤在一行里，没法按轨区分。
> 这一版改成 **MDPlayer 的模型：一行 = 一个 slot**（12 组 × 4 槽 = 48 行），并给内核加了**按槽静音**。

## 一、为什么行必须是 slot

| sync | 一个 group 的四个 slot | 可听声部 |
|---|---|---|
| 0 | 1 个 4 算子声部 | 1（算法决定哪几个算子进混音） |
| 1 | 2 个 2 算子声部（bank 0+2、1+3） | 2 |
| 2 | 3 算子 + 1 个 PCM | 2 |
| 3 | 4 个 PCM slot | 4 |

「组」只在 sync 0 里等于一个声部。sync 1 的两条声部同时响时，组行只能显示其中一条——听众无法区分、
也无法单独静音。**slot 是唯一在播放中改 sync 也不会失效的身份。**

行名 `组-槽`（`1-1 … 12-4`），角色由当前 sync + 算法决定：

- **CAR**：进混音，可听、可独奏；
- **MOD**：只做相位调制（`ymf271.c` 的算法 switch 里该算子没有 `outputN =` 赋值），按键与音高都有，
  但**独奏是静音**——它本来就没有独立的混音项；
- **PCM**：采样槽（sync 3 的四个、sync 2 的第四个）。

界面上 MOD 行在波形格写 `MOD`；PCM 槽从 M5 起画采样波形与实测音高（见 §8.8）。

## 二、内核：按槽静音（vendored libvgm）

组掩码只有 12 位（每组一位），48 个 slot 表达不了，所以：

1. `libs/libvgm/emu/cores/ymf271.c`
   - `DeviceChannels` **12 → 48**（一行一个 slot）。
   - 新增 `SlotMute`（64 位）与 `ymf271_set_slot_mute`，挂在 `DEVRW_SLOTMUTE` 上。
   - `slot_mix_attenuation()` 只把**该槽在混音里的项**缩放为 0：调制输出照旧，
     所以静音一个调制器不会改变载波的音色；静音一个载波会让它所在声部少一个分量。
   - PCM 路径同样在音量后清零，样本继续走位置——取消静音是接着播，不是重头。
   - 组静音（`YMF271Group.Muted`，12 位）保留，供其它宿主使用。
2. `libs/libvgm/emu/EmuStructs.h`：新增 `DEVRW_SLOTMUTE`（0x82）。
3. `vgmplayer.cpp::RefreshMuting`：`DEVID_YMF271` 特例——`chnMute[0]` 是槽 0–31、`chnMute[1]` 是槽 32–47。
   这芯片没有链接设备，第二个字本来是空的。
4. 我们的隔离层：`ymf271RowMuteOptions(row)` 把**行号**换成**内核槽号**（`bank*12+group`）再取反。
   这一层翻译写错过一次：行 3 打成了槽 3，结果独奏静音、别的声部在别的轨下响——症状只有「静音」，
   没有报错。现在只有 `Ymf271Tables.h` 一处做这个换算。

## 三、解码器：一行一个槽

- `channelState(row)`：`row/4` 是组、`row%4` 是 bank；PCM 槽返回一击标记，FM 槽返回自己的音高/电平，
  并把 `audible` 置为「该算法让这个算子进混音，且 TL/电平不是静音」。`audible` 是 patch 的属性，
  不是「此刻有没有按键」，所以 MOD 行在音符之间也标 MOD。
- `voicePatch` 只挂在 **CAR** 槽上，按 `(group, pair)` 缓存；一次寄存器变化重建一次，行只在
  `voicePatch` 身份变化时重绘。
- `capturePatch(row)`：sync 0 取 4 个 bank，sync 2 取 3 个，**sync 1 取该行所在的一对（0+2 或 1+3）**；
  PCM 槽返回 false。patch 的第一个字节是 sync 模式（内核只对已知模式的组复制 synced 寄存器）。
- MIDI：`NoteExtractor` 现在要求 `gate && audible`，所以调制器不再产生重复音符；面板仍显示它的按键。

## 四、播放中改 sync

行集与 sync 无关：**永远 48 行**，改的只是每行「此刻是什么」。已验证：

- 合成用例 `testOpxSyncChangeKeepsTheRows`：sync 0 时 slot 1 是算子、slot 4 是载波；切成 sync 3 后
  slot 1 变成采样、`capturePatch` 返回 false；行数始终 48。
- 真实素材 22 首 **264 个 group 全都只用一种模式**，50 ms 之后没有任何 sync 写入——所以现有曲子
  踩不到，但实现不依赖这一点。

## 五、里程碑

| # | 内容 | 可数验收 | 状态 |
|---|---|---|---|
| M1 | 48 槽行 + `组-槽` 命名 + role | 22 首全部 48 行；`01 Title Demo` 显示 `1-1 … 4-3`；PCM 行无 `MOD` | **完成** |
| M2 | 按槽静音（内核 + 播放器 + 隔离） | 独奏 `2-3`、独奏 `1-3`（该槽在这段没有采样）、全混音三个 rms，口径与现行数字见 §6。**M2 当时记的「独奏 `1-1` → 0」已被 M5 作废**：那时 PCM 槽还没有样本 | **完成** |
| M3 | sync 1 / 2 各自成 patch | `testOpxSyncOnePairsAreSeparatePatches`（pair A = bank 0+2、pair B = 1+3）；sync 2 取 3 bank | **完成** |
| M4 | 播放中改 sync | `testOpxSyncChangeKeepsTheRows` | **完成** |
| M5 | PCM 槽的波形 | 采样波形、真音高；`01 Title Demo` 的 PCM 行有波形，`--notes` 出现 67/68/69 等实测音高；`ctest` 55/55 | **完成**（2026-12-12，见 §8.8） |
| M6 | 48 个播放器实例的开销 | 见 §6：优化后 `01 Title Demo` 0.85 ms/块（7.9% 实时）、`08 Destruction Mission` 2.9 ms/块（27%）；峰值内存 129 MB（基线 21 MB） | **完成**（2026-12-12） |

## 六、48 个播放器实例的开销（M6）

**问题**：混音器开启时引擎每轨建一个播放器（`PlaybackEngine.cpp:1213`）。OPX 的 48 行里，`01 Title Demo`
有 **44 行**在整首歌里产生过事件（44 个真实 `YMF271Chip`），其余是 `SilentTrackPlayer`。每个玩家都是
完整一颗芯片。

**测量方法**（可复现，不需要听）：

```powershell
# 每个用例跑两次：engine render 3 与 1000 块，相减得到每块成本（1000 块 ≈ 2.13 s 音频）
# 脚本内容：load <song> / tick / engine play / host 0 playing / engine render <n>
Measure-Command { build\plugin\vgm_app_test.exe m6_ymf271_200.txt *> $null }
```

48 kHz、512 样本一块 = 10.67 ms 的实时预算。

| 用例 | 优化前 | 优化后 | 占一块预算 |
|---|---|---|---|
| `YMF271/01 Title Demo` | 3.75 ms/块 | **0.85 ms/块** | 7.9% |
| `YMF271/08 Destruction Mission` | 5.91 ms/块 | **2.90 ms/块** | 27% |
| `YMF278B/06 TIME'S UP!`（47 行，对照） | — | 0.75 ms/块 | 7.0% |
| `sega_md/02 Green Hill Zone`（对照） | — | 0.31 ms/块 | 2.9% |

峰值工作集：基线 20.5 MB，`01 Title Demo` **128.6 MB**，OPL4 186.6 MB。峰值包含加载时短暂存在的第二个
歌曲实例（一次重建），稳态低于这个数。

**优化**：`ymf271_update` 的组循环前加一条——**四个 slot 全被静音时整组跳过**。混音里每个输出都乘以该
slot 的衰减，被静音时为 0（`slot_mix_attenuation`），所以整组的贡献可证明是静音。在此之前，一个隔离
播放器仍然计算全部 12 个组再把 11 个丢掉；这正是 3.8 ms/块 的来源。跳过之后每块只剩本行所在的 1 个组，
音频**逐位不变**（`01 Title Demo` 全混音 rms 0.09625、行 1-1 0.03271，优化前后相同），`ctest` 55/55。

**不采用「按组合并播放器」**：每个播放器只负责一行是混音器按轨电平/声像/表头的前提；合并成一个播放器后
这些值只能从芯片状态推算，而不是从该轨的真实输出，这是本项目反复踩过的「表头与声音不一致」。

**剩余风险**：最重的歌曲仍占 27% 的一个核心；再叠加别的芯片或更慢的机器，余量约 3.3 倍。要进一步下降只能
减少播放器数量（架构变更），不在这一版。

## 七、已知限制

1. **PCM 槽的音高有 53% 量不出周期**（14 652 次 key-on 里 6 865 次能量出），那些命中回落到 C4
   触发——与 C352/K053260/K054539 同一约定，不是缺陷，见 §8.8。
2. **一个 group 的 4 个算子现在各占一行**：4 算子声部因此有 1 个 CAR 行 + 3 个 MOD 行；
   MOD 行独奏是静音，界面已标 `MOD`。
3. **调制器被静音时只去掉它的混音项**：它的相位调制仍作用于载波（与芯片行为一致，
   但意味着「静音调制器」听不出变化——它本来就没有声音）。
4. **sync 2 的上游问题**：`ymf271.c` 的 3 算子混音把两个声道都写进 `mixp[i*2+0]`（右声道拿不到）。
   这是 vendored 代码的既有行为，本次未改，也没有素材覆盖。
5. **行数从 12 变 48**：旧会话里 YMF271 的轨道设置按新编号会错位。

## 八、M5：PCM 采样（调研 2026-12-12，同日落地）

### 8.1 地址语义：`end`/`loop` 是相对 `startaddr` 的偏移，不是绝对地址

内核在 key-on 把 `stepptr` 清零（`ymf271.c:1309-1310`），读取时用 `startaddr + (stepptr>>16)`
（`:751`），越界判定是 `(stepptr>>16) > endaddr`（`:733`）。所以 `end`/`loop` 是**样本内偏移**。
第一版统计按绝对地址理解，得到 `start 0x200000 / end 0x0018FE` 这种矛盾值；按偏移重算后全部自洽。

### 8.2 PCM 寄存器（端口 4）

`pcm_tab[16] = {0,4,8,-1,12,16,20,-1,24,28,32,-1,36,40,44,-1}`（`ymf271.c:307`）：低四位是**槽号**
（`bank*12+group` 的紧凑编号，只有 group 0/4/8 有地址），3/7/11/15 是空洞。地址高四位选字段：

| 字段 | 寄存器 | 含义 |
|---|---|---|
| 0x0–0x2 | start | 24 位起始字节地址（0x2 的 bit7 = altloop，内核未使用） |
| 0x3–0x5 | end | 23 位结束偏移（含） |
| 0x6–0x8 | loop | 23 位循环起点偏移 |
| 0x9 | fs / bits / srcnote / srcb | `fs`=bit0-1，`bits`=bit2（0=8 位，1=12 位），`srcnote`/`srcb` **内核忽略**（文件头 TODO 已注明） |

播放**总是循环**：位置超过 `end` 就从 `loop` 继续（`:733-746`）。`loop == end-2` 表示末字节保持
（一次性样本的收尾），不是音乐循环。

### 8.3 速率与取样

`calculate_step`（`:438-446`）：

```
step = 2 * (fns | 2048) * pow_table[block] * fs_frequency[fs] * multiple_table[multiple] / 8
bytes/s = 44100 * step / 65536
```

`fs_frequency = {1, 1/2, 1/4, 1/8}`；`pow_table` 16 项（block 0–15，高 8 项是 0.5–64）。
8 位样本 1 字节/样本；**12 位是 3 字节 2 样本**（`:756-759`：偶数样本 `b0<<8 | (b1&0xF0)`，
奇数样本 `b2<<8 | ((b1<<4)&0xF0)`），样本率 = 字节率 × 2/3。

### 8.4 22 首素材的实测

14 652 次 PCM key-on（全部 `bits=8`，`fs` 只有 0/1）：

- 区间（`end+1`）：最小 5 B，中位 **16 KB**，最大 49 KB——没有 MB 级区间；
- 循环区：60.8% 是 ≤4 字节的收尾，39.2% 是真循环（最大 16.7 KB）；
- 字节率 6.6k–44k B/s（中位 18k），按此播放的中位时长 **0.77 s**；
- 每首**唯一样本区间 12–22 个**，全部缓存 < 400 KB；
- 4 209/4 223 次 key-on 有对应 key-off——音符长度由驱动决定，不需要再编造 80 ms 窗口；
- ROM 是 `0x85` 数据块：声明 `romSize = 4 MB`，负载按 `offset`（如 0x200000/0x20A2C0/…）放置；
  `memory::forRequirements` 已按这个规则组装，解码器只需声明 `memoryType = 0x85`。

### 8.5 周期估计在真实样本上试跑（照 `Pitch.h` 的算法逐条复刻）

14 652 次 key-on 中 **6 865 次（47%）能量出周期**，得到真实音高；7 787 次（53%）判为无周期 → C4 触发。

- 音高范围 15.6–90.1（中位 58.4，即 A#3），超出 MIDI 0–127 的仅 2.1%；
- 抽样：`cycle 30.6 @ 11 956 B/s → 391 Hz (G4)`、`cycle 117.2 @ 15 994 B/s → 136.5 Hz (C#3)`、
  `cycle 67.0 @ 15 994 B/s → 238.9 Hz (A#3)`。

这与 C352/K053260/K054539 的既有约定一致：能量出周期就报真音高，量不出就是 C4 触发。

### 8.6 实现方案（已按此落地，结果见 8.8）

1. **内存**：`kRequirements` 改为 `{16934400, true, 0x85, 8<<20, false, false}`，`attachMemory` → `setRom`。
2. **解码器**：
   - `write()` 增加端口 4 解析（`pcm_tab` 槽号 + 8.2 的字段），槽内保存 start/end/loop/fs/bits；
   - `Sample` 缓存按 `(start,end,loop,bits)`：取 region 字节 → double 数组 → `estimateCycleLength(loop区)`，
     浮点副本给行；与 OPL4 的 `sampleFor` 同构；
   - `channelState`：`wave`=样本、`sampleRate`=字节率（12 位 ×2/3）、`hz`/cents 用 `describeSamplePitch`、
     `gate`=`keyed`（删除 80 ms 窗口）、`audible`=true、`isDrum`=`cycle<=0`；
   - `noteTable`：PCM 槽用逐槽表，rate 从**当前**寄存器算（fns/multiple/fs 可滑动）；无周期或
     `quantiseFrequency` 返回 -1 时回 C4 触发；
   - `ChannelKind`：新增 `ymf271Pcm`（family `pcm`），`channelKind = isDrum ? adpcmDrum : ymf271Pcm`，
     与 K054539 的动态做法一致。
3. **不改**：驱动、静音、行模型；`audible` 已让 PCM 行可拖拽，导出会按 `isSampledChannel` 写成音频。
4. **验证**：
   - 单测：端口 4 解析、8/12 位取数与内核公式一致、区间/循环越界钳制、已知正弦区间的周期、
     噪声判为 C4、`isDrum`/`channelKind`；
   - `--notes`：`01 Title Demo` 的 PCM 行从「全部 C4」变为「47% 真音高」的分布（可数）；
   - 面板截图：PCM 行有采样波形；
   - `ctest` 55/55。

### 8.7 风险与待定

1. **ROM 副本**：每个解码器实例 4 MB（播放侧 + 扫描侧 + 双芯片实例）——可接受但要在文档里写明；
2. **测量成本**：`estimateCycleLength` 在 16 KB 区间上约 2×10⁶ 次乘加，只在 `channelState`/`noteFor`
   （消息线程）触发且按区间缓存，不进音频线程；
3. **音高范围**：2.1% 超出 MIDI 范围，方案是回 C4 触发而不是留一个「有波形没音符」的行；
4. **动态 kind**：同一 PCM 行在不同样本上可能在 `ymf271Pcm` 与 `adpcmDrum` 之间变化（K054539 已如此），
   UI 需接受行首图标会变。

### 8.8 落地结果（2026-12-12）

**实现**

- `kRequirements` = `{16934400, true, 0x85, 8<<20, false, false}`，`attachMemory` → `setRom`；
  **ROM 跨 `reset()` 保留**（`reset` 重建 Impl 时把它搬过去），否则每次 seek 之后样本就没了。
- `write()` 增加端口 4：`pcm_tab` 槽号 + `0x0..0x9` 字段（start/end/loop 全是相对 `startaddr` 的偏移，
  `0x9` = fs/bits；`srcnote`/`srcb` 内核不用，不建模）。
- `sampleFor(slot)` 按 `(start,end,loop,bits)` 缓存：8 位按 `int8/128`、12 位按内核的三字节两样本解包，
  窗口 `end+1` 字节（上限 256K 样本），循环区交给 `estimateCycleLength`，短循环回退与 OPL4 相同。
- `channelState` 的 PCM 分支：`wave` = 样本、`sampleRate` = 字节率（12 位 ×2/3，**只有拿到 bytes 才声明**，
  否则导出会写空文件）、`gate` = `keyed`（删掉 80 ms 窗口）、`isDrum` = `cycle <= 0`。
- **音高按项目的两层契约**：`note` 是「速率寄存器对芯片参考率」的 L1（`quantiseTransposition`），
  样本自身的根音走 `rootCents`，由「sample root」设置决定是否相加——C352 就是这样做的；
  OPL4 的 `noteFor` 返回的是 L1+L2，属于另一套约定，本次没有跟随。
- 新增 `ChannelKind::ymf271Pcm`（family `pcm`），`channelKind = isDrum ? adpcmDrum : ymf271Pcm`。

**验证**

- 单测：32 字节正弦 @ 44 100 B/s → `absoluteNote` 89（F6），且 `note` 单独为 60（L1）；
  12 位 48 样本周期 → 率 29 400、`absoluteNote` 75；无 ROM → C4 鼓；`isDrum`/`channelKind` 跟随。
- `--notes`（`01 Title Demo`）：PCM 行从「全部 C4」变成 `5-2: 67/68/69`、`5-4: 60` 的混合；
  全库调研口径 6 865/14 652（47%）可测出音高。
- 面板截图 `build/shots/ymf271-m5.png`：`1-1` 的波形格出现采样形状（其余槽在该时刻还没被驱动写入地址）。
- `ctest` 55/55。

**已知限制**

1. 每个解码器实例持有 4 MB ROM 副本（播放侧 + 扫描侧 + 双芯片），已确认接受。
2. 音高超出 MIDI 0–127（约 2.1%）回 C4 触发，避免「有波形没音符」的行。
3. 同一 PCM 行的 kind 会随样本在 `ymf271Pcm` 与 `adpcmDrum` 之间变化（K054539 已如此）。
4. 样本窗口上限 256K 样本（约 6 秒），实测最大 49 KB，正常素材触不到。

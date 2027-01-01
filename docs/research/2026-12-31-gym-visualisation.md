# GYM（Genecyst）可视化、MIDI 与波表/采样导出：调研

> 日期：2026-12-31
> 分支：`feature/gym-visualisation`（基于 `master` `978d2a5`）
> 范围：`libvgm` 后端已支持的 `.gym`（GYM / GYMX，YM2612 + SN76489）；目标与 VGM/VGZ、S98、DRO 同等的可视化、MIDI、波表与采样导出能力
> 状态：**已交付**（2026-12-31，实现提交 `8415d6a`、`a509f46`、`c0a0d5a`、`8780d41`；交付后修复 `968895a`、`8b3477f`；M0–M4 完成；D1–D8 均按推荐采纳，决策记录与落地区别见 `docs/desgin/2026-12-31-gym-visualisation.md` §4/§9/§11）
> 基线（`master` `978d2a5` 实测）：`vgm_chip_test` 1336 OK / 0 FAIL；`ctest` 58 项；`uv run --project tools pytest` 48 passed

## 0. 结论先行

**GYM 的播放链路已经完整工作，缺的仍然只是"格式 → `SongIr`"这一段；而且 GYM 的芯片就两颗，本项目都已实现，不需要新解码器。**

- `.gym` 已列入后端扩展名（`LibvgmBackend.cpp:11`）、macOS `Info.plist` 已声明 `com.vgmtoybox.gym`，`LibvgmTrackPlayer` 已注册 `GYMPlayer`（`LibvgmTrackPlayer.cpp:140`）。播放、seek、逐轨隔离、混音全部走通用 `PlayerA` / `PLR_DEV_INFO`。
- 实测当前分支跑 `vgm_mixer_test "test_file/gym/Stage Clear.gym" 1`：`Format : GYM`、`Duration 4.15 s`、`Chips : YM2612  SEGA PSG`、**11 轨**（`FM 1..6`、`DAC`、`SEGA PSG 1..3`、`Noise`），音频正常（FB/PSG/DAC 的逐轨 rms 都有电平）；但 `canEmitMidi no`，`[4.8]` 打印 `this backend reports no per-channel state, nothing to conform`。这正是"播放正常、可视化与 MIDI 空白"。
- `LibvgmSongInstance::prepare` 通过 `loadSongIr(player->GetPlayerType(), ...)` 分派（`LibvgmSongInstance.cpp:228-231`），表 `SongIrLoader.cpp:33-37` 目前只有 `FCC_VGM`、`FCC_S98`、`FCC_DRO`；`GYMPlayer::GetPlayerType()` 是 `FCC_GYM`，没有表项 → `songIr == nullptr` → 显示侧 `captureState` 因 `replayIr == nullptr` 返回 false（`LibvgmTrackPlayer.cpp:946-949`），MIDI 序列为 null。`SongIrLoader.h:17` 的注释已经写明 "a format ... this table does not name yet (GYM) returns null"。
- GYM 的设备固定为 **YM2612（6 FM + DAC）与 SN76489/SN76496（3 方波 + 噪声）**（`gymplayer.cpp:682-714`）。两颗芯片在本项目都有完整 decoder、`ChipPlans`、`ChipWriteRouter`、`SongReplayer`、FM 整音/patch 渲染（`OpnDecoder`、`FmVoiceDriver`、`Sn76489Decoder`）。**FM 行的整音波形/拖拽导出与 PSG 行的方波/噪声形状接入 `SongIr` 后自动可用。**
- **GYM 没有数据块、没有 ROM、没有波表内存、没有 `0xE0` 采样表。** 它的"采样"是 YM2612 第 6 通道的 `0x2A` 逐字节 PCM 流：`GYMPlayer` 把每一帧里的 `0x2A` 字节缓存起来，在这一帧的 735 个采样内均匀摊开写给芯片（`gymplayer.cpp:991-1016`、`:912-936`）。现有 `dac::buildTable` 以 `0x67` PCM 块为 bank、以 `0xE0` seek 为地址，对 GYM 会得到空 bank，因此 **DAC 行目前只能退回解码器自己的 4096 字节滚动窗口，采样列表为空**。
- 本轮的架构提案：**新增 `formats/gym` 的 reader/loader，把 60 Hz 帧计时换算成 44100 Hz tick（1 帧 = 735 tick，精确整数），并给 `dac::bankFor` 补一条"没有 PCM 块时，流字节自身就是 bank"的规则**；`dac::runsFor` / `collectYm2612DacSamples` / `applyDacHit` / `flushOpn` 的既有逻辑即可直接复用。另外需要镜像 `GYMPlayer` 的 `0xA0-0xAF` 频率锁存补全，否则少数未配对写会让面板/MIDI 音高与 libvgm 播放差一帧。
- 语料 `test_file/gym` 共 6 个 GYMX（全部未压缩、`loopFrame = 0`）。4 个含真实 PCM 流，其中 `02-Locked and Loaded.gym` 是 31.7 s 的单段连续流，`06-Crunchy Bumpkin.gym` / `11-Eat My Shorts.gym` 分别是 37 / 97 段（最长 7.48 / 24.35 s）的长段录音；`00-Rock Roll Racing.gym` 完全没有 `0x2A` 写；`01-Konami Music.gym` 有 34,633 个 `0x2A` 字节但全是 `0x80` 且从未打开 DAC；`Stage Clear.gym` 有 2 个未知命令（`0x2A`、`0x80`），libvgm 忽略它们后照常播完——**未知命令必须按 libvgm 一字节忽略，不能拒绝**。

## 1. 现状证据

| 层 | 位置 | GYM 当前行为 |
|---|---|---|
| 文件识别 / 打开 | `LibvgmBackend.cpp:11`、`plugin/Source/Standalone/Info.plist` | `.gym` 已列入扩展名与 UTI，无需改动 |
| 播放内核 | `LibvgmTrackPlayer.cpp:140` | `GYMPlayer` 已注册；`LoadFile` 按 `GYMX` 头或 raw 启发式选中 |
| 设备枚举 | `gymplayer.cpp:401-442`（`GetSongDeviceInfo`） | 恒为 2 台：`id=0` YM2612（`clock=7670453`、`volume=0x100`）、`id=1` SN76496（`clock=3579545`、`segaPSG=1`、`stereo=1`、`clkDiv=8`、`shiftRegWidth=0x10`、`noiseTaps=0x09`、`volume=0x80`） |
| 轨道布局 | `LibvgmSongInstance.cpp` 的 `describeSong`（纯 `PLR_DEV_INFO` 驱动） | 11 轨：YM2612 `FM 1..6` + `DAC`；SEGA PSG `1..3` + `Noise` |
| MIDI 序列 | `LibvgmSongInstance.cpp:228-243` | `songIr == nullptr` → `midiSequence == nullptr`，`canEmitMidi == false` |
| 显示回放 | `LibvgmTrackPlayer.cpp:944-949`、`SongReplayer` | `replayIr == nullptr` → `captureState` 返回 false，面板为空 |
| 采样收集 | `LibvgmSongInstance.cpp:296-313`、`Ym2612DacSampler.cpp:20-44` | `hasYm2612` 为真，但 `bankFor` 只读 `ir.roms` 的 `0x00/0x80` 块，GYM 没有 → `bank` 为空 → `applyDacHit` 直接返回，`collectYm2612DacSamples` 返回空 |
| 能力声明 | `LibvgmSongInstance.cpp`（`canEmitMidi = midiSequence != nullptr`） | 当前 false；loader 接入后自然为 true |
| 测试预期 | `PlaybackEngineTest.cpp:730-737` | `expectsMidi` 列表只含 `.vgm/.vgz/.nsf/.s98/.dro`；`.gym` 被断言为 `no`，接入后必须改成 `yes` |

**另发现一条与集成测试直接相关的既有行为**：`GYMPlayer` 的 tick 是 60 Hz 帧（16.667 ms），seek 只能落到整帧。`PlaybackEngineTest` 的通用 seek 断言容差目前只有 2 ms（`PlaybackEngineTest.cpp:1104`）。`Stage Clear.gym` 249 帧、时长 4.15 s，中点 2.075 s 正好落在两帧之间（124.5 帧），基线输出 `seek: 0/11 tracks on target, 11 behind` 并 FAIL；`01-Konami`（272 帧）与 `02-Locked`（1910 帧）中点落在整数帧上则通过。GYM 接入后需要像 `.s98`（10 ms tick）一样给它半帧容差（0.010 s 或与 `.s98` 相同的 0.012 s）。

## 2. GYM 格式画像（以 `libs/libvgm/player/gymplayer.cpp` 为准）

按规则 §12：规格记忆、注释与实现冲突时跟实现。以下全部从 `gymplayer.cpp` / `gymplayer.hpp` 读出，并在 `test_file/gym` 6 个文件上复核。

### 2.1 两种容器：GYMX 头与 raw 命令流

- **检测**（`PlayerCanLoadFile`，`gymplayer.cpp:88-99`）：文件 `< 4` 字节 → 0xF1；开头 4 字节是 `"GYMX"` → 有效；否则用 `CheckRawGYMFile`（`:106-177`）对 raw 命令流做启发式检查（跳过开头连续的 `0x00` 等待，逐命令检查 YM 端口寄存器范围与 PSG 字节形状），失败 → 0xF0。**libvgm 不认识某些工具写出的 `"GYM\x00"` 魔数头**——那 4 个字节会被当作未知命令，启发式直接判无效；我们的 loader 跟 libvgm 保持一致（只认 GYMX 与 raw）。
- **GYMX 头**（`LoadFile`，`:187-202`，布局见 `gymplayer.hpp:19-30`）：
  - `0x00` 4 字节 `"GYMX"`；
  - `0x04..0x1A3` 标签：title（0x04，0x20）、game（0x24，0x20）、publisher（0x44，0x20）、emulator（0x64，0x20）、encoded_by（0x84，0x20）、comment（0xA4，0x100）；libvgm 按 CP1252 → UTF-8 转换（`LoadTags`，`:297-332`），空字节结束；
  - `0x1A4` u32 `loopFrame`（单位：帧/60 Hz；0 = 无循环）；
  - `0x1A8` u32 `uncomprSize`（**解压后命令流的字节数**，0 = 未压缩）；
  - 命令流从 `0x1AC` 开始；
  - 文件 `< 0x1AC` 且以 `GYMX` 开头 → 拒绝（0xF1）。
  - **注释与实现的差异**：`gymplayer.hpp:29` 写 "0 = data is uncompressed, 1 = zlib compressed"，但代码把该值当作**解压输出缓冲大小**，只要 `> 0` 就调用 `DecompressZlibData`（`gymplayer.cpp:211-216`）。以代码为准。
- **raw 文件**：没有头、没有标签、`loopFrame = 0`、`dataOfs = 0`，命令从 `0x00` 开始；没有 zlib 压缩字段。
- **压缩**（`DecompressZlibData`，`:224-256`）：`inflateInit2(&zStream, 0x20 | 15)`（自动识别 zlib/gzip 头）；输出缓冲 `dataOfs + uncomprSize`，一次性 `inflate(Z_SYNC_FLUSH)`；失败只记日志，最终 `_decFData.resize(dataOfs + total_out)`，即使 `inflate` 返回错误，`LoadFile` 也只把 `retVal & 0x80`（仅 `inflateInit2` 失败那个 0xFF）当错误（`:213-215`），截断/损坏的压缩流会被当作"解出多少算多少"继续播放。

### 2.2 固定设备与时钟

`GenerateDeviceConfig`（`gymplayer.cpp:682-714`）硬编码两台设备，与文件内容无关：

| 设备 | libvgm 类型 | 时钟 | 其它配置 | 项目 `ChipKind` |
|---|---|---|---|---|
| FM | `DEVID_YM2612` | 7,670,453 Hz | `volume=0x100`，名字 `FM` | `ym2612`（instance 0） |
| PSG | `DEVID_SN76496` | 3,579,545 Hz | `shiftRegWidth=0x10`、`noiseTaps=0x09`、`segaPSG=1`、`negate=0`、`stereo=1`、`clkDiv=8`、`volume=0x80`，名字 `PSG` | `sn76489`（instance 0） |

- `GetSongDeviceInfo`（`:401-442`）：`id = curDev`（0/1）、`parentIdx = -1`、`instance = 0`；未 `Start` 时 `smplRate = 0`，`Start` 后返回 live 数据（`0x01`）。
- `DeviceID2OptionID`（`:444-472`）只把 `YM2612`/`SN76496` 映射到选项 0/1；没有其它设备类型。
- 本项目的 `Sn76489Decoder` 使用 `clock / (32 * period)`、Sega 语义（period 0 停振）、四种噪声模式映射到鼓键；`PLR_DEV_INFO.devCfg->clock` 由 libvgm 的 `SN76496_CFG` 提供。`shiftRegWidth` / `noiseTaps` / `stereo` 不影响已有显示与 MIDI 模型（`Sn76489Decoder.h:9-24` 已写明未建模噪声相位重置与 Game Gear 立体声掩码）。

### 2.3 命令流

`DoCommand`（`gymplayer.cpp:974-1098`）逐字节：

| 命令 | 参数 | 含义 |
|---|---|---|
| `0x00` | 无 | 等待 **1 帧（1/60 s）** |
| `0x01` | `reg`、`data` 共 2 字节 | 写 YM2612 **port 0** |
| `0x02` | `reg`、`data` 共 2 字节 | 写 YM2612 **port 1** |
| `0x03` | 1 字节 | 写 SN76489：整字节作为 `SN76496_W_REG`（latch + 负载共用一字节） |
| 其它 | 无 | **未知命令：libvgm 记一条 WARN 后忽略，只消耗这 1 个字节**（`:1092-1094`；`CalcSongLength` 的 `default` 同样跳过，`:288-290`） |

- **没有边界检查**：`0x01/0x02` 直接读 `_fileData[_filePos + 0/1]`（`:995-996`），`0x03` 直接读 `_filePos`（`:1081-1082`），`CalcSongLength` 也是 `filePos += 2/1` 不检查（`:281-287`）。截断文件上 libvgm 会越界读；我们的 reader 必须检查并拒绝（§6 D6）。
- 实测 `Stage Clear.gym` 在偏移 26、27 有 `0x2A 0x80` 两个未知命令字节，随后才是合法的 `01 2A 80 ...`；libvgm 忽略这两个字节后播完整个文件。**这是真实素材里的形状，不是损坏输入，loader 必须容忍未知命令。**
- PSG 的表示：GYM `0x03` 的整字节就是 SN76489 的字节写；与 VGM `0x50`、S98 DCSG 的约定一致，`RegisterWrite { reg = value = byte, port = 0 }`（`Sn76489Decoder.cpp:87-118` 只看 `reg`）。

### 2.4 计时、总长与循环

- tick 固定 **60 Hz**：`_tickFreq = 60`（`gymplayer.cpp:36`），`Tick2Second = ticks / 60`（`:613-618`），`GetSongInfo` 报 `tickRateMul = 1, tickRateDiv = 60`（`:391-393`）。文件里没有改变 tick 率的字段。
- `_tsMult = _outSmplRate`、`_tsDiv = 60`（`RefreshTSRates`，`:578-597`），所以采样时间 `Tick2Sample(ticks) = ticks * outSmplRate / 60`。在 44 100 Hz 下 1 帧 = **735 采样**（精确整数）。
- `CalcSongLength`（`:258-295`）：总 tick 只数 `0x00` 的个数（`_totalTicks++`）；`GetTotalTicks()` 返回它。命令流末尾没有结束标记，读到文件 EOF 结束（`DoCommand` 开头 `:976-980` 调 `DoFileEnd`）。
- **循环**（`CalcSongLength:271-272`、`GetLoopTicks:651-657`、`DoFileEnd:1100-1145`）：
  - 扫描时在读取每个命令前检查 `_totalTicks == loopFrame && loopFrame != 0`，成立则把当前 `filePos` 记为 `_loopOfs`；
  - 若 `_loopOfs == 0`（`loopFrame` 为 0、超过总帧数、或恰落在 EOF 边界）则无循环；
  - 播放到 EOF 时若有 `_loopOfs`，发出 `PLREVT_LOOP` 并跳回 `_loopOfs`；`_lastLoopTick == _fileTick` 的零长度循环会被强制终止并告警（`:1108-1112`）；
  - `GetLoopTicks() = _totalTicks - loopFrame`（有循环时），`GetSongInfo.loopTick = _loopOfs ? GetLoopTicks() : -1`。
  - 循环由 libvgm 播放器负责，`SongIr` 不带循环字段；显示侧由 `LibvgmTrackPlayer::handleEvent` 收到 `PLREVT_LOOP` 后 `pendingRewind`（`LibvgmTrackPlayer.cpp:530-549`），与 VGM/S98 同一条路径。

### 2.5 GYMPlayer 特有的频率寄存器锁存补全

`DoCommand` 对 `(reg & 0xF0) == 0xA0` 的所有写（port 0 和 port 1，包含 `0xA8..0xAF` 的 CH3 特殊模式寄存器）做补全（`gymplayer.cpp:1023-1071`）：

- 维护 `_ymFreqRegs[0x20]` 缓存：`cacheReg = (port << 4) | (reg & 0x0F)`；维护 `_ymLatch[2]`（按 `latchID = (reg & 0x08) >> 3`，即 `A0-A7` 组与 `A8-AF` 组共享一个"当前高字节"）。
- 写的是高字节（`reg & 0x04`）：
  - 如果文件里的**下一条命令**就是同一 `curCmd`（同端口）且寄存器等于 `reg ^ 0x04`，则 `needPatch = false`，只写原本两个值；
  - 否则在写完本字节后，**额外补写** `reg ^ 0x04`，值为缓存中的对应低字节；
  - 同时 `_ymLatch[latchID] = data`。
- 写的是低字节（`!(reg & 0x04)`）：
  - 若 `_ymLatch[latchID]` 不等于该通道缓存的高字节，先写 `reg ^ 0x04`（缓存高字节）并把 `_ymLatch[latchID]` 同步过去，再写原本的低字节。
- 原因见注释（`:1025-1031`）：老 OPN 频率寄存器有锁存行为，GYM 时代的 dump 经常只写 `A4`（高字节）或只写 `A0`（低字节）；libvgm 的 YM2612 GPGX core 还专门有 `OPT_YM2612_LEGACY_MODE` 注释"required for playing GYM files"（`2612intf.h:24`）。
- 在本项目 `OpnDecoder` 中频率写立即生效（`OpnDecoder.cpp:1145-1165`），没有硬件锁存延迟；于是**不补全就会在少数未配对写上让面板/MIDI 的音高与 libvgm 实际播放不同**（通常是漏掉另一字节、沿用旧值）。
- 对 6 个语料模拟该状态机：实际额外补写次数分别为 `00-Rock Roll Racing` 50、`02-Locked` 1、`Stage Clear` 8，其余 0（都是高字节补低字节；`_ymLatch` 触发的低字节补写没有在语料里出现）。开销可忽略，建议**在 loader 里逐条镜像**（含下一命令预读）。

### 2.6 YM2612 DAC / PCM：`0x2A` 是逐字节流

- **只有 port 0 的 `reg == 0x2A` 特殊**（`DoCommand:999-1016`）：不直接写芯片，而是放进 `_pcmBuffer`（大小 `_outSmplRate / 30`，44.1 kHz 下 1470 字节；`Reset()` `:816`）。port 1 的 `0x2A` 走普通写路径。缓冲区满时多余字节被丢弃（`:1010-1014`）。
- 换帧时重置本帧缓冲（`_pcmBaseTick != _fileTick` 时 `_pcmInPos = 0, _pcmOutPos = -1`，`:1004-1009`）；缓冲内容在该帧被 `Render` 摊开写给芯片（`:912-936`）：
  - `pcmSmplStart = Tick2Sample(baseTick)`，`pcmSmplLen = Tick2Sample(baseTick + 1) - pcmSmplStart`（44.1 kHz 下 735）；
  - 在帧内第 `off` 个采样（0..734）时，`pcmIdx = (playSmpl - pcmSmplStart) * pcmInPos / pcmSmplLen`；
  - 当 `pcmIdx` 变化且 `< pcmInPos` 时，向芯片写 `port 0 reg 0x2A = _pcmBuffer[pcmIdx]`；`pcmOutPos` 追到 `pcmInPos - 1` 后结束本帧流送；
  - 只要有 PCM 缓冲，`smplStep` 强制为 1（`:907-908`），逐采样推进。
  - 等价地，当帧内字节数 `N ≤ 735` 时，第 `i` 个字节在帧起始后 `ceil(i * 735 / N)` 个采样处写出（`i = 0` 在帧起点）；`N > 735` 时有些字节的索引在 `floor(off * N / 735)` 里没有对应输出，libvgm 会跳过它们。
- **DAC 使能寄存器 `0x2B` bit7**：`GYMPlayer` 不自己判断它，仍然把 `0x2A` 缓冲流送给芯片；是否发声由 YM2612 核心决定——`fmopn.c:4697-4699` 与 `ym2612.c:843-847` 都以 `0x2B & 0x80` 作为 DAC 使能，本项目 `OpnDecoder` 也一样（`OpnDecoder.cpp:963`、`:804-806`）。因此"DAC 未使能时收到的 `0x2A` 字节"在播放上没有声音，但在 `ir.writes` 里仍然存在。
- 播放 seek 时 `DoCommand` 忽略 `0x2A` 写入（`PLAYSTATE_SEEK`，`gymplayer.cpp:1001-1002`）——这是播放器 seek 的内部行为，不影响 loader 的线性解析。

### 2.7 标签

- 只有 GYMX 有标签（§2.1），libvgm `GetTags()` 已经把它们交给 `SongInfo.tags`；基线 `vgm_mixer_test` 已能打印 `Title : Stage Clear`、`Game : Virtua Fighter`。**loader 不需要解析或复制标签。**

### 2.8 GYM 不包含什么

| 资源 | GYM 是否存在 | 说明 |
|---|---|---|
| `0x67` 数据块 / ROM / RAM 上传 | 否 | 整个文件只有头（可选）+ 命令流；`SongIr.roms`、`ramCopies` 恒为空 |
| `0xE0` DAC 寻址 / 采样表 | 否 | `SongIr.dacSeeks` 恒为空；驱动不告诉你"第 N 个样本从哪开始、有多长" |
| 波表 / 波表内存 | 否 | YM2612 六路 FM + DAC，SN76489 三路方波 + 噪声；没有 ES5503 / YMF278B 类波表芯片。用户需求中的"波表"在本项目对应 **FM 整音形状/patch 波形与 PSG 周期形状**（与 VGM/VGZ 的 YM2612/SN 路径相同） |
| PCM / 采样内存 | **是，但只在 `0x2A` 流里** | 没有独立 bank；字节在帧内按 §2.6 的节奏被流送。没有独立样本目录，只能由流本身和停顿推断边界 |
| 循环 | 有（GYMX `loopFrame`） | 由 libvgm 播放器处理；6 个语料全部 `loopFrame = 0` |
| 时钟 | 固定 | 文件里不写时钟；设备配置来自 `gymplayer.cpp:682-714` |

## 3. 现有下游能力与缺口（可直接复用）

| 能力 | GYM 接入后来源 | 位置 | 现状 |
|---|---|---|---|
| 轨道 / 分组 / 名称 | `describeSong` 纯 `PLR_DEV_INFO` | `LibvgmSongInstance.cpp:637-835` | 已工作：11 轨，名称来自 libvgm 设备声明 |
| YM2612 FM 通道解码与音高 | `OpnDecoder`（variant `ym2612`） | `OpnDecoder.cpp`、`ChipPlans.cpp:33`、`ChipWriteRouter.cpp:225` | 已支持 VGM YM2612，不需改 |
| YM2612 FM 音色捕获 / 整音波形 / 导出 | `capturePatch` → `FmVoiceDriver` → `WaveExport` | `OpnDecoder.cpp:1493+`、`FmVoiceDriver.cpp`、`VoicePatch.h`、`LibvgmTrackPlayer.cpp`（`noteWaveform`）、`WaveExport.cpp` | 已支持 `ChipModel::ym2612`（`VoicePatch.h:21`、`FmVoiceDriver.cpp:45-50`、`:88-90`） |
| SN76489 方波/噪声形状与音符 | `Sn76489Decoder` | `Sn76489Decoder.cpp:87-164`、`ChipWriteRouter.cpp:163-164`、`ChipPlans.cpp:24` | 已支持 VGM `0x50`；GYM PSG 字节同表示 |
| MIDI 组装（两芯片） | `MidiSequenceBuilder` | `MidiSequenceBuilder.cpp`（`flushOpn`、`flushDecoded<Sn76489Decoder>` `:190`） | 已支持 |
| 显示回放 | `SongReplayer` + 通用 decoder | `SongReplayer.cpp` | 已支持 YM2612/SN76489；`tickRate()` 取 `SongIr::tickRate` |
| DAC 行滚动窗口 | `OpnDecoder` 的 `DacWindow`（4096 字节） | `OpnDecoder.cpp:345-435`、`:1269-1307` | 已有；只在 `dacEnabled` 时累积 |
| DAC 击打表 / 样本导出 / 行显示 | `dac::buildTable` → `applyDacHit` / `collectYm2612DacSamples` / `flushOpn` 音名映射 | `Ym2612DacSampler.h/.cpp`、`Ym2612DacSamples.cpp`、`LibvgmTrackPlayer.cpp:607-672`、`MidiSequenceBuilder.cpp:469-484` | **缺口**：`bankFor` 只认 `ir.roms` 的 `0x00/0x80` 块；GYM 没有这些块 → 表为空 |
| 采样列表 / 拖拽导出 | `LibvgmSongInstance::prepare` 收集 `dpcmSamples`；`WaveExport::writeSamples` / `writeSampleWav` | `LibvgmSongInstance.cpp:296-313`、`:434-440`；`PluginEditor.cpp:649+` | 走 DAC 表；表为空时 GYM 采样列表为空 |
| 能力声明 | `canEmitMidi = midiSequence != nullptr` | `LibvgmSongInstance.cpp` | loader 接入后自动为 true |

**结论：本轮不需要改任何芯片 decoder，不需要改 libvgm，也不需要新增芯片模型。** 需要新增的是 `formats/gym`（reader + loader），一处 `SongIrLoader` 表项，一处 `dac::bankFor` 补丁，以及测试资产与集成断言。

## 4. `test_file/gym` 语料实测

`test_file/` 被 `.gitignore` 忽略，CI 不可见；只用于调研与人工冒烟。语料共 **6 个** `.gym` 文件：

| 项目 | 实测 |
|---|---|
| 容器 | 6/6 都是 **GYMX 头**；全部 `uncomprSize = 0`（未压缩）、`loopFrame = 0`；有 title/game 等标签 |
| 文件大小 | 33,514 B ～ 3,818,052 B |
| 时长 | 272 ～ 7,189 帧（4.53 ～ 119.82 s），每首恒为 YM2612 + SN76496 两设备 |
| 写入量 | YM 端口写 10,775 ～ 1,270,145 条；PSG 写 0 ～ 255 条；`0x2A` PCM 字节 0 ～ 1,263,038 |
| 未知命令 | 仅 `Stage Clear.gym`：2 个（`0x2A`、`0x80`，偏移 26/27），libvgm 忽略后解析到 EOF |
| 截断 | 6/6 都能在文件末尾干净结束（按 libvgm 规则），无截断命令 |
| 频率写配对 | 同 tick 成对（`A4/A0` 等）几乎全部配对；未配对高/低写：`00-Rock Roll Racing` 5/5、`02-Locked` 1/1、`Stage Clear` 8/1，其余 0；模拟 GYMPlayer 补全额外写 50 / 1 / 8 条 |
| 尾部等待 | 所有文件都以 `0x00` 结束；`Stage Clear` 最后一条命令在帧 119，后面还有 130 个空等待帧（总 249 帧） |

逐文件（PCM 段数按 §6 D2/D3 决定：只统计按整帧结束后的 `0x2B` 状态为 DAC 使能的 `0x2A` 字节、按 44 100 网格摊开、间距 >512 采样切段）：

| 文件 | 大小 | 帧 / 时长 | YM 写（port0/port1，其中 `0x2A`） | PSG 写 | `0x2B` DAC | `0x2A` 字节（帧末 DAC 关/开） | 样本段（每段一个 WAV 候选） |
|---|---|---|---|---|---|---|---|
| `00-Rock Roll Racing.gym` | 597,875 B | 5,193 / 86.55 s | 105,930 / 91,488（0） | 0 | 从未写 | 0 / 0 | 0；0 字节 `0x80` |
| `01-Konami Music.gym` | 107,964 B | 272 / 4.53 s | 35,569 / 183（34,633） | 4 | 从未写 | 34,633 / 0 | 0；**只有 `0x80`（100% 静音）且 DAC 从未使能** |
| `02-Locked and Loaded.gym` | 748,485 B | 1,910 / 31.83 s | 245,458 / 3,255（236,659） | 4 | 帧 9 写 `0x80` | 1,067 / 235,592 | 1 段：235,592 B，31.69 s，7,435 Hz；34.7% 是 `0x80` |
| `06-Crunchy Bumpkin.gym` | 2,013,676 B | 3,833 / 63.88 s | 669,450 / 355（664,370） | 0 | 多次 `0x80`/`0x00` 切换 | 2,309 / 662,061 | 37 段，合计 60.38 s，最长 81,633 B（7.48 s），速率 10,850–11,102 Hz |
| `11-Eat My Shorts.gym` | 3,818,052 B | 7,189 / 119.82 s | 1,270,145 / 0（1,263,038） | 0 | 多次 `0x80`/`0x00` 切换 | 8,162 / 1,254,876 | 97 段，合计 114.35 s，最长 267,758 B（24.35 s），速率 10,727–11,046 Hz |
| `Stage Clear.gym` | 33,514 B | 249 / 4.15 s | 9,919 / 856（8,945） | 255 | 帧 6 写 `0x80` | 0 / 8,945 | 2 段（8,942 B / 1.80 s 与 3 B 短段）；含 2 个未知命令 |

要点：

1. **真实 GYM 的 PCM 是"长段录音流"，不是鼓样本表。** `02-Locked` 整首就是一段 31.7 s 连续流；`06`/`11` 是 37/97 段 0.5～25 s 的段落（由停顿和 DAC 开关分开）。`dac::Sampler` 的 512 采样（11.6 ms）切段规则在这里只能切出这些长段。
2. **`0x2B` 使能门控是必要的**：`01-Konami` 的 34,633 字节全在 DAC 关闭时写入且全是 `0x80`。按整帧结束后的 `0x2B` 状态（与 `GYMPlayer::ParseFile` 在 `Render` 之前执行整帧命令的顺序一致），`02-Locked` 排除 1,067 字节、`06` 排除 2,309 字节（整帧落在关闭状态，含部分落在帧中 `0x2B=0` 的字节）、`11-Eat` 排除 8,162 字节。不门控会在采样表里得到整首静音样本或未使能的杂段。
3. **未知命令必须容忍**：`Stage Clear` 的两个未知字节若按损坏文件拒绝，会让一个正常语料加载失败；按 libvgm 一字节跳过则与播放一致。
4. **默认导出上限会截断长段**：`SettingsDefaults.h:180` 的 `defaultSampleSeconds = 5`（最大 30）。`02-Locked` 的 31.7 s 段即使调到 30 s 仍会被截断，默认设置下 `06`/`11` 的大部分段也会被截断并在报告里计入 `truncated`（`WaveExport.cpp:762-799` 的既有行为）。这是用户需要知道的可用性取舍（§6 D3）。
5. 波形/导出的"波表"部分（FM patch 整音、PSG 方波/噪声）在这些文件上与 VGM 的 YM2612/SN76489 完全同构；`00-Rock Roll Racing`（无 PCM）和 `Stage Clear` 的 PSG 旋律正好用来验证非 DAC 路径。

## 5. 建议的架构与改动点

### 5.1 分层

```
plugin/Source/formats/gym/
  GymCommandReader.{h,cpp}   GYMX/raw 头、zlib、命令流（wait / YM / PSG / 未知）、帧 tick、边界检查
  GymSongLoader.{h,cpp}      ISongLoader：两芯片槽、60 Hz 帧 → 44100 tick、频率锁存补全、
                             帧内 PCM 摊开与 DAC 使能门控 → SongIr
```

- `formats/gym` 仍然只产出 `midi::SongIr`：不认识 libvgm、不认识 MIDI。`GymCommand` 与 `S98Command` / `DroCommand` 同级：记录端口/寄存器/数据/帧号/`streamOrder`（以及 PSG 的字节写）。
- 设备槽固定为 `chips = [{ym2612, instance=0}, {sn76489, instance=0}]`；`clockHz` 留 0（与 VGM/S98/DRO 约定一致，运行时从 `PLR_DEV_INFO` 取）。`roms` / `ramCopies` / `dacSeeks` 恒为空。
- `SongIr.tickRate = 44100.0`（理由见 §6 D1）：`frame * 735` 即绝对 tick；`totalTicks = waitFrames * 735`（`waitFrames` 即 `GYMPlayer::GetTotalTicks()` 的帧数，秒数与 libvgm 完全一致）。
- 读取顺序：`GymCommandReader` 做边界检查（截断的 YM/PSG 命令、`GYMX` 不足 0x1AC、解压失败都拒绝）；未知命令按 libvgm 忽略。

### 5.2 时基换算与 PCM 写入排程

- 帧 `t` 的命令：
  - 非 `0x2A` 的 YM/PSG 写在 `sampleTime = t * 735` 处写出（保持文件内顺序）；
  - port 0 reg `0x2A` 累积到本帧缓冲，按 §2.6 的 libvgm 公式在帧内摊开：对 `off = 0..734`，`idx = off * N / 735`，`idx` 变化时写出第 `idx` 个字节（`N ≤ 735` 时等价于第 `i` 个字节位于 `t * 735 + ceil(i * 735 / N)`；`N > 735` 时被跳过的字节不写，与 libvgm 一致）。
  - 帧起点的非 PCM 写必须先于该帧 PCM 的第 0 个字节写出（libvgm 在 `ParseFile` 里先处理这一帧的寄存器写，再在 `Render` 里流送 PCM）；PCM 字节的时间严格在 `[t*735, (t+1)*735)` 内，不会与下一帧边界写重叠。
  - 帧 `t` 里 `0x2A` 与普通写混排时，普通写仍按文件顺序在帧边界发出；`0x2A` 只按其在文件中的先后顺序进入帧缓冲，其输出时间由帧内序号决定。这正是 `GYMPlayer` 的实际顺序。
  - 末尾若存在"最后一个 `0x00` 之后"的尾随命令，它们属于帧 `waitFrames`（`sampleTime = waitFrames * 735`），`totalTicks` 不加帧（libvgm 的 `_totalTicks` 只数 `0x00`）；语料中没有这种尾随命令。
- 频率锁存补全（§2.5）在 loader 里镜像：需要一个命令预读来判定"下一条是否同端口 `reg ^ 0x04`"；补出的写与触发写同 `sampleTime`，顺序为 `GYMPlayer` 的写序。
- 每个发出的写递增 `streamOrder`（与 S98/DRO 的 `nextOrder++` 约定一致）；`fromStream` 只在本帧所有非 PCM 写处理完后 `0x2B` bit7 为 1 时对该帧的 `0x2A` 写为 true（`ParseFile` 先执行整帧命令，`Render` 才流送 PCM）；未使能期间的 `0x2A` 仍作为普通写进入 `writes`，但 `fromStream = false`（理由见 §6 D4）。

### 5.3 DAC 样本表：stream-as-bank

现有 `dac::buildTable`（`Ym2612DacSampler.cpp:97-116`）的流程：

```
buildTable(ir, maxBankBytes)
  ├─ bank  = bankFor(ir): 把 ir.roms 里 type 0x00/0x80 的块按流序拼接
  ├─ runs  = runsFor(ir, ym2612 device, tickRate): 0xE0 seek + fromStream 字节双指针合并 → Sampler
  └─ assignSampleIndices(runs, bank.size())
```

GYM 没有 `ir.roms`，也没有 `dacSeeks`。建议的改动**只有 `bankFor` 一处**：

- 若 `bankFor` 从 `ir.roms` 找到 PCM 块（0x00/0x80），保持现状（VGM 路径不变）；
- 否则，如果存在 `fromStream` 的 `0x2A` 写（port 0），**把这些写的字节按流序拼接成 bank**（GYM 路径）；每个写对应 bank 里按顺序的一个字节。
- `runsFor` 不需要改：没有 `dacSeeks` 时 `Sampler` 的初始 `start_ = 0`，每次停顿 `start_ += length_` 正好得到该段在拼接 bank 里的起始偏移；`length` 是该段字节数；`tickRate = 44100`，`duration` 是首尾字节时间差（以 tick 计），速率 = `44100 * length / duration`，与 VGM 的公式一致。
- 之后 `assignSampleIndices`、`collectYm2612DacSamples`（名字 `ym2612dac_<序号>_<start>_<length>`、`pcm8Signed`、签名字节 `byte - 0x80`）、`applyDacHit`（行波形/速率/音名）、`MidiSequenceBuilder::flushOpn` 的 DAC 音名映射全部零改动复用。
- 不改变 VGM 的原因：`VgmCommandReader` 只在 `0x67` PCM 块存在并成功 `readBankByte` 时才产生 `fromStream` 写（`VgmCommandReader.cpp:346-368`），所以有 `fromStream` 写而没有 PCM 块的 `SongIr` 只会来自 GYM（或合成测试）。这一点必须有测试兜底（§7）。
- 备选方案比较：
  - **A. `SongIr`/`RomBlock` 增加"loader 拥有"的合成 bank**：要改 `RomBlock::data` 的非拥有约定与生命周期（VGM 的 `data` 指向文件镜像、`SongIr` 不拥有），影响面大且只为一个格式服务；
  - **B. 给 GYM 写一个独立的 `GymDacSamples` 收集器**：要复制 `Sampler`、编号、命名、签名转换、音名映射，违反规则 §13（同一语义两份）；
  - **C. 推荐**上述 `bankFor` 的 stream-as-bank 规则：一个函数内分支，全部下游复用，VGM 行为逐字节不变。

### 5.4 不需要改动的地方

- `chips/OpnDecoder`、`chips/Sn76489Decoder`、`FmVoiceDriver`、`VoicePatch`、`ChipPlans`、`ChipWriteRouter`、`SongReplayer`、`MidiSequenceBuilder`、`WaveExport`、`LibvgmTrackPlayer`（除测试容差/预期外）、UI、libvgm 全部不动。
- `GYMPlayer` 的 60 Hz seek 量化不改（属于 libvgm 播放行为，由测试容差覆盖）。

### 5.5 文件改动清单（预估）

| 类型 | 位置 | 内容 |
|---|---|---|
| 新增 | `plugin/Source/formats/gym/GymCommandReader.{h,cpp}` | GYMX/raw 检测、头字段、zlib 解压、命令读取、边界检查、未知命令忽略、帧号/`streamOrder` |
| 新增 | `plugin/Source/formats/gym/GymSongLoader.{h,cpp}` | 两个芯片槽、帧→44100 tick、频率补全、帧内 PCM 摊开与 DAC 使能 `fromStream` 门控、`totalTicks` |
| 修改 | `plugin/Source/backends/libvgm/SongIrLoader.cpp` | include `player/gymplayer.hpp`；表增加 `{ FCC_GYM, &loadWith<formats::gym::GymSongLoader> }` |
| 修改 | `plugin/Source/backends/libvgm/SongIrLoader.h` | 更新 "GYM returns null" 的注释（四种格式均已有 loader） |
| 修改 | `plugin/Source/backends/libvgm/Ym2612DacSampler.cpp`（及 `.h` 的 `bankFor` 注释） | `bankFor` 无 PCM 块时把 `fromStream` 字节自身当 bank（stream-as-bank） |
| 修改 | `plugin/CMakeLists.txt` | `TOYBOX_SONG_LOADER_SOURCES` 加 `formats/gym/GymCommandReader.cpp`、`GymSongLoader.cpp`；`vgm_chip_test` 加 `Tests/formats/GymLoaderTest.cpp`；为 `vgm_chip_test` 补 zlib 链接/头文件（reader 用 zlib 解压 GYMX，`vgm_chip_test` 目前不链接 libvgm/zlib）；增加 `engine.gym` 测试 |
| 新增测试 | `plugin/Tests/formats/GymLoaderTest.cpp` + `ChipDecoderTest.cpp` 的 `runGymTests()` | 见 §7 |
| 新增资产 | `tools/src/toybox_tools/assets/make_gym_song.py`、`plugin/Tests/assets/gym_song.gym`、`assets/__init__.py` 的 `gym` 键、`tools/tests/test_assets.py` 的 `.gym` 后缀 | 集成测试用 GYMX：标签、FM 音、PSG 音、DAC 两段（使能/关闭/停顿） |
| 修改测试 | `plugin/Tests/PlaybackEngineTest.cpp` | `expectsMidi` 加 `.gym`；`kOnTarget` 给 `.gym` 半帧容差；`gym_song.gym` 资产分支断言 11 轨、FM/PSG/DAC 音符、样本数量/名称/速率/波形 |
| 文档 | `docs/research/2026-12-31-gym-visualisation.md`（本文件）、后续 `docs/desgin/2026-12-31-gym-visualisation.md`、`SongIr.h:180` 的 `formats/` 举例、`midi-output-design.md:275,623,660,811,828`、`chip-decoder-modularization.md:37,255`、`CODEBUDDY.md` 格式/后端说明 | 交付时把 GYM 从"不支持"移出并记录实际落地 |

## 6. 需要一起拍板的问题

> 均已于 2026-12-31 确认并采纳（D1–D8），结论见 `docs/desgin/2026-12-31-gym-visualisation.md` §4；此处保留原始问题与推荐。

1. **时基：60 Hz 帧还是 44 100 tick 网格？**
   - 推荐：`SongIr.tickRate = 44100.0`，每帧换算为 735 tick，PCM 在帧内按 libvgm 公式摊开。
   - 理由：`dac::Sampler::kSeparationSamples = 512`（`Ym2612DacSampler.h:27`）与 `OpnDecoder::kDacRateGap = 64`（`OpnDecoder.cpp:386`）都按 44.1 kHz tick 设计；若沿用原生 60 Hz，同帧多个 `0x2A` 写会共享同一个 tick（`dt == 0` 被 `pushDac` 丢弃），`dacBytesPerSecond` 会算成约 60 B/s 而不是 8～11 kHz，`kSeparationSamples` 又会变成 8.5 秒。而且文件本身每帧有 N 个字节摊在 735 个采样上，回成 60 Hz 是丢失信息。
   - 备选：保留 60 Hz（需同时修改 `dac::Sampler`、`OpnDecoder` DAC 速率/门控常量，影响面更大）。

2. **DAC 采样表：采用 stream-as-bank 吗？**
   - 推荐：沿 §5.3，`dac::bankFor` 在无 `ir.roms` PCM 块时把 `fromStream` 字节拼接为 bank；`runsFor`／collector／`applyDacHit` 全部复用。
   - 需要你确认接受"无 PCM 块的 VGM 不可能有 `fromStream` 写"这一前提（由 `VgmCommandReader.cpp:346-368` 保证，并补一条测试）。如果有更偏好的显式 `SongIr` 字段，请告知。

3. **GYM 的"采样"以什么为一段导出？**
   - 推荐：沿用 VGM 的 DAC 运行模型——DAC 使能期间的 `0x2A` 字节 + 采样间隔 >512（11.6 ms）切段；每段一个 WAV，命名仍 `ym2612dac_<序号>_<起始偏移>_<长度>`（起始偏移即流内字节序号）。
   - 请知悉后果：GYM 没有样本目录，真实文件得到的是**长段录音**而不是鼓样本——`02-Locked` 1 段 31.7 s，`06` 37 段最长 7.48 s，`11-Eat` 97 段最长 24.35 s；默认导出上限 5 s 会截断（最大可调 30 s，`02-Locked` 仍截断）。是否接受这一行为？若希望换策略（例如只显示 DAC 波形不导出长段，或按固定长度切分，或把默认上限调大），请现在定，避免实现后再改。
   - 备选：不给 GYM 导出 PCM 样本（只保留 FM patch/PSG 导出与 DAC 行波形）——不满足"采样导出"的需求，不推荐。

4. **DAC 使能门控**：推荐按帧末 `0x2B` bit7 置位的 port 0 期间，`0x2A` 写才标 `fromStream = true`；未使能期间的写仍保留在 `writes` 中但 `fromStream = false`。否则 `01-Konami`（全 `0x80`、从未开 DAC）会导出整首静音样本，`02`/`06`/`11-Eat` 会多出按帧末状态被排除的 1,067 / 2,309 / 8,162 字节。是否同意？

5. **频率锁存补全**：推荐在 loader 中镜像 `GYMPlayer` 的 `0xA0-0xAF` 补全状态机（含下一命令预读、`_ymLatch` 共享规则与缓存），使面板/MIDI 音高与 libvgm 播放一致；对 6 个语料只增加 50/1/8 条写。备选是只按文件原样写（实现更少，但少数未配对写时音高会与播放不同）。是否同意镜像？

6. **容器/损坏输入策略**：推荐支持 raw 与 GYMX（含 `uncomprSize > 0` 的 zlib 自动识别解压）；raw 用与 `CheckRawGYMFile` 相同的启发式校验；未知命令按 libvgm 一字节忽略（`Stage Clear` 依赖）；截断的 YM/PSG 参数、不足 0x1AC 的 GYMX、解压失败或解压长度不符 → `load()` 失败并给出原因。注意：libvgm 对截断参数会越界读、对解压错误只记日志并继续用部分输出；我们选择安全拒绝，是否接受这一有意差异？

7. **测试资产与集成断言**：推荐新增 `tools/src/toybox_tools/assets/make_gym_song.py` 生成一个 `gym_song.gym`（GYMX 头 + 标签；FM1 一个音；PSG1 一个音；DAC 使能后两段短 PCM burst，中间关闭/停顿，末尾保留等待帧；总帧数选偶数以便通用 seek 目标落在整帧上），CMake 注册 `engine.gym`，`PlaybackEngineTest` 的 `expectsMidi` 加 `.gym`、`kOnTarget` 给 `.gym` 0.010 或 0.012 s 容差，并加资产分支断言。raw / GYMX-zlib / loopFrame / 未知命令 / 截断用例放在单测。是否还需要第二个 raw 或 compressed 的 `.gym` 进集成测试？

8. **范围确认**：本轮只做上述 loader + stream-as-bank + 测试/文档；不改任何芯片 decoder、不改 libvgm、不修 `GYMPlayer` 的 60 Hz seek 量化、不实现 GYM 循环的额外显示逻辑（沿用通用 `PLREVT_LOOP`；6 个语料 `loopFrame` 全 0）、不处理 GYM 标签转换（libvgm 已给 `SongInfo`）。是否确认？

## 7. 风险与验证

- **最可能出错的点：帧内 PCM 时刻与布局顺序**。必须用断言把 `N` 字节在一帧内的每个 `sampleTime` 钉死（例如 `N=3` → `0, 245, 490`；`N=4` → `0, 184, 368, 552`；以及 `N > 735` 的跳过规则）；再断言不同帧的 `0x2A` 段在 `dac::Sampler` 里得到预期的 `start/length/duration/rate` 与切段。
- **频率补全**：单测覆盖三种分支（高字节无后继配对 → 补缓存低字节；低字节与 `_ymLatch` 不一致 → 先补高字节；成对写 → 不补）；端到端用含未配对写的资产或语料确认音高一致。
- **DAC 使能门控**：单测 `0x2B=0x00/0x80` 切换前后 `fromStream` 标记与样本段；断言未使能期间**没有**样本。
- **不得回退 VGM**：在 `GymLoaderTest` 或现有 DAC 测试里加一条对照：带 `0x67` PCM 块的合成 `SongIr` 经 `bankFor` 仍取 `ir.roms`，不被流字节替换；`vgm_chip_test` 1336 条既有断言（含 `dac.vgm` 相关）全过。
- **未知/截断输入**：`Stage Clear` 的未知命令通过；构造截断 YM/PSG 命令、短 GYMX、坏 zlib、`uncomprSize` 不符，断言拒绝原因且无半成品 `SongIr`（与 DRO/S98 的损坏输入测试同一标准）。
- **原生语料冒烟**：6/6 加载成功、`canEmitMidi yes`、11 轨、`[4.8]` 快照 11 通道、无崩溃；`Stage Clear` 的 seek 需要 `.gym` 容差才能过通用断言。注意 `[4.8]` 的 wave 值范围断言（[-1,1]）会检查 DAC 行波形；`OpnDecoder` 窗口与 `applyDacHit` 都应满足。
- **加载成本**：`11-Eat My Shorts` 有 1,263,038 条 `0x2A` 写，`SongIr` 约 2,700 万字节量级（`RegisterWrite` 约 20 B × 1.27M），`GymCommandReader`/loader 解析 + `MidiSequenceBuilder` 全量解码 + `buildTable` 两遍扫描会带来可感知的加载时间（参考 VGM `02 Green Hill Zone` 459k 写约 0.35 s 总加载）。实现时记录单首加载时间并确保不出现无谓的第二遍扫描；必要时复测 11-Eat 的加载耗时。
- **验证目标**：`vgm_chip_test` 全过（基线 1336，新增 GYM 断言）；`ctest` 基线 58 项，加 `engine.gym` 后全过；`uv run --project tools pytest` 基线 48 项，加资产校验后全过；`toybox-build --test` 干净构建；`tools/README` 与活文档同步。

## 8. 建议里程碑（调研队列）

> 本节是调研阶段的里程碑队列，与交付时的拆分（设计文档 §9 的 M0–M4）不同；最终状态以设计文档 §9/§11 为准：全部完成。

| 阶段 | 内容 | 可数验收 | 状态 |
|---|---|---|---|
| M1 | `GymCommandReader` + `GymSongLoader`：GYMX/raw、zlib、命令、帧→44100、频率补全、PCM 帧内摊开与门控、边界拒绝；`Tests/formats/GymLoaderTest.cpp` 单测 | 新增断言覆盖头/命令/计时/补全/摊开/门控/损坏输入；`vgm_chip_test` 既有 1336 条全过 | 完成 |
| M2 | `SongIrLoader` 的 `FCC_GYM` 行 + `dac::bankFor` stream-as-bank + DAC 表/采集器单测 | `vgm_mixer_test` 加载真实 GYM：`canEmitMidi yes`、11 轨、`[4.8]` 11 通道；`dac::buildTable` 对 GYM 与 VGM 两种 IR 各有断言 | 完成 |
| M3 | `make_gym_song.py` + `gym_song.gym` 资产 + CMake `engine.gym` + `PlaybackEngineTest`（`expectsMidi`、`.gym` 容差、资产音符/样本断言）+ `tools/tests` 后缀 | `ctest` 58→59 全过；`pytest` 48→49 全过（新增 `gym` 生成器与资产逐字节一致） | 完成（另增 `gym_dac_long.gym` 与 `engine.gym-dac-long`，见设计 §11 交付后修复） |
| M4 | 6 首语料冒烟 + 全量验证 + 研究/设计/活文档回写（去掉"GYM 不支持"的表述） | 6/6 加载、MIDI、快照、无崩溃；`toybox-build --test` 与全量 `ctest` 全过；文档状态回写 | 完成 |

## 9. 附：与 GYM 相关的关键代码位置

- 格式与播放器：`libs/libvgm/player/gymplayer.cpp`（`PlayerCanLoadFile:88`、`CheckRawGYMFile:106`、`LoadFile:179`、`DecompressZlibData:224`、`CalcSongLength:258`、`GetSongInfo:383`、`GenerateDeviceConfig:682`、`Render` PCM `:912-936`、`DoCommand:974`、`DoFileEnd:1100`）、`gymplayer.hpp:17-30`、`libs/libvgm/emu/cores/fmopn.c:4697-4699`、`libs/libvgm/emu/cores/ym2612.c:843-847`、`libs/libvgm/emu/cores/2612intf.h:24`。
- 本项目接入：`plugin/Source/backends/libvgm/LibvgmTrackPlayer.cpp:140`、`:944-949`、`:607-672`、`:1202-1205`；`LibvgmBackend.cpp:11`；`LibvgmSongInstance.cpp:228-243`、`:296-313`、`:352-440`；`SongIrLoader.cpp:33-37`、`SongIrLoader.h:17`。
- 解码与导出：`plugin/Source/chips/OpnDecoder.cpp:340`、`:386`、`:804-829`、`:961-972`、`:1145-1165`、`:1269-1307`；`Sn76489Decoder.cpp:87-164`；`ChipPlans.cpp:24,33`；`ChipWriteRouter.cpp:163-164,225`；`MidiSequenceBuilder.cpp:167`、`:190`、`:469-484`；`Ym2612DacSampler.h:27`；`Ym2612DacSampler.cpp:20-116`；`Ym2612DacSamples.cpp:46-172`；`LibvgmTrackPlayer.cpp:607-672`；`WaveExport.cpp:762-799`；`SettingsDefaults.h:180`。
- 测试：`plugin/Tests/PlaybackEngineTest.cpp:730-737`、`:1101-1105`、`:2278-2318`；`plugin/Tests/ChipDecoderTest.cpp`（runner 表）；`tools/tests/test_assets.py:17,20-45`。

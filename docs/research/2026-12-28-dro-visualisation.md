# DRO（DOSBox Raw OPL）可视化、MIDI 与波形/采样导出：调研

> 日期：2026-12-28
> 分支：`feature/dro-visualisation`（基于 `master` `d40ff92`）
> 范围：`libvgm` 后端已支持的 `.dro` 格式（DOSBox Raw OPL，OPL2 / DualOPL2 / OPL3）；目标与 VGM/VGZ、S98 同等的可视化、MIDI、波表/采样导出能力
> 状态：**已交付**（2026-12-28，实现提交 `11300aa`；M1–M4 完成：自动化冒烟 21/21，GUI 目视于 2026-12-29 由用户手动确认）；架构设计见 `docs/desgin/2026-12-28-dro-visualisation.md`；§5 决策均已按建议采纳（见 §6）

## 0. 结论先行

**DRO 的播放链路已经完整工作，空白的仍然只是"格式 → `SongIr`"这一段。**

- `LibvgmBackend` 已把 `.dro` 列入扩展名（`plugin/Source/backends/libvgm/LibvgmBackend.cpp:11`），macOS `Info.plist` 已有 `com.vgmtoybox.dro` 类型，`LibvgmTrackPlayer` 已注册 `DROPlayer`（`plugin/Source/backends/libvgm/LibvgmTrackPlayer.cpp:137-140`）。播放、seek、静音、逐轨隔离全部走通用的 `PlayerA` / `PLR_DEV_INFO`。
- MIDI 与可视化的所有下游——`SongReplayer`、`ChipWriteRouter`、`OplDecoder`、`MidiSequenceBuilder`、`WaveExport`、面板——都只吃 `midi::SongIr`。而 `LibvgmSongInstance::prepare` 通过 `loadSongIr(player->GetPlayerType(), ...)` 分派 loader（`LibvgmSongInstance.cpp:229-231`），`SongIrLoader` 表目前只有 `FCC_VGM` 与 `FCC_S98`（`SongIrLoader.cpp:33-37`）。DRO 的 `GetPlayerType()` 是 `FCC_DRO`，表里没有它，于是 `songIr == nullptr`：显示侧 `captureState` 直接返回 false（`LibvgmTrackPlayer.cpp:944-949`），MIDI 序列为 null、`canEmitMidi` 为 false（`LibvgmSongInstance.cpp:850`），面板全空。
- **DRO 只使用 OPL2（YM3812）与 OPL3（YMF262）**，这两颗芯片在本仓库已经有完整实现：`OplDecoder` 覆盖 OPL2/OPL3 寄存器、音高、节奏、patch 捕获（`plugin/Source/chips/OplDecoder.h:11-33`、`OplDecoder.cpp:1002-1205`），`ChipPlans` 已有 9+5 / 18+5 通道规划，`ChipWriteRouter`、`MidiSequenceBuilder`、`SongReplayer` 均能按 `ChipKind::ym3812` / `ymf262` 路由；FM 音的整音/波表导出也已有 `ChipModel::ym3812`/`ymf262`、`kOpl2Dialect`、`noteRateFor`、`fmOutputBits`（`VoicePatch.h:26-27`、`:138-208`、`:236-262`，`FmVoiceDriver.cpp:512-545`、`:766`、`:806-807`）。**因此本轮不需要新解码器，预期只需要格式读取器 + loader + 表项 + 测试与资产。**
- **DRO 没有 PCM / 波表采样内存**。OPL2 / OPL3 是纯 FM 芯片，文件里只有寄存器流，没有 VGM data block、没有 ROM/RAM 上传。对 DRO 而言，"波形/采样导出"实际是**现有 FM 行整音形状 / patch 的拖拽与批量导出**（与 VGM 的 OPL2/OPL3 完全同一条路径）；全曲"采样列表"对 DRO 恒为空是正确行为，不是缺失。
- **时基**：DRO 的 tick 固定为 1 ms（`DROPlayer::_tickFreq = 1000`，`droplayer.cpp:44`；`GetSongInfo` 报 `tickRateMul=1, tickRateDiv=1000`，`:368-369`）。`SongIr::tickRate` 必须显式写 `1000.0`。S98 阶段已经完成时基修正（`NoteExtractor` 按秒换算轮询步长，1000 Hz 下轮询步长为 1 tick = 1 ms；OPN/OPL 门长按秒换算，OPL 节奏门为 100 tick），DRO 直接受益。
- **无循环点**：`DROPlayer::GetLoopTicks()` 恒为 0（`:633-636`），`GetSongInfo` 的 `loopTick = -1`（`:371`）。`PlaybackEngine` 的时间线会得到 `loopPointSeconds = -1`、`hasLoopPoint = false`，设置循环次数不会让歌曲重复，播放到文件 EOF 结束。
- **实测现状**（当前分支、未改代码）：`vgm_mixer_test test_file/dro/sad.dro 2` 能完整跑过并 `all checks passed`——`Format : DRO`、`Duration 18.40 s`、`Chips: YM3812 (ELDA)`、`14 tracks`（`FM 1..9` + `Ch 10..14`）、`peak 0.4628`；但 `canEmitMidi no`，`[4.8]` 打印 `this backend reports no per-channel state`。这正是"播放正常、可视化与 MIDI 空白"的直接证据。

## 1. 现状证据

| 层 | 位置 | DRO 当前行为 |
|---|---|---|
| 文件识别 / 打开 | `LibvgmBackend.cpp:9-24`、`plugin/Source/Standalone/Info.plist` | `.dro` 已列入扩展名与 UTI，无需改动 |
| 播放内核 | `LibvgmTrackPlayer.cpp:137-140` | 已注册 `DROPlayer`，`LoadFile` 按 magic `"DBRAWOPL"` 选中 |
| 设备枚举 | `DROPlayer::GetSongDeviceInfo`（`droplayer.cpp:378-419`） | 返回 1 台 YM3812 / 2 台 YM3812 / 1 台 YMF262；`id = instance = curDev`，`devCfg->clock` 为 3579545 或 14318180 |
| 轨道布局 | `LibvgmSongInstance.cpp` 的 `describeSong`（`520-833`） | 纯 `PLR_DEV_INFO` 驱动；YM3812 为 14 轨、YMF262 为 23 轨（含 5 个节奏行） |
| MIDI 序列 | `LibvgmSongInstance.cpp:229-243`、`MidiSequenceBuilder.cpp` | 因 `songIr` 为空，`buildMidiSequence` 不被调用，全部轨道标为 `unavailable` |
| 显示回放 | `LibvgmTrackPlayer.cpp:944-949`、`SongReplayer` | `replayIr == nullptr` → `captureState` 返回 false，面板为空 |
| 采样收集 | `LibvgmSongInstance.cpp:350-400` 的收集器表 | 没有 OPL2/OPL3 条目（它们本来就没有 PCM），DRO 的采样列表为空是正确结果 |
| 能力声明 | `LibvgmSongInstance.cpp:850` | `canEmitMidi = (midiSequence != nullptr)` → 当前为 false；loader 接入后自然为 true |
| 循环 | `droplayer.cpp:371`、`:633-636` | `loopTick = -1`、`GetLoopTicks() = 0`；`hasLoopPoint = false`，无循环 |

## 2. DRO 格式画像（以 libvgm 实现为准）

以下规则全部从 `libs/libvgm/player/droplayer.cpp` / `droplayer.hpp` 读出。按项目规则 §12：**规格记忆、注释与实现冲突时跟实现**，并已在 `test_file/dro` 语料上验证。

### 2.1 版本判定与头部布局

- 文件签名：`0x00` 起 8 字节 `"DBRAWOPL"`（`droplayer.cpp:108`）。
- 版本不是显式字段，而是读 `u32 @ 0x08` 后启发式判定（`droplayer.cpp:111-132`）：
  1. `(temp & 0xFF00FF00) != 0` → **v0**（该版本没有写版本号）；
  2. 否则 `(temp & 0x0000FFFF) == 0` → **v1**（低 16 位为 `0`，版本在 `0x08`/`0x0A` 两个 `u16`：先 minor 后 major）；
  3. 否则 → **v2**（`0x08` 为 major u16，`0x0A` 为 minor u16）。
- `major > 2` 直接拒绝（`droplayer.cpp:131-132`）。
- 各版本实际字段偏移（**以代码与真实文件为准**）：

| 版本 | 实际偏移（`droplayer.cpp`） | 数据起点 |
|---|---|---|
| v0（`138-157`） | `0x08` u32 `lengthMS`；`0x0C` u32 `dataSize`（字节）；`0x10` u8 `hwType` | `0x11` |
| v1（`150-156`） | `0x08` u16 minor、`0x0A` u16 major；`0x0C` u32 `lengthMS`；`0x10` u32 `dataSize`（字节）；`0x14` u32 `hwType`（>255 截成 `0xFF`） | `0x18` |
| v2（`169-184`） | `0x08` u16 major、`0x0A` u16 minor；`0x0C` u32 数据长度（**pairs，×2 才是字节**）；`0x10` u32 `lengthMS`；`0x14` u8 `hwType`；`0x15` u8 `format`；`0x16` u8 `compression`；`0x17` u8 `cmdDlyShort`；`0x18` u8 `cmdDlyLong`；`0x19` u8 `regCmdCnt`；`0x1A` 起 `regCmdCnt` 字节 `regCmdMap` | `0x1A + regCmdCnt` |

- **注意 `droplayer.hpp:17-46` 的头部注释与实现/真实文件不一致**：v0 注释把 `lengthMS`/`dataSize`/`hwType` 写在 `0x04/0x08/0x0C`，代码与真实文件是 `0x08/0x0C/0x10`（数据起点 `0x11`）；v1 注释把版本写在 `0x04/0x08`，代码与真实文件是 `0x08/0x0A`；v2 注释把 major/minor 写在 `0x04/0x08`，代码与真实文件是 `0x08/0x0A`（`0x0C` 之后一致）。用 v0 语料 `dune1.dro`、`samurai.dro` 和 v1 语料 `dune_out_3_2.dro` 实测：`"DBRAWOPL"` 后 `0x08` 起是 `lengthMS`/版本，`0x11`/`0x18` 起才是寄存器流，与代码完全一致。**我们的 reader 必须按代码与真实文件，而不是按那份注释。**

### 2.2 硬件类型与 v2 的 DualOPL2 误标修正

- 内部枚举（`droplayer.cpp:24-29`）：`DROHW_OPL2 = 0`、`DROHW_DUALOPL2 = 1`、`DROHW_OPL3 = 2`。
- v0 与 v1 的文件字节与内部枚举**相反**：文件 `0`=OPL2，`1`=OPL3，`2`=DualOPL2；代码在 `droplayer.cpp:158-162` 把 `1`/`2` 对调。
- v2 文件字节与内部枚举一致：`0`=OPL2，`1`=DualOPL2，`2`=OPL3（`droplayer.cpp:169-185`）。
- **v2 的 DOSBox 0.73 常把 OPL3 文件误写成 `DualOPL2`**（`droplayer.cpp:189-212` 的注释与逻辑）。libvgm 默认 `DRO_V2OPL3_DETECT`（`droplayer.cpp:57`、`droplayer.hpp:64-73`）：扫描**初始化块**，只有满足
  `初始化块写过寄存器 0x105` 且 `写入 0x105 的最后值 bit 0 == 1` 才把 `hwType` 改成 OPL3。
  - 初始化块定义：从数据起点开始，遇到第一条延迟命令、或遇到 `(cmd & 0x7F) >= regCmdCnt` 为止；`0x105` 由 `bit7<<1 | regCmdMap[低 7 位]` 得到（`ScanInitBlock`，`droplayer.cpp:306-324`）。
  - 没有这条修正时，v2 语料里 `prehist.dro`、`wlove.dro` 会被当成双 OPL2，但真实文件使用 port 1（OPL3 第二 bank）且有 `0x105 = 01`。
- 未知的 `hwType`（v0/v1/v2 的其它值）在设备创建 `switch` 里走 `default`，按 **OPL3** 处理（`droplayer.cpp:217-232`）。

### 2.3 设备与通道（libvgm 侧）

| 解析后的硬件 | libvgm 设备 | 时钟 | 项目 `ChipKind` | DRO 选择器含义 |
|---|---|---|---|---|
| `OPL2` | 1 × `DEVID_YM3812` | 3,579,545 Hz | `ym3812`（instance 0） | `0` = 芯片 0；`1` 无设备可路由，被 `WriteReg` 丢弃 |
| `DualOPL2` | 2 × `DEVID_YM3812` | 3,579,545 Hz | `ym3812`（instance 0、1） | `0` = 芯片 0（左声道），`1` = 芯片 1（右声道） |
| `OPL3` | 1 × `DEVID_YMF262` | 14,318,180 Hz（`3579545 * 4`） | `ymf262`（instance 0） | `0/1` = OPL3 的寄存器 bank 0/1（即项目的 `port` 0/1） |

- `GenerateDeviceConfig`：`droplayer.cpp:661-692`（OPL2 时钟 `3579545`，YMF262 乘 4；`flags = 0`）。
- `GetSongDeviceInfo`：`droplayer.cpp:378-419`，`id = curDev`、`instance = curDev`；DualOPL2 的两颗是 `id=0,1`、`instance=0,1`、同 type。
- DualOPL2 在播放器里按左右声道硬声像（`_devPanning`：chip0 `0x01` 静右，chip1 `0x02` 静左，`droplayer.cpp:222-225`、`:755-759`），但这只影响 libvgm 的混音，不影响 `SongIr` 的槽位映射。
- 关键路由语义在 `WriteReg`（`droplayer.cpp:1083-1098`）：
  - `port` 是 DRO 选择器 0/1；
  - `_portShift`：OPL2/DualOPL2 为 0，OPL3 为 1；`_portMask = (1 << _portShift) - 1`（`droplayer.cpp:216-232`）；
  - `devID = port >> _portShift`，**`devID >= 设备数` 直接 return**；
  - 芯片实际收到的端口是 `port & _portMask`；即 OPL3 的 0/1 变成 bank 0/1，DualOPL2 的 1 变成第二颗芯片、端口 0；单 OPL2 的 `port=1` 被丢弃。

### 2.4 命令流与计时

**v0 / v1（`DoCommand_v1`，`droplayer.cpp:975-1032`）**：逐字节命令，`_selPort` 初值 0：

| 字节 | 含义 |
|---|---|
| `0x00` | 1 字节延迟：`tick += 1 + nextByte` |
| `0x01` | 2 字节延迟：`tick += 1 + LE16(next2)`；**但有"漏写 escape"启发式**（见下） |
| `0x02` / `0x03` | 选择器 `_selPort = cmd & 1`；不写寄存器 |
| `0x04` | 转义：下一个字节被当作寄存器号（只对 `< 0x08` 有意义）；见下 |
| 其它 | 寄存器写：`(reg = cmd, data = nextByte)`，发给当前 `_selPort` |

v1 的两处历史兼容规则（语料实测都出现过）：

1. **初始化块内**（`_filePos < _initBlkEndOfs`）：`0x01`、`0x04` 与 `0x04` 后跟 `reg >= 8` 都**不按延迟/转义解释**，而是当作对寄存器 `0x01`/`0x04` 的直接写。原因是 DOSBox v1 的初始寄存器 dump 不写 escape（`droplayer.cpp:997-998`、`:1019-1020`）。
2. **初始化块之后**：`0x01` 只有在后两字节不满足"未转义写"形状时才当延迟；形状为 `!(lo & ~0x20) && (hi == 0x08 || hi >= 0x20)`（`lo` 只能是 `0x00/0x20`，`hi` 为 `0x08` 或 `>= 0x20`）时按寄存器 `0x01` 写处理（`droplayer.cpp:999-1002`）。`0x04` 后字节 `< 8` 才是转义，否则是对寄存器 `0x04` 直接写（`:1015-1025`）。
3. `_initBlkEndOfs` 由 `ScanInitBlock` 算出（`droplayer.cpp:240-305`）：先从数据起点按"寄存器号递增的初始 dump"扫描，遇到序号回落即停；再继续按命令扫描（跳过 `0x02/0x03` 选择器），遇到 `0x00/0x01` 或合法 `0x04` 转义时停止。v0/v1 的 `_initBlkEndOfs` 既用于上述解析启发式，也用于 `Reset()` 跳过重复初始化写。

**v2（`DoCommand_v2`，`droplayer.cpp:1034-1069`）**：每命令固定 2 字节 `(regCmd, data)`：

- `regCmd == cmdDlyShort`：`tick += 1 + data`（短延迟）；
- `regCmd == cmdDlyLong`：`tick += (1 + data) << 8`（长延迟，单位 256 tick）；
- 否则：`port = (regCmd & 0x80) >> 7`，`index = regCmd & 0x7F`；`index >= regCmdCnt` 则**忽略**（不写芯片）；否则 `reg = regCmdMap[index]`，写 `(port, reg, data)`。
- 延迟判定在查表**之前**，所以 `regCmdMap` 里出现 `0x00/0x01` 等数值不会冲突；语料的延迟码为 `0x7A/0x7B`，映射表里有 `0x01/0x04/0x08/...` 等寄存器号。
- `regCmdCnt > 0x80` 的边界：libvgm 先用原始值算出 `dataOfs = 0x1A + regCmdCnt`，再截断为 `0x80` 并只拷贝 `0x80` 字节（`droplayer.cpp:177-182`）。实现上应镜像这一顺序（或作为损坏输入处理，见 §5 决策）；实际语料最大 `regCmdCnt = 122`，不会触及。

**时间与结束**：

- tick 单位恒为 1 ms（`_tickFreq = 1000`，`droplayer.cpp:44`、`:560-579`）；`GetSongInfo` 报 `tickRateMul=1 / tickRateDiv=1000`（`:368-369`），`GetTotalTicks()` 返回头部的 `lengthMS`（`:234`、`:628-631`）。
- 没有结束标记：`DoCommand_*` 在 `_filePos >= 文件大小` 时结束（`droplayer.cpp:977-980`、`:1036-1039`、`DoFileEnd` `:1071-1081`）。**libvgm 不按头部 `dataSize` 限制命令流**，只按实际文件长度；播放到 EOF 设置 `PLAYSTATE_END`（`Render` 在 `:945-949` 看到 `_psTrigger` 后退出，之后 `PlayerA` 触发结束）。
- **头部 `lengthMS` 与实际流时长不一致**：在 21 个语料文件里 10 个不一致（`lengthMS` 是最后一次写入/估计时刻，不是流总长）。例如 `dune_arrakis_out_1.dro` 头 `329025 ms`、流实际 `338700 ms`（+9.675 s）；`dune_out_3_2.dro` `61632` vs `64448`；`samurai.dro` `68640` vs `72898`。libvgm 播放以流 EOF 结束，但 `GetTotalTicks()`/界面时长读的是头部 `lengthMS`；这属于 libvgm 既有播放行为。
- `loopTick = -1`，`GetLoopTicks() = 0`，源码中无循环起始/循环字段（`droplayer.cpp:371`、`:623-636`）。DRO 不支持循环。

### 2.5 DRO 不包含什么

| 资源 | DRO 是否存在 | 说明 |
|---|---|---|
| VGM 式 data block / ROM / RAM 块 | 否 | 整个文件只有一个头部 + 寄存器命令流；`SongIr.roms` / `ramCopies` / `dacSeeks` 恒为空 |
| PCM / ADPCM / 波表采样内存 | 否 | OPL2/OPL3 是纯 FM 合成芯片（无 Y8950 的 Delta-T、无 YMF278B 的波表）；全曲采样导出列表为空是正确行为 |
| FM 音色（patch） | 是 | 来自寄存器流，`OplDecoder::capturePatch`（OPL2 / OPL3 2-op）与 `FmVoiceDriver` 的 `kOpl2Dialect` 已有；FM 行的整音波形/拖拽导出走现有 `WaveExport` |
| 循环点 / 标签 | 否 | `GetTags()` 返回空列表（`droplayer.cpp:354-358`）；`loopTick = -1` |

### 2.6 现有 OPL 下游能力（DRO 可直接复用）

| 下游 | 现状 | 位置 |
|---|---|---|
| `OplDecoder` 变体 | `opll` / `opl2` / `opl3`；`ChipConfig::flags` 携带变体；OPL3 支持第二 bank、`0x104/0x105`、`0xE0` 每算子波形 | `OplDecoder.h:37-68`、`OplDecoder.cpp:396-432`、`:442-825` |
| 通道布局 | OPL2 9 旋律 + 5 节奏（+ Y8950 第 15 行）；OPL3 18 旋律 + 5 节奏 | `OplDecoder.h:26-30`、`OplDecoder.cpp:316-342`、`ChipPlans.cpp:28-32` |
| Patch / 波形导出 | `capturePatch` 对 OPL2/OPL3 2-op 输出 9/11 条寄存器；`LibvgmTrackPlayer` 用 `FmVoiceDriver` 渲染 `noteWaveform`；`WaveExport` 负责拖拽与批量导出 | `OplDecoder.cpp:1002-1205`、`FmVoiceDriver.cpp:512-545`、`:766`、`:806-807`、`LibvgmTrackPlayer.cpp:1120-1199`、`VoicePatch.h:26-27`、`:138-208`、`:236-262` |
| MIDI 组装 | `oplVariantFor` 按设备类型选变体；按设备 id 查轨；DualOPL2 的两颗 YM3812 是独立 `PLR_DEV_INFO`（`id=0,1`） | `MidiSequenceBuilder.cpp:494-509`、`:512-556`、`:693-701` |
| 写路由 | `ChipKind::ym3812` → `OplDecoder` 端口 0；`ChipKind::ymf262` → 带 `port`（bank 0/1） | `ChipWriteRouter.cpp:167-180` |
| 显示回放 | `SongReplayer` 按设备类型给 `OplDecoder` 设 `slotFlag(opl2/opl3)`；`ChipConfig.timeBaseHz = tickRate` | `SongReplayer.cpp:171-180`、`:245` |

**已存在、DRO 会继承的边界（不是本 feature 引入）**：

1. **OPL3 4-op 模式**：`OplDecoder` 读取并保存 `0x104`/`0x105`，但通道仍按 2-op 独立显示/出音符（`2026-11-28-opl3-visualisation.md` 决策 D1=A；`OplDecoder.cpp:298-302`、`:795-814`）。语料中 `square.dro` 确有 `port 1 reg 0x04 = 0x04`（4-op pair 2-5 使能）。
2. **OPL3 节奏行的 `capturePatch`**：`OplDecoder::capturePatch` 的节奏专用分支条件是 `variant != opll && variant != opl3`（`OplDecoder.cpp:1058-1059`），OPL3 的 5 个节奏通道（18..22）随后落到 `channel >= melodic` 返回 false（`:1131-1133`）。所以 OPL3 节奏行能触发/显示 gate，但没有整音形状导出；OPL2 节奏行正常。
3. **节奏行名称**：当前 `describeSong` 对 `ym3812` / `ymf262` 不使用 `channelNames`（`LibvgmSongInstance.cpp:720-728` 附近的 `tableNames` 排除列表），节奏行显示为 `Ch 10..14` / `Ch 19..23`，而不是 `Bass Drum` 等。与 VGM 的 OPL 文件现状一致。

## 3. `test_file/dro` 语料实测

`test_file/` 被 `.gitignore:123` 忽略，CI 不可见；它用于调研和人工冒烟，不作为 CI 依赖。语料共 **21 个** `.dro` 文件：

| 维度 | 实测 |
|---|---|
| 版本 | v0：2 个；v1：10 个；v2：9 个 |
| 解析后的硬件 | OPL2：16 个；OPL3：5 个（其中 v2 `prehist.dro`、`wlove.dro` 头部写 `DualOPL2`，靠初始化块 `0x105` 检出 OPL3；v0 `dune1.dro`、`samurai.dro` 与 v2 `square.dro` 为 OPL3）；真实 `DualOPL2`：0 个（格式支持，必须用合成单测覆盖） |
| 时长 | 18.4 s ～ 329.0 s（21 首共约 4470 s） |
| 写入数 | 1,701 ～ 74,482 条/首（`princess_maker_2_out_3_2.dro` 最多） |
| 头部 `lengthMS` vs 流实际 tick | 10/21 不一致（最大 `dune_arrakis_out_1.dro` 差 +9.675 s） |
| v0/v1 历史 quirk（同一解析路径） | 语料实际触发：初始化块内 `0x01` 当写 3 次、初始化块后未转义 `0x01` 形状 1 次、`0x04` 当写 2 次 |
| 选择器越界写 | `dirtyold.dro`（v2，硬件 OPL2 单芯片）有 71 条 port 1 写；libvgm 的 `WriteReg` 会丢弃它们，我们的 loader 也必须丢弃，不能当成 OPL2 的 port 1 |
| OPL3 寄存器 | 3 个 v2 OPL3 文件（`prehist.dro`、`wlove.dro`、`square.dro`）均写 `0x105 = 0x01`；`square.dro` 另写 `0x104 = 0x04`（4-op） |
| 节奏寄存器 | 21/21 都有 `0xBD` 写入（是否打开 bit5 未单独统计） |
| 文件结构 | 21/21 解析到 EOF 恰好结束，`dataSize` 与 `文件长度 - dataOfs` 一致；无截断、无尾随字节 |

## 4. 需要新增与改动的地方

| 类型 | 位置 | 内容 |
|---|---|---|
| 新增 | `plugin/Source/formats/dro/DroCommandReader.{h,cpp}` | DRO 头解析、版本/硬件判定、初始化块扫描、命令解码、绝对 tick；纯格式层，不依赖 libvgm / MIDI |
| 新增 | `plugin/Source/formats/dro/DroSongLoader.{h,cpp}` | `ISongLoader`：`Hardware → ChipSlot`（`ym3812` / `ymf262`，实例 0/1），命令 → `RegisterWrite`（含选择器路由与丢弃规则），`tickRate = 1000.0`，`totalTicks` |
| 修改 | `plugin/Source/backends/libvgm/SongIrLoader.{cpp,h}` | include `player/droplayer.hpp`；表加 `{ FCC_DRO, &loadWith<formats::dro::DroSongLoader> }`；更新"尚不支持 DRO/GYM"注释为仅 GYM |
| 修改 | `plugin/CMakeLists.txt` | 三个源列表各加两个 `formats/dro/*.cpp`（`VGMToybox`、`vgm_mixer_test`、`vgm_chip_test`）；注册 DRO 集成测试 |
| 新增测试 | 格式单测（建议 `plugin/Tests/formats/DroLoaderTest.cpp` 或与 S98 一致放 `Tests/chips/`，见决策） | 头部/版本/硬件/quirk/损坏输入/映射/tick 断言 |
| 新增资产 | `tools/src/toybox_tools/assets/make_dro_song.py`（`uv run --project tools toybox-assets dro`）+ 生成 `.dro`（提交） | 集成测试用可控 DRO（建议覆盖 OPL3 v2 + DualOPL2→OPL3 检测 / v1 OPL2 或 DualOPL2） |
| 修改测试 | `plugin/Tests/PlaybackEngineTest.cpp` | `expectsMidi` 列表加 `.dro`；DRO 资产分支的 `expectNote` 等断言 |
| 文档更新 | `docs/research/2026-12-28-dro-visualisation.md`、`docs/desgin/2026-12-28-dro-visualisation.md`、`CODEBUDDY.md:171`、`docs/desgin/midi-output-design.md:275,623,660,827`、`docs/desgin/chip-decoder-modularization.md:37,255`、`plugin/Source/midi/SongIr.h:180-183` | 交付后把 DRO 从"不支持"移出、记录里程碑状态与实际落地差异 |

**不需要改的**：`chips/` 下任何解码器、`MidiSequenceBuilder`、`SongReplayer`、`ChipWriteRouter`、`ChipPlans`、`LibvgmTrackPlayer`、`FmVoiceDriver`、`WaveExport`、UI 扩展名/过滤器、`libs/libvgm`（DROPlayer 已存在且无需补丁）。

## 5. 需要一起拍板的问题

1. **"波表采样导出"的范围**：DRO 只有 OPL2/OPL3 寄存器流，没有 PCM/波表采样内存；现有 FM 行整音形状/波形的拖拽与批量导出会通过 `OplDecoder` + `FmVoiceDriver` + `WaveExport` 直接可用，但全曲"采样列表"对 DRO 恒为空。确认这就满足需求，还是你期望另外的 OPL 算子/波形导出形态？
2. **DRO 支持范围**：按 libvgm 只覆盖 OPL2 / DualOPL2 / OPL3 三种硬件；本轮不做 GYM，也不顺带修 OPL3 的 4-op 合并与 OPL3 节奏行 patch（见 §2.6 的既有边界）。是否接受？
3. **`SongIr::totalTicks` 用哪个值**：推荐用**解析到的流末尾 tick**（镜像 libvgm 播放实际到 EOF 才结束；也是 S98 loader 的约定），而不是头部 `lengthMS`。证据：10/21 语料两者不同，`lengthMS` 会提前截断结尾；`MidiSequenceBuilder` 用 `totalTicks` 关闭仍在发声的音符。代价是与 libvgm `GetTotalTicks()`（界面时长/进度条）在部分真实文件上不同——播放时长仍由 libvgm 决定，本轮不改播放行为。是否同意？
4. **libvgm 兼容 quirk 的忠实度**：推荐**全部镜像**（v0/v1 版本启发式、v0/v1 漏写 escape 的解析规则、v2 `DualOPL2`→`OPL3` 初始化块检测、选择器越界写丢弃、只读实际文件长度不按 `dataSize` 截断、`regCmdCnt > 0x80` 的 dataOfs 顺序）。这些是"播放与分析必须一致"的约束；损坏/越界输入（libvgm 会越界读的位置）我们改为安全拒绝并测试，是否有异议？
5. **损坏输入策略**：与 S98 一致，头部不足、`dataOfs` 越界、命令流被截断等直接 `load()` 失败（`songIr = null`，面板留空，播放仍由 libvgm 尽力播放），还是尽量容错解析到最后一个完整命令？推荐前者（有明确错误、无越界；S98 已如此）。
6. **加载器测试的摆放**：S98 review 的 P3-3 记录"格式 loader 测试放在 `Tests/chips/`"是债。现在有第二个格式，建议新建 `plugin/Tests/formats/` 放 `DroLoaderTest.cpp`，并在一个单独的纯搬移提交中把 `S98Test.cpp` 一起移过去（保持测试名与顺序，先例是 M-4 的纯搬移）。也可继续放 `Tests/chips/DroTest.cpp` 以免动 S98。选哪个？
7. **测试资产与集成覆盖**：建议两个生成资产——`dro_opl3.dro`（v2、头部 `DualOPL2` 靠 `0x105` 检测成 OPL3、含 port 1 第二 bank 与节奏触发）与 `dro_dual_opl2.dro`（v1、硬件 DualOPL2，两个芯片各发一个音，顺便覆盖 v1 解析与双设备轨道）；DualOPL2 只做单测还是也进资产？v0 是否只需要单测？
8. **播放时长与头部 `lengthMS` 的已知偏差**：是否保持 libvgm 现状（只修 `SongIr.totalTicks`，不改播放时间线显示），还是把"DRO 真实流末尾时长"也纳入本 feature？推荐保持现状，单独记录为 libvgm 播放行为问题，避免把可视化功能扩大成播放器改造。

## 6. 实施结果与验证（2026-12-28）

- 落地提交：`9580fd6`（`S98Test.cpp` 纯搬移到 `Tests/formats/`）、`b1b25cb`（CMake loader 源列表收敛为 `TOYBOX_SONG_LOADER_SOURCES`）、`11300aa`（`DroCommandReader` / `DroSongLoader`、`SongIrLoader` 的 `FCC_DRO` 行、单元测试、两个资产与集成断言）；文档随本提交更新。
- 与调研阶段提案的实际差异：
  - 设计草案里的 `headerLengthMs()` 未暴露：生产代码没有消费者，reader 只保留 `timeTicks()` / `tick`，`SongIr::totalTicks` 取解析流末尾，避免留下无人读取的 API/字段。
  - §4 所说"三个源列表各加两个文件"已被 `b1b25cb` 取代：`formats/dro` 只在 `TOYBOX_SONG_LOADER_SOURCES` 这一份列表里追加，三处目标自动共享。
  - `streamOrder` 只在 reader 发出的寄存器写上递增；v2 无效 map index 不产生排序项。
- 决策 D1–D8 全部按建议采纳：D1 仅现有 FM 整音/patch 导出、无 PCM 采样列表；D2 只做 OPL2/DualOPL2/OPL3、不做 GYM、不动 OPL3 4-op/节奏 patch；D3 `totalTicks` 取解析流末尾；D4 镜像 libvgm quirk 并把截断改成安全拒绝；D5 损坏输入直接 `load()` 失败；D6 `Tests/formats/` + S98 测试纯搬移；D7 两个资产生成；D8 libvgm 播放时长按头部 `lengthMS` 的偏差只记录、不修。
- 资产：`tools/src/toybox_tools/assets/make_dro_song.py` 生成 `dro_opl3.dro` 与 `dro_dual_opl2.dro`（原 PowerShell 脚本在工具重构 `124b83d` 中迁移为 Python，`pytest` 逐字节校验）。制作 `dro_opl3.dro` 时发现 OPL3 的 `0xC0` 必须带上 bit 4/5（左右输出门控），否则 AdLibEmu 的 OPL3 核把通道输出乘成 0——音符能提取、播放却全静音；已在生成脚本注释里写明。
- 验证：
  - `vgm_chip_test`：**1326 OK / 0 FAIL**（原 1173 条 + 新增 153 条 DRO 断言）。
  - `ctest`：**58/58**（新增 `engine.dro`、`engine.dro-dualopl2`，含通用 seek/loop/end、`[4.8]` 快照一致性与 MIDI 能力检查）。
  - 真实语料 `test_file/dro` 21/21 冒烟：加载成功；轨道数 14（OPL2）/ 23（OPL3）；`canEmitMidi yes`；`[4.8]` 快照为 14 / 23 个通道；无崩溃。`--notes` 的短窗口下 19/21 有音符；`hard_nova_out_6.dro` 首次 key-on 在 57.637 s、`populous_out_1.dro` 在 61.994 s，所以 1 s 窗口内为零是素材本身。
  - 1 s 窗口全量 `vgm_mixer_test` 冒烟有 10/21 文件触发通用断言失败，例如 `dune_out_3_2.dro` 的"播放到结尾"（libvgm 界面时长取头部 `61.632 s`、流实际 `64.448 s`）与静音开头的音频窗口断言；属于 D8 记录的 libvgm 播放时长/素材静音窗口行为，不是 loader 解析差异（21/21 的 IR、轨道与快照均正常）。
  - 本轮（2026-12-28）未启动 GUI；界面目视（OPL2/OPL3 面板、MIDI 列表）已于 2026-12-29 由用户手动确认正常。

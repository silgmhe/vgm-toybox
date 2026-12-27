# S98 可视化与 MIDI：把 S98 接进已有的 `SongIr` 管线

> 日期：2026-12-27
> 分支：`feature/s98-visualisation`（基于 `master` `b45bc82`）
> 范围：`libvgm` 后端已支持的 `.s98` 格式；目标与 VGM/VGZ 同等的可视化、MIDI、波形/采样导出能力
> 状态：**已交付**（2026-12-27，`a15fbeb..0505902`；M1–M4 完成、M5 部分）。§1–§6/§9 保留调研当时的行号与命名作为依据；其中 `VgmReplayer` 已改名 `SongReplayer`、`VgmCommandReader` 已移到 `formats/vgm/`、`Builder::parse` 已变为 `Builder::build(const SongIr&)`。§8 的决策均已有结论（列表后附“实际落地”）。

## 0. 结论先行

**S98 的播放已经工作，空白的不是芯片，也不是可视化，而是"格式 → `SongIr`"这一段只有 VGM 一个 loader。**

- `LibvgmBackend` 已把 `.s98` 列入扩展名（`LibvgmBackend.cpp:11`），`LibvgmTrackPlayer` 已注册 `S98Player`（`LibvgmTrackPlayer.cpp:138`），时间线、seek、静音、逐轨隔离都走通用 `PlayerA` / `PLR_DEV_INFO`，不需要为新格式重做播放。
- MIDI 与可视化的所有下游——`VgmReplayer`、`ChipWriteRouter`、32 个 `IChipDecoder`、`MidiSequenceBuilder`、采样收集器、面板——都只吃 `midi::SongIr`。但 `LibvgmSongInstance::prepare` 只调用 `VgmSongLoader`（`LibvgmSongInstance.cpp:273-282`），且 `MidiSequenceBuilder::parse` 又自己重新调用一次 `VgmSongLoader`（`MidiSequenceBuilder.cpp:134-157`）。S98 因此得到 `songIr == nullptr`：`captureState` 直接返回 false（`LibvgmTrackPlayer.cpp:946-949`），MIDI 序列返回 null（`LibvgmSongInstance.cpp:223-230`），面板全空。
- libvgm 的 `S98Player` 只支持 11 种设备类型（`s98player.cpp:31-52`），**每一种在本仓库都已经有 `IChipDecoder` 和 `ChipPlans` 表项**。所以不需要新的芯片模型。

建议的架构是一句话：**把 S98 做成与 VGM 平级的 `ISongLoader`，并且让 `LibvgmSongInstance` 只解析一次 `SongIr`，MIDI、回放、显示、采样收集全部读同一份。** 另外必须修两处把 44.1 kHz 写进类型假设的时序代码（`NoteExtractor` 的 64 tick 轮询和 OPN/OPL 的固定 tick 门长），否则 S98 v1 的 100 Hz tick 会被放大 441 倍。最后，S98 的 OPNA 文件里真正的"采样"不是 ROM 块，而是**通过 ADPCM-B 数据端口（port 1 reg `0x08`）逐字节写入的 256 KB RAM**——这是 §8 需要拍板的范围问题。

## 1. 现状证据

### 1.1 已经工作的部分

| 层 | 文件/位置 | S98 当前行为 |
|---|---|---|
| 识别与打开 | `LibvgmBackend.cpp:11`、`:14-24` | 扩展名含 `.s98`，`canOpen` 直接通过 |
| 播放内核 | `LibvgmTrackPlayer.cpp:137-140`、`:173-196` | `PlayerA` 已注册 `S98Player`；`LoadFile` 按文件内容选引擎 |
| 设备枚举 | `LibvgmSongInstance.cpp:532-570` | `GetTags()` / `GetSongDeviceInfo()` 是 `PlayerBase` 通用接口，S98 已实现（`s98player.cpp:548-651`） |
| 轨道布局与静音 | `LibvgmSongInstance.cpp:602-831`、`LibvgmTrackPlayer.cpp:375-501` | 全按 `PLR_DEV_INFO` 做，S98 的设备也带 `devDecl` / `devCfg` / `channelCount` |
| 时间线/循环/seek | `LibvgmSongInstance.cpp:479-509`、`LibvgmTrackPlayer.cpp:226-317` | 走 `PlayerBase` / `PlayerA` 通用时间函数，S98 实现了 `Tick2Sample` / `Seek` |

### 1.2 空白的真正原因：两条都只认 VGM

**路径 A：显示**

```
LibvgmSongInstance::prepare()
  ├─ probe->load() / start() / enumerate()       ← S98 已经能走到这里
  ├─ formats::vgm::VgmSongLoader loader;         ← LibvgmSongInstance.cpp:273-282
  │    loader.load(playerMemory, parsed)         ← S98 magic 失败 → songIr = nullptr
  ├─ probe->setReplaySource(songIr, ...)         ← :442
  └─ createPlayer(): player->setReplaySource(songIr, ...)  ← :897

LibvgmTrackPlayer::captureState()                ← :944
  └─ if (replayIr == nullptr || replayIr->writes.empty()) return false;   ← :946-949
```

**路径 B：MIDI 与逐轨跳过**

```
LibvgmSongInstance::prepare()
  └─ buildMidiSequence(playerMemory.data, size, ...)   ← :221
       └─ MidiSequenceBuilder::parse()
            ├─ formats::vgm::VgmSongLoader             ← MidiSequenceBuilder.cpp:140
            └─ 解析失败 → nullptr
        → :227-230 把所有 track.midiCapability 标成 unavailable
        → trackProducedEvents 不填（不跳过任何轨，但也不产生 MIDI）
```

**两条路径还各自调用了一次 `VgmSongLoader`。** VGM 目前是解析两次；接 S98 不能变成解析三次，否则长曲（下面实测 S98 每首 5.5 万～13 万条写入）的加载成本直接翻倍。

### 1.3 S98 测试语料的实测

仓库有一个被 `.gitignore` 忽略、CI 不可见的 `test_file/s98/`（22 个文件），用脚本读出的事实：

| 项目 | 数值 |
|---|---|
| 文件 | 22 个，全部 `S98 v1` |
| 设备 | 全部是默认 OPNA（YM2608），`clock = 7987200` |
| 有效 tick | `tickMult=0`, `tickDiv=0` → libvgm 默认 `10/1000` = **100 Hz（10 ms/ tick）**（`s98player.cpp:251-254`） |
| 长度 | 33.0 ～ 142 s（`totalTicks` 3302 ～ 14166） |
| 循环 | **22/22 都有 loop offset**，且都不是 0（Intro → loop 结构） |
| 写入数 | 每首 55,450 ～ 129,159 条 |
| 主要寄存器 | OPNA FM（port 0 的 `0x27/0x28/0xA0-0xA6` 等）、SSG（port 0 `0x08/0x09/0x0A`）、rhythm（port 0 `0x10`）、**ADPCM-B（port 1 `0x00-0x05/0x09-0x0B` 以及 `0x08` 数据口）** |
| 特别发现 | 每首有 **36,680 条 `port 1 reg 0x08`** 写入（22 首相同，像同一套鼓采样 bank）：这是 OPNA 的 ADPCM-B 数据端口，驱动用它把采样字节写进芯片内 256 KB DeltaT RAM，不是普通寄存器配置 |

这些文件在 CI 里没有，但它们是真实世界的形状：**S98 的用户文件主要就是 OPNA + FM + SSG + rhythm + ADPCM-B 样本流。**

## 2. S98 格式画像（libvgm 视角）

只看与本次实现相关的部分，全部以 `libs/libvgm/player/s98player.cpp` 为准（规则 §12：实现与规格冲突时跟实现）。

### 2.1 头与版本

- 0x00 `"S98"`；0x03 版本字符 `'0'`～`'3'`，libvgm 只接受这四个（`s98player.cpp:183-186`）。
- 0x04 `tickMult`、0x08 `tickDiv`、0x0C compression、0x10 tagOfs、0x14 dataOfs、0x18 loopOfs；0x1C 在 v3 是设备数（`s98player.cpp:193-198`、`:228-239`）。
- v0/v1 没有设备表，固定一台 OPNA、7987200 Hz（`s98player.cpp:203-209`、`:241-249`）。
- v2 的设备表从 0x20 起，每项 16 字节，遇到 devType 0 结束（`s98player.cpp:210-227`）；v3 由 0x1C 的个数决定（`:228-239`）。
- tick 默认值：`tickMult=10`, `tickDiv=1000`（`s98player.cpp:251-254`）。**时间换算：1 tick = tickMult / tickDiv 秒**（`Tick2Second`，`:855-860`），所以 `tickRate = tickDiv / tickMult`（默认 100）。这里 tickRate 是 double，可能是非整数。
- 压缩字段在 libvgm 里没有实现；S98 没有 VGM 的 `0x67` 数据块机制（`SongIr.roms` 对 S98 必为空）。

### 2.2 设备类型与映射

libvgm 的 S98 设备表（`s98player.cpp:29-52`）：

| S98 devType | 名字 | libvgm `DEVID_*` | 本项目 `ChipKind` |
|---|---|---|---|
| 1 | PSGYM (YM2149) | `DEVID_AY8910` | `ay8910` |
| 2 | OPN (YM2203) | `DEVID_YM2203` | `ym2203` |
| 3 | OPN2 (YM2612) | `DEVID_YM2612` | `ym2612` |
| 4 | OPNA (YM2608) | `DEVID_YM2608` | `ym2608` |
| 5 | OPM (YM2151) | `DEVID_YM2151` | `ym2151` |
| 6 | OPLL (YM2413) | `DEVID_YM2413` | `ym2413` |
| 7 | OPL (YM3526) | `DEVID_YM3526` | `ym3526` |
| 8 | OPL2 (YM3812) | `DEVID_YM3812` | `ym3812` |
| 9 | OPL3 (YMF262) | `DEVID_YMF262` | `ymf262` |
| 15 | PSGAY (AY-3-8910) | `DEVID_AY8910` | `ay8910` |
| 16 | DCSG (SN76489) | `DEVID_SN76496` | `sn76489` |

其余 devType（10-14、≥17）在 libvgm 里映射为 `0xFF`，`Start()` 里直接跳过（`s98player.cpp:1041-1063`）；loader 必须采取同样行为，不能为它们建 `ChipSlot`。

注意两处 libvgm 的转换：

- PSGYM 与 PSGAY 都落到 `DEVID_AY8910`，实例号 `GetDeviceInstance` 按 `DEV_ID` 计数（`s98player.cpp:653-669`），所以两个 PSG 类型共用一个实例计数器。loader 的 `ChipSlot.instance` 必须按映射后的 `ChipKind` 计数，才能与 `ChipWriteRouter::deviceFor(type, instance)` 对上。
- OPNA 的 SSG 不是设备表项，而是核心在 `Start()` 时通过 `SetupLinkedDevices` 挂上的子设备（`s98player.cpp:1076-1081`），和 VGM 的 YM2608 / YM2610 SSG 一模一样的机制；`ChipWriteRouter::queueOpn`（`ChipWriteRouter.cpp:114-132`）把 port 0 的 `0x00..0x0F` 拆给 `Ay8910Decoder`，无需新代码。

### 2.3 命令流

每一条命令都在当前 tick 上执行；三种控制字节，其余全是 3 字节寄存器写（`s98player.cpp:1346-1382`）：

| 字节 | 操作 |
|---|---|
| `0xFF` | `+1 tick` |
| `0xFE <varint>` | `+(varint + 2) ticks`（varint 是 7-bit 低位优先、最高位继续，`s98player.cpp:1410-1425`） |
| `0xFD` | 结束 |
| 其他 `cmd` | `deviceIndex = cmd >> 1`，`port = cmd & 1`，随后 2 字节 = reg、data；等价于 VGM 的 `(port << 1) | 0 = reg`、`(port<<1)|1 = data`（`s98player.cpp:1376`、`:1384-1405`） |

DCSG（SN76489）是唯一特例：`s98player.cpp:1394-1400` 中若 `reg == 1` 视为 Game Gear 立体声写（SN76496_W_GGST），否则把 **`data`** 当作 SN76489 的字节寄存器写到 `SN76496_W_REG`。现有 `Sn76489Decoder::write` 只读 `write.reg`（`Sn76489Decoder.cpp:86-120`），而 VGM loader 对 0x50 的表示是 `reg = data = 指令字节`（`VgmCommandReader.cpp:376-382`、`VgmSongLoader.cpp:85`）；S98 loader 必须采用同一表示，并且像 VGM loader 忽略 0x4F 一样忽略 `reg==1` 的 GG 立体声写。

`CalcSongLength`（`s98player.cpp:282-317`）的 `totalTicks` 是把流线性走一遍（不管 loopOfs 跳转）累加出来的；loader 的 `SongIr::totalTicks` 取同一个数。loop offset 不进入 `SongIr`：播放与循环由 libvgm 负责，显示侧沿用现有 VGM 的 `PLREVT_LOOP → rewind + advanceTo(position)` 机制。

### 2.4 设备配置细节（影响解码器时钟）

- AY8910：`S98DEV_PSGYM`（YM2149）不除频；`S98DEV_PSGAY` 会把 `clock /= 2` 后写进 `AY8910_CFG`（`s98player.cpp:946-967`）。`PLR_DEV_INFO.devCfg->clock` 是调整后的值，和 VGM 路径一样由运行时提供。
- SN76489：`segaPSG=1, stereo=1, clkDiv=8`（`s98player.cpp:968-983`）。
- 所以 **loader 不要把文件头的 clock 作为解码依据**；`ChipSlot::clockHz` 按 `VgmSongLoader.h` 的既有约定留 0，由 `VgmReplayer` / `MidiSequenceBuilder` 从 `PLR_DEV_INFO` 读取（`VgmReplayer.cpp:129-131`、`MidiSequenceBuilder.cpp:438-453`）。

### 2.5 S98 的"采样"到底在哪里

| 资源 | S98 是否存在 | 说明 |
|---|---|---|
| FM 音色（patch 寄存器） | 是 | 与 VGM 一样从寄存器写推断；`capturePatch` + `FmVoiceDriver` 已覆盖 YM2203/2608/2612/2151/2413/3526/3812/YMF262 |
| PSG 方波/噪声 | 是 | AY / SN 的 `ChannelKind` 与形状绘制 |
| ROM / 波表数据块 | **否** | S98 格式没有 `0x67` 这类块，`SongIr.roms` 为空 |
| OPNA 内建 rhythm ROM | 硬件内置 | libvgm 的 `YM2608_ADPCM_ROM`；`VgmReplayer::adoptNewBuffers` 已通过 `attachRhythmRom` 挂给 `OpnDecoder`（`VgmReplayer.cpp:49-62`、`:274`），S98 会自动获得 rhythm 6 行的波形显示 |
| OPNA ADPCM-B 样本 | **是，通过寄存器流** | `port 1 reg 0x08` 逐字节写入核心的 256 KB DeltaT RAM；libvgm `S98Player::Reset` 为 OPNA 分配 `0x40000` 并清零（`s98player.cpp:1171-1184`），核心在 `YM_DELTAT_ADPCM_Write` 的 `0x60` 模式下写入（`ymdeltat.c:318-369`）。**本项目的 `OpnDecoder::writeAdpcmB` 没有处理 `0x08`，也没有这块内存**（`OpnDecoder.cpp:668-711`） |
| YM2612 DAC 流 | 是寄存器写（0x2A），无 bank/0xE0 | `applyDacHit` 需要 `dac::Table` 的 run，S98 没有 0xE0/0x8n，因此只会有 decoder 的最近窗口，没有按样本名的 MIDI 编号/批量导出 |

`collectOpnAdpcmSamples` 只认 `0x82` 块（`OpnAdpcmSamples.cpp:36-46`），S98 上直接返回空；rhythm 的波形仍由解码器路径显示，但"批量采样导出"列表是空的。ADPCM-B 更是连显示都没有——这是 §8 的决策 1。

## 3. 架构缺陷清单（S98 暴露出来的）

| # | 缺陷 | 证据 | 影响 |
|---|---|---|---|
| A1 | 显示路径硬编码 `VgmSongLoader` | `LibvgmSongInstance.cpp:273-282` | S98 无 `songIr`，面板/MIDI 全空 |
| A2 | MIDI builder 自己重新解析 VGM | `MidiSequenceBuilder.cpp:134-157` | 双倍解析；MIDI 与显示是两份来源（违反 §13）；S98 无入口 |
| A3 | `NoteExtractor` 轮询步长是固定 64 **tick**，注释按 44.1 kHz 算 | `NoteExtractor.cpp:9-12`、`:99` | 在 S98 的 100 Hz 下变成 0.64 s 一采，短音符合并/漏音，MIDI 时间错乱 |
| A4 | OPN / OPL 的门长是固定 tick 常量（按 44.1 kHz 写死） | `OpnDecoder.cpp:147-149`（3528/2205）、`OplDecoder.cpp:21-22`（4410/5292） | 100 Hz 下 80 ms 门变成 35 s：ADPCM-A/DAC/rhythm 行常亮，MIDI 音符不结束 |
| A5 | `VgmCommandReader` 放在 `backends/libvgm/`，却被 `formats/vgm/` include | `VgmSongLoader.cpp:5` | 格式层反向依赖后端目录；S98 要新增一个同类文件时更需要一个干净边界 |
| A6 | 格式选择不在一个地方 | 播放按内容（libvgm 自己选引擎），分析只按 VGM；`LibvgmBackend` 按扩展名 | 将来 DRO/GYM 同样空白；loader 与播放器可能选成不同格式 |
| A7 | 能力声明无条件 `canEmitMidi = true` | `LibvgmSongInstance.cpp:851` | 现有 DRO/GYM 实际无 MIDI，承诺与事实不符 |
| A8 | OPNA 数据端口上传的采样内存无人重建 | libvgm `ymdeltat.c:333-369` vs `OpnDecoder.cpp:668-711` | S98 真语料中 ADPCM-B 行只有控制状态，无波形/无法导出 |
| A9 | S98 的 loop 是非零 intro→loop；显示侧 `rewind + advanceTo` 对 S98 未验证 | `s98player.cpp:1299-1344`、`LibvgmTrackPlayer.cpp:542-548` | 可能表现为第二遍状态错位；需要一条真实循环断言 |

## 4. 目标架构

### 4.1 分层（把格式解析和引擎适配分干净）

```
plugin/Source/
├── formats/                        纯格式层：字节流 → SongIr；不认识 libvgm、不认识 MIDI
│   ├── vgm/
│   │   ├── VgmCommandReader.{h,cpp}     （从 backends/libvgm 移入）
│   │   └── VgmSongLoader.{h,cpp}
│   ├── s98/
│   │   ├── S98CommandReader.{h,cpp}     新增：头、tick、设备表、命令流 → S98Command
│   │   └── S98SongLoader.{h,cpp}        新增：ISongLoader 实现，S98 → SongIr
│   └── (将来 dro/、gym/、spc/、gsf/ …)
├── midi/                           格式中立：SongIr、NoteStream、ChipPlans（不变）
├── chips/                          寄存器 → ChannelState（只做两处时序修正）
└── backends/
    ├── libvgm/
    │   ├── LibvgmSongInstance.cpp  prepare() 里只解析一次 SongIr，再分发给 MIDI/显示/采样
    │   ├── SongIrLoader.{h,cpp}    新增：libvgm 播放器类型 → loader 表
    │   ├── MidiSequenceBuilder.*   改为接受 const midi::SongIr&
    │   ├── VgmReplayer.*           → 建议改名 SongReplayer.*（纯改名，逻辑已格式中立）
    │   └── … 采样收集器（读 SongIr，不变）
    └── (将来 snes/、gba/ …)
```

**边界规则**

1. `formats/` 只产出 `midi::SongIr`：`chips`、`writes`、`totalTicks`、`tickRate`；不出现 `PLR_DEV_INFO`、`DEVID_*`、`MidiSequence`、`ChannelState`。S98 的 `S98SongLoader` 因此可进 `vgm_chip_test`（不链接 libvgm）。
2. `formats/` 里不知道 libvgm 播放器内部如何选引擎。**格式选择由 libvgm 播放器本身决定**：probe 加载成功后读 `probe->player().GetPlayer()->GetPlayerType()`（`FCC_VGM` / `FCC_S98`），在 `backends/libvgm/SongIrLoader.cpp` 的表里找到对应 loader；这样播放与分析的格式判断只有一处，不依赖扩展名（文件丢失文件名也能工作），也不靠第二份 magic 嗅探。
3. 新增 libvgm 支持格式（DRO/GYM）只需加一个 loader + 表里一行；核心、UI、模型层都不改。
4. 新增独立后端（SPC/GSF，未来的 `backends/snes`、`backends/gba`）只实现 `ISongBackend` 和自己的 `SongIrLoader` / loader；`midi/`、`chips/`、`playback/` 仍只认识 `SongIr` 和自己的端口类型。S-DSP / GBA APU 这类新芯片加在 `chips/`，测试加在 `Tests/chips/` 的新族文件；`ChipPlans` 的 `static_assert` 会强制补通道计划（现有机制）。

### 4.2 `S98SongLoader` 设计

`formats/s98/S98CommandReader` 负责"字节 → 命令"，`S98SongLoader` 负责"命令 + 设备表 → SongIr"。拆成两个文件是为了让测试能够逐条命令断言（tick/设备/端口/寄存器），和 VGM 侧 `VgmCommandReader` / `VgmSongLoader` 对称。

```cpp
// formats/s98/S98CommandReader.h
struct S98Command
{
    enum class Kind { registerWrite, wait, end };
    Kind kind = Kind::end;
    uint8_t deviceIndex = 0;      // 头里的设备序号（也是 S98 命令的 device 字段）
    uint8_t port = 0;             // 命令字节最低位
    uint8_t reg = 0;              // 写命令的地址字节（DCSG 时可能是 GG 立体声标志）
    uint8_t data = 0;             // 写命令的数据字节
    uint32_t tick = 0;            // 这条命令生效的绝对 tick
    uint32_t streamOrder = 0;     // 同 SongIr 的写入顺序（含等待命令的占位含义见下）
};

struct S98DeviceHeader
{
    uint32_t devType = 0;
    uint32_t clock = 0;
    uint32_t pan = 0;             // 解析但暂不使用（libvgm 启动时也不使用）
};

class S98CommandReader
{
public:
    S98CommandReader (const void* data, std::size_t size);
    bool isValid (void) const;
    uint8_t version (void) const;           // 0..3
    uint32_t tickMult (void) const;          // 已套默认值
    uint32_t tickDiv (void) const;           // 已套默认值
    const std::vector<S98DeviceHeader>& devices (void) const;
    bool next (S98Command& command);        // 越界/损坏时停止并置 invalid
};
```

- 读取时做边界检查（libvgm 对 v2 设备表、`0xFE` varint 没有长度保护；loader 不能越界读）。`0xFE` 的 varint 移位超过 28 位、或读穿文件即判损坏停止。
- `S98SongLoader::load` 先 `S98CommandReader` 校验 `"S98"` + 版本 `'0'..'3'`；`tickRate = (double) tickDiv / (double) tickMult`（默认 `1000/10 = 100`）。**不要**把 tick 预先缩放成 44100（见决策 3）。
- `Slot` 表：对每个 S98 设备头，若 `s98DeviceKind(devType)` 为已知 `ChipKind`，按该 kind 计数器给 `instance = count++`，建立 `ChipSlot`；设备序号 → `ir.chips` 下标的映射数组用于命中写入。未知设备类型的写入直接忽略（与 libvgm 启动跳过一致）。
- 写映射：
  - 普通设备：`RegisterWrite { deviceId = slotIndex, port = cmd.port, reg = cmd.reg, value = cmd.data, sampleTime = cmd.tick, streamOrder }`。
  - DCSG：`cmd.reg == 1` 忽略（GG 立体声，和 VGM loader 忽略 0x4F 一样）；否则 `RegisterWrite { deviceId = slotIndex, port = 0, reg = cmd.data, value = cmd.data, ... }` 以匹配 `Sn76489Decoder` 与 VGM loader 的既有约定。
  - `streamOrder`：沿用 `VgmSongLoader` 的约定，每命令递增（loader 自己维护计数器；同 tick 的 RAM 上传与 key-on 需要靠它保持顺序）。S98 目前没有 RAM copy 命令，但同一 tick 内的多条写仍要保序（`VgmReplayer` 的 `advanceTo` 按 vector 顺序喂）。
- `ir.totalTicks` = 线性走到 `0xFD`/EOF 累加的 tick 总数，与 libvgm `CalcSongLength` 一致；`ir.loop` 不填（`SongIr` 没有字段，播放侧负责循环）。
- S98 的 tag 不经过 loader：`describeSong` 已经通过 libvgm `GetTags()` 拿到并进 `SongInfo.tags`。S98 v1/v2 只给标题、v3 是 `[S98]` PSF 风格 key/value；这不是本次要做的功能，只需回归测试确认不被破坏。

### 4.3 只解析一次：`LibvgmSongInstance::prepare` 的新顺序

现状（`LibvgmSongInstance.cpp:200-457`）里 MIDI 在 `songIr` 之前构建，然后采样收集在 `songIr` 之后。目标顺序：

```
1. probe = LibvgmTrackPlayer; prepare(); load(playerMemory); setTimeline(); start()
2. enumerate() → info/tracks/deviceInfo（不变）
3. songIr = loadSongIrFromProbe(*probe, playerMemory, error)     ← 唯一一次解析
     ├─ 读 player->GetPlayer()->GetPlayerType()
     ├─ 表: FCC_VGM → formats::vgm::VgmSongLoader
     │       FCC_S98 → formats::s98::S98SongLoader
     └─ 失败 → 日志记录，songIr 保持 null（DRO/GYM 目前走这条）
4. if (songIr != nullptr)
       midiSequence = buildMidiSequence(*songIr, deviceInfo, tracks, transposeBySampleRoot)
   else
       midiSequence = nullptr; 所有 track.midiCapability = unavailable
5. trackProducedEvents ← midiSequence->events（不变，仅在有 MIDI 时）
6. 采样收集 + dacTable（不变；都读 songIr）
7. probe->setReplaySource(songIr, ...)
8. channelKindFor、refreshTimelineFacts（不变）
```

要点：

- `MidiSequenceBuilder.h` 新签名：

```cpp
std::unique_ptr<playback::MidiSequence> buildMidiSequence (
    const midi::SongIr& ir,
    const std::vector<PLR_DEV_INFO>& devices,
    const std::vector<playback::TrackInfo>& tracks,
    bool transposeBySampleRoot);
```

  `Builder::parse` 里的加载/`size < 0x40` 检查删除；`dispatch`、`inferNotes`、`encode` 保持原样。`Builder` 内的 `tickRate = ir.tickRate` 已在 `MidiSequenceBuilder.cpp:147`。
- **VGM 行为不变**：把这次拆分做成两个提交：
  1. `refactor(midi): build the MIDI sequence from SongIr`（只改签名和调用方、删重复解析；用现有 VGM 测试证明输出一致）；
  2. `feat(s98): ...` 加 loader 和表项。
  这符合规则 §9（重构不夹带行为变更）。
- 解析失败时 `canEmitMidi` 当时仍按旧值返回 `true`（`LibvgmSongInstance.cpp:851`），这是 A7 的既有问题；已在决策 6 中改为 `midiSequence != nullptr`（无解析结果就不承诺 MIDI）。
- `probe` 的 `setReplaySource` 在 `prepare` 末尾已经有了（`:442`）；新顺序不改变它。

### 4.4 时序基底修正（必须项）

`SongIr` 的契约（`SongIr.h:125-140`）已经写明：loader 声明 `tickRate`，assembly 层只做一次秒换算，decoder 拿到 `ChipConfig::timeBaseHz`，不假设 44.1 kHz。S98 的 100 Hz tick 把这个契约里漏掉的两处假设暴露出来：

1. **`NoteExtractor`**
   - 现状：`kPollStep = 64`（`NoteExtractor.cpp:12`），`extractPerformance` / `extractNotes` 不接受时间基底（`NoteExtractor.h:27-35`）。
   - 修正：把 `tickRate`（或 `timeBaseHz`）传进来，轮询步长按**目标时间间隔**算：
     ```cpp
     // 目标仍是 ~1.45 ms；用 64/44100 作为基准，让 44100 Hz 下结果仍是 64，
     // VGM/S98/NSF 现有的 VGM 输出完全不变。
     const uint32_t pollStep = std::max<uint32_t> (1, (uint32_t) std::lround (timeBaseHz * 64.0 / 44100.0));
     ```
     100 Hz → `round(0.145)` 被 `max(1)` 拉成 1 tick（10 ms，即 S98 本身的分辨率）；1.79 MHz → 约 2598 tick（也是 1.45 ms，比现在的 64 tick 更省）。
   - 调用点：`MidiSequenceBuilder` 五处（`:372`、`:472`、`:545`、`:678`、`:785`）传 `tickRate`；`plugin/Tests/chips/*Test.cpp` 直接调用处传对应 decoder 的 reset 时基（默认保持 44100 → 结果不变）。
2. **`OpnDecoder` 与 `OplDecoder` 的固定 tick 门长**
   - `OpnDecoder.cpp:147-149`：`kAdpcmAGate = 3528`（注释写 80 ms @44.1k）、`kDacGate = 2205`、`kDacInterval = 2205`；使用处 `:746`、`:784`、`:789`。
   - `OplDecoder.cpp:21-22`：`kRhythmGate = 4410`、`kAdpcmGate = 5292`；使用处 `:364`、`:478`、`:514`。
   - 两个 decoder 已经把 `ChipConfig::timeBaseHz` 存成 `streamRate`（`OpnDecoder.cpp:844`、`OplDecoder.cpp:392`）。把常量改成"秒"，在 `reset` 后用 `streamRate` 换算成 tick：`std::lround (0.080 * streamRate)` 等；44.1 kHz 下逐位相同（3528、2205、4410、5292），100 Hz 下变成 8/5/10/12 tick，语义正确。
   - 全仓库搜过 `44100`/`3528`/`2205` 等：S98 设备集合（OPN/OPL/AY/SN/OPM）里只有这两处硬编码 tick 门长；AY/SN/OPM 的 `advance` 不依赖时基（`Ay8910Decoder.cpp:83-87`、`Sn76489Decoder.cpp:120`、`OpmDecoder.cpp:174-177`），`OplDecoder.cpp:906/946` 的 `now` 只比较上面两个常量。其他使用固定 tick 常量的 decoder（如 K054539）不属于 S98，先不顺手改，避免扩大行为面（可在 M2 的测试规范里记一条：新 decode 不得用固定 tick 常量）。
   - 需要补测试：用 `ChipConfig{ clock, 100.0 }` 跑一个 OPN rhythm/DAC key-on 与 OPL rhythm key-on，断言 gate 在约 80/50/100 ms 对应的 tick 后关闭；同一断言在 44100 下沿用旧数值（防回归）。

### 4.5 显示侧：格式中立的 replayer

`VgmReplayer` 的输入只有 `SongIr + PLR_DEV_INFO + RomCache`，构造器与 `advanceTo` 里没有任何 VGM 字节（`VgmReplayer.cpp:68-93`、`:314-393`）；`tickRate()` 读 `song->tickRate`（`:95-98`）。`LibvgmTrackPlayer::captureState`（`LibvgmTrackPlayer.cpp:944-1388`）用 `seconds * replayer->tickRate()` 得到 tick 位置（`:969-972`），只要 `songIr` 存在就会工作。

- 建议把 `VgmReplayer.{h,cpp}` 改名为 `SongReplayer.{h,cpp}`（纯重命名 + 注释更新，单独提交）；不改逻辑。`VgmReplayer.h` 目前有 BOM，改名时注意保留/统一编码（按文件规则不要整份重写）。
- S98 不需要新 decoder：`ChipWriteRouter::route` 对 `ChipKind::ym2608 / ym2612 / ym2203 / ym2151 / ym2413 / ym3812 / ym3526 / ymf262 / ay8910 / sn76489` 的分支全部已存在（`ChipWriteRouter.cpp:161-338`）；`VgmReplayer::adoptNewBuffers` 对 OPN variant、OPL variant、OPNA rhythm ROM 的处理也已存在（`VgmReplayer.cpp:144-198`、`:49-62`、`:274`）。
- 唯一需要确认的是 `channelKindFor` 里 `isSsg` 的判定（`LibvgmTrackPlayer.cpp:862`）：`sourceType == DEVID_AY8910` 对 S98 的 OPNA 子设备同样成立，因为 `describeSong` 写 `sourceDeviceType = child.type`（`LibvgmSongInstance.cpp:823-824`）。
- S98 的曲目循环（22/22 非零 loop）要加一个集成断言：播放跨过 loop 点后 `captureState` 仍有效、且状态对应循环起点而不是停在曲尾。现有 VGM 的 `loop.vgm` 测试覆盖的是 VGM 路径；S98 的 `PLREVT_LOOP` 由 `S98Player::HandleEOF` 发出（`s98player.cpp:1299-1336`），路径相同但需要证据。

### 4.6 采样/波形能力（按格式事实限定）

接入后，S98 自动获得：

| 功能 | S98 上的状态 | 依赖 |
|---|---|---|
| 音轨列表、分组、通道名、类型图标、逐轨隔离/静音 | 可用 | `describeSong` + `ChannelKinds`（已通用） |
| 键盘页 FM 波形（YM2203/2608/2612/2151/2413/3526/3812/YMF262） | 可用 | `capturePatch` → `FmVoiceDriver`；已覆盖这些模型（`FmVoiceDriver.cpp:36-42`） |
| PSG 方波/噪声行（AY/SN） | 可用 | `ChannelKind` 形状；与 VGM AY/SN 相同 |
| OPNA rhythm 6 行波形 | 可用 | `OpnDecoder` 读内置 ROM；`VgmReplayer::attachRhythmRom` 对 S98 生效 |
| OPNA ADPCM-B 行 | **部分：状态/音高/gate/MIDI，无波形/无法导出** | 缺数据端口上传内存（§3 A8，决策 1） |
| MIDI 序列（所有 S98 芯片） | 可用 | `SongIr` + 现有 decoders / ChipPlans；需 `NoteExtractor`/OPN 时序修正（§4.4） |
| 采样批量导出 | 对 S98 基本为空（OPNA rhythm 需确认导出路径；FM/PSG 本就不是采样） | S98 无 ROM 块；M4 处理 ADPCM-B |
| 采样拖拽导出 | FM 音色可用（`renderNoteAt`）；采样行取决于对应行的 `wave/rate` | 同上 |
| 歌曲信息/tag | 已可用（libvgm `GetTags`），v1 仅 TITLE，v3 PSF 标签 | 无需 loader |

**不要承诺不存在的功能**：S98 没有外部采样块，不能指望 FM/PSG 行产生"采样文件"；这与 VGM 上 FM/PSG 的行为一致（VGM 只在有 ROM 块的采样芯片上才有采样导出）。

## 5. 长期迭代视角（SPC / GSF 等）

这次改动的价值不止 S98：

- **格式与引擎解耦已经存在**：`SongBackend.h:17-23` 的端口约定、`BackendRegistry`、`ISongInstance` / `ITrackPlayer` 都不依赖 libvgm；`Backends/BuiltInBackends.cpp` 留了可选后端注册位。SPC/GSF 将各自是 `backends/<x>` + 自己的 loader，不碰 `formats/libvgm`。
- **芯片与格式解耦已经存在**：`IChipDecoder`（`IChipDecoder.h`）只吃 `RegisterWrite`（`ChipTypes.h:76-113`），`SongIr` 不含 MIDI 概念（`SongIr.h:125-174`）。S-DSP / GBA APU 只需在 `chips/` 新增 decoder、`ChipKind` 加一项、`ChipPlans.cpp` 补行（有编译期约束）和测试族文件；`MidiSequenceBuilder` 的 `flushDecoded` 模板可以直接复用，或者新后端直接产生 `NoteStream`（`midi/NoteStream.h`，即 `midi-output-design.md` §18 已验证的两种生产者形态）。
- **这次要补的是"每个引擎只解析一次、格式解析器平级"这个结构**：S98 是第一个与 VGM 共享 libvgm 引擎的第二种格式；把 loader 表做好后，DRO/GYM 是各加一个 loader + 一行；SPC/GSF 是各加一个后端目录并复用同一套 `SongIr` / decoder / MIDI 管线。反过来，如果现在把 S98 特判塞进 `LibvgmSongInstance` / `MidiSequenceBuilder`，第二个格式到来时会复制一遍，违反规则 §4/§13。

## 6. 文件与改动清单

| 文件 | 动作 | 内容 |
|---|---|---|
| `plugin/Source/formats/s98/S98CommandReader.{h,cpp}` | 新增 | 头解析（v0-v3、设备表、tick、loopOfs）、命令流（0xFF/0xFE/0xFD/写）、边界检查 |
| `plugin/Source/formats/s98/S98SongLoader.{h,cpp}` | 新增 | `ISongLoader`；设备类型→`ChipKind` 表（11 行）、实例计数、DCSG/普通写映射、`tickRate`、`totalTicks` |
| `plugin/Source/formats/vgm/VgmCommandReader.{h,cpp}` | 移动 | 从 `backends/libvgm/` 移入，更新 `VgmSongLoader.cpp`、`NesDpcmBank.cpp`、`PlaybackEngineTest.cpp`、`RenderProbe.cpp` 的 include |
| `plugin/Source/backends/libvgm/SongIrLoader.{h,cpp}` | 新增 | `playerType (FCC_*) → loader` 表；`loadSongIrFromProbe()`；未知 FCC 返回 null + 原因 |
| `plugin/Source/backends/libvgm/LibvgmSongInstance.cpp` | 修改 | `prepare()` 重排：一次解析 `songIr` → `buildMidiSequence(*songIr)` → 采样收集；失败时保留现有 unavailable 行为 |
| `plugin/Source/backends/libvgm/MidiSequenceBuilder.{h,cpp}` | 修改 | 接受 `const SongIr&`；删掉内部 VGM 解析、`VgmCommandReader`/`VgmSongLoader` include |
| `plugin/Source/chips/NoteExtractor.{h,cpp}` | 修改 | 增加时基参数，`pollStep` 由时基换算（44100 下仍为 64）；更新调用点与测试 |
| `plugin/Source/chips/OpnDecoder.cpp` | 修改 | 门长常量改为秒→按 `streamRate` 换算；可选：ADPCM-B 数据端口内存（决策 1） |
| `plugin/Source/chips/OplDecoder.cpp` | 修改 | rhythm/DeltaT 门长常量同理 |
| `plugin/Source/backends/libvgm/VgmReplayer.{h,cpp}` | 改名（建议） | `SongReplayer.{h,cpp}`，逻辑不变；更新 `LibvgmTrackPlayer` 引用 |
| `plugin/Tests/chips/CrossTest.cpp` 或新 `S98Test.cpp` | 新增测试 | S98 loader：v1/v2/v3、设备表、DCSG 特例、tick/varint、未知设备忽略、损坏输入边界；S98 写序列喂给现有 decoders 的 MIDI 断言 |
| `plugin/Tests/chips/OpnTest.cpp` / `OplTest.cpp` | 补测试 | 100 Hz 时基下 gate 长度 |
| `plugin/Tests/PlaybackEngineTest.cpp` | 补集成测试 | 加载 S98 资产：`SongInfo.formatName=="S98"`、16 轨 OPNA、MIDI 事件非零、`captureState` 行数/名称/波形、循环后状态 |
| `plugin/Tests/assets/make_s98_*.ps1` + `.s98` | 新增 | 生成最小 S98 资产（v1 OPNA+loop、v2 多设备、OPNA ADPCM-B 数据流、YM2612/OPM/OPL3/AY/SN 等）供 CI；不要依赖被 ignore 的 `test_file/s98` |
| 活文档 | 更新 | `docs/desgin/midi-output-design.md` 的"第一版不做 S98/DRO/GYM"和 §5.1 的 tap 讨论需改为已实现路径；`docs/desgin/playback-backend-design.md` 的 `formats` 目录可补 S98；`docs/desgin/2026-12-08-ymf271...` 无关 |

## 7. 里程碑（调研队列；基线：`master` `b45bc82`，`ctest` 55/55、`vgm_chip_test` 1051 条 OK）

| 阶段 | 内容 | 可数验收 | 状态 |
|---|---|---|---|
| M1 | 纯重构：`MidiSequenceBuilder` 接受 `SongIr`、`VgmCommandReader` 移入 `formats/vgm`、`VgmReplayer` 改名（可拆提交）；VGM 全量回归 | 现有芯片断言 + ctest 不变，VGM MIDI/显示输出不变 | **完成**（`a15fbeb`） |
| M2 | 时序修正：`NoteExtractor` 时基参数、OPN/OPL 门长换算；补 100 Hz 单测 | 新增时序断言；44100 下旧断言全过；100 Hz 下 gate 在正确 tick 关闭 | **完成**（`d98ebfb`） |
| M3 | S98 loader + `SongIrLoader` 表 + `LibvgmSongInstance` 接通 | loader 单测覆盖 v0-v3、11 种设备、DCSG、等待/varint、边界；`vgm_chip_test` 新用例全过；S98 资产有 MIDI/`captureState`；ctest 全绿 | **完成**（`3e9afb4` + `d98ebfb`；`canEmitMidi` 改为实际序列是否存在） |
| M4 | OPNA ADPCM-B 数据端口内存重建（决策 1 通过后）：显示波形/音高/导出；并确认 rhythm 的批量采样导出路径 | S98 OPNA 上传流中 ADPCM-B 行 `wave != null`、`sampleRate > 0`，导出生成可播放 WAV；VGM OPNA 回归不变 | **完成（导出范围受限）**（`b9efeed`：`OpnDeltaTMemory.h` 共享模型；上传字节进入面板波形与批量导出列表；rhythm ROM 与 DeltaT RAM 分离。rhythm/ADPCM-A 的批量导出仍只走 ROM 块路径，S98 的 rhythm 只有面板波形可用） |
| M5 | 真实语料冒烟（`test_file/s98` 22 首）与资产 CI；可选 DRO/GYM loader 占位说明 | 生成的 `s98_opna.s98` 进 CI；真实语料可出 MIDI、16 轨、无崩溃 | **部分完成**（`0505902`：`engine.s98` 进 ctest，56/56；`test_file/s98/music01.s98` 手工跑通完整 `vgm_mixer_test`，其余 21 首未逐首跑；DRO/GYM 留空，设计表已留位） |

### 实际落地与调研提案的差异（2026-12-27）

- 决策 1 采纳：OPNA ADPCM-B 数据端口上传重建为 M4 独立提交，并额外修了 `OpnDecoder` 的地址移位必须跟随 `control2`（x1 DRAM 为 shift 2，不再是固定 5）。现有 `testOpnAdpcmBAddressShift` 因此显式写 `0x01=0x01` 选择 ROM 模式；OPNA 上没有写 `0x01` 的文件现在跟核心一样按 shift 2 读。
- 决策 3 采纳：S98 保留原生 tickRate；`NoteExtractor` 的轮询间隔按时间而不是固定 64 tick，OPN/OPL 门长按秒换算。
- 决策 6 采纳：`LibvgmSongInstance::getCapabilities().canEmitMidi` 现在是 `midiSequence != nullptr`，DRO/GYM 不再虚假声明。
- 决策 4/5 采纳：`VgmCommandReader` 已移到 `formats/vgm/`，`VgmReplayer` 已改名 `SongReplayer`。
- 集成测试里的一条既有 seek 断言容差从 2 ms 调到 12 ms：S98 v1 的 10 ms tick 网格使 46.035 s 只能落到 46.030 s，原容差小于一 tick；卡死/未移动仍会以数秒差距失败。
- 已知仍空白：DRO/GYM 的可视化（`SongIrLoader` 无表项，返回 null）；S98 的 rhythm/ADPCM-A 批量采样导出未单独实现（面板波形来自 `attachRhythmRom`，已自动可用）；OPNA 的 ADPCM-B 批量导出按本文件实现。

## 8. 当时需要讨论和决策的问题（均已拍板）

> 每条开头的【】为结论；实施证据见上表与“实际落地”段。原建议文字保留作背景。

1. **ADPCM-B 数据端口的上传内存要不要纳入本轮？（最关键）** 【已采纳：做了 M4】
   真实 `test_file/s98` 22 首全部是 OPNA，且每首都有 36,680 条 `port 1 reg 0x08` 数据写入。不实现的话，MIDI/音轨/FM/SSG/rhythm 都能显示，但 ADPCM-B 采样行**没有波形、不能导出、音高 root 测不出**。实现方式建议：
   - 在 `chips/` 增加一个纯模型（例如 `OpnAdpcmBImage`）照 `ymdeltat.c:333-369` 的 `0x60` 写内存语义维护 256 KB 数据与 `now_addr`，由 `OpnDecoder` 在 `write()` 里喂、`channelState` 读；离线采样收集器复用同一模型（一个来源，避免显示和导出两份实现）。
   - 代价：需要新增约 150-250 行 + 测试；涉及 `OpnDecoder` 的 ADPCM-B 状态机（现在只跟踪寄存器，无内存）。
   - 备选：先只做 M3（MIDI/状态可见），把 M4 明确记为"已知缺口"，等以后有需求再做。**我的建议：做（至少显示层），但它是一个独立里程碑，不和 M3 混在一个提交里。**
2. **格式选择的位置**：【已采纳：`SongIrLoader` 表按 libvgm `GetPlayerType()` 分派】建议由 `LibvgmSongInstance` 读 probe 的 `GetPlayer()->GetPlayerType()`，在 `backends/libvgm/SongIrLoader` 表里分派（播放器和分析器天然一致）。备选是由 `formats` 提供一个基于 magic 的全局 loader 列表（但会与 libvgm 自身的引擎选择形成第二份判断，违反规则 §13）。
3. **时基方案**：【已采纳：保留原生 tickRate】建议保留 S98 原生 `tickRate = tickDiv/tickMult`（通常 100），修 `NoteExtractor` 和 OPN/OPL 的硬编码 tick 常量。备选是在 `S98SongLoader` 里把 tick 乘成 44100 的"规范单位"——它会让现有假设暂时蒙混过关，却把契约违规留在代码里，下一个 CPU 周期率格式（SPC/GSF）还会再撞一次。**推荐前者。**
4. **`VgmCommandReader` 是否移动到 `formats/vgm/`**：【已采纳：已移入】建议移动（纯搬移 + include 更新，单独提交）。若不想动 `backends/libvgm/` 的现有测试 include，也可先只让 `formats/s98` 保持干净、VGM 留原地，但长期边界不整齐。
5. **`VgmReplayer` 是否改名为 `SongReplayer`**：【已采纳：已改名】建议改名（它本来就只消费 `SongIr`）；纯重命名、不改逻辑。若希望减少本轮 diff，可暂不改名。
6. **`canEmitMidi` 与 DRO/GYM 的既有承诺**：【已采纳：改为 `midiSequence != nullptr`】当前 `getCapabilities` 恒为 true（`LibvgmSongInstance.cpp:851`），但 DRO/GYM 实际 `buildMidiSequence` 为 null。建议改为 "解析成功且有事件时为 true"（或至少让 DRO/GYM 不被承诺），以符合"能力对象表达差异"；请确认是否接受改这个行为（会改变 DRO/GYM 的 UI 能力显示，不影响 S98 正确性）。
7. **测试资产**：【已采纳：`make_s98_song.ps1` + `s98_opna.s98`，CMake `engine.s98`】CI 不能依赖 `test_file/`（`.gitignore`）。建议按现有 `plugin/Tests/assets/make_*.ps1` 风格新增最小 S98 生成脚本（S98 v1/v2/v3 + OPNA 含 ADPCM-B 上传 + 其他设备类型各一条），放入仓库由 CMake 注册为 `vgm_mixer_test` 的额外资产用例。是否接受新增这些脚本/二进制资产？
8. **范围边界**：【已确认：DRO/GYM 不做，架构留位；SPC/GSF 另做】DRO/GYM 本轮不做（表结构留位）；SPC/GSF 不在本轮实现，只确认新架构不阻碍它们。是否确认？

## 9. 风险与验证

- **语法/版本**：libvgm 只接受 `'0'..'3'`；`S98SongLoader` 必须与 `S98Player::LoadFile` 的默认设备/tick 规则逐条一致（默认 OPNA 7987200、tick 10/1000、v2 设备表终止于 0、v3 设备数读 0x1C）。用"同一 S98 文件同时过 libvgm 播放器与 loader"的集成测试防漂移。
- **时基**：所有 S98 用例必须至少包含 `tickRate=100` 与一个 `1000/10` 默认之外的显式 tick 组合（如 `tickMult=1, tickDiv=60`），防再次只在 44.1 kHz 下验证。
- **MIDI/显示同源**：一次解析 `SongIr` 同时喂 `MidiSequenceBuilder` 与 `VgmReplayer`，并用 `trackProducedEvents` 与 `captureState` 相互印证（某个轨有 MIDI 事件但 `captureState` 无行 → 失败）。
- **循环**：S98 语料 22/22 有非零 loop；集成测试必须跨过一次 loop，断言第二遍的 `captureState` 与 MIDI 仍正确（`PlayerA` 的 `GetCurTime` 在循环时减去 loop 段，显示侧 `rewind + advanceTo` 要与之对齐）。
- **性能**：S98 最长 129k 写入；只解析一次后，`SongIr` 约 1.5 MB（`RegisterWrite` 12 字节估算），与 VGM 相同量级；不要新增按帧解析。
- **回归基线**：M1 前先记录当前 `vgm_chip_test`（1051 条 OK、0 FAIL）、`ctest`（55/55）与 `vgm_mixer_test` 的 VGM 输出；每个里程碑后重跑并在提交说明写证据（规则 §9）。

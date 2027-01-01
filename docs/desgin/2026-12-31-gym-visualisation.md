# GYM 可视化、MIDI 与采样导出：架构设计与里程碑

> 日期：2026-12-31
> 分支：`feature/gym-visualisation`（基于 `master` `978d2a5`）
> 关联调研：`docs/research/2026-12-31-gym-visualisation.md`（格式事实、libvgm 行号、语料实测与决策清单）
> 状态：**已交付**（2026-12-31；M0–M4 完成，提交 `8415d6a`、`a509f46`、`c0a0d5a`、`8780d41`；交付后修复 `968895a`、`8b3477f`；本地最终基线 `vgm_chip_test` 1472 OK / 0 FAIL、`ctest` 60/60、`uv run --project tools pytest` 49 passed；落地与验证见 §11）
> 基线（`master` `978d2a5` 实测）：`vgm_chip_test` 1336 OK / 0 FAIL；`ctest` 58 项；`uv run --project tools pytest` 48 passed；真实语料 `test_file/gym` 6 首
> 目标呈现：**尽量与 Sega Genesis 的 VGM/VGZ 一致**——同样的 YM2612 `FM 1..6` + `DAC` 与 SEGA PSG `1..3` + `Noise` 轨道、键盘页音色/波形、混音条、MIDI 音符、波形与采样导出；差异只来自格式本身没有的信息（无样本目录、无波表内存、无 `0xE0` 寻址表）

## 1. 目标与非目标

**目标**

1. `.gym`（GYM / GYMX，YM2612 + SN76489）接入与 VGM/VGZ、S98、DRO 同一套 `SongIr` 管线，获得与 Genesis VGM/VGZ 同等的：
   - 可视化：11 条轨道（`FM 1..6`、`DAC`、`SEGA PSG 1..3`、`Noise`）；FM 行的按键、音高、电平、FM patch 字段与整音波形；PSG 行的方波/噪声形状；DAC 行的运行波形、速率与音名；
   - MIDI：`MidiSequenceBuilder` 产出的音符/弯音序列、逐轨能力（`ym2612 {6 melodic, 1 oneShot}`、`sn76489 {3 melodic, 1 oneShot}`）与录出，`canEmitMidi = true`；
   - 波表/采样导出：
     - FM 行整音波形/拖拽与键盘页快照导出（复用 `OpnDecoder::capturePatch` → `FmVoiceDriver` → `WaveExport`）；
     - PSG 行单周期波形导出（复用 `Sn76489Decoder` 的周期形状）；
     - YM2612 DAC 采样列表与拖拽导出：由 `0x2A` 流重建样本表，走现有 `collectYm2612DacSamples` / `applyDacHit` / `writeSamples`。
2. 不修改 `libs/libvgm`，不新增芯片解码器，不触碰 UI / 播放引擎逻辑。
3. 加格式仍只改一处：`formats/gym/` 两个文件 + `SongIrLoader` 一行表项 + 共享源列表一处，不改解码器、MIDI、UI。

**非目标（本轮明确不做）**

- 不修 `GYMPlayer` 的 60 Hz seek 量化（16.7 ms 帧网格）——只在集成测试给 `.gym` 半帧容差；
- 不修 libvgm `GYMPlayer` 的 `0x2A` 帧缓冲随输出采样率变化（`_outSmplRate/30`）——分析口径固定 44 100 Hz，正常文件每帧字节数远低于上限（语料最大 188）；
- 不实现 GYM 的样本目录/固定切分——格式里没有；沿用 DAC 运行模型（见 D3）；
- 不为 GYM 实现自定义循环显示逻辑——GYMX `loopFrame` 由 libvgm 播放器处理，显示侧沿用通用 `PLREVT_LOOP` → `pendingRewind`；
- 不处理 GYMX 标签——libvgm 的 `LoadTags` / `GetTags()` 已经进 `SongInfo.tags`；
- 不改变 VGM/VGZ、S98、DRO 的任何既有输出（VGM 的 `bankFor` 行为逐字节不变，由测试锁定）。

## 2. 架构总览

沿用 S98/DRO 之后的四层边界：

```
文件字节 (.gym: GYMX 头 / raw 命令流)
   │
   ▼
LibvgmTrackPlayer / PlayerA ──► GYMPlayer (libvgm, 已注册)
   │                              │ GetPlayerType() == FCC_GYM
   │                              ▼
   │                        SongIrLoader 表（按 playerType 分派）
   │                              │  FCC_GYM → formats::gym::GymSongLoader
   │                              ▼
   │                        GymCommandReader ──► SongIr（唯一解析结果）
   │                          (GYMX/raw、zlib、命令、帧号)       │
   │                                                              │
   │      ┌───────────────────────────┬───────────────────────────┴───────────────┐
   │      ▼                           ▼                                           ▼
   │  MidiSequenceBuilder        SongReplayer（显示）               采样收集：dac::buildTable
   │  （MIDI 序列、逐轨能力）     （captureState、键盘/面板）        → collectYm2612DacSamples
   ▼                                                                  （bankFor: stream-as-bank）
PlaybackEngine（播放/seek/静音/循环，不改）
```

关键不变量：

- **只解析一次**：`LibvgmSongInstance::prepare` 在 `probe->start()` 与 `enumerate()` 后调用 `loadSongIr(player->GetPlayerType(), ...)`（`LibvgmSongInstance.cpp:228-231`）；MIDI、显示、采样收集读同一份 `SongIr`。GYM 只加表项，不引入第二份解析。
- **格式与芯片隔离**：`formats/gym` 只认识 GYM 字节与自身 quirk，输出 `midi::ChipKind` + `RegisterWrite`；`chips/OpnDecoder`、`chips/Sn76489Decoder` 只认识各自寄存器；MIDI/显示/导出不认识 GYM。
- **播放与分析共用格式判断**：分派键是 libvgm 实际选中的播放器类型 `FCC_GYM`，不是扩展名或第二份 magic 嗅探。
- **时间基契约**：`SongIr::tickRate = 44100.0`，把 GYM 的 60 Hz 帧精确换算为 **735 tick/帧**（`44100 / 60 = 735`，整数，不丢精度）。下游全部按秒换算；解码器拿到的 `ChipConfig::timeBaseHz` 与 VGM 的 YM2612/SN76489 完全相同，因此 DAC 速率窗口、门长、轮询步长与 VGM 行为一致（决策 D1）。
- **一份数据一个来源**：帧数/`totalTicks` 只在 loader 一处计算；频率锁存补全只在 loader 一处；DAC bank 只在 `dac::bankFor` 一处决定；设备时钟仍由运行时 `PLR_DEV_INFO` 提供，loader 不抄时钟常数。

## 3. 模块设计

### 3.1 `plugin/Source/formats/gym/GymCommandReader.{h,cpp}`

纯格式层（与 `S98CommandReader` / `DroCommandReader` 同层），不包含 libvgm / JUCE / MIDI 头；为 GYMX 压缩流使用 zlib（纯 C 库）。职责：校验容器、解压、把命令流解成"带绝对帧号的命令"。

接口（名字可在实现时微调，语义固定）：

```cpp
namespace toybox::formats::gym
{
    struct GymCommand
    {
        enum class Kind { wait, ymWrite, psgWrite, ignored };
        Kind kind = Kind::wait;
        uint8_t port = 0;      // ymWrite: 0 或 1（对应文件命令 0x01 / 0x02）
        uint8_t reg = 0;       // ymWrite 的寄存器
        uint8_t data = 0;      // ymWrite 的数据；psgWrite 的整字节
        uint32_t frame = 0;    // 该命令所在的绝对帧号（此前的 0x00 个数）
    };

    class GymCommandReader
    {
    public:
        explicit GymCommandReader (const void* data, std::size_t imageSize);

        bool isValid (void) const;
        const std::string& error (void) const;

        /** 已走过的 0x00 个数；读完后即 libvgm 的 GetTotalTicks()（帧数）。 */
        uint32_t waitFrames (void) const;

        bool next (GymCommand& command);   // false：流结束或损坏（看 isValid）
    private:
        ...
    };
}
```

规则（每条引用 `libs/libvgm/player/gymplayer.cpp` 行号，理由写在注释里）：

1. **容器检测**（`PlayerCanLoadFile:88-99`、`LoadFile:179-222`）：
   - 文件 `< 4` 字节 → 拒绝（`truncated GYM header`）；
   - 前 4 字节 `"GYMX"` → GYMX：`size < 0x1AC` 拒绝（`truncated GYMX header`）；`uncomprSize = le32@0x1A8`；命令流起点 `0x1AC`；`loopFrame@0x1A4` 与标签**不解析/不保留**（循环归 libvgm 播放器，标签归 libvgm `GetTags()`，loader 不造第二份）；
   - 否则 → raw 命令流：按 `CheckRawGYMFile:106-177` 逐条校验（跳过开头连续 `0x00`；`0x01/0x02` 要求 `reg < 0xB8`、port0 `reg >= 0x21`、port1 `reg >= 0x30`；`0x03` 的 PSG 字节锁存/数据配对规则；其它命令非法）；失败拒绝（`not a GYM stream`）；**不认 `"GYM\x00"` 等其它魔数头**，与 libvgm 一致。
2. **zlib 解压**（`DecompressZlibData:224-256`，`LoadFile:211-216`）：
   - `uncomprSize > 0` 时，payload 从 `0x1AC` 到文件末尾，按 libvgm 的 `inflateInit2(&z, 15 + 32)`（自动识别 zlib/gzip 头）解压；
   - 输出缓冲上限 `uncomprSize`（实现多留 1 字节以识别解压输出超出声明长度），并设 64 MB 总上限（参照 `LibvgmVgz.cpp` 的 `kMaxImageBytes`）防压缩炸弹；
   - 与 libvgm 的差异（有意）：`inflate` 出错、或实际解出字节数 `!= uncomprSize` → 拒绝并报 `GYM data decompression failed`（超上限报 `GYM payload is too large`）；libvgm 对 `inflate` 错误只记日志并继续用部分输出（`gymplayer.cpp:243-255` 的返回值只有 `inflateInit2` 失败会以 `0x80` 让 `LoadFile` 返回 0xFF）。本项目的损坏输入策略是安全拒绝（D6）；
   - 未压缩路径直接指向输入 bytes；压缩路径由 reader 拥有解压后的 `std::vector<uint8_t>`。
3. **命令解码与帧号**（`DoCommand:974-1098`、`CalcSongLength:258-295`）：
   - `0x00` → `wait`，`frame` 随后递增 1；
   - `0x01` / `0x02` → `ymWrite`，`port = 0 / 1`，后跟 `reg`、`data` 两个字节；
   - `0x03` → `psgWrite`，后跟一个字节（`data`）；
   - 其它 → 作为 `ignored` 命令返回，只消耗这 1 个字节（`Stage Clear.gym` 依赖；与 `DoCommand:1092-1094` 一致），loader 忽略它、不中止。**保留成命令而不是在 reader 里跳过**，是为了频率补全的"下一条命令"预读与 `GYMPlayer` 的原始字节预读一致：未知字节后面紧跟的 `ymWrite` 不算"紧接着的配对写"；
   - `ymWrite`/`psgWrite` 缺少参数字节（EOF 截断）→ `isValid() == false`，`error = "truncated GYM command"`；不再越界读（libvgm 的 `DoCommand` 没有边界检查，见调研 §2.3）；
   - `frame` 是该命令之前出现的 `0x00` 个数；最后一个 `0x00` 之后的尾随命令 `frame == waitFrames`；
   - `streamOrder` **不由 reader 维护**：一条 GYM 命令在 loader 里可能展开成多条 `RegisterWrite`（频率补全、帧内 PCM 摊开），顺序由 loader 按发出顺序赋值（见 3.2）。
4. **不做什么**：不映射设备/端口、不计算 tick（帧→tick 换算与频率锁存补全都在 loader）、不建 `SongIr`。

### 3.2 `plugin/Source/formats/gym/GymSongLoader.{h,cpp}`

`ISongLoader` 实现（与 `VgmSongLoader` / `S98SongLoader` / `DroSongLoader` 同层）。

**槽位与契约**

- `parsed.tickRate = 44100.0`；每帧 `kSamplesPerFrame = 735`（`constexpr`，一处定义）；`parsed.totalTicks = reader.waitFrames() * 735`（读完流后设置；与 libvgm `GetSongInfo.songLen` 的帧数换算成秒完全相等）。
- `parsed.chips = [{ ym2612, instance=0, clockHz=0, flags=0 }, { sn76489, instance=0, clockHz=0, flags=0 }]`，顺序与 `GYMPlayer::GetSongDeviceInfo` 的 `id = 0 / 1` 一致；时钟留给运行时 `PLR_DEV_INFO`（`gymplayer.cpp:682-714` 的 7670453 / 3579545）。
- `roms`、`ramCopies`、`dacSeeks` 恒为空（GYM 没有这些概念）。
- 失败时 `out = SongIr {}` 并写入 `error = reader.error()`（与 S98/DRO 一致）。

**命令 → `RegisterWrite`（帧分组）**

loader 按帧收集命令再一次性发出该帧的写；这是为了镜像 `GYMPlayer::Render` 的顺序（`gymplayer.cpp:900-936`：`ParseFile` 先把这一帧的寄存器写立即送给芯片，`Render` 再把这一帧缓存的 `0x2A` 字节从帧起点起均匀流送）：

```
对每个帧 f（从 0 起，直到 reader.waitFrames()，含可能的尾随帧）：
  1. 按文件顺序发出该帧的 YM/PSG 写（sampleTime = f * 735）：
       - YM 写：先做 §3.2.1 的频率锁存补全，得到 1 或 2 条写；
       - PSG 写：RegisterWrite{ deviceId = sn 槽, port = 0, reg = byte, value = byte }；
       - 同时更新本帧结束后的 dacEnabled：port 0 的 reg 0x2B 写把 dacEnabled 设为 (value & 0x80) != 0
         （同一帧多次写按文件顺序，最后一条生效，因为整帧写都在 Render 之前到达芯片）；
  2. 若本帧有 N 个 PCM 字节（port 0 的 0x2A 写按文件顺序收集）：
       - 对 off = 0..734：idx = (off * N) / 735；当 idx 与上一个发出的 idx 不同且 < N 时，
         在该 offset 发出 RegisterWrite{ deviceId = ym 槽, port = 0, reg = 0x2A, value = pcm[idx],
         sampleTime = f * 735 + off, fromStream = dacEnabled }；
       - N <= 735 时等价于第 i 个字节位于 f * 735 + ceil(i * 735 / N)；N > 735 时按 libvgm 的
         floor(off * N / 735) 规则跳过没有对应输出的索引（与 GYMPlayer 相同）；
       - 门控：整帧的 PCM 字节使用本帧所有非 PCM 写处理完后的 dacEnabled（D4）；
  3. 每条发出的写按发出顺序递增 streamOrder（从 0 起）。
```

- **顺序不变量**：同一帧内，非 PCM 写（含 0x2B）先于该帧 PCM 字节 0；PCM 字节 0 的 `sampleTime` 也是 `f * 735`，所以同刻顺序由 `streamOrder` 与向量顺序保证：`SongReplayer::advanceTo` 按 `writes` 向量顺序喂给解码器（`SongReplayer.cpp` 的 `for (; nextWrite < song->writes.size(); ++nextWrite)`），`OpnDecoder` 因此先看到 0x2B 使能、再看到 0x2A 字节，与播放一致。
- **帧缓冲大小**：libvgm 的运行期缓冲是 `_outSmplRate / 30`（44.1 kHz 下 1470 字节，48 kHz 下 1600）；loader 不按宿主采样率截断，保留该帧全部 `0x2A` 字节（正常文件远小于 1470；语料最大 188）。差异记录在 §10。
- **尾随帧**（`frame == waitFrames`，最后一个 `0x00` 之后的命令；语料 0 例）：非 PCM 写时间戳为 `totalTicks`；尾随 PCM 写保留为 `sampleTime = totalTicks`、`fromStream = false`（libvgm 在 EOF 的 `DoFileEnd` 前只可能渲染 1 个采样，这些字节不应进入样本表）；`totalTicks` 不增加（与 `GetTotalTicks()` 只数 `0x00` 一致）。测试固定此行为。
- **错误传播**：`while (reader.next(cmd))` 之后检查 `reader.isValid()`；损坏则失败并复位 `out`（与 DRO/S98 的 S98 review 约定一致）。

#### 3.2.1 频率锁存补全（镜像 `GYMPlayer::DoCommand:1023-1071`）

GYM 的 `0xA0-0xAF` 写（port 0/1 都算，含 `0xA8-0xAF` CH3 特殊模式寄存器）在 `GYMPlayer` 里有补全逻辑；本项目的 `OpnDecoder` 对频率写立即生效（`OpnDecoder.cpp:1145-1165`），不补全会让少数未配对写与 libvgm 播放音高不一致。loader 内维护与 `GYMPlayer` 相同的状态并逐条镜像：

- 状态：`uint8_t freqRegs[0x20] = {}`（下标 `cacheReg = (port << 4) | (reg & 0x0F)`），`uint8_t latchState[2] = {}`（下标 `latchID = (reg & 0x08) >> 3`，`A0-A7` 与 `A8-AF` 两组各自共享一个"当前高字节"，与 port 无关，与 GYMPlayer 相同）。
- 需要一命令预读（loader 自己缓存下一条 `GymCommand`；不改变 reader 接口）：写高字节（`reg & 0x04 != 0`）时，若下一条命令是**同一端口的 `ymWrite` 且 `reg == 当前 reg ^ 0x04`**，则 `needPatch = false`；否则 `needPatch = true`。
- 处理顺序：
  - 高字节：`freqRegs[cacheReg] = data`；发出原写 `(port, reg, data)`；`latchState[latchID] = data`；若 `needPatch`，追加 `(port, reg ^ 0x04, freqRegs[cacheReg ^ 0x04])`；
  - 低字节：若 `latchState[latchID] != freqRegs[cacheReg ^ 0x04]`，先发出 `(port, reg ^ 0x04, freqRegs[cacheReg ^ 0x04])` 并同步 `latchState[latchID]`，再发出原写 `(port, reg, data)`。
- 补出的写与原写同 `sampleTime`（同一帧），并按上述顺序进入本帧的非 PCM 列表。其它寄存器（含 `0x2A`/`0x2B`）不参与补全。
- 语料实测额外写只有 50 / 1 / 8 条（调研 §4），开销可忽略。

### 3.3 `plugin/Source/backends/libvgm/SongIrLoader.{cpp,h}`

- `SongIrLoader.cpp` 增加 `#include "player/gymplayer.hpp"`、`#include "formats/gym/GymSongLoader.h"`；
- `kLoaders` 表增加 `{ FCC_GYM, &loadWith<formats::gym::GymSongLoader> }`；
- `SongIrLoader.h` 注释移除 "this table does not name yet (GYM)"，改为四种 libvgm 格式（VGM/S98/DRO/GYM）都由表分派；
- `LibvgmSongInstance` 不加任何格式分支。

### 3.4 `plugin/Source/backends/libvgm/Ym2612DacSampler.cpp`：stream-as-bank

现有流程（`Ym2612DacSampler.cpp:20-116`）：

```
buildTable(ir, maxBankBytes)
  ├─ bank = bankFor(ir, maxBytes)      只拼接 ir.roms 里 type 0x00/0x80 的 PCM 块
  ├─ device = 第一个 ym2612 槽位
  ├─ runs = runsFor(ir, device, tickRate)  0xE0 seek + fromStream 字节 → Sampler
  └─ assignSampleIndices(runs, bank.size())
```

改动只收在一处：

- `buildTable` 先确定 YM2612 槽位 `device`，把 `device` 传给 `bankFor`（`bankFor(ir, maxBytes, device)`；头文件注释同步更新）。
- `bankFor` 规则：
  1. 若 `ir.roms` 中存在可用的 PCM 块（`!isRam && data != nullptr && (memoryType == 0x00 || memoryType == 0x80)`，原逻辑），**保持现状**：按流序拼接这些块，不再看流写（VGM 路径逐字节不变）；
  2. 否则（没有 PCM 块），若 `device` 有效，则把 `ir.writes` 中属于该设备、`port == 0 && reg == 0x2A && fromStream` 的写**按流序**的字节拼接成 bank（上限 `maxBytes`）。每个 `fromStream` 写在 bank 里恰好占一个字节，顺序与 `runsFor` 遍历 `writes` 的顺序相同。
- **`runsFor` 不需要改**：GYM 的 `dacSeeks` 为空，`Sampler` 初始 `start_ = 0`；遇到 >512 tick 的停顿 `start_ += length_`（包括 `duration_ == 0` 被丢弃的 1 字节段，也照样推进偏移，见 `Ym2612DacSampler.h:150-170`），所以 `Run::start` 正好是段首字节在拼接 bank 中的下标；`duration` 是首尾字节时间差，`rate = 44100 * length / duration`（与 VGM 同一整数除法）。
- 下游全部不用改：`assignSampleIndices`、`collectYm2612DacSamples`（`Ym2612DacSamples.cpp:46-172`，名称 `ym2612dac_<序号>_<起始偏移>_<长度>`、`pcm8Signed`、`byte - 0x80`）、`applyDacHit`（`LibvgmTrackPlayer.cpp:607-672`）、`MidiSequenceBuilder::flushOpn` 的 DAC 音名映射（`MidiSequenceBuilder.cpp:469-484`）。
- **为什么不改 `SongIr`/`RomBlock`**：`RomBlock::data` 的契约是指向文件镜像、IR 不拥有数据（`SongIr.h:84-93`）；为 GYM 引入"loader 拥有的合成块"会改动通用所有权模型。stream-as-bank 把 GYM 的特例限制在 `bankFor` 一个函数里。
- **安全前提**：`VgmCommandReader` 只在 `0x67` PCM 块存在且成功取字节时才产生 `fromStream` 写（`VgmCommandReader.cpp:346-368`），所以"有 `fromStream` 写而没有 PCM 块"的 `SongIr` 只会来自 GYM 或合成测试；`GymLoaderTest` 补一条对照断言（带 ROM 块的 IR 即使带 `fromStream` 仍用 ROM bank）。
- **`fromStream` 门控与 bank 对齐**：GYM loader 只把 DAC 使能期间的 `0x2A` 标为 `fromStream = true`，所以拼接 bank 只含真正会发声的字节；未使能的 `0x2A` 写仍在 `writes` 里（供解码器/寄存器时间线），但不占 bank 下标。

### 3.5 下游复用与呈现效果对齐（与 Genesis VGM/VGZ）

GYM 接入后不写任何 UI 代码；呈现完全走 VGM 的 YM2612/SN76489 同一条路径：

| 呈现面 | Genesis VGM/VGZ 的路径 | GYM 接入后 |
|---|---|---|
| 芯片 / 分组 | `PLR_DEV_INFO` → `describeSong`；YM2612 组名 `YM2612`（6 FM + `DAC`），SN76496 组名 `SEGA PSG`（`1..3` + `Noise`） | 完全一致：11 轨（`GYMPlayer::GenerateDeviceConfig` 恒创建两台设备，PSG 无写的文件同样有 4 条静音行，与声明了 SN76489 时钟的 VGM 相同） |
| 混音条 / 隔离 / 电平 | 每轨一个 libvgm 实例，`ChipPlans`：`ym2612 {6,1,0}`、`sn76489 {3,1,0}`；求和逐样本等于 plain mix | 一致；`[3]` 通用断言与逐轨 rms 在语料基线已通过 |
| 键盘页 FM 行 | `OpnDecoder` 填 `period/block/volume/fm*`/`voicePatch`；`LibvgmTrackPlayer` 按 `noteWaveform` 渲染 patch 整音波形；拖拽/导出走 `FmVoiceDriver` + `WaveExport` | 一致（`OpnDecoder` variant `ym2612` 不变） |
| 键盘页 PSG 行 | `Sn76489Decoder`：三路方波 + 噪声（鼓键）；周期形状绘制/导出 | 一致（PSG 字节表示与 VGM `0x50` 相同：`reg = value = byte`） |
| DAC 行 | `applyDacHit` 取当前 `dac::Run` 的字节画波形、`sampleRate`、音名 `C4 + 样本序号`；没有表时退回 `OpnDecoder` 4096 字节滚动窗口 | 有表（stream-as-bank），显示当前段波形/速率/音名；无 PCM 文件与 VGM 无表时一样显示解码器窗口（为空/静音） |
| MIDI | `MidiSequenceBuilder` 的 `flushOpn`（YM2612 6 FM + DAC）与 `flushDecoded<Sn76489Decoder>`；DAC 音名经 `dacTable` 映射 `noteForSample`；`canEmitMidi = midiSequence != nullptr` | 一致；每个 FM/PSG/DAC 音符与 VGM 同规则、同时间基 |
| 采样列表 / 批量导出 | `LibvgmSongInstance::prepare`：`hasYm2612` → `dac::buildTable` → `collectYm2612DacSamples` → `dpcmSamples`；File → Export → All PCM Samples 写 WAV | 一致，但内容是 GYM 的实际形状：DAC 使能期间的长段流（`02-Locked` 1 段 31.7 s、`06` 37 段、`11-Eat` 97 段）；默认 5 s 上限会截断（可调到 30 s）并在报告计 `truncated`（D3） |
| 拖拽导出 | 键盘页波形窗：`writeDraggableShape` → FM 整音 / 采样 / 周期 | 一致（FM patch、PSG 周期、DAC 当前段） |
| 标题 / 标签 | VGM GD3 → `SongInfo.tags` | GYMX 标签由 libvgm `GetTags()` 进 `SongInfo.tags`；raw 无标签（同 VGM 无 GD3） |
| 时长 / 进度 / 循环 | 播放时长由 libvgm `GetTotalTicks()`；显示侧 `SongIr::totalTicks`；循环为 libvgm `PLREVT_LOOP` | GYM 二者都是等待帧数 × 1/60 s，**秒数完全一致**；有 `loopFrame` 时播放器循环、显示侧 `pendingRewind`；6 首语料无循环 |
| 播放 / seek | `PlayerA` + 文件对应播放器 | 播放不改；GYM seek 落点 16.7 ms 网格（与 S98 10 ms 网格同类），集成测试给 `.gym` 与 `.s98` 相同的半/一格容差 0.012 s |

**与 Genesis VGM/VGZ 无法一致的地方（格式事实，不承诺）**：

- GYM 没有 `0x67` 采样 bank，也没有 `0xE0` 样本表；同一个鼓点：VGM 能按 `0xE0`/停顿切成短击打并显示 bank 偏移，GYM 只能按 11.6 ms 停顿切成**长段流**，`Run::start` 是流内字节序号而非 bank 偏移；文件名前缀沿用 `ym2612dac_`（同一采集器）。
- GYM 没有波表芯片（YM2612 是 FM + DAC，SN76489 是方波 + 噪声）；"波表"呈现为 FM 整音/patch 波形与 PSG 周期形状，与 VGM 的 YM2612/SN 文件相同，不会出现 ES5503/YMF278B 类波表行。
- `GYMPlayer` 恒带 SN76489，因此只有 YM2612 的 GYM 也会显示 4 条静音 PSG 行（VGM 只有声明了 SN76489 时钟才列出该芯片）。

## 4. 决策记录（对应调研 §6，均按推荐采纳）

| 编号 | 决策 | 结论 |
|---|---|---|
| D1 | **时基**：`SongIr.tickRate = 44100.0`，1 帧 = 735 tick，帧内 PCM 按 libvgm 公式摊开 | **采纳**。不保留原生 60 Hz：`dac::Sampler::kSeparationSamples = 512`（`Ym2612DacSampler.h:27`）与 `OpnDecoder::kDacRateGap = 64`（`OpnDecoder.cpp:386`）都按 44.1 kHz tick 设计，60 Hz 下同帧多字节 `dt == 0` 会被丢弃、速率失真到约 60 B/s；且文件本身每帧 N 字节就摊在 735 个采样上，回成 60 Hz 丢信息 |
| D2 | **DAC 采样表**：`dac::bankFor` 在无 `ir.roms` PCM 块时把该 YM2612 的 `fromStream` 字节按流序当 bank（stream-as-bank）；`runsFor` / collector / `applyDacHit` 零改动 | **采纳**。不改 `SongIr`/`RomBlock` 所有权模型，不复制第二套采样器；前提由 `VgmCommandReader` 保证并加测试 |
| D3 | **采样粒度**：沿用 VGM DAC 运行模型——DAC 使能期间、间距 >512 tick 切段 | **采纳**并接受长段：`02-Locked` 1 段 31.7 s、`06` 37 段（最长 7.48 s）、`11-Eat` 97 段（最长 24.35 s）；默认 `export.sampleSeconds = 5` 会截断（最大 30 s，31.7 s 仍截断），行为与其它芯片共用 `writeSamples`，不改默认值 |
| D4 | **DAC 使能门控**：只有帧内所有非 PCM 写处理完后 `0x2B` bit7 为 1 时，该帧 `0x2A` 写标 `fromStream = true`；未使能写保留在 `writes` 中但 `fromStream = false` | **采纳**。`01-Konami`（34,633 字节全 `0x80`、从未开 DAC）因此不出静音样本；`02-Locked` / `06` / `11-Eat` 的 1,067 / 2,309 / 8,162 字节（启用前或整帧末尾关闭的帧）不进样本表。门控状态取整帧结束值，对齐 `GYMPlayer::ParseFile` 先执行整帧命令再 `Render` 流送 PCM 的顺序 |
| D5 | **频率锁存补全**：loader 镜像 `GYMPlayer` 的 `0xA0-0xAF` 补全状态机（预读下一命令、`freqRegs[0x20]`、`latchState[2]`、高/低字节分支） | **采纳**。语料只多 50/1/8 条写；保证面板/MIDI 音高与 libvgm 播放一致 |
| D6 | **容器与损坏输入**：支持 raw（`CheckRawGYMFile` 同规则）与 GYMX（含 `uncomprSize > 0` 的 zlib 自动识别）；未知命令按 libvgm 一字节忽略；截断参数/短 GYMX/解压错误或长度不符 → `load()` 失败并给原因 | **采纳**。与 libvgm 的差异（越界读、解压部分继续）是有意的安全拒绝，写入注释与测试 |
| D7 | **测试资产与集成**：新增 `tools/src/toybox_tools/assets/make_gym_song.py` 生成 `gym_song.gym`（GYMX + 标签 + FM/PSG 音 + DAC 两段 burst + 预使能写 + 尾随等待），CMake 注册 `engine.gym`；`PlaybackEngineTest` 的 `expectsMidi` 加 `.gym`，`kOnTarget` 给 `.gym` 与 `.s98` 一样 0.012 s；资产分支断言音符/轨道/样本 | **采纳**。raw / 压缩 / 未知命令 / 截断 / 补全分支只在单测构造，集成只加一个主资产 |
| D8 | **范围**：只做 loader + stream-as-bank + 测试资产/文档；不改解码器、不改 libvgm、不修 60 Hz seek 量化、不新增 GYM 循环/标签逻辑 | **采纳** |

## 5. 测试策略与资产

### 5.1 单元测试：`plugin/Tests/formats/GymLoaderTest.cpp`（不依赖 libvgm）

在 `ChipDecoderTest.cpp` 注册 `runGymTests()`：`vgm_chip_test` 增加 `Source/formats/gym/*.cpp` 的编译与（如需）`zlibstatic` 链接；测试直接调用 `GymCommandReader` / `GymSongLoader` / `dac::buildTable` / `dac::bankFor` / `runsFor` / `collectYm2612DacSamples`（`vgm_chip_test` 已编译 `Ym2612DacSampler.cpp`、`Ym2612DacSamples.cpp`、`SampleCollector.cpp`）。

| 类别 | 应断言的（"应当"，不是观测现状） |
|---|---|
| 容器检测 | GYMX 合法；`< 0x1AC` 的 GYMX 拒绝；raw 合法最小流通过；raw 非法寄存器/PSG 字节按 `CheckRawGYMFile` 拒绝；`"GYM\x00"` 魔数头拒绝；`< 4` 字节拒绝 |
| zlib | 用 zlib `compress` 造一段 `uncomprSize > 0` 的 GYMX，断言命令解析结果与未压缩一致；坏压缩数据拒绝；实际解压长度与 `uncomprSize` 不一致拒绝；超过上限拒绝 |
| 命令 | `0x00` 帧号递增；`0x01/0x02` → YM `port 0/1`；`0x03` → PSG 字节；未知命令单字节忽略后继续解析下一条（含连续两个未知字节）；截断的 YM/PSG 参数拒绝且 `out` 为空的 `SongIr` |
| 时基/契约 | `tickRate == 44100`；帧 f 非 PCM 写时间 = `f * 735`；`totalTicks == waitFrames * 735`；尾随命令帧 == `waitFrames`、时间 = `totalTicks`、不增加 `totalTicks`；`chips` 两槽 `ym2612/0`、`sn76489/0` 且 `clockHz == 0`；`roms/ramCopies/dacSeeks` 为空 |
| 频率补全 | 成对 `A4,A0` 不补；孤立 `A4` 补缓存中的 `A0`（高字节补写先后顺序）；孤立 `A0` 且 `latchState` 与缓存高字节不同 → 先补高字节再写低字节；两个 port 的 `cacheReg` 分开但共享 `latchID`；`A8-AA/AC-AE` 的 `latchID = 1` 独立；补写与原写同 `sampleTime`、顺序正确、`streamOrder` 递增 |
| PCM 摊开 | 单帧 `N=1` → offset 0；`N=3` → `0,245,490`；`N=4` → `0,184,368,552`；`N=735` → 每个 offset 0..734 一个；`N=1470` 只发 `floor(off*1470/735)` 出现的偶索引（735 条，不重不漏）；两帧的字节时间以 735 分隔；非 PCM 写先于同刻的 PCM 字节 0 |
| DAC 门控 | 初始关闭；同帧内 `0x2A` 在 `0x2B=0x80` 之前出现时整帧仍为 `fromStream=true`（整帧结束后状态）；同帧 `0x80` 再 `0x00` 最后关闭 → 整帧 `fromStream=false`；port 1 的 `0x2B` 不影响门控；关闭期间 `0x2A` 仍在 `writes` 中但 `fromStream=false`；`0x2A` 在 port 1 走普通写（不摊开） |
| PSG 映射 | `0x03 byte` → `RegisterWrite{sn 槽, port 0, reg=byte, value=byte, time=f*735}`；与 YM 写按文件顺序混排 |
| DAC 表（GYM） | 用 loader 产出的 `SongIr`：`bank` 等于所有 `fromStream` 字节的流序拼接；多个停顿段 `Run.start` 等于段首字节在 bank 的下标（含被丢弃的 1 字节段占位）；`rate == 44100 * length / duration`；`assignSampleIndices` 去重与编号；`collectYm2612DacSamples` 的名称/长度/`pcm8Signed` 字节与 `byte - 0x80`；门控掉的字节不出现在 bank |
| DAC 表（VGM 回归） | 合成带 `0x67` PCM 块（type 0x00 与 0x80）的 `SongIr`：`bankFor` 仍只拼 ROM 块，即使另有 `fromStream` 写；`runsFor` 的 `0xE0` seek 结果不变（与现有 `dac.vgm` 行为一致） |

### 5.2 生成资产与集成测试

- 新增 `tools/src/toybox_tools/assets/make_gym_song.py`，在 `assets/__init__.py` 注册键 `gym`，`tools/tests/test_assets.py` 的 `GENERATED_SUFFIXES` 加 `.gym`；产物 `plugin/Tests/assets/gym_song.gym` 入库，`uv run --project tools pytest` 逐字节校验。
- `gym_song.gym` 设计（数值在实现时可微调，覆盖点固定）：
  - GYMX 头（`GYMX` + title/game 标签 + 填充到 `0x1AC`），`loopFrame = 0`、`uncomprSize = 0`；
  - 90 帧（1.5 s，偶数帧便于通用 seek 目标落整帧）：
    - 帧 0：YM2612 FM1 patch + key-on（A4 = MIDI 69，使用与 `dac.vgm` 相同的 `0x22/0x1D` 频率），帧 60 key-off；同时写 SN76489 定时分频（`0x8E, 0x0F`），但音量仍关闭（静音）；
    - 帧 30（0.50 s）：SN76489 ch1 的 `0x90` 音量写让 A4 发声，帧 75 关闭（`0x9F`）。分频必须提前到帧 0：SN76496 核在 period=0 时每个采样翻转一次输出，若静音等到帧 30 才写 period，plain 与 mixer 的块对齐奇偶会决定方波极性，实测 `[3]` 残差 +6.02 dB（整体反相）失败，提前写分频后降到 -16 dB 通过；
    - 帧 2：4 个 `fromStream=false` 的在使能前 `0x2A` 字节（验证门控，不产生样本）；
    - 帧 6 写 `0x2B = 0x80`，帧 6..11 每帧 100 个交替 `0x30/0xD0` 的 PCM 字节 → 样本 0：600 字节、起始偏移 0、约 6 kHz；
    - 帧 12 写 `0x2B = 0x00`，停顿到帧 30；
    - 帧 30 写 `0x2B = 0x80`，帧 30..32 每帧 60 个 PCM 字节 → 样本 1：180 字节、起始偏移 `0x258`、约 3.6 kHz；帧 33 `0x2B = 0x00`；其余到帧 89 为等待；最后一个 `0x00` 结束。
  - 预期采样名：`ym2612dac_00_000000_00258`、`ym2612dac_01_000258_000B4`（`%02u_%06X_%05X`）。
- `plugin/CMakeLists.txt`：
  - `TOYBOX_SONG_LOADER_SOURCES` 追加 `Source/formats/gym/GymCommandReader.cpp`、`Source/formats/gym/GymSongLoader.cpp`（三目标共享：`VGMToybox`、`vgm_mixer_test`、`vgm_chip_test`）；
  - `vgm_chip_test` 源列表加 `Tests/formats/GymLoaderTest.cpp`；`target_link_libraries(vgm_chip_test PRIVATE zlibstatic)`（`VGMToybox`/`vgm_mixer_test` 已通过 `LIBVGM_TARGETS` 获得 zlib；`vgm_chip_test` 之前不链接 zlib，若 `zlibstatic` 的 include 目录未传播则补 `target_include_directories`，不引入 libvgm 其它目标）；
  - 注册 `toybox_console_test(engine.gym vgm_mixer_test "${CMAKE_CURRENT_SOURCE_DIR}/Tests/assets/gym_song.gym" 2)`，`LABELS integration`、`TIMEOUT 120`；`ctest` 58 → 59 项。
- `plugin/Tests/PlaybackEngineTest.cpp`：
  - `expectsMidi`（`:730-737`）加入 `.gym`；
  - `kOnTarget`（`:1101-1105`）：`.s98` 或 `.gym` → `0.012`，其余 `0.002`；注释写明 GYM 帧 1/60 s，半帧 8.33 ms（`Stage Clear.gym` 249 帧的中点落在半帧）；
  - `gym_song.gym` 分支：
    - `tracks.size() == 11`，分组/名称包含 `YM2612`（`FM 1..6`、`DAC`）与 `SEGA PSG`（`1..3`、`Noise`）；
    - `expectNote`：`("YM2612", "FM 1", 0, 0.000, 69)`、`("SEGA PSG", "1", 0, 0.500, 69)`、`("YM2612", "DAC", 0, 0.100, 60)`、`("YM2612", "DAC", 1, 0.500, 61)`（末两个是 sample 0/1 的 C4+C5 编号，与 VGM 的 `flushOpn` 同一映射）；
    - `engine.currentSamples()`：2 个，名字/长度符合生成器的 600 B 与 180 B、速率 > 0、非 cycle（证明 stream-as-bank 与门控；精确速率与有符号样本值由单测 `testGymDacTableEndToEnd` / `ExportTest::testDacStreamBank` 钉住）；
    - 通用 `[4.8]` 快照不再打印 "no per-channel state"，11 行全部命名且波形范围合规；DAC 行在 0.10–0.20 s 窗口有波形。
- 所有既有 `.vgm`/`.s98`/`.dro` 资产的行为不变（VGM 的 DAC 测试 `dac.vgm` 与 `DroLoaderTest` 不回归）。

### 5.3 真实语料冒烟（手动，不入 CI）

对 `test_file/gym` 的 6 首逐个跑 `vgm_mixer_test <file> 1`（或 `--tracks`/短窗口），断言：加载成功、11 轨、`canEmitMidi yes`、`[4.8]` 有 11 通道快照、`engine.currentSamples()` 与调研 §4 的段数一致（`00`/`01` 为 0，`02` 为 1，`06` 为 37，`11-Eat` 为 97，`Stage Clear` 为 2，用 `vgm_app_test` 的 `samples` 命令核对）、无崩溃；`Stage Clear` 的 `[4]` seek 在 `.gym` 容差下通过。可选在应用中手动打开一首含 PCM 的 GYM 确认面板与 VGM 的 Genesis 文件一致（由你实际确认）。

## 6. CMake、文档与提交拆分

- **提交拆分**（规则 §8/§9）：
  1. `refactor(dac)` 先做 `dac::bankFor` 的 stream-as-bank 扩展 + 对应单测（旧行为/VGM 回归不变；不依赖 GYM loader）；
  2. `feat(gym)` `formats/gym` reader + loader + `SongIrLoader` 表项 + CMake 源列表 + 单元测试；
  3. `feat(gym)` `make_gym_song.py` + `gym_song.gym` 资产 + `engine.gym` + `PlaybackEngineTest` 更新；
  4. 文档回写（调研/设计状态、里程碑、活文档）与语料冒烟结果。
- 实施完成时更新活文档：
  - `plugin/Source/midi/SongIr.h:180` 的 `ISongLoader` 注释加入 `formats/gym`；
  - `plugin/Source/backends/libvgm/SongIrLoader.h:14-21`（移除 GYM 未支持）；
  - `docs/desgin/midi-output-design.md:275,623,660`（GYM 不再列为不支持；`:811` 的修订行与 `:828` 历史行保留，另在决策记录顶部补一条 2026-12-31 的 GYM 修订）；
  - `docs/desgin/chip-decoder-modularization.md:37,255`（格式列表与 reader 行加 `formats/gym`）；
  - `CODEBUDDY.md` 的格式/后端说明可补 gym loader；`tools/README.md` 的资产生成列表无需手改（键自动列出，如提及示例可加）。
- 本设计文档与调研文档的里程碑/状态回写到设计文档 §9、§11 与调研状态行。

## 7. 质量属性对照（`.codebuddy/rules/code-quality.md`）

- **§4 可扩展**：加 GYM = `formats/gym/` 两个文件 + `SongIrLoader` 一行 + 共享源列表一处；解码器、MIDI、显示、UI 零改动；`bankFor` 的流回退只在一处。
- **§13 单一来源**：`tickRate`、`kSamplesPerFrame`、`totalTicks` 只在 loader 一处；帧内分布公式与门控只在 loader 一处；bank 只在 `bankFor` 一处；`fromStream` 只在 loader 标记；时钟/名称来自 libvgm `PLR_DEV_INFO`；UI 扩展名列表不新增第二处。
- **§12 跟实现不跟记忆/注释**：GYMX 头与 zlib 规则以 `gymplayer.cpp` 为准（头注释把 `uncomprSize` 写成"1=zlib compressed"的坑只写一次）；频率补全逐行镜像 `:1023-1071`；每处引用行号。
- **§2 注释写为什么**：解释为何 44100 而非 60 Hz、为何帧内 PCM 摊开、为何整帧结束后才决定门控、为何 stream-as-bank 而不是改 `SongIr`、为何拒绝坏压缩而不是部分继续。
- **§7.5 核心断言、界面用眼睛**：reader/loader/补全/摊开/门控/DAC 表全部可单测；界面不写像素断言，用 `vgm_mixer_test` 资产 + `[4.8]` 快照 + 应用/你确认。
- **§9 重构不夹带行为变更**：`refactor(dac)` 单独提交并保持 VGM 输出；`feat(gym)` 才接入新格式。

## 8. 长期迭代与覆盖目标

**一次交付（本 feature）**：GYM 可视化 / MIDI / FM+PSG 波形导出 / YM2612 DAC 采样表与导出接入（见 §9 里程碑）。

**长期覆盖目标（与本次交付分开）**：

| 格式 | 播放器现状 | 需要新增 | 预计涉及的新芯片 | 状态 |
|---|---|---|---|---|
| VGM/VGZ | libvgm `VGMPlayer` | 已有 loader | — | 完成 |
| S98 | libvgm `S98Player` | 已有 loader（`formats/s98`） | — | 完成 |
| DRO | libvgm `DROPlayer` | 已有 loader（`formats/dro`） | — | 完成 |
| **GYM** | libvgm `GYMPlayer`（已注册） | `formats/gym` reader/loader + 表项 + `bankFor` 流回退 | 无（YM2612/SN76489 已存在） | **完成（`a509f46`）** |
| SPC / GSF | 不在 libvgm，需要新后端 | 新 backend + 格式/内存装载 + loader；芯片层新增 S-DSP / GBA APU | 有（新 `ChipKind`/decoder/plan） | 未开始（长期） |

**新格式接入清单**：① `formats/<fmt>` 实现 reader/`ISongLoader`（纯格式、可单测）；② `SongIrLoader` 按 `playerType` 加一行；③ 单测 + 可复现资产 + `vgm_mixer_test` 集成；④ 回写活文档。只有出现新芯片才动 `chips/`、`ChipPlans`、`ChipWriteRouter` 与解码器测试；UI 与 MIDI 组装不为格式改动。

## 9. 里程碑

基线（`master` `978d2a5` 实测）：`vgm_chip_test` 1336 OK / 0 FAIL；`ctest` 58 项；`tools` pytest 48 passed；本地真实 GYM 语料 6 首（不入 CI）。每个里程碑完成时回写本表状态并提交。

| 阶段 | 内容 | 可数验收 | 状态 |
|---|---|---|---|
| M0 决策 | 确认调研 §6 的 D1–D8（时基、stream-as-bank、采样粒度、门控、频率补全、容器/损坏、资产与集成、范围） | 决策写入 §4；无功能代码 | **完成**（D1–D8 均按推荐采纳） |
| M1 DAC 表扩展 | `dac::bankFor` 无 PCM 块时的 stream-as-bank + `buildTable` 传设备 + 单测（GYM 式 IR 与 VGM ROM 回归） | 新断言全过；`vgm_chip_test` 既有 1336 条不回归；VGM `dac.vgm` 输出不变 | **完成**（`8415d6a`；`ExportTest::testDacStreamBank` 22 条断言，VGM 行为不变） |
| M2 格式层与分派 | `GymCommandReader.{h,cpp}`、`GymSongLoader.{h,cpp}`、`SongIrLoader` 的 `FCC_GYM` 行、CMake 加载器列表/zlib、`Tests/formats/GymLoaderTest.cpp`、`runGymTests()` | reader/loader 单测覆盖 §5.1 全矩阵；`vgm_chip_test` 0 FAIL；`vgm_mixer_test` 对真实 GYM：`canEmitMidi yes`、11 轨、`[4.8]` 11 通道 | **完成**（`a509f46`；`vgm_chip_test` 1470 OK / 0 FAIL，新增 112 条；`Stage Clear.gym` 报 `canEmitMidi yes` 与 11 通道快照） |
| M3 资产与集成 | `make_gym_song.py` + `gym_song.gym` + `gym` 键 + `.gym` 后缀；CMake `engine.gym`；`PlaybackEngineTest`（`expectsMidi`、`.gym` 容差、资产音符/轨道/样本断言） | `gym_song.gym` 通过：11 轨、FM A4@0.00、PSG A4@0.50、DAC 样本 0/1@0.10/0.50、2 个采样名称/长度正确、`canEmitMidi yes`、快照合规；`ctest` 58→59 全过；`pytest` 48→49 全过且资产逐字节一致 | **完成**（`c0a0d5a`；`engine.gym` 通过，`ctest` 59 项、`pytest` 49 passed；资产中 PSG 分频移到帧 0，见 §11） |
| M4 语料、验证与文档 | 6 首 `test_file/gym` 手动冒烟；干净构建 + 全量 `ctest`；回写调研/设计状态与活文档 | 6/6 加载、`canEmitMidi yes`、11 通道快照、采样段数符合调研 §4、无崩溃；`toybox-build --test` 全过；文档无 "GYM 不支持" 过时表述 | **完成**（`8780d41`；6/6 通过，`toybox-build --no-deploy --test` 全过，`ctest` 59/59；交付后修复见下一行） |
| 交付后修复 | DAC 长段拖拽导出（`968895a`）；审查修复（`8b3477f`：raw 启发式窗口对齐 libvgm 的 `0x200`、latch 注释与不可达分支、拒绝原因断言） | 最终 `vgm_chip_test` 1472 OK / 0 FAIL；`ctest` 60/60；`pytest` 49 passed；审查记录 `docs/review/2027-01-01-gym-visualisation-review.md` | **完成**（2027-01-01） |

## 10. 风险与缓解

| 风险 | 影响 | 缓解 |
|---|---|---|
| 帧内 PCM 时间公式与 libvgm 不一致 | 样本段时长/速率错、DAC 行滚动速率错、MIDI 音符时刻偏 | 单测钉死 `N=1/3/4/735/1470` 的每个 `sampleTime`；对照 `gymplayer.cpp:912-936` 公式；语料冒烟看段长度/速率 |
| 频率补全状态机与 GYMPlayer 不一致 | 少数未配对写音高与播放不同 | 单测覆盖高/低字节/成对/双 `latchID`/双 port 分支；语料额外写计数 50/1/8 可对照 |
| DAC 门控取错时机（按命令时刻 vs 整帧结束） | `0x2B` 与 `0x2A` 同帧时样本表多/少字节 | 按 `ParseFile` 先整帧命令再 `Render` 的语义取整帧结束值；单测专门覆盖 `0x2A` 在 `0x2B` 前的同帧用例 |
| 多 YM2612 或 VGM ROM 被 stream-as-bank 误伤 | VGM DAC 导出回归 | `bankFor` 仅在**没有任何 PCM 块**时走流回退，并只拼 `buildTable` 选中的 YM2612 设备；单测锁定带 ROM 块的 IR 仍用 ROM |
| `fromStream` 写但没有 PCM 块的假设被破坏 | 其它格式意外走流回退 | 现有 `VgmCommandReader` 保证（`VgmCommandReader.cpp:346-368`）；加回归断言；文档记录前提 |
| `vgm_chip_test` 新增 zlib 依赖在 CI 三平台配置问题 | 构建失败 | `zlibstatic` 由 `libs/libvgm/utils` 的 CPM 在配置期已创建；如 include 未传播显式加 include 目录；`toybox-build --test` 干净构建验证 |
| GYM 长 PCM 流（1.26 M 写）加载耗时 | 打开慢、内存约 2.7e7 B 的 `SongIr` | 只解析一次（既有架构）；`buildTable` 一次；实施时记录 `11-Eat My Shorts` 加载耗时，若异常再看是否重复扫描；不改既有架构 |
| 60 Hz seek 量化导致通用集成断言失败 | `engine.gym` 或语料在 `[4]` FAIL | `kOnTarget` 给 `.s98`/`.gym` 0.012 s（半帧 8.33 ms），注释写原因；其余格式仍用 2 ms |
| 默认采样上限截断长段被误认为缺样本 | 用户看导出少/截断 | 与现有设置页/报告一致（`export.sampleSeconds`，默认 5 s，最大 30 s）；设计/调研明确记录；不改默认值 |
| 未知命令容忍与损坏拒绝边界混淆 | 好文件失败或坏文件越界 | 未知命令作为 `ignored` 命令（loader 忽略）；只有参数字节不足/头损坏/解压失败才拒绝；测试分别覆盖 |
| SN76489 的 period=0 静音与块对齐 | 静音等到音符帧才写 period 时，SN 核每采样翻转输出，plain/mixer 的块对齐奇偶会让方波整体反相（`[3]` 等增益求和 +6.02 dB 残差失败） | 资产在帧 0 先写分频（静音）、帧 30 只开音量（§5.2）；6 首真实语料 `[3]` 全部通过 |

## 11. 实际落地与验证

**提交**

- `8415d6a` `feat(dac): build the DAC bank from stream bytes when a song has no PCM block`（M1）
- `a509f46` `feat(gym): read Genecyst GYM streams into SongIr`（M2；含 `SongIrLoader` 表项、CMake 与单测）
- `c0a0d5a` `feat(gym): add gym_song.gym asset and end-to-end integration checks`（M3；含 `PlaybackEngineTest` 与 `engine.gym`）
- `8780d41` `docs(gym): record the delivered GYM feature and update live documentation`（M4）

**与设计的差异**

1. 未知命令在 reader 里作为 `GymCommand::Kind::ignored` 返回（loader 忽略），而不是不产生命令：这样频率补全的一命令预读与 `GYMPlayer` 读原始字节的行为完全一致（未知字节夹在配对写之间时不当作配对）。
2. `dac::bankFor` 增加 `device` 参数并校验该槽位是 `ym2612`；`buildTable` 先定位 YM2612 槽位再取 bank，无 YM2612 时用 `chips.size()` 哨兵，避免误读其它芯片的 `fromStream` 写。
3. 资产把 SN76489 分频写到帧 0（静音），帧 30 只写音量：原设计帧 30 才写 `0x8E, 0x0F, 0x90` 会因 period=0 逐采样翻转输出与块对齐奇偶导致 `[3]` 残差 +6.02 dB（方波整体反相）；调整后 `-16.06 dB` 通过，音名/时刻断言不变。
4. 设计 §5.1 的 `N=4` 偏移笔误 551 更正为 552（`ceil(3 * 735 / 4) = 552`），实现与单测按公式。
5. `vgm_chip_test` 的 zlib 链接写成 `if(TARGET zlibstatic) ... else find_package(ZLIB)`，同时支持 libvgm 自带 zlib 与系统 zlib；`zlibstatic` 的 PUBLIC include 已覆盖源与构建目录，无需额外 `target_include_directories`。
6. 集成资产分支断言采样名称/长度/非 cycle/`rate > 0`；精确的采样字节、速率与偏移由 `GymLoaderTest::testGymDacTableEndToEnd` 与 `ExportTest::testDacStreamBank` 钉住。

**验证结果**

- `vgm_chip_test`：**1470 OK / 0 FAIL**（基线 1336；M1 新增 22 条 + M2 新增 112 条；既有断言不回归）。
- `ctest`：**59/59**（新增 `engine.gym`；`toybox-build --no-deploy --test` 全量构建与测试 exit 0，总耗时约 194 s）。
- `uv run --project tools pytest`：**49 passed**（新增 `gym` 生成器与资产逐字节校验；原 48 条不回归）。
- 真实语料 `test_file/gym` 6 首：`vgm_mixer_test <file> 1` 全部 **`Result : all checks passed`**，均为 11 轨、`canEmitMidi yes`、`[4.8]` 11 通道快照；`vgm_app_test` 的 `samples` 命令核对采样段数：`00` 0、`01-Konami` 0、`02-Locked` 1、`06-Crunchy` 37、`11-Eat` 97、`Stage Clear` 2，与调研 §4 一致。
- `Stage Clear.gym` 的 `[4]` seek 在 `.gym` 0.012 s 容差下通过；6 首全部通过 `[3]` 等增益求和。
- 加载耗时：`11-Eat My Shorts.gym`（3.8 MB、1.27 M 写、97 段）`vgm_mixer_test` 报告 `Loaded in 747.5 ms`，在可接受范围；未见重复解析。
- **GUI 确认**：自动化不启动 GUI；用户于 2027-01-01 用本地 `dist` 构建实际打开 GYM 测试：键盘页 FM 模型（patch 波形）拖拽导出正常；DAC 行拖拽导出发现速度过快（菜单导出正常），修复（`968895a`）后确认“没问题了”。代码路径与 VGM 的 YM2612/SN76489 相同，`captureState` 已在 `vgm_mixer_test` 的 `[4.8]` 验证。

**交付后修复（2027-01-01，`968895a`）：DAC 长段拖拽导出变快**

- 现象：FM 行拖拽导出正常，DAC 行从键盘页拖出的采样比菜单 File → Export 快到 1–30 倍（用户实测 GYM）。
- 根因：`LibvgmTrackPlayer::applyDacHit` 把行 `wave` 抽稀到 8 192 点供绘制，但 `sampleRate` 仍按整段长度计算；拖拽走 `writeSampleWav`，文件时长 = `wave.size() / sampleRate`，而菜单导出走收集器的完整 `DecodedSample`。GYM 的 DAC 段普遍超过 8 192 字节（`02-Locked` 235,592、`06` 最大 81,633、`11-Eat` 最大 267,758）。
- 修复：`applyDacHit` 保留整段击打的 `wave`（绘制层已有 `decimateForDisplay` 均匀抽样），拖拽与菜单导出读同一份完整字节与速率；新增 `gym_dac_long.gym`（10,000 字节连续 DAC 段）与 `engine.gym-dac-long` 回归断言 DAC 行 `wave->size() == 10000` 且 `sampleRate` 与批量样本一致（`ctest` 59 → 60 项）。

**审查修复（2027-01-01，`8b3477f`；记录见 `docs/review/2027-01-01-gym-visualisation-review.md`）**

- raw GYM 的启发式窗口改为 `min(imageSize, 0x200)`，与 `GYMPlayer::PlayerCanLoadFile` 实际看到的前 `0x200` 字节一致（`gymplayer.cpp:90-96`、`DataLoader.c:32-34,77-82`）；补“窗口内合法、尾部 `0x03 0x3F`”用例与两条拒绝原因断言；删掉 `GymSongLoader` 中不可达的 `index >= count` 分支；尾随帧注释与 §3.2 对齐。
- 同步修正本文与两份 DAC 设计文档的修复日期（2026-01-01 → 2027-01-01）、调研文档状态/里程碑表与最终测试数。
- 验证：`vgm_chip_test` 1472 OK / 0 FAIL（新增 2 条断言）；`ctest` 60/60；`uv run --project tools pytest` 49 passed。

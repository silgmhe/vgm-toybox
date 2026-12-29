# DRO 可视化与 MIDI 接入：架构设计与里程碑

> 日期：2026-12-28
> 分支：`feature/dro-visualisation`（基于 `master` `d40ff92`）
> 关联调研：`docs/research/2026-12-28-dro-visualisation.md`（格式事实、libvgm 行为、语料实测与决策清单）
> 状态：**已实现**（2026-12-28）；M0–M5 全部完成（M4 自动化语料冒烟 21/21，GUI 目视 2026-12-29 由用户手动确认）；实际落地与验证见 §11
> 基线：`ctest` 56/56、`vgm_chip_test` 1173 OK / 0 FAIL（开工前，`master` `d40ff92`）；完成后 `ctest` 58/58、`vgm_chip_test` 1326 OK / 0 FAIL

## 1. 目标与非目标

**目标**

1. `.dro`（DOSBox Raw OPL；OPL2 / DualOPL2 / OPL3）接入 `/vgm`、`/s98` 同一套 `SongIr` 管线，获得与 VGM/VGZ 同等的：
   - 可视化：芯片/轨道布局、FM 行的按键、音高、电平、音色波形（整音形状）、节奏行触发；
   - MIDI：`MidiSequenceBuilder` 产出的音符/弯音序列、逐轨能力与录出；
   - 波形/音色导出：FM 行的整音波形拖拽与批量导出（沿用现有 `OplDecoder` → `VoicePatch` → `FmVoiceDriver` → `WaveExport` 路径）。
2. 不修改 `libs/libvgm`，不新增芯片解码器，不触碰 UI / 播放引擎逻辑。
3. 为后续格式（GYM、SPC/GSF 等）保持同一形态：**一个格式目录 + 一个 `ISongLoader` 实现 + `SongIrLoader` 一行表项**。

**非目标（本轮明确不做）**

- GYM、SPC、GSF 等其它格式；
- 为 OPL2/OPL3 增加 PCM 采样导出——这两颗芯片没有采样内存，DRO 也没有 data block，全曲采样列表为空是正确行为（FM 行的整音波形导出是已有功能）；
- OPL3 的 4-op 声部合并、OPL3 节奏行的 `capturePatch`（这两个是现有 OPL3 解码器的边界，VGM 与 DRO 同样受影响，见调研 §2.6）；
- 修正 libvgm `DROPlayer` 的播放时长（`GetTotalTicks()` 取头部 `lengthMS`）与真实流 EOF 的差异；它影响界面进度条/时长但不影响 `SongIr` 与可视化/MIDI（见调研 §2.4 与决策 4/8）；
- 修改 `PlaybackEngineTest` 之外的既有测试期望（唯一必要改动是 `expectsMidi` 列表加入 `.dro`）。

## 2. 架构总览

沿用 S98 交付后的四层边界，不在格式层和芯片层之间增加新抽象：

```
文件字节 (.dro)
   │
   ▼
LibvgmTrackPlayer / PlayerA ──► DROPlayer (libvgm, 已注册)
   │                              │ GetPlayerType() == FCC_DRO
   │                              ▼
   │                        SongIrLoader 表（按 playerType 分派）
   │                              │  FCC_DRO → formats::dro::DroSongLoader
   │                              ▼
   │                        DroCommandReader ──► SongIr（唯一解析结果）
   │                              │
   │      ┌───────────────────────┼─────────────────────────┐
   │      ▼                       ▼                         ▼
   │  MidiSequenceBuilder    SongReplayer（显示）      采样收集器表
   │  （MIDI 序列、逐轨能力） （captureState、面板）   （无 OPL 条目 → 空）
   ▼
PlaybackEngine（播放/seek/静音，不改）
```

关键不变量：

- **只解析一次**：`LibvgmSongInstance::prepare` 已经在 `probe->start()` 与 `enumerate()` 之后调用 `loadSongIr(player->GetPlayerType(), ...)`（`LibvgmSongInstance.cpp:229-231`），MIDI、显示、采样收集读同一份 `SongIr`。DRO 只是给分派表加一行，不引入第二份解析。
- **格式与芯片保持隔离**：`formats/dro` 只认识 DRO 的字节与自身 quirk，输出 `midi::ChipKind` + `RegisterWrite`；`chips/OplDecoder` 只认识 OPL 寄存器；MIDI/显示/导出不认识 DRO。
- **播放与分析共用同一个格式判断**：分派键是 libvgm 实际选中的播放器类型（`FCC_DRO`），不是扩展名或第二份 magic 嗅探。
- **时间基契约**：`SongIr::tickRate = 1000.0`（DRO tick = 1 ms，`droplayer.cpp:44`、`:368-369`）；下游一律按秒换算，不假设 44.1 kHz。`NoteExtractor` 在 1000 Hz 下的轮询步长是 1 tick（1 ms），OPL 节奏门 100 ms = 100 tick。

## 3. 模块设计

### 3.1 `plugin/Source/formats/dro/DroCommandReader.{h,cpp}`

纯格式层（和 `S98CommandReader` 同层），不包含 libvgm / JUCE / MIDI 头。职责：把 DRO 头与命令流解成"带绝对 tick 的寄存器写 + 已解析硬件类型"。

建议接口（名字可在实现时微调，语义固定）：

```cpp
namespace toybox::formats::dro
{
    enum class Hardware { opl2, dualOpl2, opl3 };

    struct DroCommand
    {
        uint8_t selector = 0;   // DRO 的端口/芯片选择器（0 或 1），尚未映射到设备
        uint8_t reg = 0;
        uint8_t data = 0;
        uint32_t tick = 0;      // 绝对 tick，1 tick = 1 ms
        uint32_t streamOrder = 0;
    };

    class DroCommandReader
    {
    public:
        explicit DroCommandReader (const void* data, std::size_t size);

        bool isValid (void) const;
        const std::string& error (void) const;
        uint16_t versionMajor (void) const;
        uint16_t versionMinor (void) const;
        Hardware hardware (void) const;      // 含 v2 DualOPL2 → OPL3 检测的结果
        uint32_t timeTicks (void) const;      // 解析到的流末尾 tick

        bool next (DroCommand& command);      // 返回 false：结束或遇到损坏（由 isValid 区分）
    private:
        ...
    };
}
```

（实际实现未暴露 `headerLengthMs()`：生产代码没有消费者，不保留无人读取的字段/API。）

**职责与规则，全部集中在 reader 一处**：

1. **头与版本**（`droplayer.cpp:108-132`、`:138-185`）：
   - 签名 `"DBRAWOPL"`；按 libvgm 的 `le32(0x08)` 启发式判定 v0 / v1 / v2（v0：`temp & 0xFF00FF00 != 0`；v1：`temp & 0xFFFF == 0`，`0x08` min、`0x0A` maj；否则 v2：`0x08` maj、`0x0A` min）；`major > 2` 拒绝；
   - 各版本字段按调研 §2.1 的实际偏移读取（**不按 `droplayer.hpp` 的过时注释**；v0 `0x08/0x0C/0x10` 数据起点 `0x11`；v1 版本 `0x08/0x0A`、`0x0C/0x10/0x14`、起点 `0x18`；v2 `0x08/0x0A/0x0C/0x10/0x15..0x19/0x1A`、起点 `0x1A+regCmdCnt`）；
   - v2 `regCmdCnt`：复现 libvgm 顺序（先按原值算 `dataOfs = 0x1A + regCmdCnt`，查表时按 clamp 到 `0x80` 的计数判断越界；见调研 §2.4）。
2. **硬件解析**（`droplayer.cpp:189-232`）：
   - v0/v1 做 `1↔2` 对调（文件 `0`=OPL2、`1`=OPL3、`2`=DualOPL2）；v2 直接 `0`=OPL2、`1`=DualOPL2、`2`=OPL3；
   - v2 且原始值为 `DualOPL2` 时，扫描初始化块（同 `ScanInitBlock`，`droplayer.cpp:306-324`：遇到延迟码或 `(cmd & 0x7F) >= regCmdCnt` 停止），若写过 `0x105` 且最后一次写值 `bit0 == 1`，解析为 `opl3`；
   - 未知硬件类型按 libvgm 的 `default` 落到 `opl3`。
3. **初始化块扫描**（`droplayer.cpp:240-328`）：v0/v1 计算 `_initBlkEndOfs` 供命令解码的"漏写 escape"规则使用（第一段寄存器号递增扫描 + 第二段命令扫描）；v2 只做 `0x105` 检测。扫描必须带边界检查（libvgm 原实现对 `data[filePos+1]` 无越界保护）。
4. **命令解码与计时**：
   - v0/v1：`0x00` 短延迟、`0x01` 两字节延迟（含初始化块内当写、块后未转义形状两条规则）、`0x02/0x03` 选择器、`0x04` 转义（含块内/非法寄存器时当写）、其余为寄存器写（`droplayer.cpp:975-1032`）；
   - v2：先判 `cmdDlyShort` / `cmdDlyLong` 再 `selector = bit7`、`mapIndex = low7`，越界 index 忽略；延迟累加分别为 `1+data`、`(1+data)<<8`（`droplayer.cpp:1034-1069`）；
   - `streamOrder` 只在发出的寄存器写上递增（v2 无效 map index 不产生排序项）；`sampleTime` 为绝对 tick。
   - 所有延迟累加使用带溢出检查的 `uint32_t`（或饱和），不回绕。
5. **边界与损坏输入**：
   - 版本所需最小头长不足、`dataOfs > size`、v2 映射表放不下、命令在延迟/写/转义中途被截断 → `isValid() == false`；
   - 流读取到**文件末尾**为止（不按头部 `dataSize` 截断），与 libvgm 的 `DoCommand_*` 一致（调研 §2.4）；`dataSize` / `lengthMS` 仅作元数据保留；
   - 与 libvgm 唯一有意的差异：libvgm 对截断文件会越界读，我们安全拒绝并在 `error` 中说明（见决策 5）。
6. **不做什么**：不决定设备 ID / 端口映射 / `ChipKind`（那是 loader 的职责）；不把 `Hardware` 再拆成两套枚举。

注释要求：每条 quirk 旁引用被镜像的 `droplayer.cpp` 行号，并说明"为什么必须这样"（播放与分析一致；v0/v1 注释与代码不符的坑只写一次，见调研 §2.1）。

### 3.2 `plugin/Source/formats/dro/DroSongLoader.{h,cpp}`

`ISongLoader` 实现（与 `VgmSongLoader` / `S98SongLoader` 同层）：

- 构造 `DroCommandReader`；非法则返回 false，`error` 写入原因（含版本/偏移信息）。
- `out = midi::SongIr {}`；`out.tickRate = 1000.0`。
- **芯片槽位由 `Hardware` 唯一决定**：

| `Hardware` | `SongIr::chips` | 说明 |
|---|---|---|
| `opl2` | `{ ym3812, instance 0 }` | 单颗 YM3812 |
| `dualOpl2` | `{ ym3812, instance 0 }, { ym3812, instance 1 }` | 与 `DROPlayer::GetSongDeviceInfo` 的 `id/instance = curDev` 对应 |
| `opl3` | `{ ymf262, instance 0 }` | 单颗 YMF262 |

  - `clockHz = 0`、`flags = 0`：与 VGM/S98 loader 相同，由运行时 `PLR_DEV_INFO`（`devCfg->clock` 3579545 / 14318180）填入；不在这里写第二份时钟常数。
  - 槽位顺序即设备顺序；`deviceId` 是 `chips` 下标。
- **命令 → `RegisterWrite` 的路由唯一实现在 loader 内**（镜像 `WriteReg`，`droplayer.cpp:1083-1098`）：

| `Hardware` | selector | 结果 |
|---|---|---|
| `opl2` | 0 | chip 0，`port = 0` |
| `opl2` | 1 | **丢弃**（单芯片没有第二个设备；libvgm `devID >= size`） |
| `dualOpl2` | 0 / 1 | chip 0 / chip 1，`port = 0` |
| `opl3` | 0 / 1 | chip 0，`port = 0 / 1` |

  - 被丢弃的写不产生 `RegisterWrite`（`dirtyold.dro` 的 71 条越界写即此类）；`registerWrite.streamOrder` 沿用 reader 的顺序；`sampleTime = tick`。
- `out.totalTicks = reader.timeTicks()`（解析到的流末尾，**不是**头部 `lengthMS`，见决策 3）；若拒绝则 `out` 复位为 `SongIr {}`（与 S98 一致）。
- `roms` / `ramCopies` / `dacSeeks` 保持为空。
- `Hardware → ChipKind` 是格式专属翻译，放在 `formats/dro`；下游不再出现 `DROHW_*` 或 DRO 字段。

### 3.3 `backends/libvgm/SongIrLoader.{cpp,h}`

- `SongIrLoader.cpp` 增加 `#include "player/droplayer.hpp"` 与 `#include "formats/dro/DroSongLoader.h"`；
- `kLoaders` 表增加一行 `{ FCC_DRO, &loadWith<formats::dro::DroSongLoader> }`；
- `SongIrLoader.h` 注释把 "DRO, GYM" 改为仅 GYM；
- 分派仍只按 `playerType`，不在 `LibvgmSongInstance` 增加任何格式分支。

### 3.4 下游复用：为什么不需要改

| 关注点 | 现有机制（已随 S98 落地） | DRO 接入后 |
|---|---|---|
| `OplDecoder` 变体 | `SongReplayer` 按 `PLR_DEV_INFO.type` 给 `ChipConfig::flags` 设 `slotFlag(opl2/opl3)`（`SongReplayer.cpp:171-180`）；`MidiSequenceBuilder::oplVariantFor` 按类型选变体（`MidiSequenceBuilder.cpp:494-509`） | DRO 的 YM3812/YMF262 自然落到 `opl2`/`opl3` |
| 通道布局 / 轨道 | `ChipPlans`：`ym3812 {9,5,0}`、`ymf262 {18,5,0}`（`ChipPlans.cpp:28-32`）；`describeSong` 全按 `PLR_DEV_INFO` | OPL2 14 轨、OPL3 23 轨、DualOPL2 28 轨（两组，组名带 `#1/#2`） |
| 写入路由 | `ChipWriteRouter`：`ym3812` 走 `DEVID_YM3812`（port 0）；`ymf262` 透传 `port`（`ChipWriteRouter.cpp:167-180`） | OPL3 的 bank 1 写（port=1）到达 `OplDecoder`；`0x105`/`0x104` 的 port 1 处理已存在（`OplDecoder.cpp:795-814`） |
| MIDI | `flushOpl` 每设备一次；`trackFor` 按 `device->id` + 本地通道查轨（`MidiSequenceBuilder.cpp:512-556`、`:693-701`）；`trackByDeviceChannel` 用设备 id 建键 | DualOPL2 两颗设备 id 0/1 各自映射；OPL3 18 通道自然输出 |
| 显示 | `SongReplayer` 按设备建解码器；`LibvgmTrackPlayer::captureState` 用 `voicePatch` 渲染 `noteWaveform` | FM 行显示音色波形/按键/音高；无需改动 |
| 波形导出 | `OplDecoder::capturePatch`（OPL2/OPL3 2-op）+ `ChipModel::ym3812`/`ymf262` + `noteRateFor`/`fmOutputBits` + `kOpl2Dialect`（`VoicePatch.h:26-27`、`:138-208`、`:236-262`；`FmVoiceDriver.cpp:512-545`、`:766`、`:806-807`） | 拖拽/批量导出直接可用 |
| `canEmitMidi` | `getCapabilities` 已按 `midiSequence != nullptr` 计算（`LibvgmSongInstance.cpp:850`） | 有 loader 后自动为 true |
| 播放/seek/静音 | `PlayerA` + `DROPlayer`（已注册），通用时间函数 | 不改；无循环点由 `hasLoopPoint` 如实反映 |

**唯一需要注意的下游契约**：`SongIr::totalTicks` 被 `MidiSequenceBuilder::inferNotes` 当作结束时刻（`MidiSequenceBuilder.cpp:170`）用于关闭仍在响的音符；DRO 取**解析流末尾**而非头部 `lengthMS`，否则结尾被截断（决策 3）。另外播放界面时长仍由 libvgm 的 `GetTotalTicks()`（头部 `lengthMS`）决定，二者可能相差数秒——本 feature 记录为 libvgm 既有行为，不改。

## 4. 测试策略与资产

### 4.1 单元测试（loader/reader，不依赖 libvgm）

按项目"核心用断言"的原则，`DroCommandReader` / `DroSongLoader` 覆盖下列矩阵（每条都能对应调研中的真实语料事实或 libvgm 行号）：

| 类别 | 断言内容（应写"应当"，不写观测现状） |
|---|---|
| 头与版本 | v0/v1/v2 三种布局都能读出 chips/tickRate/时长；版本启发式（v0 的 `0xFF00FF00`、v1 的低 16 位为 0、v2 的 major/minor）；`major > 2` 拒绝 |
| 硬件 | v0/v1 的 `1/2` 对调；v2 `0/1/2`；未知类型落 OPL3；v2 `DualOPL2` 初始化块写过 `0x105 bit0=1` → `opl3`，未写/值 bit0=0 → 保持 `dualOpl2`；初始化块之后才写 `0x105` 不触发检测 |
| v0/v1 命令 | `0x00` 短延迟、`0x01` 两字节延迟（含 `1+LE16` 语义）；初始化块内 `0x01/0x04` 当写；块后未转义 `0x01` 形状当写；块后合法 `0x04` 转义；`0x02/0x03` 选择器；寄存器写 0x00..0x04 的边界 |
| v2 命令 | `cmdDlyShort`/`cmdDlyLong` 任意码值（非 `0x7A/0x7B` 也成立；延迟判定先于查表）；`port = bit7`；`regCmdMap` 查表；越界 index 被忽略不产生写；tick 绝对累加（含 `(1+data)<<8`）；`regCmdCnt > 0x80` 的 dataOfs 行为 |
| 设备映射 | 单 OPL2 的 selector 1 写被丢弃；DualOPL2 的两个槽位与 selector 0/1 分别写 chip 0/1、port 0；OPL3 的 selector 0/1 → port 0/1、同一 deviceId；`streamOrder` 单调 |
| 契约 | `tickRate == 1000.0`；`totalTicks == 流末尾 tick`（含尾部延迟；构造一个头部 `lengthMS` 与流末尾不同的样本，断言 `totalTicks` 取流末尾）；`roms/ramCopies/dacSeeks` 为空 |
| 损坏输入 | 非 `DBRAWOPL`、过短头（v0/v1/v2 各自最小值）、`dataOfs > size`、v2 映射表不足、延迟/写/转义/映射在 EOF 中途截断 → 全部拒绝；`dataSize` 与实际长度不同不被当作截断（按 EOF 解析，与 libvgm 一致） |
| 输出完整性 | 合成一个含初始化块 + 延迟 + 多端口写的 v2 流，断言 `chips` 与 `writes` 的完整序列（chip/port/reg/value/time） |

**测试文件位置**（已落地）：新建 `plugin/Tests/formats/DroLoaderTest.cpp`；`S98Test.cpp` 已按 S98 review P3-3 的债在独立纯搬移提交 `9580fd6` 移到 `Tests/formats/`（runner 调用顺序不变）。`ChipDecoderTest.cpp` 增加 `runDroTests()` 调用；两目录共用 `Tests/chips/ChipDecoderTestSupport.h`（CMake 给 `vgm_chip_test` 加了 `Tests/chips` include 路径）。每个用例都确认真的走到了被断言的分支（例如损坏输入要过前面的长度检查）。

### 4.2 生成资产与集成测试

CI 不能依赖 `test_file/`（`.gitignore`）。新增生成器 `tools/src/toybox_tools/assets/make_dro_song.py`（原按既有 PowerShell 资产生成脚本风格编写，工具重构 `124b83d` 后统一为 Python，用 `uv run --project tools toybox-assets dro` 生成），生成并提交两个小资产：

| 资产 | 头/硬件 | 覆盖点 | 断言 |
|---|---|---|---|
| `dro_opl3.dro` | v2，头部 `hwType = DualOPL2(1)`，初始化块写 `0x105 = 0x01`（强制走检测分支） | v2 延迟码/映射表、DualOPL2→OPL3 检测、OPL3 port 1 第二 bank 音、`0xBD` 节奏触发、`lengthMS` 与流末尾一致 | 轨道 23 条（YMF262 分组）；`expectNote` 断言 bank 0 音与 bank 1 音的音高/时刻、鼓行；`canEmitMidi` true；采样列表为空（OPL 无 PCM）；[4.8] 快照通过 |
| `dro_dual_opl2.dro` | v1，`hwType = 2`（v1 语义 → DualOPL2） | v0/v1 解析（含初始化块 quirk）、双 YM3812 两实例、两芯片各一个音、selector 0/1 路由 | 28 轨、两个 `YM3812 #1/#2` 分组；两颗各 `expectNote` 一个音；MIDI 能力 true；[4.8] 快照通过 |

- 统一由 `tools/src/toybox_tools/assets/make_dro_song.py` 生成（`uv run --project tools pytest` 逐字节校验），二进制入库（与其它 `plugin/Tests/assets/*.vgm` 遵循同一惯例）。
- `plugin/CMakeLists.txt` 注册 `engine.dro`、`engine.dro-dualopl2`（`toybox_console_test(... vgm_mixer_test <asset> 2)`，LABELS `integration`，TIMEOUT 120），使 `ctest` 从 56 增至 58 项。
- `plugin/Tests/PlaybackEngineTest.cpp`：
  - `expectsMidi`（`:730-731`）加入 `.dro`；
  - DRO 资产分支断言 `expectNote`、轨道数/命名、`currentSamples()` 为空（DRO 不产生采样）；
  - 通用 `[4]` 的 seek / loop / end 对 DRO 也会跑：DRO tick 1 ms，现有 2 ms 容差足够覆盖取整误差（实测确认；若不够再按格式给容差，不要放宽全局）；无循环点下 loop 次数不会触发重复，`hasLoopPoint` 为 false；
  - 通用 `[4.8]` 快照一致性现在会真正执行（此前 DRO 打印 "no per-channel state"），断言每行名称/chip/数值范围合规；这同时验证 `captureState` 与 `OplDecoder` 在 DRO 路径上的接线。

### 4.3 真实语料冒烟（手动，不入 CI）

对 `test_file/dro` 的 21 个文件逐个跑 `vgm_mixer_test <file> 1`（或 `--tracks`/较短渲染），确认：加载成功、轨道数符合芯片（OPL2 14 / OPL3 23 / DualOPL2 28）、`canEmitMidi` 为 yes、快照不再为空、无崩溃；记录汇总到调研文档"交付验证"一节。可选在应用中手动打开一首 OPL2 与一首 OPL3 看面板与 MIDI 列表（由你实际确认，和 S98 一样）。

## 5. CMake 与文档改动

- `plugin/CMakeLists.txt`：先以纯重构 `b1b25cb` 把三处重复的 VGM/S98 loader 源列表收敛为 `TOYBOX_SONG_LOADER_SOURCES`；DRO 只在那一份列表里追加两个文件，三个目标（`VGMToybox`、`vgm_mixer_test`、`vgm_chip_test`）自动共享。测试源列表加 `Tests/formats/DroLoaderTest.cpp`；`toybox_console_test` 注册两个 DRO 资产。
- 交付后更新文档：
  - `CODEBUDDY.md:171`（`Source/formats/` 列表加 `dro/`）；
  - `docs/desgin/midi-output-design.md:275,623,660`（DRO 不再列为不支持）；`:827` 是 2026-10-19 的历史决策行，原文保留，另在决策记录表顶部补一条 2026-12-28 的修订记录；
  - `docs/desgin/chip-decoder-modularization.md:37,255`（格式列表与 `VGMCommandReader` 行加入 `formats/dro`）；
  - `plugin/Source/midi/SongIr.h:180-183`（`ISongLoader` 注释）、`plugin/Source/backends/libvgm/SongIrLoader.h:14-21`（移除 DRO）；
  - 调研/设计文档回写里程碑状态与"实际落地与提案差异"（若有）。

## 6. 质量属性对照（`.codebuddy/rules/code-quality.md`）

- **§4 可扩展**：加 DRO = 新增 `formats/dro/` 两个文件 + `SongIrLoader` 一行 + 测试/资产 + CMake 源列表；不改解码器、MIDI、显示、UI。`Hardware → ChipSlot` 与 `Hardware → 路由` 各有一张集中的表，没有散落的 `switch`。
- **§13 单一来源**：`tickRate` 显式 1000；`totalTicks` 只在 loader 一处计算；DRO 路径规则全部收在 reader，Loader 不再重复解析；`OplDecoder` 的时钟由运行时装填，loader 不抄时钟数；UI 扩展名列表不新增第二处。
- **§12 跟实现不跟记忆/注释**：v0/v1 头注释与实现冲突时以 `droplayer.cpp` 与真实语料为准（调研 §2.1）；quirk 行号写入注释，测试锁住行为。
- **§9 重构不夹带行为变更**：若移动 `S98Test.cpp` 到 `Tests/formats/`，单独纯搬移提交并保持断言/输出集合不变；功能提交只做 DRO。
- **§7.5 核心断言、界面用眼睛**：reader/loader/映射全部可单测；界面复用既有 OPL 行绘制与 `captureState`，以 `vgm_mixer_test` 资产 + `vgm_app_test`/手动打开 DRO 核验，不新增像素断言。
- **§2 注释写为什么**：记录"为什么丢弃 selector 越界写"、"为什么 `totalTicks` 取流末尾"、"为什么镜像 v1 漏 escape 规则"等理由，引用被镜像的 libvgm 行号；不复述代码。

## 7. 长期迭代：格式扩展路径与覆盖目标

**一次交付（本 feature）**：DRO 可视化 / MIDI / FM 波形导出接入，见 §8 里程碑。

**长期覆盖目标（与本次交付分开）**：

| 格式 | 播放器现状 | 需要新增 | 预计涉及的新芯片 | 状态 |
|---|---|---|---|---|
| VGM/VGZ | libvgm `VGMPlayer` | 已有 loader | — | 完成 |
| S98 | libvgm `S98Player` | 已有 loader（`formats/s98`） | — | 完成 |
| **DRO** | libvgm `DROPlayer`（已注册） | `formats/dro` reader/loader + 表项 | 无（`ym3812`/`ymf262` 已存在） | **完成（`11300aa`）** |
| GYM | libvgm `GYMPlayer`（已注册） | `formats/gym` reader/loader + 表项 | 无（YM2612/SN76489 已有；按 GYM 实际设备表确认） | 未开始（下一候选） |
| SPC / GSF | 不在 libvgm，需要新后端（模拟器） | 新 backend + 格式/内存装载 + loader；芯片层新增 S-DSP / GBA APU | 有（新 `ChipKind`/decoder/plan） | 未开始（长期） |

**新格式接入清单（长期保持）**：① `formats/<fmt>` 实现 reader/`ISongLoader`（纯格式、可单测）；② `SongIrLoader` 按 libvgm `playerType` 加一行；③ 单测 + 可复现资产 + `vgm_mixer_test` 集成测试；④ 更新活文档。只有出现新芯片时才动 `chips/`、`ChipPlans`、`ChipWriteRouter` 与解码器测试；UI 与 MIDI 组装不应为格式改动。

## 8. 里程碑

基线（`master` `d40ff92`）：`ctest` 56/56，`vgm_chip_test` 1173 OK / 0 FAIL；本地真实 DRO 语料 21 个（不入 CI）。每个里程碑完成时回写本表状态并提交。

| 阶段 | 内容 | 可数验收 | 状态 |
|---|---|---|---|
| M0 决策 | 确认研究文档 §5 与本文 §10 的待定项（采样范围、范围边界、totalTicks、quirk 镜像、损坏输入、测试位置、资产范围、播放时长） | 决策记录写回本文 §10；无功能代码 | **完成**（D1–D8 均按推荐采纳） |
| M1 Reader | `formats/dro/DroCommandReader.{h,cpp}` + 单测（头/版本/硬件检测/初始化块/v0-v1 quirk/v2 延迟映射/损坏输入） | 新增 reader 断言全过；`vgm_chip_test` 0 FAIL；不涉及 libvgm / MIDI / UI | **完成**（`11300aa`；153 条新断言） |
| M2 Loader + 分派 | `DroSongLoader.{h,cpp}`；`SongIrLoader` 加 `FCC_DRO` 行；单测（槽位、路由/丢弃、`tickRate=1000`、`totalTicks`、输出序列）；CMake 源列表 | 合成 DRO 经 loader 得到期望的 `chips`/`writes`/`tickRate`/`totalTicks`；`vgm_chip_test` 全过且既有 1173 条不回归；`vgm_mixer_test` 对真实 `test_file/dro/sad.dro` 显示 `canEmitMidi yes`、`[4.8]` 有快照 | **完成**（`11300aa` + 纯重构 `b1b25cb`；`sad.dro` 快照 14 通道） |
| M3 资产与集成 | `tools/src/toybox_tools/assets/make_dro_song.py` 生成 `dro_opl3.dro`、`dro_dual_opl2.dro` 并入库；CMake 注册两个 `engine.dro*`；`PlaybackEngineTest` 更新 `expectsMidi` 与资产断言 | 两个资产在 `vgm_mixer_test` 中通过：期望音符/轨道数（23/28）/分组、`canEmitMidi` yes、快照合规、无 PCM 采样；`ctest` 58/58（56+2）；`vgm_chip_test` 全过 | **完成**（`11300aa`；`engine.dro`、`engine.dro-dualopl2` 均通过；`ctest` 58/58） |
| M4 真实语料与目视 | 21 个 `test_file/dro` 文件逐一手动冒烟（加载、轨道数、MIDI、快照、无崩溃）；应用中手动查看至少一首 OPL2 与一首 OPL3 的面板/MIDI（或 harness 快照） | 21/21 加载且 `canEmitMidi yes`、`[4.8]` 有通道快照、无崩溃；结果写入调研文档；目视由你确认（或记录无法自动验证项） | **完成**（自动化 21/21，结果见调研 §6；GUI 目视于 2026-12-29 由用户手动确认） |
| M5 文档与交付 | 回写调研/设计状态与差异；更新 `CODEBUDDY.md`、`midi-output-design.md`、`chip-decoder-modularization.md`、`SongIr.h`/`SongIrLoader.h` 注释；全量干净构建 + `ctest` | 文档无过时 "DRO 不支持"；干净构建通过；`ctest` 58/58；提交推送到 `feature/dro-visualisation` | **完成**（文档与 `ctest` 58/58；提交/推送见 §11） |

## 9. 风险与缓解

| 风险 | 影响 | 缓解 |
|---|---|---|
| 与 libvgm 的 DRO 解析细节不一致（版本启发式、v1 漏 escape、v2 检测、越界选择器） | 面板/MIDI 与听到的音乐不同（漏音、错轨、错音） | 所有 quirk 集中 reader/loader，逐条写单测并引用 `droplayer.cpp` 行号；用真实语料冒烟；`SongIrLoader` 按 libvgm 实际 playerType 分派 |
| DRO 头注释与实现不符导致照注释写错 | 全部文件头字段错位 | 以代码 + 语料字节为准，已实测记录在调研 §2.1；测试固定实际偏移 |
| 头部 `lengthMS` 与真实流末尾不同 | 若误用 `lengthMS` 作 `totalTicks`，MIDI 尾部音符被提前截断 | loader 用解析流末尾；单测构造两者不同的样本；调研记录 10/21 语料差异 |
| DualOPL2 无真实语料 | 双芯片映射/轨道错误可能到用户才发现 | 合成单元测试 + `dro_dual_opl2.dro` 集成资产；断言两颗 `id/instance` 与两组轨道 |
| 继承的 OPL3 4-op / OPL3 节奏 patch 限制 | 特定 DRO 的音色显示/导出不完整 | 明确列为非目标并记录；如需处理单独开题，不在本 feature 暗中修改 OplDecoder 行为 |
| 无循环点与 `hasLoopPoint` | 用户期待循环设置对 DRO 生效 | 与格式事实一致：`loopPointSeconds = -1`；测试仅验证不越界/正常结束 |
| 损坏文件越界 | 崩溃/内存错误 | reader 全部带边界检查，拒绝而非越界；损坏输入单测 |
| 播放时长与界面进度差异 | 进度条可能与实际音频尾部差数秒 | 已记录为 libvgm 播放行为，不在本 feature 修；决策 8 确认 |

## 10. 待确认决策（与调研 §5 对应）

| 编号 | 决策 | 推荐 | 结论 |
|---|---|---|---|
| D1 | "波表采样导出"对 DRO 的含义：仅现有 FM 整音/patch 波形导出；无 PCM 采样列表 | 确认无 PCM；FM 导出沿用现有路径 | **采纳**（FM 波形/整音导出沿用现有路径，采样列表对 DRO 为空） |
| D2 | 范围：仅 OPL2 / DualOPL2 / OPL3；不做 GYM；不修 OPL3 4-op / 节奏 patch | 接受 | **采纳**（继承限制写入风险与非目标） |
| D3 | `SongIr::totalTicks` 取解析流末尾，不取头部 `lengthMS` | 取流末尾 | **采纳**（单测锁定 header != stream 的场景） |
| D4 | 镜像全部 libvgm DRO 解析 quirk（含 v0/v1 漏 escape、v2 检测、越界写丢弃、按 EOF 不按 dataSize、regCmdCnt 边界）；越界读改安全拒绝 | 镜像 + 安全拒绝 | **采纳**（逐条单测 + 语料冒烟） |
| D5 | 损坏输入直接 `load()` 失败（`songIr = null`）而非尽量容错 | 直接失败并给出错误信息 | **采纳**（与 S98 一致；`error` 写入原因） |
| D6 | 格式 loader 单测放 `Tests/formats/`，并把 `S98Test.cpp` 单独纯搬移过去；或继续放 `Tests/chips/` | 新建 `Tests/formats/`（S98 纯搬移独立提交） | **采纳**（`9580fd6` 纯搬移） |
| D7 | 集成资产：`dro_opl3.dro`（v2+检测+port1+节奏）与 `dro_dual_opl2.dro`（v1+双芯片）；v0 仅单测 | 两资产 | **采纳**（`ctest` 56→58） |
| D8 | 播放时长（界面读头部 `lengthMS`）保持 libvgm 现状 | 保持现状，仅记录 | **采纳**（语料冒烟记录受影响文件，不改播放代码） |

## 11. 实际落地与验证（2026-12-28）

**提交**

- `9580fd6` refactor(test): move the S98 loader tests to Tests/formats（纯搬移）
- `b1b25cb` refactor(cmake): keep the song loader sources in one list（纯重构）
- `11300aa` feat(dro): read DOSBox Raw OPL streams into SongIr（reader/loader/分派/单元测试/资产/集成断言）
- 本文件与调研/活文档的状态回写（M5）

**与设计的差异**：`headerLengthMs()` 未暴露（无消费者）；`streamOrder` 只在发出的写上递增；CMake 改为单一 loader 源列表而非三处追加；S98 测试先纯搬移到 `Tests/formats/`。

**验证结果**

- `vgm_chip_test`：1326 OK / 0 FAIL（新增 153 条 DRO 断言；原 1173 条不回归）。
- `ctest`：58/58（含 `engine.dro`、`engine.dro-dualopl2`；资产断言覆盖 OPL3 检测、port-1 bank 音、节奏鼓、DualOPL2 两芯片音符、轨道数/分组、无 PCM 采样，以及通用 seek/loop/end/`[4.8]` 快照一致性与 MIDI 能力）。
- 真实语料 `test_file/dro` 21/21：加载成功、轨道数 14（OPL2）/23（OPL3）、`canEmitMidi yes`、快照 14/23 通道、无崩溃；详见 `docs/research/2026-12-28-dro-visualisation.md` §6。
- 资产 `dro_opl3.dro` 的 OPL3 `0xC0` 写 `0x3E`（左右输出使能 bit4/5）是必需的，否则 AdLibEmu OPL3 核输出为静音；原因已写在 `tools/src/toybox_tools/assets/make_dro_song.py` 注释里。

**自动化之外的目视确认**：自动化不启动窗口；用户已于 2026-12-29 手动打开 OPL2 与 OPL3 DRO，确认面板波形/按键/电平与 MIDI 列表正常。代码路径与 `vgm_app_test` 共享，`captureState` 在 `vgm_mixer_test` 中已按同协议验证。

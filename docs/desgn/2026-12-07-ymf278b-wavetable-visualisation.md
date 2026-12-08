# YMF278B（OPL4）波表可视化：24 个采样声部

> 2026-12-07。M1 / M1.5 / M3 已实现，M2 / M4 于 2026-12-08 挂起。**它的父设备不是“OPL4 的 FM 半”**——那半边是链接的 YMF262，见第二节与 M3。

## 一、为什么先做波表半

`test_file/YMF278B` 下共 **29 个 VGM**（根目录 23 + `MoonDriver_Demo_(MSX2+)` 6），其中 **25 首是波表曲**：这些曲子的音乐 **全部** 写在 port 2（波表文件），FM 半只有 55 条初始化写、**0 次 key-on**；波表半每首 314–17 502 条写。

两个例外，都是 MoonDriver 子目录里的：**05 encounter the unknown environment** 是唯一两半全开的曲子（FM 44 085 条写 / **10 641 次 key-on** + 24 个 PCM 声部），它才是 M3 的验收样本；4 个 `OPL3 Demo` 是 FM-only（0 条波表写）。

以 `03 Bad Luck ~Cool Stage` 为例：76.15 s、1 739 次波表 key-on、15 个 wave、14 个 slot。

旧实现把 YMF278B 的**父设备**当成 OPL3：`ChipPlans` 写 `{18,5,0}`、`ChipWriteRouter` 把 0xD0 全部送进 `OplDecoder`，而 `OplDecoder` 把任何非零端口都折成 1（`OplDecoder.cpp:437`）。于是 port 2 的波表寄存器被读成 OPL3 第二 bank，波表声部一条音符都没有。`PlaybackEngineTest.cpp:2280-2297` 早已把这个缺口记成 TODO。

## 二、libvgm 的真实拓扑

- `YMF278B` 父设备声明 **24 个通道 = 波表声部**（`ymf278b.c:168-171`）；
- FM 半是链接在它后面的 **YMF262 子设备**（`:178-183`），被 `isTrackDevice` 过滤掉（`LibvgmSongInstance.cpp:74-77`）。

阶段 1 只把父设备从“假 OPL3”改成“真波表半”；2026-12-08 的 M3 又把链接的 YMF262 接成了第二个组（18 FM + 5 鼓），见第五节。

## 三、阶段 1 的设计

| 层 | 内容 |
|---|---|
| 解码器 | 新增 `chips/Ymf278bDecoder`，24 个 voice，`ChannelKind::ymf278bPcm` |
| 端口 | 只认 port 2（3–5 是内存窗口）；port 0/1 明确忽略 |
| 寄存器 | `0x08–0xF7`：24 × 10 参数（wave 低/高、FN 低/高/OCT、TL、pan/key、5 个包络字节） |
| 键 | 参数 4 bit7 = key on/off；`keyOns` 计数 |
| 内存 | `0x84` ROM + `0x87` RAM（次级内存）；MoonSound 的 2 MB `yrw801.rom` 编进二进制，ROM 0–2 MB、RAM 2–2.625 MB |
| wave 头 | 12 字节 @ `wave*12`（wave ≥384 且 header≠0 时走 `header*0x80000 + (wave-384)*12`） |
| 样本 | `start` 24 位、`loop` 16 位、`end` 16 位反码（长度 `0x10000-end`）；8 / 12 / 16-bit |
| 音高 | `step = calcStep(OCT,FN)`（`ymf278b.c:463`）；`rate = step * streamRate / 65536`；周期由 `estimateCycleLength` 从样本量出，`hz = rate / cycle` |
| 无周期 | 4 个样本以下的 loop 视为噪声/一击；`isDrum = true`，note table 回 C4 触发 |
| 波形 | `ChannelState.wave` = 解出的样本；`sampleRate = rate`；`tableWave = false` |
| 计划 | `ChipPlans::ymf278b {24,0,0}`；`carriesFm` 不再包含它 |
| 行 | `LibvgmSongInstance` 给 24 个通道命名 `WT 1..24` |
| 路由 | `ChipWriteRouter` / `VgmSongLoader` / `MidiSequenceBuilder` 把 port 2–5 交给新解码器；`OplDecoder` 拒绝 port >1 |

## 四、里程碑

| # | 内容 | 可数验收 | 状态 |
|---|---|---|---|
| M1 | 波表解码器 + 24 行 + 波形 + 路由 | `03 Bad Luck` 显示 `WT 1..24`；前两个 key-on 在 0.03 / 0.24 s；每行有波形 | **完成** |
| M1.5 | 0x87 RAM + 内嵌 YRW801 | MoonDriver 05/06 的 WT 行出现真实波形；06 的 `WT 6` 使用 RAM 样本 | **完成**（2026-12-08） |
| M2 | 真实音高 | 不再用 C4 回退的行数下降；同一 wave 在不同 FN/OCT 下的音高差可用采样周期解释 | **挂起**（2026-12-08 业主决定不再要求；见 §6.1） |
| M3 | FM 子设备成为轨道 | `opl4.vgm` 的 `FM 1` / `FM 10` 音符回到断言；18 FM + 5 鼓行 | **完成**（2026-12-08） |
| M4 | 真实曲目验收 | 05/06 的 WT 与 FM 各自成组；WT1 独奏只有 PCM、FM1 独奏只有 FM | **挂起**（2026-12-08 业主决定不再要求；已完成的部分见 §5） |

## 五、已实测的验收

`03 Bad Luck ~Cool Stage`（2 s 窗口，MIDI `--notes`）：

```
WT 1  0.03:60, 0.24:60
WT 2  0.43:60
WT 3  0.63:60
...
WT 9  1.83:60
WT 18 G#3（一个能测出周期的样本）
```

截图：`build/shots/opl4-03.png`（harness `shot`，1500×1400）。24 行均为 `WT n`，每行有键位/波形；旧的 `FM 1..18 / Ch 19` 不再出现。

单元测试：`testYmf278bWavetableVoice` 与 `testYmf278bRamWave`（`ChipDecoderTest.cpp`）：前者用 12 字节头 + 100 样本 8-bit 方波断言 441 Hz、波形长度、gate 和 key-off；后者把 wave 384 的 12 字节头放在 RAM 偏移 0、样本起点 `0x201200`，断言它从 0x87 图像里读出 100 样本与 441 Hz。`ctest` 55/55。

**MoonDriver 05/06（2026-12-08）**：两首都需要 MoonSound 的 `yrw801.rom`，06 还上传 640 KB 的 0x87 RAM。内嵌 ROM 与 RAM 接通后，05 的 `WT 1` 显示 `G#6` 带波形，06 的 `WT 6` 显示 `G#0` 的自定义 RAM 样本；音频轨道的 `--tracks` 也确认多条 WT 行有非零 RMS。

**两设备布局（M3，2026-12-08）**：05 的 18 FM + 24 PCM 现在分成两组：父设备 `WT 1..24`（YMF278B），链接子设备 `FM 1..18 + Bass Drum..Hi-Hat`（YMF262），共 47 行。`ChipWriteRouter` 把 `0xD0` 端口 0/1 交给子 `OplDecoder`，端口 2–5 交给父 `Ymf278bDecoder`；`LinkedDeviceKind::extraVoices` 让 WT 轨独奏 suspend/mute FM、FM 轨独奏 mute PCM。05 的实测：`WT 1` 独奏 rms 0.0546，`FM 1` 独奏 rms 0.00938，全混音 0.09431；`--notes` 中 FM1/FM10 与 WT 行各有自己的音符。06 没有 FM key-on，47 行里 FM 组静音，WT 组照常。

**全部素材的批量检查（2026-12-08，M4 收口前的最后一次测量）**：29 个文件逐个用 `vgm_mixer_test --notes` 载入，**29/29 行结构正确**（24 WT + 23 FM）。25 首波表曲都在 WT 行出音符；4 个 `OPL3 Demo` 出 16–18 个 FM 行；05 出 14 个 WT + 16 个 FM 行；06 出 8 个 WT、0 个 FM，与它没有 FM key-on 相符。

**这份数字只是下限**：`dumpTrackNotes` 对每轨固定只录 2.0 秒（`PlaybackEngineTest.cpp:399`），`--notes` 的 seconds 参数只影响音频统计、不影响音符清单，所以“整首有多少行出音符”从未被测过。M4 因此没有可数的收口依据——它被挂起而不是被标成完成，原因就在这里。

## 六、已知限制

1. **多数长采样音高回退 C4（挂起）**：这些是录音样本，loop 里没有可测周期，`estimateCycleLength` 返回 0，行上标 C4 只表示“无音高触发”，不是量出了 C4。2026-12-08 业主看过素材后认为效果已经足够，M2 不再要求。**重新打开的触发条件**：有人指出某首具体曲子音高明显不对——那时先拿样本根音或更合适的测量窗口验证，不要先动 `estimateCycleLength`。
2. **波形行很密（随 M2/M4 挂起）**：样本可达 36k 点，行宽只有 ~100 px，远看是一条线；导出仍是完整样本。是否改画循环窗口没有决定。
3. **5 行节奏组**：OPL4 行里不再有它们；OPL3 的节奏组仍按 `docs/memo/2026-12-07-the-opl3-rhythm-nobody-plays.md` 挂起。
4. **YRW801 的发行权**：这份 2 MB ROM 是 Yamaha 的第三方素材，已按用户要求编进二进制；把它随 `dist` 分发前需要确认授权。代码只负责把它从 `Yrw801Data` 交给音频与解码器。

## 七、一句话

> **OPL4 现在是 47 行：24 个采样声部 + 18 FM + 5 鼓，两半各成一组、各自可独奏。**
> **音高不追到样本根音（M2）与整曲验收（M4）已于 2026-12-08 由业主收口——挂起不是“没做”，是“决定不做”，理由写在第 6 节。**

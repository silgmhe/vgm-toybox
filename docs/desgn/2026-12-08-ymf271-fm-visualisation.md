# YMF271（OPX）的 FM 整音波形

> 2026-12-08。回答「OPX 的 12 行什么时候能像 OPM/OPL 那样画出整个音符」。
>
> 结论：**sync 0 / 2 的组现在有整音波形**，走的是和其它 FM 芯片同一条路——抓 `VoicePatch`，用内核自己渲染。
> sync 1 的整音波形不做，sync 3 的四路采样仍是一击（理由见 §5、§6）；PCM 行只改名、不做波形。

## 一、芯片：四种模式，按组切换

12 个 group，每组 4 个 slot，组的 sync 模式决定这 4 个 slot 是什么（`ymf271.c:1367-1405`、写 `0x00|group` 到 port 6）：

| sync | 4 个 slot | 输出路径 |
|---|---|---|
| 0 | **1 个 4 算子 FM 声部** | `ymf271_update` case 0 |
| 1 | 2 个 2 算子 FM 声部（bank 0/2、1/3 各一对） | case 1 |
| 2 | **3 算子 FM + 1 个 PCM slot** | case 2 |
| 3 | **4 个独立 PCM slot** | case 3 |

sync 是寄存器写出来的，运行中可以变；**同一个 group 不是「一条 FM 通道」或「一条 PCM 通道」，它此刻是什么由这个字节决定。**

## 二、22 首测试素材的实际情况

`test_file/YMF271` 的 22 首全部是同一个驱动、同一套布局：

```
groups:  0 1 2 3 4 5 6 7 8 9 10 11
sync:    3 0 0 0 3 0 0 0 3 0  0  0
```

- **groups 0/4/8 = sync 3**，即 **12 个 PCM slot**；**其余 9 组 = sync 0**，即 **9 个 4 算子声部**；
- 全库只写过 `sync=0`（198 次）与 `sync=3`（66 次），**没有 sync 1/2**；
- 每首都带 `0x67` type `0x85` 的 ROM 块（180–421 KB）。**内核在 `mem_base == NULL` 时连 FM 组都直接静音**（`ymf271.c:791`），所以这份 ROM 不是可选的；
- 以 `01 Title Demo` 为例：FM key-on 810、PCM key-on 826；FM 组用到的算法只有 0/2/3/6/10/12/15，波形只选 0 与 7；
- 驱动每键一次都重写整套 4-slot 参数：`0xD/0xE`（输出电平）、`0x4`×4（TL）、`0xC`（算法）、`0x1/0x2`（LFO）、`0xB`×4（波形+反馈）、`0x3`×4（multiple+detune）、`0x5..0x8`×4（包络），最后 `0x9/0xA` 音高。

**所以行名不能说谎**：12 行里 9 行是 FM、3 行是 PCM，而它们都叫过 `FM n`。

## 三、实现

| 层 | 内容 |
|---|---|
| 共享表 | 新增 `chips/Ymf271Tables.h`：pow/multiple 表、`fm_tab`、载体表、`slotHz()` 与它的反函数 `frequencyWord()`。解码器与渲染器读同一份，避免两个答案 |
| 解码器 | 每个 slot 保存 15 个寄存器字节；`capturePatch` 输出「sync 字节 + 每个 bank 15 个寄存器」，键位清零；`channelState` 在寄存器变化时重建并缓存 patch（`Group::version`），行只在 patch 身份变化时重绘 |
| 型号 | `ChipModel::ymf271`：`deviceIdFor → DEVID_YMF271`、`clockFor = 16934400`、`noteRateFor = 16934400/384 = 44 100`、`fmOutputBits = 14`（实测峰值 0.250@16 位） |
| 驱动 | `kOpxDialect`：`init` 什么也不做（sync 在 patch 里且必须最先写，因为核心只对「已知模式」的组复制 synced 寄存器）；`noteOn` 先写 `0xA` 再写 `0x9`（`0x9` 会锁存整个频率字），然后写 bank 0 的键位；`noteOff` 清同一个键位；`afterPatch` 为空（输出电平在 patch 的 `0xD/0xE` 里） |
| 端口 | `VoicePatch` 的端口从「bit 8 一位」推广到 bits 8–10，因为 OPX 有 4 个算子 bank 加 PCM/定时器文件；按键的 bank 取 patch 里**最小的端口**（OPX 的 sync 字节在 port 6，不可能按键） |
| 音高 | **载波的 multiple 参与基频**，所以 `load` 从 patch 的算法与各 bank 的 TL 里挑出「最响的载体」（与解码器同一条规则），把它的 multiple 交给方言；`noteOn` 用 `frequencyWord` 反算 fns/block |
| 速率 | **OPX 内核没有重采样器**：`ymf271_update` 每个输出样本只前进一步，LFO 还硬编码除了 44 100（`ymf271.c:623`）。所以它固定跑在 `clock/384`，`rate()` 如实返回 44 100，面板与导出按这个速率重采样；面板的 `noteWaveformRate` 从常量改成 `voiceDriver->rate()` |
| 行名 | `prepare()` 把 `SongIr` 的解析提前到 `enumerate()` 之前，`describeSong` 扫 `0xD1` 的 sync 写，按 kind 命名：`FM 1..9` / `PCM 1..3` |

## 四、里程碑

| # | 内容 | 可数验收 | 状态 |
|---|---|---|---|
| M1 | sync 0/2 组的整音波形 | `01 Title Demo` 的 9 个 FM 行有波形、音符名与 `--notes` 一致；`fmOutputBits` 实测 14 | **完成**（2026-12-08） |
| M2 | 行名按歌曲的 sync 区分 FM/PCM | `01 Title Demo` 显示 `PCM 1/2/3` 与 `FM 1..9`；`08 Destruction Mission` 同样 | **完成**（2026-12-08） |
| M3 | 单元测试 | `testYmf271ReachesFullScale`（峰 1.000）、`testYmf271RequestedPitchIsWhatComesOut`（440 → 440，核心 44 100）、`testOpxCapturePatch`（sync 字节在前、4×15、无键位、sync 3 拒绝、sync 2 只取 3 bank） | **完成**（2026-12-08） |
| M4 | PCM 半的真实波形 | 用 `0x85` ROM 量周期、画采样、标真音高 | **未开始**（见 §6） |
| M5 | sync 1（一个 group 两个声部） | 两路的 patch 与两行/一行的显示规则；目前 `capturePatch` 明确返回 false | **未开始**（见 §5） |

当前基线：`ctest` 55/55；`01 Title Demo` 面板实测 6 条 FM 行各渲染 **70 560 样本 @ 44 100**（1.6 s）。

## 五、sync 2 已支持，sync 1 不做

- **sync 2（3 算子 FM + 1 个 PCM）已经支持**：`capturePatch` 取 bank 0–2，sync 字节在前；第四个 slot 是采样，本来就不属于这个 patch，它的按键仍按 PCM 一击处理。**但没有一首真实曲目用它**，所以只有单元测试覆盖「patch 的形状」（`testOpxCapturePatch` 的 sync 2 段），没有内核级的渲染断言——这份支持目前是「读懂了内核 + 能被单测调用」，不是「听过」。
- **sync 1 不做**：它是一个 group **两个声部**（bank 0/2 一对、1/3 一对，各有自己的算法与键位）。我们的行模型是「一行 = 一个 group」，一个 patch 描述不了两路，硬做会把第二路画成第一路的音色——那是错的图，不是缺的图。所以 `capturePatch` 对它明确返回 false，行回退成一周期形状（和没有音符时一样）。

## 六、已知限制

1. **PCM 的 3 行只有 C4 一击**（`ChannelKind::adpcmDrum`、80 ms 门），没有波形。要做真波形需要 `0x85` ROM、start/end/loop 与 `srcnote/srcb/fs`，工作量与 OPL4 的波表半相当。
2. **patch 在键开时抓取**：之后对 `0x4`（TL）的动态写入（这 22 首里 TL 写了数千次）不进波形。与 OPM/OPN 的既有取舍一致。
3. **MIDI 能力位仍是「12 路旋律」**：PCM 组在 MIDI 里发 C4 音符（`ChannelPlan` 是每芯片一张表，无法按歌曲区分组）。
4. **行在无音符时回退成一周期形状**：这是所有 FM 芯片共用的既有行为（`KeyboardRowPaint` 用 `voicePatch` 是否为空决定），不是 OPX 特有。

## 七、一句话

> **9 个 4 算子组现在画的是内核渲染的整个音符，3 个 PCM 组如实叫 PCM——这一版不再假装 12 行都是 FM。**

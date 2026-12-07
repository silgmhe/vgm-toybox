# OPL3 节奏组挂起了：204 首素材，没有一首打开它

> 2026-12-07。用户决定：**暂时找不到用 OPL3 节奏组的曲子，记录后跳过。**
>
> 和 4-op 那份备忘录一样，目的不是讲故事，而是**下一次回来能在十分钟内接上**。

## 一、为什么挂起（一句话）

**没有可对照的素材。** 本机 `G:\VGM` 下 1 593 个 VGM/VGZ 里，真正写 `0x5E`/`0x5F` 的 OPL3 曲目有
**200 首**（177 首 Tokimeki + 23 首其他）；仓库另有 **4 首**（含下面第二部分的 Nectaris）。
**这 204 首没有一首**把 `0xBD` 的 bit5 置 1：

| 统计 | 结果 |
|---|---|
| `G:\VGM` 的 `0xBD` 取值 | `0xC0` × 179，`0x00` × 23 |
| 仓库 4 首的 `0xBD` | 全部 `0xC0`，且都只写一次 |
| 节奏模式至少开过一次 | **0 首** |
| `0x104` 非零（4-op） | **0 首** |
| YMF278B（OPL4）的 FM 半 | **0 个文件** |

没有一首能让那 5 行响，也就没有“改完是对是错”的判定依据。4-op 也是这样挂起的，见
`docs/memo/2026-11-28-the-4op-question-is-parked.md`。

## 二、用户新加的 `01 Title.vgz` 不是节奏组样本（它是 FM 鼓）

`test_file/ymf262/01 Title.vgz` = **Nectaris（ネクタリス）Title**，Windows 9x，1997，June Chikuma。
VGM 1.51，YMF262 clock 14 318 180，10.65 s，5 374 条寄存器写，442 次 key-on，18 个通道全用。

| 事实 | 值 |
|---|---|
| `0xBD` | **只在 0.000 s 写一次，`0xC0`** → 节奏关，LFO 颤音/震音深度都开 |
| `0x104` / `0x105` | `0x00` / `0x01`（无 4-op，newm 开） |
| ch6 / 7 / 8 | 25 / 22 / 24 次 key-on，`0xB0` 写 76 / 67 / 73 次 → **普通旋律通道，不是被借用的鼓** |
| PCM / data block | 无；命令只有 `0x5E`/`0x5F` 和等待 |

听感上的“鼓”是**固定音高的短门 FM 音色，被通道分配器轮流写到 17 个旋律通道上**：

| 层 | fnum / block | 频率 | 门长 | 音色签名 | 次数 | 间隔 |
|---|---|---|---|---|---|---|
| 低频打击 | `0x287` / 1 | 61.4 Hz | 13 ms | fb 4、wave 2/0、TL 4/0 | 28 | 约 353 ms |
| 中频打击 | `0x287` / 4 | 490.8 Hz | 13–22 ms | fb 7、wave 0/2、TL 0/2–7 | 112 | 约 176 ms |

（“底鼓/军鼓/踩镲”是推断；固定音高、短门、节拍网格、同音色跨 17 通道复用是测出来的。）

用户导出的 `YMF262_FM-12_2026_1107_200500.wav` 是 **FM 12 = 通道 11**（命名规则
`LibvgmSongInstance.cpp:733` 的 `channel + 1`）：48 kHz 单声道 1.631 s，只有一次起音，峰值 0.125，
频谱重心 654 Hz，60 ms 后已静音——对应 490.8 Hz 那个短门音色，不是持续音。

**所以这首曲子验证的是“FM 鼓已经在旋律行上发声并可视化”，验证不了节奏组。**

## 三、代码现状

### 已经完成的（18 行旋律）

| 项 | 位置 |
|---|---|
| 13 条寄存器 patch（8 算子 + `0xE0`/`0xE3` + `0xC0` + `0x08` + `0xBD`） | `OplDecoder.cpp:1113-1167`；断言 `ChipDecoderTest.cpp:8284` |
| 两个算子的波形都进 patch（载波不再丢） | `VoicePatch.h` 的 `opWaveform`；同上测试 |
| 芯片级状态（`0x08` bit6、`0xBD` bit7/6） | `OplDecoder.cpp:1158-1160`；`FmLevelTest.cpp` 颤音深度测试 |
| 第二 bank（`0x5E`/`0x5F` → 通道 9–17） | `VgmSongLoader.cpp:100`；`ChipDecoderTest.cpp:1451` |
| 音高除数 **288** | `FmVoiceDriver.cpp:542`；440 Hz 测试 `FmLevelTest.cpp:252` |
| 端口由寄存器自己的 bit8 决定 | `FmVoiceDriver.cpp:749` |
| 电平 **16**（实测 0.1182） | `VoicePatch.h:186-192` |
| 18 行 + 5 行规划 | `ChipPlans.cpp:31` `{ 18, 5, 0 }` |

`ctest` 55/55，`dist` 已包含这些代码。

### 没完成的（5 行节奏）

| 位置 | 状态 |
|---|---|
| `rhythmWrite` 记录上升沿、`rhythm[]` 门 | **已有**，且与变体无关：`OplDecoder.cpp:339-368` |
| `channelState` 给 18–22 行 gate / present | **已有**：`:892-929` |
| `isDrum` 对 18–22 返回 true | **已有**：`:973-982` |
| `capturePatch` 的 OPL2 鼓分支 | **显式排除 OPL3**：`:1041` |
| `capturePatch` 的旋律分支 | **拒绝通道 ≥ 18**：`:1114` |
| 结果 | 18–22 行拿不到 patch，面板回退到合成单周期（不是真鼓） |
| one-shot 的 dialect 选择 | **只认 OPL2**：`FmVoiceDriver.cpp:723-732`；OPL3 鼓 patch 会被当旋律音按 `hz=0` 去 key 通道 0 |
| `0xBD` 的 LFO 深度 | init/noteOn 只写 `0x20 \| trigger`，会清掉深度：`:627-638` |
| 鼓 patch 的 `0xE0` 波形 / BD 的 `0xC0` | OPL2 分支没有拷贝：`OplDecoder.cpp:1094-1097` |
| D3（未开节奏时隐藏 5 行） | **未实施**，5 行始终显示 |

## 四、已经证清的规则（回来时直接引用）

`nukedopl3.c` 的节奏映射与 OPL2 **完全一致**，现有 `kDrums` 表可以复用：

| 事实 | `nukedopl3.c` |
|---|---|
| bit0 HH → ch7 slot0；bit1 CYM → ch8 slot1；bit2 TOM → ch8 slot0；bit3 SD → ch7 slot1；bit4 BD → ch6 两个 slot | `:782-827` |
| 节奏模式下 ch7/ch8 的两个 slot 都不被调制，直接输出；**ch6（BD）仍按 `alg`/feedback 连线** | `:884-905` |
| 波形寄存器 `0xE0` 参与合成（`newm == 0` 时截成两位） | `:707-714` |
| 进入节奏模式时 `chtype = ch_drum`，`muted = 0` | `:766-777` |

**OPL3 与 OPL2 鼓在代码上的差异是四项**：model 必须是 `ymf262`、要拷贝 `0xE0` 波形、BD 要拷贝 `0xC0`、
`0xBD` 要保留 LFO 深度；此外电平/长度必须重新实测，不能沿用 OPL2 的 `trim 1.0` / `0.30 s`。

## 五、拿到真曲子后的第一步（不要跳）

1. **先找歌，不要先改代码。** 判据只有一条：解压后存在 `0x5E BD xx` 且 `xx & 0x20`，
   或者 `0x5F 04 yy` 且 `yy ≠ 0`（4-op）。`G:\VGM` 已扫完，没有；需要外部素材（VGMrips 等）。
2. **先测量**：确认 bit5 是哪一次写开的、哪几个 trigger 位在响、ch6–8 的算子寄存器与
   `0xA6/0xA8`、`0xB6/0xB8` 是否在写。没有这些，实现只能靠猜。
3. **先写合成流的断言，再写产品代码**：`0xBD = 0x30`（节奏开 + BD）应让第 19 行拿到 patch，
   `model == ymf262`、`triggerMask == 0x10`，并且渲染结果非零；再补 SD/TOM/CYM/HH。
4. **最后才测电平与长度**：用 `noteWave::render` 量一个 OPL3 鼓的峰值，定 `trim`；
   `lengthSeconds` 用衰减实测，不从 OPL2 抄。

## 六、一句话

> **OPL3 缺的不是代码，是一首能让那 5 行响的曲子。**
> 在没有对照组之前改鼓 patch，就是 OPL2 鼓那四轮的原样重演——所以这次先挂起。

**附**：设计文档 `docs/desgn/2026-11-28-opl3-visualisation.md` 的第二节与第八节写于
`0c4e6f1` 之前，仍说“`capturePatch` 里没有 OPL3 这一支”；现状以本备忘录第三节为准。

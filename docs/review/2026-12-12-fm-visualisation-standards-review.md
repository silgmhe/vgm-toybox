# FM 可视化 feature 审查（规范 / 可读性 / 文档一致性）

> 分支 `review/fm-visualisation`，审查时与 `feature/fm-visualisation` 同一提交 `12577f3`。
> 相对 master：**197 个提交、132 个文件、+17 942 / −662 行**。
> 本轮深审：**OPX（YMF271）六个提交**（`87bbd03` `ef64b01` `682894c` `8333c8d` `2cd20c4` `12577f3`，合计 +2 185 行）
> 及其与静音、面板、导出、文档的接缝；其余 191 个提交做结构与规范扫读。
>
> 结论：**逻辑与注释质量高于本仓库平均，但有 1 处调试代码进了 `dist`，1 处违反仓库自己写的维护政策，
> 以及 5 处「同一事实两个写者」。规范类问题集中在最近一轮（OPX）的收尾没有扫干净，不是设计问题。**
>
> **已按本文件修复：`2f21808`（16 文件，+446/−194），`ctest` 55/55，`dist` 重建。** 逐条状态见下表，
> 验证方法见 §九。

## 修复进度

| 编号 | 内容 | 严重度 | 状态 |
|---|---|---|---|
| P0-1 | `DBGPW` 调试打印进入产物（`dist` 已含该字符串） | 阻塞 | ✅ `2f21808` |
| P0-2 | 三个 vendored 补丁，但没有 `libs/libvgm/PATCHES.md`；政策文件仍写「目前：无本地补丁」 | 阻塞 | ✅ `2f21808` |
| P1-1 | `FmVoiceDriver.cpp` 尾部四处缩进错 + 文件无结尾换行 | 高 | ✅ `2f21808` |
| P1-2 | `Ymf271Decoder.h` 类注释仍写「sync 3 = 80 ms one-shot」「sync 2 的 PCM 槽不解码」 | 高 | ✅ `2f21808` |
| P1-3 | OPX 行名有两处实现（`LibvgmSongInstance.cpp:746` / `LibvgmTrackPlayer.cpp:1072`） | 高 | ✅ `2f21808`（`opx::rowName`） |
| P1-4 | 设计文档 §七/§八 与 §8.8 自相矛盾（M5 已落地但仍写「未动工」「仍是 C4 一击」） | 高 | ✅ `2f21808` |
| P1-5 | 设计文档 M2 行的 rms 已被 M5 作废（写着独奏 `1-1` → 0，实际 0.0327），与 §6 的同一首歌冲突 | 高 | ✅ `2f21808`（M2 标注作废、指向 §6 口径） |
| P2-1 | OPX 时钟常量有 4 个生产写入点（解码器两个、`noteRateFor`、`clockFor`） | 中 | ✅ `2f21808`（`kOpxClock`） |
| P2-2 | 方言选择是 5 层嵌套三元，加一族要插在链条中间 | 中 | ✅ `2f21808`（`kDialects` 表） |
| P2-3 | 面板预算按 `channel >= 9` 分「两半」，48 行芯片上含义不成立 | 中 | ✅ `2f21808`（奇偶分半，`panelClockFor`） |
| P2-4 | 「最响的载体」这条规则在解码器与驱动各实现一次 | 中 | ✅ `2f21808`（`opx::bestCarrierBank` + `isSilentOperator`） |
| P2-5 | 死代码：`Ymf271Decoder::Channel` 枚举（12 通道）、`Impl::now`、`applySlot` 的 `time` 参数 | 中 | ✅ `2f21808` |
| P2-6 | `kRows = 48` 与 `opx::kSlots` 两个常量；`ChipPlans` 的 48 没有任何断言绑到解码器 | 中 | ✅ `2f21808`（`testOpxPlanMatchesRows`） |
| P2-7 | `testOpxPcmIsAOneShot` 名字与行为相反（已改成跟随键关） | 中 | ✅ `2f21808`（`testOpxPcmFollowsTheKey`） |
| P2-8 | `KeyboardRowPaint.cpp:372` 的 `"MOD"` 绕过语言包（`AUDIO`/`MASTER` 都在 `en.lang` 里） | 中 | ✅ `2f21808`（定为角色缩写，注释写明理由） |
| P2-9 | 两处新增的连续空行（`Ymf271Decoder.cpp:320-321`、`:409-410`） | 中 | ✅ `2f21808`（另清掉 `LibvgmTrackPlayer.cpp` 四处同类） |
| P2-10 | `ChipDecoderTest.cpp:3052` 语句与右花括号同行 | 中 | ✅ `2f21808` |
| P2-11 | `midi-output-design.md` 内部矛盾：`:448` 写 0–47，`:735` 写「旋律 ×12」；`:985` 仍提「PCM one-shot」用例 | 中 | ✅ `2f21808` |
| P3-1 | `isCarrier` 里 `bank >> 1` 是「对内的位置」不是「对号」，与 `keyBankOf` 的 `bank & 1` 并列读起来像 bug | 低 | ✅ `2f21808`（`positionInPair`） |
| P3-2 | `singleSlotMuteOptions` 的边界写 `< 64`（位数）而不是槽数 | 低 | ✅ `2f21808`（`opx::kSlots`） |
| P3-3 | `sampleFor` 的 `count < 16` 阈值没有注释 | 低 | ✅ `2f21808` |
| P3-4 | `FmVoiceDriver.h:28-29`「OPN 与 OPM 有五处差异」——现在有七种方言 | 低 | ✅ `2f21808` |
| P3-5 | 「16-bit scale 以前在这里」这类墓碑注释 | 低 | ✅ `2f21808` |
| P3-6 | `ChipDecoderTest.cpp` 已到 9 038 行 | 低 | 记录，未改 |
| — | `kOneShotNote` 这个名字偏了（现在是「测不出音高的触发音」） | 低 | **不改**：五个解码器同名，跨芯片约定 |


## 一、审查范围与方法

### 1.1 深审（逐 hunk）

| 文件 | 性质 |
|---|---|
| `plugin/Source/chips/Ymf271Tables.h`（新，173 行） | 共享表、`frequencyWord`、行↔槽换算 |
| `plugin/Source/chips/Ymf271Decoder.{h,cpp}`（新 804 行） | 48 槽解码器、PCM 采样测量 |
| `plugin/Source/backends/libvgm/FmVoiceDriver.cpp`（新 1 049 行，其中 OPX 约 200 行） | OPX 方言、`opxCarrierMultiple`、速率例外 |
| `libs/libvgm/emu/cores/ymf271.c`（+121） | 48 通道、`SlotMute`、整组跳过 |
| `libs/libvgm/emu/EmuStructs.h`、`player/vgmplayer.cpp`（+8 / +23） | `DEVRW_SLOTMUTE`、`RefreshMuting` 特例 |
| `plugin/Source/backends/libvgm/LibvgmMuteIsolation.h`（+78） | 行号→槽号掩码 |
| `plugin/Source/backends/libvgm/LibvgmSongInstance.cpp`（+210） | 行名、解析顺序 |
| `plugin/Source/backends/libvgm/LibvgmTrackPlayer.cpp`（+392） | 快照、面板波形预算、导出速率 |
| `plugin/Source/playback/WaveExport.cpp`、`ChipState.h`、`ChipTypes.h`、`KeyboardRowPaint.cpp` | `audible` 从解码器走到导出门槛与 `MOD` |
| `plugin/Tests/ChipDecoderTest.cpp`、`FmLevelTest.cpp` | OPX 用例 |
| `docs/desgn/2026-12-08-ymf271-fm-visualisation.md`、`docs/desgin/midi-output-design.md`、`docs/desgin/maintenance-policy.md` | 文档一致性 |

### 1.2 扫读（不逐行）

其余 191 个提交（OPL2/OPLL/OPL3/OPM/OPL4/NSF/VRC7）只看：新文件规模、是否有第二份表、
是否有调试残留、是否有字面量颜色、`if/for` 是否缺花括号、文档里程碑与代码是否对得上。

### 1.3 基线

- `ninja -C build` 无警告级错误；`ctest --test-dir build --timeout 400 -j 4` → **55/55 通过**（本轮实测）。
- 工作区干净（只有未跟踪的 `.vscode/`）。

### 1.4 本轮没有验证的

- 没有听音频，没有跑面板截图（本轮是规范审查）。
- 191 个提交里的 OPL/NSF 部分没有逐行复核；本文件不对它们下结论。
- 「`MOD` 行拖不出文件」这类交互已由之前的 harness 断言覆盖，本轮不重复。

## 二、值得保留的做法

先记四条，因为它们在修复时最容易被顺手改掉。

1. **每个非显然的数字都写明出处**。`Ymf271Tables.h:35-58` 把 `pow_table` / `multiple_table` /
   `pcm_tab` / `fm_tab` 的 `ymf271.c` 行号写进注释；`kCarriers4/2/3` 还写了「从 switch 的 `outputN =`
   读出来」的方法。这是第 12 条（位宽去实现里读）最完整的一次执行。
2. **同一张表只写一次，两个消费者共享**。`Ymf271Tables.h:10-19` 明确说「渲染器若再抄一份
   `pow_table`，两份只会在有人修其中一份之前保持一致」——这正是第 13 条的语言。
3. **`audible` 是 patch 的属性，不是按键的瞬间状态**（`ChipTypes.h:158-165`）。这一句把「调制器
   在音符之间也标 MOD」和「采样行在两次击之间仍可拖拽」两个看似矛盾的行为统一了，也解释了为什么
   拖拽门槛可以读它。
4. **改错的地方留下了症状描述**。`LibvgmMuteIsolation.h:121-127` 与设计文档 §二.4 都记着「行 3
   打成了槽 3，症状只有静音」。第 12 条「自洽的错值更难发现」在这里有实例。

## 三、阻塞项

### P0-1 调试打印进了产物

```555:565:plugin/Source/chips/Ymf271Decoder.cpp
	if (port == 4)
	{
		{
			static int dbg = 0;

			if (dbg < 24)
			{
				++dbg;
				std::printf ("DBGPW t=%u reg=%02X val=%02X\n", w.sampleTime, w.reg, w.value);
			}
		}
```

`port == 4` 是 PCM 寄存器文件，每首歌开头都会写十几次；计数器是函数内 `static`，所以**整个进程**打印
24 行（跨实例共享，也就顺带成了两个解码器之间的共享可变状态）。

证据（本轮实测，不是推断）：

```
build/plugin/vgm_mixer_test.exe "test_file/YMF271/01 Title Demo.vgz" 1 44100 | grep -c DBGPW
24
```

而且是**发布进 `dist` 的**：

```
grep -c DBGPW dist/Standalone/VGMToybox.exe   → 1（字符串在二进制里）
```

同类残留只有一个（`git diff master..HEAD | grep '^+.*std::printf'` 只命中这一处），所以是清理时漏了
这一块，不是习惯问题。

修法：删掉整个 `{}` 块；`<cstdio>` 也不要补——这个文件本来不该有 `printf`（它现在能编译，是靠
`Ymf271Decoder.h` → `IChipDecoder.h` 的传递包含，这本身也是不该依赖的）。

验证：`grep -c DBGPW dist/Standalone/VGMToybox.exe` 应为 0；`vgm_mixer_test ... --notes` 的 stdout
只剩行表。

### P0-2 vendored 补丁没有登记，政策文件还是旧结论

`docs/desgin/maintenance-policy.md:22` 写的是硬性要求：

> **本地补丁**必须记录在 `libs/libvgm/PATCHES.md` ✓（**目前：无本地补丁** ✓ —— 一旦新增，
> 同一提交里补上这个文件 ✓）

现状：

- `libs/libvgm/PATCHES.md` **不存在**；
- 而本 feature 改了 vendored 树的**三处**：`emu/cores/ymf271.c`（48 通道 + `SlotMute` + 整组跳过）、
  `emu/EmuStructs.h`（`DEVRW_SLOTMUTE`）、`player/vgmplayer.cpp`（`RefreshMuting` 的 `DEVID_YMF271`
  特例）；
- 这是 `libs/libvgm/emu/cores/` 的**第一个会改变行为的本地补丁**：此前只有 RF5C68 调查期的**临时
  调试插桩**，并在 `7eca176` 里全部回退（提交说明：「a half-working instrument in a vendored core
  is worse than none」）。所以「本地补丁为无」在此之前是真的，这次开始不是了。

为什么这条比 P0-1 重要：政策文件存在的目的是「下次同步上游时知道要重打什么」。现在下次同步会把
三处改动静默覆盖：`DeviceChannels` 回到 12，48 行的静音掩码全部打空——**症状是「独奏不静音、
别的声部串进来」，而编译和 55 条测试都可能是绿的**（测试跑的是我们自己的构建）。

修法：新增 `libs/libvgm/PATCHES.md`（每条：文件、行、改了什么是、为什么、上游若接受就删掉），
并把 `maintenance-policy.md:22` 的「目前：无本地补丁」改成指向该文件。上游同步清单里追加一条
「同步后先重读 PATCHES.md」。

### P1-1 `FmVoiceDriver.cpp` 的尾部缩进与结尾换行

```1039:1049:plugin/Source/backends/libvgm/FmVoiceDriver.cpp
	return chips::noteRateFor (loadedModel);
	}          // ← 多一个 tab

	int FmVoiceDriver::noteWidth (void) const   // ← 函数定义被缩进
	{
	...
	return chips::fmOutputBits (loadedModel);
	}

	} // namespace toybox::backends::libvgm     // ← 命名空间括号被缩进，且文件没有结尾换行
```

`tail -c | xxd` 确认最后一行以 `libvgm` 结束、**没有 `\n`**。按 `file-edits.md` 与上一次
YM2608 审查（P1-1/P1-2 都是格式噪音）的标准，这是同一类缺陷。

修法：把 1040、1042、1047、1049 四行的前导 tab 去掉，文件补结尾换行。

### P1-2 解码器的类注释与实现矛盾

```10:25:plugin/Source/chips/Ymf271Decoder.h
	- **sync 2** - a three-operator voice on banks 0-2 plus a PCM slot on bank 3. Only the FM half
	  is decoded; the PCM slot would need a sample length that the registers do not describe.
	- **sync 3** - the group is four independent PCM slots. A slot has no pitch and no end register
	  we can read, so a key-on is a fixed 80 ms one-shot, the same marker the X1-010 and the OPN's
	  ADPCM use.
```

这两条在 `12577f3` 之后都不成立：

- sync 2 的 PCM 槽**现在解码**（`channelState` 里 `isPcmSlot(sync, bank)` 对 sync 2 的第 4 槽为真，
  走采样分支）；`sampleRate`、`wave`、`isDrum` 都有值。
- sync 3 **没有 80 ms 窗口**了：`kPcmGateSamples`/`kOneShotPeriod` 已删，`gate = slot.keyed`，
  设计文档 §8.8 也写了「删掉 80 ms 窗口」。

这是全文件的第一段注释、也是唯一描述「这个芯片怎么工作」的地方。现状是：一个新人先读它，
得到 sync 3 是一击、sync 2 的 PCM 不建模，然后读代码发现两处都不是——他会怀疑代码，而不是注释。

同一条注释的后半句「A slot has no pitch」也不准：M5 之后 PCM 槽的音高是量出来的。

修法：把 sync 2/3 两段改写成现状（「PCM 槽读 `0x85` ROM，`gate` 跟随键关，音高由读速率 / 周期
量出」），并把「80 ms」这段历史交给设计文档 §8.8，不在两处各说一遍。

### P1-3 OPX 行名有两处实现

```746:746:plugin/Source/backends/libvgm/LibvgmSongInstance.cpp
					name = juce::String (channel / 4 + 1) + "-" + juce::String (channel % 4 + 1);
```

```1072:1072:plugin/Source/backends/libvgm/LibvgmTrackPlayer.cpp
					// change that while it plays. `组-槽` is the only name that stays true through it.
					channelName = std::to_string (channel / 4 + 1) + "-" + std::to_string (channel % 4 + 1);
```

两处的算式逐字相同，也都硬编码了 `4`（而 `opx::kRowsPerGroup` 就在共享表里躺着）。

更要紧的是**第二处自相矛盾**：同一函数在 1211-1214 行写着

> Taking the name from the track removes the second naming rule instead of correcting it.

也就是「行名从 track 取，second naming rule 已被删除」——而 1072 行正是那条被删掉的规则的复活版
（`tracks == nullptr` 时走它，即导出/MIDI 命名路径）。两条路径名字一旦不同（例如以后改成
`1-01` 或 0 基），mixer 和导出的文件里会是两种拼法，而且没有任何测试会红。

修法：在 `Ymf271Tables.h` 加

```cpp
inline std::string rowName (int row);   // "组-槽"，1 基，一个人写
```

两个调用点都走它；`channel / 4` 与 `channel % 4` 也换成 `opx::groupOfRow/bankOfRow`。
验证：一条断言 `rowName(0) == "1-1" && rowName(47) == "12-4"`，再把任一处的 `+ 1` 去掉看它会不会红。

### P1-4 设计文档内部矛盾（M5）

`docs/desgn/2026-12-08-ymf271-fm-visualisation.md` 现在同时写着：

| 位置 | 原文 | 与哪条矛盾 |
|---|---|---|
| `:25` | 「PCM 行暂时只有 C4 命中标记（M5 才画采样）」 | §8.8、M5 行 |
| `:115` | 「**PCM 槽仍是 C4 一击**，没有波形（M5）」 | §8.8 |
| `:124` | 「## 八、M5 调研（2026-12-12，**只调研，未动工**）」 | §8.8 记录它已落地 |
| `:182` | 「### 8.6 实现方案（**待开工**）」 | 同上 |

而 `:73` 的里程碑表已经把 M5 标成**完成**（2026-12-12）。

这类矛盾在本项目有过代价：`ef64b01` 就是为了修「文档说 sync 2 不做、代码其实做了」而存在的。
同一个文档里里程碑说完成、正文说没做，比单处写错更难发现——读者会以为正文是更新的那一段。

修法：`:25`、`:115` 改写为现状；`:124` 标题改成「§八 M5 调研与落地（2026-12-12）」；`:182`
改成「实现（已落地，见 8.8）」。历史保留在 §8.8，因为它记的是**为什么**（偏移语义那条）。

### P1-5 里程碑表里的验收数字被后来的一步作废，没有回写

| 位置 | 数字 |
|---|---|
| M2 行（`:70`） | 独奏 `2-3` → 0.01398；独奏 `1-1` → **0**；全混音 **0.04862** |
| §6（`:105`） | 全混音 **0.09625**、行 `1-1` **0.03271** |
| 本轮实测（同一条命令） | 全混音 **0.09625**、`1-1` **0.03271**、`2-3` **0.01446** |

```
build/plugin/vgm_mixer_test.exe "test_file/YMF271/01 Title Demo.vgz" 2 44100 --tracks
```

差异不是渲染窗口：1 s / 3 s / 5 s 分别量到 0.09692 / 0.09540 / 0.09574，都离 0.04862 很远。

真正的解释是 **M2 的数字属于 M5 之前**：那时 PCM 槽还没有样本，`1-1` 是一击标记、没有可听的
字节，所以「独奏 1-1 → 0」在当时是对的；M5 之后同一个槽有采样波形，自然有了电平。全混音
0.04862 → 0.09625 也是同一批变化的结果。

于是现状是：**里程碑表 M2 行的「可数验收」记录的是已被后续里程碑改变的状态**，而它被标成「完成」。
这不是算错，是验收数字没有跟着功能一起回写——第 0 条说的「事后补的成本三倍」在这里是「事后不补」。

修法：M2 行改成「当时的中间状态，验收已被 M5 取代」，或者直接重跑上面那条命令、用同一口径覆盖；
并在里程碑表里约定：**后续里程碑改动了同一份数据，要回写前一行的数字**。

## 四、应改（P2）

### P2-1 OPX 的时钟有四个生产写入点

| 位置 | 值 |
|---|---|
| `Ymf271Decoder.cpp:16` | `kDefaultClock = 16934400` |
| `Ymf271Decoder.h:66` | `kRequirements { 16934400u, ... }` |
| `chips/VoicePatch.h:244` | `16934400.0 / 384.0` |
| `FmVoiceDriver.cpp:96` | `case ymf271: return 16934400;` |

`384` 这个除数也出现两次（`VoicePatch.h:244`、`Ymf271Decoder.cpp:455`）。第 13 条的判据在这里是
四条命中：这份数据有几个写入点？四个。

后果不是理论上的：`core.rate` 决定 `frequencyWord` 的求解、`noteRateFor` 决定 `Ymf271NoteTable`
的换算、`kRequirements` 决定歌曲没写时钟时用哪个。改一处而漏另一处，症状是「音高对但波形长短
不对」或反过来——和 OPL3 那次 `288 vs 72`（`38081a0`，导出低两个八度）是同一类。

修法：`Ymf271Tables.h` 里加

```cpp
constexpr uint32_t kClock = 16934400;
constexpr double kRateDivisor = 384.0;
constexpr double kNativeRate = kClock / kRateDivisor;
```

四处引用它。验证：只改共享表里的 `kRateDivisor` 为 385，`testOpxFmNote` 的 A4 应当红——若它不红，
说明还有一处没走这张表。

### P2-2 方言选择是 5 层嵌套三元

```904:914:plugin/Source/backends/libvgm/FmVoiceDriver.cpp
	dialect = (patch.oneShot && isOpll (patch.model))  ? &kOpllRhythmDialect
			  : (patch.oneShot && isOpl2 (patch.model)) ? &kOpl2RhythmDialect
			  : isOpm (patch.model)						? &kOpmDialect
			  : isOpx (patch.model)						? &kOpxDialect
			  : isOpll (patch.model)					? &kOpllDialect
			  ...
			  : (isOpl2 (patch.model) || isOpl3 (patch.model)) ? &kOpl2Dialect
															: &kOpnDialect;
```

这正是 `code-quality.md` 第 4 条点名的形状：「加一种格式应当是加一行，而不是在四处改代码并祈祷
它们的顺序一致」。这里的顺序**确实**有关（`oneShot` 必须压过 `model`），所以插错位置不会报错，
只会让一个鼓 patch 走成旋律方言。

而 `docs/desgn/2026-11-22-fm-driver-structure.md` 的表格里，方案 A 的代价写的是「加第 3 个 `if`」——
当时是 2 种方言，现在 7 种，代价已经变成图中这样。

修法：表驱动，沿用仓库已有的形状（`contentViews()`、`BackendRegistry`）：

```cpp
struct DialectEntry { bool oneShot; ChipModel model; const Dialect* dialect; };
constexpr DialectEntry kDialects[] = { { true, ym2413, &kOpllRhythmDialect }, ... };
```

`oneShot` 一列进表，就再也插不错位置。`Dialect` 本身（函数指针结构）是好的，不要动。

### P2-3 面板预算按 `channel >= 9` 分两半

```1146:1156:plugin/Source/backends/libvgm/LibvgmTrackPlayer.cpp
					const double nowMs = juce::Time::getMillisecondCounterHiRes ();
					const int half = (channel >= 9) ? 1 : 0;
					...
					const bool refresh = entry.wave != nullptr && (half == 0 || panelSecondHalf)
										 && nowMs - lastPanelRenderMs[half] >= kPanelRenderIntervalMs;
```

`LibvgmTrackPlayer.h:276-277` 把这个设计写成「melodic 与 rhythm 两半」，但 9 只是
**OPL 家族的旋律行数**。在 OPX 上它意味着：行 0–8 一个时钟、行 9–47 另一个时钟，39 行挤在
33 ms 一格里，每次只能重渲一行。

而 OPX 一行的波形是 **70 560 个样本**（44.1 kHz 下 1.6 秒，本 feature 的面板实测），是 OPL2 一行
（8 kHz 下约四千点）的一个数量级以上。M6 量的是**音频**开销，没有量**面板**开销。48 行的页面上，
首屏填充走的是另一条 `kPanelFirstFillBudgetMs = 8.0` 的路径——8 ms 只够渲染零点几个 OPX 音符。

这不一定是 bug（预算本来就是为了不卡），但它现在是：一个为 9 行设计的常数，作用在 48 行、
每行贵一个数量级以上的芯片上，且没有测量支撑。建议：

1. 把 9 换成具名常量并写明它只对 OPL 成立；
2. 分半规则改成「按 decoder 的通道数 / 每帧 2 行轮转」，不再依赖通道号；
3. 补一次测量（harness `shot` 前后 `panelFrameRenderMs`），若首屏超过约 0.5 s，把 OPX 的
   首屏预算按「一行」而不是「8 ms」计。

### P2-4 「最响的载体」实现两次

- `Ymf271Decoder::channelState`（`Ymf271Decoder.cpp:635-655`）：`isCarrier && !silent` → `audible`；
- `FmVoiceDriver::opxCarrierMultiple`（`FmVoiceDriver.cpp:628-704`）：同一批判据再写一遍，挑 multiple。

驱动的注释自己承认这是同一条规则（`:619`「`Ymf271Decoder::channelState` already applies both」）。
两份的输入也不同：解码器看**当前寄存器**，驱动看**patch 里重放出来的寄存器**，还多了
`present[]`（sync 1 只有一对）。

第 13 条的判据：这份数据（哪一行是声部）有两个写者，语义相同。现在它们恰好一致；一旦解码器
加上「`ch0Level`/`ch1Level` 之外的电平项」或驱动多一条 `present` 规则，就会分叉——症状是
「行上写着 A4，实际听到的是 A4 的 2 倍频」（multiple 不同）。

修法：在 `VoicePatch.h` 或 `Ymf271Tables.h` 加一个纯函数

```cpp
int carrierBank (int sync, int algorithm, const uint8_t tl[kBanks], const bool present[kBanks]);
```

解码器与驱动各喂自己的数组。这是第 6 条（纯逻辑必须能被调用）的直接应用，也给了它一个
可以断言的形状。

### P2-5 死代码

| 位置 | 内容 | 依据 |
|---|---|---|
| `Ymf271Decoder.h:43-58` | `enum Channel { channel0 … channel11, numChannels }` | 全仓无引用；且与 `kRows = 48` 直接冲突 |
| `Ymf271Decoder.cpp:296` | `uint32_t now` | 只在 `advance()` 被写（`:578`），无人读 |
| `Ymf271Decoder.cpp:329` | `(void) time;` + `applySlot(..., uint32_t time)` | 参数已无意义，四个调用点都传 `w.sampleTime` |
| `FmVoiceDriver.cpp:31-33` | 「The 16-bit scale that used to live here…」 | 墓碑注释，说的是已删的常量 |

`enum Channel` 是最容易误导的一个：一个 12 项的枚举放在一个 48 行的类里，名字叫 `numChannels`，
下一个加代码的人很可能拿它当 `channelCount`。

修法：删枚举、删 `now`、`applySlot` 去掉 `time` 参数（`write()` 相应少传一个实参）、删墓碑注释。
`advance()` 留空实现并注明「本芯片不需要时间」。

### P2-6 `48` 有四个来源

| 位置 | 值 |
|---|---|
| `Ymf271Decoder.h:105` | `kRows = 48` |
| `Ymf271Tables.h:23` | `kSlots = kBanks * kGroups` = 48 |
| `libs/libvgm/emu/cores/ymf271.c:107` | `return 48` |
| `plugin/Source/midi/ChipPlans.cpp:38` | `{ 48, 0, 0 }` |

前两个在同一个子系统里，`kRows` 应该直接 `= opx::kSlots`。内核的 48 与 `ChipPlans` 的 48 是
分层必然（一个是设备声明，一个是计划表），但**`ChipPlans` 与解码器的 `channelCount()` 之间
没有任何断言**——`grep` 过 `plugin/Tests`，没有一条测试把两者绑起来。

后果：计划表说 48、解码器说 44 时，`describeSong` 的 `beyondPlan` 命名与 MIDI 能力位会按 48 算，
而实际只有 44 行——名字会跳号，不报错。

修法：`kRows = opx::kSlots`；在 `ChipDecoderTest` 加一条断言（对每个 `ChipKind` 比较
`plan.melodicCount + oneShot + tail` 与解码器 `channelCount()`），先把 ymf271 覆盖上。

### P2-7 测试名字与行为相反

`ChipDecoderTest.cpp:3129` `testOpxPcmIsAOneShot` 现在的断言是：

```3148:3149:plugin/Tests/ChipDecoderTest.cpp
			check (distance (notes[0].endSample, 5000) <= 64, "and ends at the key-off");
```

也就是**跟随键关**，不是一击。M5 删掉了 80 ms 窗口，但函数名留在了 `main` 的调用清单里
（`:8907`）。下一个读到这个名字的人会以为「PCM 是一击」这条设计还在。

修法：改名 `testOpxPcmFollowsTheKey`（调用点一起改），注释里写明它与 8.8 的关系。

### P2-8 `MOD` 绕过语言包

```370:372:plugin/Source/ui/KeyboardRowPaint.cpp
		g.setColour (theme::secondaryText ().withAlpha (0.7f));
		g.setFont (juce::Font (juce::FontOptions (11.0f)));
		g.drawText ("MOD", area, juce::Justification::centred, false);
```

同文件 `:318` 的 `"-"` 是既有例外（一个标点，不携带语义），但 `MOD` 是**面向用户的状态说明**，
和 `AUDIO`（`en.lang:51`）、`MASTER`（`:54`）同一性质，而后者都在语言包里。

两个选择，都要在注释里说清：
1. 加 `keyboard.modRole` 到 `en.lang` / `zh-Hans.lang`，走 `LanguagePack`；
2. 或者声明它是芯片角色缩写（与行名里的 `FM`/`PCM` 同类），不翻译——那就把注释从「为什么写 MOD」
   补成「为什么它和 `FM n` 一样不进语言包」。

### P2-9 / P2-10 格式噪音

`Ymf271Decoder.cpp:320-321`、`:409-410` 是两处连续空行（`git blame` 都指向 `12577f3`）；
`ChipDecoderTest.cpp:3052` 是语句与右花括号同行：

```
				   "algorithm 8 adds S1 beside the silenced S4");		}
```

按上一次 YM2608 审查的同一标准，这些属于「同一提交里应当扫掉」的项。

### P2-11 MIDI 文档三处与代码脱节

| 位置 | 原文 | 现状 |
|---|---|---|
| `midi-output-design.md:448` | YMF271「0–47」 | ✓ 与代码一致 |
| `:735` | 「旋律 **×12**」「12 个 group × 4 个 bank」 | ✗ 已是 48 行 |
| `:985` | 「七条 OPX 用例覆盖 … **PCM one-shot**」 | ✗ one-shot 已删；现在是 12 条用例 |

同一个文档 448 与 735 互相矛盾，且 735 是「芯片覆盖表」——那张表的用途正是数覆盖，写 12 会让人
以为这一项没做完。

修法：`:735` 改成 48 并指向设计文档；`:985` 更新用例名与条数。

## 五、记录（P3）

1. **`isCarrier` 的 `bank >> 1`**（`Ymf271Tables.h:106`）：对 sync 1，bank 0/2 是 A 对、1/3 是 B 对，
   而 `>> 1` 给出的是「对内的第几个」（0,0,1,1）——值是对的，但它和 `keyBankOf` 的 `bank & 1`
   （对号）并排出现，读起来像把两个概念搞混了。建议改名 `positionInPair` 并补一句
   「pairs are interleaved, so `>>1` is the position, `&1` the pair」。
2. **`singleSlotMuteOptions` 的边界**（`LibvgmMuteIsolation.h:135`）：`slotIndex < 64` 是**位数**，
   不是槽数（48）。越界行会被当成「全部可听」而不是拒绝，静默地把整颗芯片放出来。用
   `opx::kSlots` 更有意义。
3. **`sampleFor` 的 `count < 16`**（`Ymf271Decoder.cpp:171`）：一个短于 16 样本的区间直接当无波形。
   这个数从哪来没有写；实测最小 5 字节，所以它确实会命中。要么写明理由（自相关至少需要一个周期
   的两倍），要么改成从估计器的最小窗口推。
4. **`FmVoiceDriver.h:28-29`**「The OPN and the OPM differ in five places」：现在七种方言。
   同一段的 `channelMask` 注释「two on the OPN, three on the OPM」也漏了 OPX 的四位。
5. **`ChipDecoderTest.cpp` 已 9 038 行**：本 feature 往里加了 947 行。按
   `docs/desgn/testing-architecture.md` 的分工，它已经该按芯片族拆文件了；不阻塞，但再长下去
   单文件编译与定位成本会变成下一个话题。

## 六、架构评估：可演进吗

### 6.1 立得住的三件事

| 机制 | 为什么可演进 |
|---|---|
| `IChipDecoder` + `ChipRequirements` | 新芯片 = 新文件 + 一个 `kRequirements` + 一个 `ChipKind`；汇编器「问」解码器要什么，而不是维护一张镜像表 |
| `Dialect`（函数指针结构）+ `Core` | 七种方言共用一个 core 与一份渲染，加一族只加四个函数 |
| `ChannelKind` → `familyOf` → 字形/波形 | `familyOf` 里的 `assert` 强制新枚举值必须归族；OPX 加 `ymf271Pcm` 没有改 UI 一行，正是因为这条链是完整的 |

这三条都是「加东西改一处」的正面例子，值得在下一个芯片上继续用。

### 6.2 四个真实风险

1. **vendored 内核的补丁会随上游同步消失**（P0-2）。这是本 feature 引入的**新维护面**：以前
   `libs/libvgm` 是只读的，现在有三处语义依赖它。缓解手段只有 PATCHES.md + 同步清单，
   没有自动化。
2. **48 行 × 每行一个播放器**。M6 把 `01 Title Demo` 从 3.75 降到 0.85 ms/块，但设计文档 §6
   记录的最重一首仍占 27% 一个核心，峰值工作集 129 MB（基线 21 MB）。这个形状在「再加一颗
   YMF271」或「更慢的机器」上没有余量；文档里已写明「要再降只能减少播放器数量」，也就是一次
   架构变更。
3. **面板预算的粒度是按 OPL 设计的**（P2-3）。48 行、每行 1.6 秒音频的芯片第一次出现，
   预算逻辑没有跟着变。这不是「再加一颗芯片」的问题，而是**行数从 12 跳到 48** 之后的第一次
   压力测试。
4. **方言选择从 `if` 变成了嵌套三元**（P2-2）。结构是对的（`Dialect`），分派是错的（链）。
   再进一族（OPL3 rhythm 解封、YM2610 的 ADPCM-B）就会开始出错。

### 6.3 一句话

**架构本身是可演进的**（新芯片只改一处，这一条在 OPX 上被验证了）；**不可持续的是收尾**：
调试打印、格式、文档状态、多个 48/时钟写入点，都是「写完没扫一遍」而不是「设计错了」。

## 七、与 `code-quality.md` 逐条对照

| 条目 | 结论 | 依据 |
|---|---|---|
| 0. 不为了快少写 | ⚠️ 部分 | 注释与测试都在，但 `DBGPW`、`Channel` 枚举、`now` 是「先放着」的残留 |
| 1. 名字说明意图 | ✓ | `slotIndexOfRow`、`pcmBytesPerSecond`、`audible` 都合格；`kOneShotNote` 现在是「测不出音高时的触发音」，名字已偏（P3） |
| 2. 注释写为什么、只写一次 | ⚠️ | 为什么写得很好（`Tables.h` 全篇），但「行→槽换算」在 3 处解释、「80 ms」在 2 处解释且都已过期 |
| 3. 高内聚低耦合 | ✓ | 芯片算术在 `chips/`，UI 不出现芯片名；`MOD` 判断用的是 `channelKind`/`audible` 而不是 `DEVID_YMF271` ——但 `LibvgmTrackPlayer.cpp:1068` 用了 `DEVID_YMF271` 判行名，是这一层唯一的例外 |
| 4. 加东西只改一处 | ⚠️ | `Dialect`/`ChannelKind` 达标；方言分派与行名不达标（P2-2、P1-3） |
| 5. 不留技术债 | ✗ | `DBGPW`、`Channel` 枚举、`now`、墓碑注释 |
| 6. 纯逻辑可调用 | ✓ | `frequencyWord`、`isCarrier`、`pcmBytesPerSecond` 都是无状态函数，且都有测试 |
| 7. 颜色走主题 | ✓ | 本轮 `git diff` 里新增的颜色只有 `theme::`（`KeyboardRowPaint.cpp:370`、`PlayView`） |
| 7.5 核心断言、界面用眼 | ✓ | 解码器/驱动有单测；面板有 `shot` |
| 8. 提交即最小可读单元 | ✓ | 六个提交各自一件事，`ef64b01` 甚至只为「文档说错」单独一个提交 |
| 9. 重构不夹带行为变更 | ✓ | `682894c` 标题是 feat，行为变更（48 行）写在正文里，没有伪装成 refactor |
| 10. 掩码改动跨型号验证 | ✓ | 48 位掩码只在 YMF271 上生效（`vgmplayer.cpp` 的 `DEVID_YMF271` 分支与 `LibvgmTrackPlayer.cpp:468` 的 `ymf271RowMuteOptions`），其他芯片走原 32 位路径；本轮抽一首 OPL4（`05 encounter the unknown environment`）复核渲染正常，全混音 rms 0.09431 |
| 11. 读状态前问所有权 | ✓ | `setRom` 跨 `reset` 的搬移写清了；`voicePatch` 的缓存键是 `(group, pair)` |
| 12. 位宽去实现里读 | ✓ | `kCarriers*`、`pcm_tab`、`multiple_table` 全部带 `ymf271.c` 行号；`14 bit` 是实测 |
| 13. 一份数据一个来源 | ✗ | 时钟（4 处）、行名（2 处）、48（4 处）、载体规则（2 处）、验收数字（2 处） |
| 断言写应当 | ✓ | 全是「应当」句式；`testYmf271RequestedPitchIsWhatComesOut` 还打印了实测值 |

## 八、建议的修复顺序

1. **P0-1**（删调试打印）→ 重新构建 → 确认 `dist` 里没有 `DBGPW`。这一步不改任何行为，
   应当 `ctest` 全绿。
2. **P0-2**（写 `PATCHES.md` + 改政策文件的一句话）。纯文档，但决定了下次同步上游会不会翻车。
3. **P1-1/P2-9/P2-10**（格式）。一个提交，不夹带行为。
4. **P1-2/P1-4/P1-5/P2-11**（文档与注释）。一个提交；P1-5 要么把 M2 行标注成「已被 M5 取代」，
   要么用 `vgm_mixer_test … --tracks` 重测覆盖，二选一，不要两个数并存。
5. **P2-5/P2-6**（死代码与常量）。一个提交，`kRows = opx::kSlots` 加一条计划表断言。
6. **P2-1**（时钟收进 `Tables.h`）。一个提交，改完看哪些测试会红——这是验证「四个写入点是否
   真的等价」的唯一办法。
7. **P1-3/P2-4**（行名与载体选择各收成一个函数）。这两条是真正的「架构还债」，
   每条都要配一个新断言。
8. **P2-2/P2-3/P2-7/P2-8**（方言表、面板预算、测试改名、MOD 文案）。

一条纪律：**第 3 步之前不要动任何行为**。现在 55/55，是后续每一步的对照基线。

## 九、修复记录（`2f21808`）

按 §八 的顺序做的，1→8 全部在一个提交里；**第 3 步之前没有改任何行为**，所以每一步都能对着
`12577f3` 的 55/55 比。

### 9.1 每条的证据

| 项 | 怎么确认 |
|---|---|
| P0-1 | `vgm_mixer_test … \| grep -c DBGPW` 由 **24 → 0**；重建后 `dist` 与 `build` 产物一致，二进制里搜不到该字符串 |
| P0-2 | `libs/libvgm/PATCHES.md` 新增（三处补丁：文件、改动、理由、能否上游、同步后要跑的四条检查）；`maintenance-policy.md` 的「目前：无本地补丁」改为指向它 |
| P1-3 | `opx::rowName` 两个调用点共用；`testOpxRowNames` 断言 `0 → "1-1"`、`3 → "1-4"`、`4 → "2-1"`、`47 → "12-4"` |
| P2-6 | `kRows = opx::kSlots`；`testOpxPlanMatchesRows` 断言 `ChipPlans` 的 48 等于 `Ymf271Decoder::channelCount()` 且等于 `opx::kSlots` |
| P2-4 | `testOpxCarrierAgreesWithAudible` 走全部 16 个算法：驱动的载体是解码器 `audible` 的行，被衰减到 0x7F 的载体不是 |
| P2-1 | `kOpxClock` / `kOpxRateDivisor` 在 `VoicePatch.h`，四个原写入点全部改读它 |
| P2-3 | `panelClockFor(row) = row & 1`；harness `shot` 后 48 行仍按 `1-1 … 12-4` 画出波形与 `MOD` |
| 音频 | `01 Title Demo` 全混音 **0.09625**、行 `1-1` **0.03271**、`1-2` **0.01589**——与修复前逐位相同 |

### 9.2 三条新断言都做过「改坏会不会红」

| 改动 | 结果 |
|---|---|
| `rowName` 去掉 `+ 1` | FAIL 4 条（`row 0 is group 1 slot 1` 等） |
| `ChipPlans` 的 48 改 47 | FAIL `the OPX plan promises as many rows as the decoder reports` |
| `bestCarrierBank` 的 `<` 改 `>` | FAIL `the only loud carrier is S4, so the pitch is built on it`（每个算法一条） |

三处改回后重跑：`Result : PASS`。

### 9.3 测试执行上的一个坑（记下来）

`vgm_chip_test` / `vgm_mixer_test` / `vgm_app_test` 在 CMake 里是 `EXCLUDE_FROM_ALL`，所以
**`ninja -C build` 不会重建它们**，而 `ctest` 会拿旧二进制跑。第一次全量测试就踩到了：代码已经
改回，`ctest` 却报三类失败——那是上一次「故意改坏」留下的二进制。正确顺序是
`ninja -C build vgm_chip_test vgm_mixer_test vgm_app_test` 再 `ctest`（`build.ps1 -Test` 就是这样）。

### 9.4 顺带发现的 harness 缺口（未修）

`assert engine wave.<n> <op> <value>` 的 `fieldMatches` 只认 `==`、`!=`、`contains`、`~=`，**没有
`>`**。写 `assert engine wave.0 > 100` 会失败，而括号里显示的值（6399）看起来明明大于 100——很容易
被误解成「阈值太低」而去改数字。要么支持 `>`/`<`，要么在语法文档里写明只支持四个运算符。

### 9.5 没做的

1. **P3-6 拆测试文件**：`ChipDecoderTest.cpp` 9 000 行，未动；按 `docs/desgn/testing-architecture.md`
   的分工应该按芯片族拆，但那是一次纯搬移，值得单独一个提交。
2. **`kOneShotNote` 改名**：五个解码器同名，改一处就破坏约定，不改。
3. **面板开销的测量**：P2-3 只把分半规则从「channel >= 9」换成奇偶，并给了具名函数；
   「48 行 × 1.6 秒音频的芯片首屏要多久」仍然没有数字。这是现在唯一还没量过的 OPX 性能项，
   要量就用 `shot` 前后读 `panelFrameRenderMs`。

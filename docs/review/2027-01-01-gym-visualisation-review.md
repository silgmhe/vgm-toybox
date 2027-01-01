# GYM 可视化 / MIDI / 采样导出 feature 代码审查

> 分支：`feature/gym-visualisation`（`968895a`，相对 `master` `978d2a5` 共 7 个提交、27 个文件、+2664/−61，含 2 个二进制资产）
> 审查日期：2027-01-01
> 本轮基线（实测）：`vgm_chip_test` 1470 OK / 0 FAIL；`ctest` 60/60（17.2 s）；`uv run --project tools pytest` 49 passed。
>
> 结论：**核心实现质量良好，没有发现会破坏播放、面板、MIDI 或采样导出的功能缺陷。**
> `GymCommandReader` / `GymSongLoader` 的每条 quirk 都对照 `libs/libvgm/player/gymplayer.cpp` 的实际代码逐行核对过
> （容器与 zlib、`CheckRawGYMFile`、帧内 `0x2A` 摊开公式、`0xA0-0xAF` 锁存补全、`0x2B` bit7 门控、未知命令单字节忽略），
> 测试覆盖扎实。问题集中在：**raw 文件的启发式检查窗口与 libvgm 实际不一致**（超过 512 字节时）、
> **交付状态文档未回写**（设计文档仍写“待实施”，调研 §8 四行仍“未开始”，用户的手动确认未记录），
> 以及注释、日期与测试小账。

## 一、审查范围与方法

逐 hunk 审查的文件：

| 文件 | 性质 |
|---|---|
| `plugin/Source/formats/gym/GymCommandReader.{h,cpp}`（91/292 行） | 新建：容器检测（GYMX / raw 启发式）、zlib 解压、命令读取、损坏输入拒绝 |
| `plugin/Source/formats/gym/GymSongLoader.{h,cpp}`（45/287 行） | 新建：两芯片槽、帧→44100 tick（735/帧）、频率锁存补全、帧内 `0x2A` 摊开、DAC 门控、尾随帧、`totalTicks` |
| `plugin/Source/backends/libvgm/SongIrLoader.{h,cpp}`、`midi/SongIr.h` | `FCC_GYM` 表项与注释更新 |
| `plugin/Source/backends/libvgm/Ym2612DacSampler.{h,cpp}` | `bankFor` 的 stream-as-bank 回退；`buildTable` 先定位 YM2612 槽位 |
| `plugin/Source/backends/libvgm/LibvgmTrackPlayer.cpp` | 交付后修复 `968895a`：DAC 行 `wave` 保留整段击打，删除 8 192 显示上限 |
| `plugin/CMakeLists.txt`、`Tests/ChipDecoderTest.cpp` | 共享源列表、`vgm_chip_test` 的 zlib 链接、`GymLoaderTest.cpp`、`engine.gym*` 两项 |
| `plugin/Tests/formats/GymLoaderTest.cpp`（694 行）、`Tests/chips/ExportTest.cpp`（+146）、`Tests/PlaybackEngineTest.cpp`（+81） | 单测、stream-as-bank 单测与 VGM 回归、资产/seek/MIDI 集成断言 |
| `tools/src/toybox_tools/assets/make_gym_song.py`（176 行）、`assets/__init__.py`、`tools/tests/test_assets.py`、`gym_song.gym`、`gym_dac_long.gym` | 生成器、资产、逐字节回归 |
| `docs/research/2026-12-31-gym-visualisation.md`、`docs/desgin/2026-12-31-gym-visualisation.md`、`docs/desgin/{midi-output-design,chip-decoder-modularization,libvgm-visualisation,ym2612-dac-visualisation-and-export}.md`、`CODEBUDDY.md` | 调研、设计、活文档 |

对照实现：`libs/libvgm/player/gymplayer.cpp` 全文（`PlayerCanLoadFile:88-99`、`CheckRawGYMFile:106-177`、
`LoadFile:179-222`、`DecompressZlibData:224-256`、`CalcSongLength:258-295`、`Render:885-960`、`ParseFile:962-972`、
`DoCommand:974-1098`、`DoFileEnd:1100-1144`）、`utils/DataLoader.c:32-34,77-82`、`player/playera.cpp:375`、
`emu/cores/fmopn.c:4697-4699`。代码、注释与设计文档中引用的 `gymplayer.cpp` 行号逐条核对过，全部落在对应代码上。

本轮没有启动 GUI（按项目规则，界面由用户手动确认）：用户已在 2027-01-01 用本地 `dist` 构建实际测试 GYM，
FM 模型导出正常，DAC 拖拽导出过快的问题在 `968895a` 修复后确认“没问题了”。测试基线在本地刚编译出的二进制上实测；
没有再建一个全新目录做干净配置构建（`ctest` 60 项全部按当前源码运行，`toybox-build --test` 已在交付提交时通过）。

## 二、值得保留的做法

1. **以被镜像的实现为准**（规则 §12）：`GymCommandReader.h:38-58` 把容器、zlib、命令规则逐条对照 `gymplayer.cpp` 行号列出；
   头注释把 `uncomprSize` 被误写成“1 = zlib compressed”的坑只解释一次；`GymSongLoader` 的帧内摊开公式
   `floor(off * N / 735)`、`0xA0-0xAF` 锁存补全（含一命令预读）与 `GYMPlayer::DoCommand:1023-1071` 逐分支一致；
   `GymLoaderTest` 用 `N=1/3/4/735/1470` 钉死每个 `sampleTime`，单测直接调用纯逻辑（规则 §6）。
2. **stream-as-bank 收在一个函数里**（规则 §13）：`dac::bankFor` 只在没有任何 `0x00/0x80` PCM 块时退回 `fromStream` 字节，
   `runsFor` / `collectYm2612DacSamples` / `applyDacHit` / MIDI 音名零改动；`buildTable` 先定位 YM2612 槽位再取 bank，
   用 `chips.size()` 哨兵避免误读其它芯片的 `fromStream` 写；VGM 的 ROM 路径由 `ExportTest::testDacStreamBank` 回归锁定。
3. **损坏输入安全拒绝**：reader 对截断命令、短 GYMX、坏 zlib、解压长度不符、超 64 MB 上限都给出具体原因并复位 `SongIr`；
   未知命令按 libvgm 单字节忽略并保留为 `ignored` 命令，使频率补全的预读与 `GYMPlayer` 读原始字节完全一致（`Stage Clear.gym` 依赖）。
4. **重构与交付分层清楚**（规则 §8/§9）：`8415d6a`（`feat(dac)`）单独扩展 `bankFor` 并保持 VGM 输出；`a509f46` 只做格式层与分派；
   `c0a0d5a` 资产与集成；`8780d41` 文档回写；`968895a` 是对用户实测缺陷的独立修复提交，附带回归资产 `gym_dac_long.gym`
   与 `engine.gym-dac-long`，并把显示抽稀放回绘制层（`KeyboardRowPaint` 的 `decimateForDisplay` 已负责），
   拖拽与菜单导出重合同一份完整字节与速率（规则 §11：读的是同一对象）。
5. **测试分层**：`Tests/formats/GymLoaderTest.cpp` 不依赖 libvgm（`vgm_chip_test` 链 zlib，`if(TARGET zlibstatic)` 带回退）；
   `ExportTest` 补 VGM 回归；`PlaybackEngineTest` 更新 `expectsMidi`、`.gym` 半帧容差（0.012 s）与资产音符/采样断言；
   `gym_song.gym` 的 PSG 分频提前到帧 0 的原因写进了生成器与设计文档。6 首真实语料冒烟与 `11-Eat` 加载耗时（747.5 ms）
   记录在研究/设计文档。

## 三、问题清单

| 编号 | 内容 | 严重度 | 状态 |
|---|---|---|---|
| P2-1 | raw GYM 的启发式检查覆盖整份镜像，而 libvgm 的 `PlayerCanLoadFile` 只检查前 `0x200` 字节；>512 字节的无头 GYM 可能“能播但没有可视化” | 中 | ✅ `8b3477f` |
| P2-2 | 交付状态文档未回写：设计第 6 行仍“待实施”、§11 仍“留待用户实际打开确认”；调研 §8 里程碑表四行仍“未开始”；`ctest` 最终数 60 与文档里的 59 未统一 | 中 | ✅ `a462451` |
| P3-1 | 三处修复日期写成 `2026-01-01`，提交 `968895a` 与本地构建时间是 `2027-01-01`（且早于 2026-12-31 的 feature 本身） | 低 | ✅ `a462451` |
| P3-2 | `GymSongLoader.h:34-38` 说 libvgm “ends the song in the same ParseFile before rendering that frame”，实际 `Render` 仍渲染 1 个采样（可能写出尾随字节 0）才 break；设计 §3.2 的写法才准确 | 低 | ✅ `8b3477f` |
| P3-3 | `GymSongLoader.cpp:135-140` 的 `if (index >= count)` 不可达（`offset < 735` 时 `floor(off * N / 735) ≤ N − 1`） | 低 | ✅ `8b3477f` |
| P3-4 | 两条拒绝用例只断言 `!ok` 未断言错误文本；交付后修复与文档提交号未记入 §11/调研状态行 | 低 | ✅ `8b3477f` / `a462451` |
| INFO | DAC 行保留整段后，`applyDacHit` 单次长段分配可达约 1 MB（`11-Eat` 最长段 267,758 字节）、缓存上界约 4 MB bank × 4 B；正确性修复的合理取舍，记录即可 | 信息 | 已记录（本审查） |

### P2-1 raw 启发式窗口与 libvgm 不一致

```69:73:plugin/Source/formats/gym/GymCommandReader.cpp
	// No header: libvgm only opens such a file when `CheckRawGYMFile`'s heuristic accepts its
	// command stream, so a raw image is checked here the same way before being parsed.
	if (! checkRawStream (raw, imageSize))
	{
		fail ("not a GYM stream");
		return;
	}
```

libvgm 确实只在 `GYMPlayer::PlayerCanLoadFile` 里做这个启发式，但它先 `DataLoader_ReadUntil(dataLoader, 0x200)`（`gymplayer.cpp:95`），
而 `DataLoader_GetSize()` 返回的是**已加载字节数**（`utils/DataLoader.c:32-34`；`ReadUntil` 在 `:77-82` 按 offset 追加读取），
所以 `CheckRawGYMFile` 实际只看到前 `0x200` 字节（文件更短时看到全部）；`PlayerA` 用 `CanLoadFile` 选型
（`player/playera.cpp:375`）。`GymCommandReader.h:44-46,67` 与 `:137` 的注释声称“按 `CheckRawGYMFile` 同规则”，没提这个窗口。

后果：一个长度超过 `0x200` 的无头 raw GYM，只要前 512 字节通过启发式、尾部出现启发式不接受但在 `DoCommand` 里是合法命令的字节
（例如没有先导频率锁存的 PSG 数据字节 `0x03 0x3F`，或未知命令字节），libvgm 会选中 GYM 并正常播放，而我们的 loader 会报
`not a GYM stream` 拒绝 → 播放正常但面板/MIDI/采样为空——正是这次 feature 要消除的症状。截断命令仍按 D6 在 `next()` 拒绝，不受影响。

**修法**：镜像参考的窗口，一行改动 + 一条单测：

```cpp
// PlayerCanLoadFile reads only 0x200 bytes before CheckRawGYMFile, and DataLoader_GetSize
// reports the bytes loaded so far (DataLoader.c:32-34, ReadUntil:77-82), so libvgm's raw
// heuristic never sees past the first 0x200 bytes.
constexpr std::size_t kRawHeuristicBytes = 0x200;
...
if (! checkRawStream (raw, (std::min) (imageSize, kRawHeuristicBytes)))
```

测试：`std::vector<uint8_t> raw (0x200, 0x00); raw[0] = 0x01; raw[1] = 0x2B; raw[2] = 0x80;` 再追加 `{ 0x03, 0x3F }`。
前 512 字节通过启发式，尾部 `0x3F` 若被启发式看到会返回 false；按窗口检查应 `load` 成功且最后一条写是 `psgWrite 0x3F`
（与 `DoCommand` 一致）。当前实现这条用例会被拒绝。

### P2-2 交付状态文档未回写

用户已在 2027-01-01 实际测试 GYM（FM 模型导出正常；DAC 拖拽导出过快在 `968895a` 修复后确认“没问题了”），
但文档仍停在交付前/修复前状态：

- `docs/desgin/2026-12-31-gym-visualisation.md:6`：“状态：**设计完成，决策已确认（D1–D8 全部采纳推荐），待实施**”；
- `docs/desgin/2026-12-31-gym-visualisation.md:387`：“**未做**：……界面/面板与键盘页的 Sega Genesis VGM 对照呈现留待用户实际打开确认”；
- `docs/research/2026-12-31-gym-visualisation.md:296-303` §8“建议里程碑（调研队列）”四行全部仍为“未开始”，
  而同一文档 `:6` 已写“已交付、M0–M4 完成”，设计 §9（`:339-343`）也已标“完成”——同一事实有两张里程碑表和两套拆分（规则 §13）；
  §6 标题 `:259` 仍写“需要一起拍板的问题”，没有指向“均已确认、结论见设计 §4”的一句；
- `ctest` 项数：设计 §9 M4 行 `:343` 与 §11 验证结果 `:382` 写 `59/59`，修复后为 `60/60`（§11 `:393` 已记 `59 → 60`）；
  建议状态行统一写最终基线（`vgm_chip_test` 1470 OK / 0 FAIL、`ctest` 60/60、`pytest` 49 passed）；
- 提交号：设计 §11 `:368` 的“本设计/调研/活文档回写所在提交（M4）”未填具体 hash（`8780d41`），
  “交付后修复”段落 `:389-393` 也没写修复提交 `968895a`；调研状态行 `:6` 同样只列了前三个实现提交。

建议：设计状态行改为“已交付/已完成”，§11 记录用户手动确认的日期与范围（键盘页 FM 模型导出与 DAC 拖拽导出；自动化未启动窗口的事实保留）；
调研 §8 标为已被设计 §9 取代（或删表指向设计 §9），§6 加一行结论指针；补齐 `8780d41`、`968895a` 与最终测试数。

### P3-1 年份写错

`docs/desgin/2026-12-31-gym-visualisation.md:389`、`docs/desgin/libvgm-visualisation.md:1271`、
`docs/desgin/ym2612-dac-visualisation-and-export.md:117` 的“2026-01-01 修复”应为 **2027-01-01**：
提交 `968895a` 的时间是 `2027-01-01 00:55 +0800`，且 `2026-01-01` 早于本 feature 的 2026-12-31，时间线不成立。

### P3-2 尾随帧注释对 libvgm 的描述不准

`GymSongLoader.h:34-38` 与 `GymSongLoader.cpp:109-118` 写“libvgm ends the song in the same ParseFile before rendering that frame”。
实际：尾随命令在 `ParseFile` 里执行到 EOF → `DoFileEnd` 置 `PLAYSTATE_END`（`gymplayer.cpp:1139-1140`），但 `Render`
同一轮仍会走 PCM 块并以 `smplStep=1` 渲染 1 个采样，然后才在 `:952-956` break；若尾随帧有 `0x2A`，libvgm 会写出第 0 个字节。
所以“尾随帧不会产生样本”的结论是对的（1 字节段 `duration=0` 被 `Sampler` 丢弃），但“before rendering that frame”不准确。
设计 §3.2 `:160` 的“libvgm 在 EOF 的 `DoFileEnd` 前只可能渲染 1 个采样”才是准确写法，建议把两处注释改成同一说法
（一个坑只解释一次，规则 §2）。

### P3-3 不可达的越界保护

```135:140:plugin/Source/formats/gym/GymSongLoader.cpp
			// For count > 735 the formula skips some byte indices; GYMPlayer never sends them
			// either, so they are left out rather than shifted to another timestamp.
			if (index >= count)
			{
				continue;
			}
```

`offset ∈ [0, 734]`、`count ≥ 1` 时 `index = floor(offset * count / 735) ≤ floor(734 * count / 735) ≤ count − 1`，
永不为真（libvgm 的同一处 `_pcmOutPos < _pcmInPos`（`gymplayer.cpp:928`）同样不可能失败）。建议删掉这段死分支，
把“为什么 `N > 735` 会跳过源字节”留在上一行注释里（规则 §5/§6：分支要可测）。

### P3-4 测试小账

- `GymLoaderTest.cpp:175`（`< 4` 字节）与 `:238-240`（截断 PSG）只断言 `!load(...).ok`，未像其余拒绝用例一样断言
  `error`（应为 `truncated GYM header` / `truncated GYM command`）；补上后可防错误原因回归。
- `GymLoaderTest.cpp:480` 的 `N=3` 用例注释写等价形式 `ceil(i * 735 / N)`，实现是 `floor(off * N / 735)`；
  两者等价（首个使 `floor(off * N / 735) == i` 的 off 即 `ceil(i * 735 / N)`），可以接受，但建议注释点明等同性，避免读的人重新推导。

### INFO DAC 行整段保存的取舍

`LibvgmTrackPlayer.cpp:602-658` 保留整段后，`dacWaves` 每项为 `length × 4 B`；缓存上界为 bank 上限
（`dac::buildTable` 传 `4u << 20`，`LibvgmSongInstance.cpp:307`）× 4 B ≈ 16 MB，GYM 语料最大 `11-Eat` 约 1.26 M 字节 → 约 5 MB。
首次遇到长段会在 `captureState`（`PlaybackEngine.cpp:1688`，音频线程每块调用）分配约 1 MB（旧上限 8 192 点是 32 KB）。
这是正确性修复的合理取舍（旧实现在同一处也做 `make_shared<vector>`，只是更小），无需改设计；建议在 `LibvgmTrackPlayer`
或设计文档里留一句这个上界，未来若真要省内存，可让 `ChannelState::wave` 指向 bank 的一段而不是复制成 float。

## 四、架构评估：能否长期迭代

**可以，加格式路径再次只需要一处。** `formats/gym` 不 include libvgm / JUCE / MIDI 头，只产出 `ChipKind` + `RegisterWrite`；
分派键是 libvgm 实际选中的 `FCC_GYM`；播放与显示/MIDI/采样读同一份 `SongIr`（`LibvgmSongInstance::prepare` 单次解析）；
`dac::bankFor` 的流回退把“无 PCM 块的格式”收在一个函数里，没有改 `SongIr`/`RomBlock` 所有权模型，也没有第二套采样器。
时基 44100 Hz（735 tick/帧）沿用 VGM 下游契约，DAC 速率窗口、512 采样切段与门控长度无需特殊分支。
下一个格式仍按 `formats/<fmt>` + `SongIrLoader` 一行 + `TOYBOX_SONG_LOADER_SOURCES` 一处；若格式再用 zlib，`vgm_chip_test`
的 zlib 链接块已覆盖同一共享源列表。

**继承而非本次引入的债**：`SongIrLoader` 丢弃 `error` 文本（S98 review P3-2 保留）；OPL3 4-op 合并与 OPL3 节奏 `capturePatch` 未做；
`GYMPlayer` 的 60 Hz seek 量化与 `0x2A` 缓冲随输出采样率变化（`_outSmplRate / 30`）未修（设计 §1 非目标，已写明）。

## 五、与 `code-quality.md` 的关键条对照

| 条款 | 评估 |
|---|---|
| §2 注释写为什么 | 基本通过：quirk 都引用被镜像代码行号；P3-2 一处对 libvgm 行为的描述不准确 |
| §3 高内聚/低耦合 | 通过：格式层纯字节解析、loader 只翻译成 `SongIr`，不跨层 |
| §4 可扩展 | 通过：`formats/gym` + 表一行 + 源列表一处；`bankFor` 回退一处 |
| §5 不留债 | 基本通过：P3-3 死分支、P2-1 窗口注释需清理 |
| §7.5 核心断言、界面用眼睛 | 通过：reader/loader/补全/摊开/门控/DAC 表全可单测；界面由用户实测确认，待回写文档（P2-2） |
| §8/§9 提交即最小可读单元、重构不夹带行为变更 | 通过：`feat(dac)` 单独提交，修复提交附回归资产与断言 |
| §12 位宽/常量去实现里读 | 基本通过：P2-1 的检测窗口没读 `DataLoader.c` 的 `GetSize` 语义；P3-2 的 `ParseFile`/`Render` 交互同理 |
| §13 一份数据一个来源 | 基本通过：同一事实的里程碑/状态出现在调研 §8 与设计 §9 两份且状态不一致（P2-2） |
| 文档一致性 | 未过：P2-2（状态/确认/ctest 数）、P3-1（年份）、P3-4（提交号） |

## 六、建议修复顺序

1. **代码提交（P2-1、P3-2、P3-3、P3-4）**：`GymCommandReader` raw 窗口改为 `min(imageSize, 0x200)` 并写清理由；
   删掉 `GymSongLoader.cpp:135-140` 的不可达分支；把尾随帧注释与设计 §3.2 的措辞对齐；补 P2-1 与 P3-4 的断言。
   修改后跑 `vgm_chip_test`、全量 `ctest` 与 `tools` 的 `pytest`。
2. **文档提交（P2-2、P3-1、P3-4 的提交号）**：回写设计/调研状态与里程碑、用户手动确认记录、`2026-01-01 → 2027-01-01`、
   补齐 `8780d41`/`968895a` 与最终测试数。
3. 完成后按惯例先做一次 CI 验证与干净构建，再决定合入 master；当前 `feature/gym-visualisation` 的 7 个提交尚未推送。

## 七、修复结果（2027-01-01）

- `8b3477f`（代码）：`GymCommandReader` raw 窗口对齐 libvgm 的 `0x200` 字节并补注释；删 `GymSongLoader` 不可达的 `index >= count` 分支；尾随帧注释与设计 §3.2 对齐；`GymLoaderTest` 补“窗口内合法 + 尾部 `0x03 0x3F`”用例、两条错误文本断言与 `N=3` 等价性说明。
- `a462451`（文档）：设计状态改为已交付（最终基线写在状态行）、交付后修复行补入里程碑表、`8780d41` / `968895a` / `8b3477f` 提交号、§11 记录 2027-01-01 用户手动确认；调研 §6 标注已确认、§8 四行状态改为完成并指向设计 §9；三处 `2026-01-01` 改为 `2027-01-01`。
- 验证：`vgm_chip_test` **1472 OK / 0 FAIL**（新增 2 条断言）；`uv run --project tools toybox-build --no-deploy --test` 全量构建与 **`ctest` 60/60** 通过；`uv run --project tools pytest` **49 passed**。

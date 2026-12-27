# S98 可视化 / MIDI feature 代码审查

> 分支：`feature/s98-visualisation`（`fd59c68`，相对 `master` `b45bc82` 共 8 个提交、41 个文件、+2296/−230）
> 审查日期：2026-12-27
> 本轮基线（实测）：`vgm_chip_test` 1148 OK / 0 FAIL；`ctest` 56/56。
>
> 结论：**架构方向是对的，分层和单一数据源都做对了；功能代码本身没有发现会破坏播放/可视化的缺陷。**
> 问题集中在三类：**验证的诚实性**（两条边界测试其实没测到它声称的分支）、**VGM 侧行为变更缺少回归证据**、
> **文档与代码改名/交付状态脱节**；其余是注释位置、缩进、默认值重复等可读性/债项。
>
> **已按本文件修复**：`77877e3..0b7d4d1` + 本记录；修复后 `vgm_chip_test` 1173 OK / 0 FAIL、`ctest` 56/56，
> 并在真实 VGM OPNA 曲目 `test_file/YM2608/10 Hey [Myrtle].vgz` 上跑通 `vgm_mixer_test`。逐条见 §七。

## 一、审查范围与方法

逐 hunk 审查的文件：

| 文件 | 性质 |
|---|---|
| `plugin/Source/formats/s98/S98CommandReader.{h,cpp}`（345 行） | S98 v0–v3 头、设备表、命令流解析 |
| `plugin/Source/formats/s98/S98SongLoader.{h,cpp}`（156 行） | 设备表→`ChipKind`、写入→`SongIr` |
| `plugin/Source/backends/libvgm/SongIrLoader.{h,cpp}`（88 行） | 按 libvgm `GetPlayerType()` 分派的 loader 表 |
| `plugin/Source/chips/OpnDeltaTMemory.h`（198 行） | 共享的 Delta-T 寄存器/外部内存地址模型 |
| `plugin/Source/backends/libvgm/OpnDeltaTSamples.cpp`（−182/+?） | 采样收集器改用共享模型 + 上传 RAM 重建 |
| `plugin/Source/chips/OpnDecoder.{h,cpp}`、`NoteExtractor.{h,cpp}`、`OplDecoder.{h,cpp}` | 时基换算、ADPCM-B 上传、rhythm ROM 分离 |
| `plugin/Source/backends/libvgm/LibvgmSongInstance.cpp`、`MidiSequenceBuilder.{h,cpp}`、`SongReplayer.{h,cpp}`、`NesDpcmBank.cpp`、`LibvgmTrackPlayer.{h,cpp}` | 单次解析、改名/移动、`canEmitMidi` |
| `plugin/CMakeLists.txt`、`plugin/Tests/**` | 目标源表、S98 单测、两个既有测试文件的改动、S98 资产与生成脚本 |
| `docs/research/2026-12-27-s98-visualisation.md`、`docs/desgin/*.md` | 调研结论、里程碑、活文档 |

同时对照了 `libs/libvgm/player/s98player.cpp` 与 `libs/libvgm/emu/cores/ymdeltat.c`（被模拟的那份实现），
核对了版本默认值、设备表映射、实例编号、DCSG 特例、命令字节时机，以及 Delta-T 地址移位/写口/读口语义。

本轮没有听音频、没有开 GUI；运行了 `vgm_chip_test` 与全量 `ctest`。

## 二、值得保留的做法

1. **`SongIrLoader` 用 libvgm 自己选的 `playerType` 分派格式**（`SongIrLoader.cpp:31-37`）。
   这与播放器共用同一个“这是什么格式”的判断，不引入第二份 magic sniff；DRO/GYM 返回 null 时面板留空，
   而不是猜命令流。加一个新格式确实是“一行表项 + 一个 `ISongLoader`”。
2. **`LibvgmSongInstance::prepare` 只解析一次 `SongIr`，MIDI、显示、采样收集共享同一对象**
   （`LibvgmSongInstance.cpp:221-241`）。这是规则 §13 的直接落地：旧的双重解析正是 S98 三份解析的入口。
3. **`DeltaTMemory` 被解码器和离线收集器共用**，并且注释写清每条规则来自 `ymdeltat.c` 哪一段
   （`OpnDeltaTMemory.h:28-42`、`:67`）。地址移位跟随 `control2`（x1 DRAM shift 2，ROM/ x8 shift 5；
   OPNB base 8）与核心一致，且有一个显式写 `0x01=0x01` 的既有测试守住 ROM 模式。
4. **时基契约落到秒上**：`NoteExtractor` 轮询间隔按 `timeBaseHz` 换算（44.1 kHz 时仍是 64 tick），
   OPN/OPL 门长从 tick 常量改成秒再按 `streamRate` 换算，44.1 kHz 的旧 tick 值逐位不变；
   100 Hz 与 44.1 kHz 都有断言。这个改法对后续 CPU 周期率的格式（SPC/GSF）是正确的。
5. **调研文档记录了“实际落地与提案的差异”**（`docs/research/2026-12-27-s98-visualisation.md:372-379`），
   包括 address shift 的行为变化和 seek 容差调整——不藏改动，这一点值得保持。

## 三、问题清单

| 编号 | 内容 | 严重度 | 状态 |
|---|---|---|---|
| P1-1 | 两条 S98 损坏输入测试因提前撞上 `dataOffset > size` 而没测到 v2 终止符 / v3 设备数分支 | 高 | ✅ `51a200a` |
| P1-2 | VGM OPNA Delta-T 行为变更（默认 shift 2）与 ROM 块收集路径没有 VGM 侧回归测试 | 高 | ✅ `51a200a`（块路径断言 + 真实 VGM 冒烟） |
| P1-3 | 交付后文档仍停留在“未写代码/未开始/旧类名/旧签名” | 高 | ✅ `0b7d4d1`、`3990c51` |
| P2-1 | 两条测试函数文档注释被新用例隔开，悬在别的函数上方 | 中 | ✅ `e00773e` |
| P2-2 | `OpnDecoder.cpp:438-441` 辅助函数多一层缩进 | 中 | ✅ `e00773e` |
| P2-3 | `S98Test.cpp` 所有测试函数在全局命名空间，与其他芯片族文件约定不一致 | 中 | ✅ `51a200a` |
| P2-4 | 时基缺失的 44100 回退散在 5 处；默认参数会吞掉未来 format 的漏传 | 中 | ✅ `3990c51` |
| P2-5 | 采样收集器在“有 ROM 块又走端口上传”时与解码器分叉 | 中 | ✅ `77877e3`（含混合输入断言） |
| P2-6 | seek 容差从 2 ms 放宽到 12 ms 作用于所有格式，VGM 断言被顺带放宽 | 中 | ✅ `2034e6b` |
| P2-7 | M4 标记“完成”，但其验收里的 rhythm 批量导出在文档里同时写“仍空白” | 中 | ✅ `0b7d4d1`（改标“完成（导出范围受限）”） |
| P3-1 | `DeltaTMemory` 有未使用成员/方法，地址公式重复，复位未镜像 core 的 `portstate` | 低 | ✅ `3e40418` |
| P3-2 | `S98SongLoader.h` 的“测试保证与 libvgm 表不漂移”表述过高；错误信息无偏移量 | 低 | 部分：措辞已改（`e00773e`）；`error` 仍被 `SongIrLoader` 丢弃（无消费者），保留记录 |
| P3-3 | 格式 loader 测试放在 `Tests/chips/` 且依赖 `backends/libvgm` 收集器；缺少 v1 非默认 tickMult 等小用例 | 低 | 部分：小用例已补（`51a200a`）；目录迁移留到格式测试变多时 |
| P3-4 | `storeAdpcmBMemory` 注释把“文件范围”写成“硬件能力” | 低 | ✅ `e00773e` |
| P3-5 | `K054539Decoder.cpp:77` 仍有固定 3528 tick 门长（既有债，未来 CPU 时基格式会踩） | 低 | ✅ `4209afa` + `IChipDecoder` 不变量（`3990c51`） |

### P1-1 两条损坏输入测试通过的原因不是它断言的原因

```274:285:plugin/Tests/chips/S98Test.cpp
	{
		std::vector<uint8_t> noTerminator = makeHeader ('2', 10, 1000, 0x40);
		appendDevice (noTerminator, 4, 7987200);
		rejects (noTerminator, "a v2 device table without its terminator is rejected");
	}

	{
		std::vector<uint8_t> tooMany = makeHeader ('3', 10, 1000, 0x50);
		put32 (tooMany, 0x1C, 4);		// four entries need 0x20 + 0x40 > dataOfs
		rejects (tooMany, "a v3 device count that overruns the header is rejected");
	}
```

`makeHeader` 只创建 `0x20` 字节，`appendDevice` 追加 16 字节，所以：

- `noTerminator` 大小 `0x30`，`dataOffset = 0x40`；`S98CommandReader.cpp:79-82` 在解析设备表**之前**
  就因 `dataOffset > size` 返回 false；
- `tooMany` 大小 `0x20`，`dataOffset = 0x50`，同样在 `:79-82` 提前返回，`:119-123` 的 v3 设备数越界检查
  根本没有执行。

结果：`S98CommandReader.cpp:92-116`（v2 表未终止）与 `:119-123`（v3 count 越界）两条边界没有测试保护，
而 `ctest` 全绿会让人以为有。修法：

- v2 用例把 `dataOffset` 设为 `0x30`（图像大小也为 `0x30`），这样首轮读完第 1 个条目后 `pos + 16 > 0x30`
  才会命中；或 `padTo(0x40)` 并在 `0x30` 填一个非 0 的 `devType`；
- v3 用例在 `put32(tooMany, 0x1C, 4)` 后 `padTo(tooMany, 0x50)`，让 `dataOffset <= size` 通过，才轮到
  `count * 16 > dataOffset - 0x20`；
- 两天前件建议各自再断言一个“合法的同类输入能加载”，防止再次因为更早的检查而假过。

### P1-2 VGM OPNA 的 Delta-T 行为变了，但只有 S98/解码器侧有测试

`OpnDeltaTMemory` 把 Delta-T 地址移位从“固定的 base shift”改成跟随 `control2`：OPNA 复位默认
`control2 = 0` → x1 DRAM shift 2（`OpnDeltaTMemory.h:67-69`、`:183-187`），只有写了 `0x01=0x01`（ROM 模式）
才是旧的 shift 5。`OpnDecoder.h:120-130` 与调研文档都承认这是一个行为变更。

但：

- 现有 VGM OPNA 回归只改了 `OpnTest.cpp:681-703` 这一个解码器断言（显式补 `0x01=0x01`）；
- `collectOpnDeltaTSamples` 的 **ROM 块路径（`0x81` / `0x82` 回退 / `0x83`）没有任何测试**
  （全仓搜索：只有 `S98Test.cpp` 调用了它，且只测上传 RAM 路径，`OpnDeltaTSamples.cpp:145-235` 的
  `usingUpload == false` 分支未被触及）；
- M4 验收写的是“VGM OPNA 回归不变”，实际行为是“未写 `0x01` 的 VGM OPNA 文件从 shift 5 变成 shift 2”。

与 `ymdeltat.c:277-308`/`:333-360` 对照，新行为跟核心一致，方向没错；但这是既有输入类（VGM OPNA，
尤其是原语料里带 ADPCM-B 的文件）的可见变化，必须有 VGM 侧证据：补一条构造 `0x81`/`0x82` 块的
`collectOpnDeltaTSamples` 单测（分别覆盖不写 `0x01` 与写 `0x01=0x01`），并对至少一首真实 VGM OPNA
的 Delta-T 文件名/范围做前后对照，写进提交说明或本表。

### P1-3 文档状态与代码现状脱节

- `docs/research/2026-12-27-s98-visualisation.md:6` 仍写“状态：调研与架构提案，未写代码”；
  `:362` 标题写“均未开始”，但同一张表 M1–M4 标着“完成”；`:381` 仍是未回答的“需要讨论和决策的问题”。
  另外文中仍按旧状态引用不存在或已改名的对象：`:143`、`:184`、`:309-312`、`:355` 的 `VgmReplayer`/旧路径，
  `:283` 的“解析失败时 canEmitMidi 仍返回 true（多行）”已被决策 6 改掉，`:278` 的 `Builder::parse` 已不存在。
  修法：顶部状态改成“已交付（`a15fbeb..0505902`），M1–M4 完成、M5 部分”，§7 标题去掉“均未开始”，
  §8 每条前面标注“已采纳/未做”，旧行号引用改成指向当前文件或只保留“当时依据”。
- `docs/desgin/libvgm-visualisation.md` 仍有 **11 处** `VgmReplayer`，包括 `:50` 的文件路径
  `backends/libvgm/VgmReplayer.h/.cpp` 和 `:55-59` 的类定义；文件已改名 `SongReplayer.{h,cpp}`。
  这份可视化设计文档仍是活文档（正文还在用“现已落地”更新），会误导读者找不存在的文件。
- `docs/desgin/chip-decoder-modularization.md:37` 仍建议“复用现有的 `Builder::parse` 逻辑”；
  `Builder::parse` 已改名为 `build(const SongIr&)` 且不再解析任何格式，解析已归 loader。
- `plugin/Source/midi/SongIr.h:178` 的 `ISongLoader` 注释还写“One implementation per format
  (`VgmSongLoader` today, an NSF loader later)”；现在有两种实现（`formats/vgm`、`formats/s98`）。
- M4 的验收包含“并确认 rhythm 的批量采样导出路径”，状态写“完成”；但同一文档
  `:379` 又写“S98 的 rhythm/ADPCM-A 批量采样导出未单独实现”。应把 M4 的状态/验收措辞改成
  与事实一致（面板波形走 `attachRhythmRom` 已可用，但批量导出列表对 S98 为空），或补实现后再标完成。

### P2-1 两条文档注释被新测试隔开

插入新用例时把原有函数的说明留在了原位置，现在悬在别的函数上方：

```699:710:plugin/Tests/chips/OpnTest.cpp
	/** The non-B YM2610 has only channels 1, 2, 4 and 5 wired up; the B revision has all six.
		The same register stream must therefore sound one note on the first and two on the second. */
	/** **The OPNA Delta-T memory** is a 256 KB RAM the driver fills through the data port, not a
		VGM block. ...
	*/
	void testOpnaDeltaTPortUpload (void)
```

这段 YM2610 说明应移回 `testOpnbFourChannelVariant`（`:884`）上方。`OplTest.cpp:435-441` 同理：
“The OPL's patch registers are addressed by slot...” 现在悬在 `testTimeBaseDrivesGateLength`（`:444`）上方，
应移回 `testOplPatchRegisters`（`:479`）上方。

### P2-2 `OpnDecoder.cpp` 里 `ticksForSeconds` 多缩进一层

```436:442:plugin/Source/chips/OpnDecoder.cpp
	double streamRate = 44100.0;

		uint32_t ticksForSeconds (double seconds) const
		{
			return (uint32_t) std::max (1.0, (double) std::lround (seconds * streamRate));
		}
	std::vector<uint8_t> adpcmBRom;
```

同一 `Impl` 的成员都在一个 tab；这个函数多了 tab。它不影响功能，且在 `OpnDecoder.cpp` 内是唯一一处，
但按仓库对格式噪音的标准应修掉（同时把 `adpcmBRom` 之前缺少的空行补回）。

### P2-3 `S98Test.cpp` 的测试函数都在全局命名空间

其他族文件（`OpnTest.cpp:13`、`OplTest.cpp:15`、`NesTest.cpp:13`、`CrossTest.cpp:22` …）把全部 helper
和测试函数放进匿名命名空间，只有 `runXxxTests()` 在外部。`S98Test.cpp` 只把 helper 放在匿名命名空间
（`:19-81`），`:83-410` 的 8 个 `testS98*` 和 `runS98Tests` 都是全局符号，与拆分提交写下的约定
（“Family helpers stay in each file's anonymous namespace; only runXxxTests() has external linkage”）
不一致，也平白扩大了链接符号面。把测试函数移入匿名命名空间即可。

### P2-4 缺省时基 = 44100 的回退有 5 份

- `NoteExtractor.h:32,38` 的默认参数 `timeBaseHz = 44100.0`；
- `NoteExtractor.cpp:102` 的 `timeBaseHz > 0.0 ? ... : 44100.0`；
- `MidiSequenceBuilder.cpp:138` 的 `ir.tickRate > 0.0 ? ... : 44100.0`；
- `SongReplayer.cpp:98` 的 `tickRate()` 第三份；
- `ChipTypes.h:119` 的 `ChipConfig::timeBaseHz = 44100.0`。

对 VGM/S98 当前所有调用都传了正确值，没有 bug；但 `NoteExtractor` 的两个公开接口保留默认值，
意味着下一次接入 SPC/GSF 这类 CPU 周期率格式时，漏传一个 `timeBaseHz` 会静默回到 44.1 kHz 网格
（恰好是这次 S98 要修掉的病）。建议二选一：把 `timeBaseHz` 改为必填参数（测试调用点显式写
`44100.0`），或在 `SongIr`/loader 入口断言 `tickRate > 0` 并只保留一处具名回退常量；
同时给 `SongIr::tickRate` 的注释补一句“loader 必须写入有效值，不许依赖回退”。

### P2-5 同一首歌既有 ROM 块又走端口上传时，面板与导出会分叉

`OpnDeltaTSamples.cpp:150,194` 只在 `usingUpload`（没有块、只能从 256 KB RAM 重建）时应用端口写：

```cpp
const bool usingUpload = image == &uploaded;
...
if (storesByte && usingUpload)
{
    uploaded[index] = memoryByte;
    uploadedAny = true;
}
```

而 `OpnDecoder` 不论 `adpcmBRom` 来自 `0x81` 块、`0x82` 回退（`OpnDecoder.cpp:919-925`）还是上传，
只要收到 `0x08` 数据端口写就执行 `storeAdpcmBMemory()`（`:698-706`），写进自己那份 `adpcmBRom` 副本。
对“带 ROM 块、同时在流里写端口 `0x08`”的混合输入，面板画的是改过的字节、采样导出切的是块里的原始字节，
同一个语义两个结果（规则 §13 第 11/13 条）。建议收集器把 `storesByte` 同样应用到所选 `image`（越界时按
`imageMask`），或让两边都从同一个 `DeltaTMemory` 驱动的镜像取字节；并加一条混合输入的断言。

另外 `OpnDeltaTSamples.cpp:219` 的 `deltaT.end == 0` 只挡住“从未写过 end 寄存器”的情况；
若显式写 end 页 0，`DeltaTMemory` 会算出 `end = (0 << shift) | ((1 << shift) - 1)` 非 0，这是核心的行为，
不用改，只需知道这一条不是“end 未设置”的通用防线。

### P2-6 seek 容差放宽 6 倍作用于所有格式

`PlaybackEngineTest.cpp:1104` 把全局 `kOnTarget` 从 `0.002` 改为 `0.012`，注释解释的是 S98 v1 的 10 ms
tick 网格（46.035 s 只能落到 46.030 s）。S98 的算术是对的，但 VGM 的 1/44100 s 网格原本能守住 2 ms，
现在一起放宽到 12 ms，属于“容差比它本该抓住的缺陷大”（规则 §10 的同类问题）。建议改成按输入的时间网格
计算，例如 `.s98` 用 12 ms、其余保持 2 ms；更好的是从 `replayer->tickRate()` 或文件头 `tickMult/tickDiv`
推出 `max(0.002, 1/tickRate)` 再放进 `SeekReport` 的判定。

### P2-7 M4 的验收口径自相矛盾

见 P1-3 最后一条：要么补 S98 OPNA rhythm 的批量导出（若确实需要，`collectOpnAdpcmSamples` 需像
Delta-T 一样能取内置 ROM），要么把 M4 验收改写为“面板波形可用；批量导出仅限 ROM 块格式”，并把
M4 状态改为“完成（导出范围受限）”。不要一边写完成一边写空白。

### P3-1 `DeltaTMemory` 里的死成员与重复公式

- `limit`（`OpnDeltaTMemory.h:56`）只被写入，任何消费者都没读；`address()`（`:74-77`）没有调用者。
  按规则 §5 删掉或补上使用它的路径。
- `case 0x02/0x03`、`0x04/0x05` 与 `refreshAddresses()`（`:140-154` 对 `:189-195`）是同一组公式写了两遍；
  抽一个 `decodeAddresses()` 只在写寄存器后调用，以后修位宽只需改一处。
- `reset()` 没有像 `ymdeltat.c:420-436` 那样把 OPNB 的 `portstate` 置为 `0x20`（core 默认值）。当前
  `write()` 的可观察结果不受影响（因为 control 写会把 `0x20` 补回来，数据端口写两者都不匹配 0x60），
  但既然模型声称镜像核心子集，应在注释或代码里说清为什么可以少这一位。
- 核心在 `case 0x00` 会按 `memory_size` 钳制 `end`/`start`（`ymdeltat.c:239-255`），本模型不知道图像大小
  所以没做；收集器用 `min(last-start+1, size-start)` 兜底、解码器用 `adpcmBByte` 越界回 0 兜底，没有越界风险，
  但可在 `DeltaTMemory` 注释里写明“范围钳制由持有图像的一方负责”，避免下一个消费者再补一遍不同的规则。

### P3-2 `S98SongLoader` 的注释与诊断

- `S98SongLoader.h:14-17` 写“the loader tests hold every supported type to this mapping so the two cannot
  drift apart silently”。测试里的期望值是手写常量（`S98Test.cpp:87-97`），如果 libvgm 的 `S98_DEV_LIST`
  改了映射，测试不会失败——它只证明 `chipKindForS98Device` 与这里的字面量一致。把措辞改成“枚举了
  libvgm 支持的 11 种类型”即可，别承诺做不到的防漂移。
- `S98SongLoader.cpp:37` / `:115` 的 `error` 只有 `"not an S98 stream"` / `"damaged S98 stream"`；
  而 `SongIrLoader::loadSongIr` 还把 `error` 丢掉换成 `nullptr`（`SongIrLoader.cpp:50-55`）。当前没有
  调用方展示错误，所以是 P3；未来若有“文件无法分析”的 UI 提示，建议把失败原因与字节偏移带出来。

### P3-3 测试组织与小用例

- `S98Test.cpp` 在 `Tests/chips/` 下，但它测的是 `formats/s98` 的解析器和 `backends/libvgm/OpnDeltaTSamples`
  的采样收集，并非芯片解码器；随着 DRO/GYM/SPC/GSF 的 loader 加入，考虑放到 `Tests/formats/` 并在
  CMake 单独一段，避免“芯片族文件”里混进格式测试（也避免 `vgm_chip_test` 为此继续引入后端收集器）。
  这不是本轮必须改的，但现在是决定目录边界最便宜的时候。
- 缺的小用例：v1 头里 `tickMult != 0`（应保留并只用默认 tickDiv=1000）；多字节 varint（如 `0xFE 0x80 0x01`）；
  v3 里多个同型设备与未知设备混排时实例号只按已映射 kind 计数。现有测试已覆盖主路径，补上更稳。

### P3-4 `storeAdpcmBMemory` 注释把范围说成硬件

`storeAdpcmBMemory`（`OpnDecoder.cpp:661-672`）写“only the OPNA has this write-to-RAM path in the files we read”。约束本身
（只给 `ym2608` 分配内置 RAM 镜像）没问题，但 `ymdeltat.c:333-360` 的端口 `0x08` 外存写在 YM2610 上也存在
（写入的是外部 ROM/内存区域）；准确说法是“本轮只重建 OPNA 的内置 256 KB RAM；OPNB 不分配该镜像”。

### P3-5 残留的固定 tick 门长

本次审计把 S98 设备集合里用到 tick 门长的 OPN/OPL 都改成了秒；`K054539Decoder.cpp:77` 的
`kDrumGate = 3528` 仍是固定 44.1 kHz tick。它不在 S98 设备表内，所以不阻塞本 feature；但下一个
CPU 时基格式（SPC/GSF）若引入这颗芯片或复用该解码器，同一类 bug 会重现。建议在
`IChipDecoder.h` / `ChipConfig::timeBaseHz` 的注释里加一句不变量“decoder 不得把时间写死为
44.1 kHz tick，门长须从秒经 `ChipConfig::timeBaseHz` 换算”，并把 K054539 列入后续清单。

## 四、架构评估：能否长期迭代

**可以，且比改动前更适合新格式。** 关键边界的现状：

- `formats/<fmt>`：只做“字节 → `SongIr`”，认识设备类型，不认识 MIDI、播放器或 UI；
  `S98SongLoader` 与 `VgmSongLoader` 同形，新增 DRO/GYM 只需照此实现并往 `SongIrLoader` 表加一行。
- `backends/libvgm`：唯一知道 libvgm 的地方。`SongIrLoader` 用播放器选出的 `playerType` 做分派，
  播放与分析不会分叉；未来 SPC/GSF 若不走 libvgm，则是另一个 `ISongBackend` 产同样的 `SongIr`，
  `ChipWriteRouter`、解码器、面板、MIDI 编码器都无需改。
- `chips/`：领域模型与解码，`DeltaTMemory` 这种硬件会话模型放在芯片层并由解码器 + 收集器共用，
  正是 SPC 的 S-DSP ARAM 上传、GBA Direct Sound 的 RAM 这类需求该照的形状。
- `midi/`：时基契约改成“loader 声明 tickRate、所有解码器按 `ChipConfig::timeBaseHz` 看时间”，
  对 CPU 周期率格式成立；`NoteExtractor` 的轮询数按时间换算后与 tickRate 无关。

需要提前还的两件事（详见 P2-4、P3-3）：把 44100 回退收成一处/改为必填，别让下一个 loader 漏传；
以及给 `IChipDecoder` 明确写下“不得假设 44.1 kHz tick”的不变量。

## 五、与 `code-quality.md` 的关键条对照

| 条款 | 评估 |
|---|---|
| §3 高内聚/低耦合 | 通过：格式解析、播放适配、芯片模型、呈现分层清楚 |
| §4 可扩展 | 通过：loader 表、`ISongLoader`、`ChipKind` 表；新格式主要加文件 |
| §7.5 核心用断言 | 部分：主路径覆盖好；P1-1 两个边界实测没覆盖、P1-2 VGM 侧缺测 |
| §9 重构不夹带行为变更 | 重构提交（`a15fbeb`）干净；`b9efeed` 带 VGM 行为变化，已在提交说明与调研文档单列，但补测不足（P1-2） |
| §10 跨型号/容差 | 部分：decode 侧跨 shift 验证了，collector 块路径未验证；seek 容差全局放宽（P2-6） |
| §12 位宽去实现里读 | 通过：`S98CommandReader`/`OpnDeltaTMemory` 注释逐条引用 `s98player.cpp`/`ymdeltat.c` 行号 |
| §13 单一来源 | 基本通过（单次解析、共享 Delta-T 模型）；P2-4 时基回退、P2-5 混合输入分叉需收口 |
| 文档一致性 | 未过：P1-3 多处仍停在调研/旧命名状态 |

## 六、建议修复顺序

1. P1-1（改测试输入，让 v2/v3 边界真正执行）+ P1-2（补 `collectOpnDeltaTSamples` 块路径/OPNA 默认 shift 的 VGM 侧断言）。
2. P1-3（更新调研文档状态与旧引用、活文档 `SongReplayer`、`SongIr.h` 注释、M4 口径）。
3. P2-1/P2-2/P2-3（注释归位、缩进、S98Test 匿名命名空间）——一次小提交，不改行为。
4. P2-6（seek 容差按格式/时基）+ P2-5（收集器把端口上传应用到同一镜像）。
5. P2-4（收口 44100 回退与必填参数；同步测试调用点）+ P3 项按需。

## 七、修复记录

| 提交 | 内容 | 验证 |
|---|---|---|
| `77877e3` | `OpnDeltaTSamples` 在选中 ROM 块镜像后对端口 `0x08` 写做 copy-on-write，导出与解码器看到同一份字节 | 新增混合输入用例；`vgm_chip_test` 通过 |
| `51a200a` | 修好 v2/v3 损坏输入用例的构造（先过 `dataOffset <= size` 才轮到表检查）；测试函数移入匿名命名空间；补 v1 保留 tickMult、多字节 varint、v3 未知设备与实例号；补 `collectOpnDeltaTSamples` 的 OPNA `0x81` 默认 shift 2 / `control2=0x01` shift 5、OPNB `0x83` shift 8 与混合上传用例 | `vgm_chip_test` 1171 OK / 0 FAIL |
| `3990c51` | 新增 `chips::kDefaultTimeBaseHz` 单一回退；`extractPerformance`/`extractNotes` 的 `timeBaseHz` 改为必填并更新 46 处测试调用与 `runChip`；`IChipDecoder` 写明时基不变量；`SongIr::tickRate`、`ISongLoader` 注释更新 | 编译所有测试目标通过；`vgm_chip_test` 通过 |
| `2034e6b` | seek 容差只对 `.s98` 用 12 ms，其余格式恢复 2 ms | `ctest` 含 `engine.s98` 通过 |
| `e00773e` | OpnTest/OplTest 文档注释归位；`OpnDecoder::Impl::ticksForSeconds` 缩进修正；`storeAdpcmBMemory` 注释与 `S98SongLoader.h` 测试说明收紧 | 注释/格式改动，测试通过 |
| `3e40418` | `DeltaTMemory` 删除未用的 `limit`/`address()`，start/end 解码收进 `refreshAddresses()`，reset 镜像 OPNB `portstate = 0x20`，注明范围钳制归镜像所有者 | `vgm_chip_test` 通过 |
| `4209afa` | `K054539` 鼓触发门从固定 3528 tick 改为 80 ms 经 `streamRate` 换算；`K054539Test` 增加 100 Hz 断言（key-on tick 10 → end tick 18） | `vgm_chip_test` 1173 OK / 0 FAIL |
| `0b7d4d1` | 调研文档标为已交付、补 §8 决策结论、M4 改为“完成（导出范围受限）”；`libvgm-visualisation.md` 全面改为 `SongReplayer`；`chip-decoder-modularization.md` 的 loader 说明更新；CODEBUDDY 增加 `Source/formats/` | 文档检查；检索活文档无 `VgmReplayer`/`Builder::parse` 残留（调研文档顶部说明历史命名） |

**最终验证（本机）**

- `ninja -C build console_tests`：全部测试目标编译通过。
- `vgm_chip_test`：1173 OK / 0 FAIL / exit 0。
- `ctest --test-dir build --output-on-failure -j 4`：56/56 通过。
- 真实 VGM OPNA：`vgm_mixer_test "test_file/YM2608/10 Hey [Myrtle].vgz" 2` → `Result : all checks passed`，ADPCM-B 轨 12 notes；生成物已清理。

**保留为记录、未改**

- P3-2 的 `SongIrLoader` 丢弃 `error` 文本：当前没有 UI 消费者，扩充接口需随“分析失败提示”功能一起设计。
- P3-3 的目录迁移（`Tests/chips/` → `Tests/formats/`）：等 DRO/GYM/SPC/GSF 的 loader 测试出现再一次性调整，避免现在改名增加无谓 diff。

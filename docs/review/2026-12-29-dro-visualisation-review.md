# DRO 可视化 / MIDI feature 代码审查

> 分支：`feature/dro-visualisation`（`bcd662c`，相对 `master` `d40ff92` 共 6 个提交、20 个文件、+2237/−35）
> 审查日期：2026-12-29
> 本轮基线（实测）：`vgm_chip_test` 1326 OK / 0 FAIL；`ctest` 58/58。
>
> 结论：**架构与实现质量良好，没有发现会破坏播放、可视化或 MIDI 的功能缺陷。**
> `DroCommandReader` 的每条 quirk 都按 `libs/libvgm/player/droplayer.cpp` 的实际实现镜像、注明行号并配了断言；
> 问题集中在两类：**一条损坏输入测试其实没走到它声称的分支**（同 S98 review P1-1 的毛病，但只涉及一个防御性边界）、
> **交付状态文档还写着“GUI 目视待确认”**（用户已于 2026-12-29 手动确认效果不错）；其余是注释/文档的小账。
>
> **已按本文件修复**：`472d3c5`、`1e0c7d7`、`e639129` + 本记录；修复后 `vgm_chip_test` 1336 OK / 0 FAIL、`ctest` 58/58。
> 逐条状态见 §三 表格。

## 一、审查范围与方法

逐 hunk 审查的文件：

| 文件 | 性质 |
|---|---|
| `plugin/Source/formats/dro/DroCommandReader.{h,cpp}`（116/458 行） | DRO 头、版本启发式、硬件解析、初始化块扫描、v0/v1/v2 命令流 |
| `plugin/Source/formats/dro/DroSongLoader.{h,cpp}`（28/136 行） | `Hardware → ChipSlot`、选择器路由、`SongIr` 组装 |
| `plugin/Source/backends/libvgm/SongIrLoader.{h,cpp}` | 分派表增加 `FCC_DRO` 行与注释更新 |
| `plugin/Source/midi/SongIr.h`、`CODEBUDDY.md`、`docs/desgin/midi-output-design.md`、`docs/desgin/chip-decoder-modularization.md` | 活文档与注释 |
| `plugin/CMakeLists.txt` | `TOYBOX_SONG_LOADER_SOURCES`、测试源列表、`engine.dro*` 两项 |
| `plugin/Tests/formats/DroLoaderTest.cpp`（686 行） | reader/loader 单测 |
| `plugin/Tests/{chips → formats}/S98Test.cpp`、`plugin/Tests/ChipDecoderTest.cpp` | 纯搬移与 runner 增加 `runDroTests()` |
| `plugin/Tests/PlaybackEngineTest.cpp`、`plugin/Tests/assets/make_dro_song.ps1`、`dro_opl3.dro`、`dro_dual_opl2.dro` | `expectsMidi`/资产断言、生成脚本与资产 |
| `docs/research/2026-12-28-dro-visualisation.md`、`docs/desgin/2026-12-28-dro-visualisation.md` | 调研、设计与里程碑 |

同时对照了 `libs/libvgm/player/droplayer.cpp` 全文，核对了版本判定（`:111-132`）、头偏移（`:138-185`）、
硬件映射与 v2 检测（`:189-232`）、`ScanInitBlock`（`:240-325`）、`DoCommand_v1` / `DoCommand_v2`（`:975-1069`）
与 `WriteReg`（`:1083-1098`）——`DroCommandReader` / `DroSongLoader` 注释里引用的行号逐条落在对应代码上。

另外用脚本读取了 `test_file/dro` 21 个语料的头与初始化块，复核调研文档 §3 的统计（见 P3-3）。

本轮没有开 GUI；运行了 `vgm_chip_test` 与全量 `ctest`。**未能运行 `make_dro_song.ps1`**：
本轮 PowerShell 工具无法启动、Bash 调用 pwsh 被安全策略拦截，因此脚本与已提交二进制的一致性只做了静态核对
（脚本算出的头+流长度 81/111 字节与入库文件大小一致、结构对应；两个资产已被集成测试实际使用并通过）。
若构建机有 pwsh，建议下次顺手跑一遍脚本并确认 `git status` 无 diff。

> 修复时（2026-12-30）补记：工具重构 `124b83d` 后 `make_dro_song.ps1` 已删除，生成器为
> `tools/src/toybox_tools/assets/make_dro_song.py`；`uv run --project tools pytest` 中的
> `test_assets.py` 已对 `dro_opl3.dro` / `dro_dual_opl2.dro` 做逐字节校验，上述“未能运行脚本”的限制不再存在。

## 二、值得保留的做法

1. **以被镜像的实现为准，而不是注释或记忆**（规则 §12）。`DroCommandReader.h:35-58` 逐条列出镜像规则及
   `droplayer.cpp` 行号；`droplayer.hpp` 头注释与实现/真实文件不符这件事只写一次，并指向调研文档。
   版本启发式、v0/v1 的 `1↔2` 硬件对调、v0/v1 漏 escape 形状、v2 延迟码先于映射表、`regCmdCnt > 0x80`
   的 `dataOfs` 顺序、selector 越界写丢弃，全部有对应断言。
2. **越界读改成安全拒绝**：libvgm 对截断文件会读 `data[_filePos+1]` 之外；reader 全部检查边界并在 `error`
   里给出具体原因，且损坏输入不会留下半成品 `SongIr`（`DroSongLoader.cpp:90`、`:125-129`，`DroLoaderTest.cpp:134-143`）。
3. **单一来源收口到位**（规则 §13）：
   - 三个目标的 loader 源列表收成 `TOYBOX_SONG_LOADER_SOURCES`（`plugin/CMakeLists.txt:185-194`），下个格式只改一处；
   - 硬件判定只在 `hardwareFor`，路由只在 `routeSelector`，槽位只在 `addChips`；
   - `tickRate = 1000.0` 与 `totalTicks = reader.timeTicks()` 各只出现一次；
   - 时钟不写死，留给运行时 `PLR_DEV_INFO`（与 VGM/S98 一致）。
4. **重构与功能分离干净**（规则 §8/§9）：`9580fd6`（S98 测试纯搬移）、`b1b25cb`（CMake 源列表纯重构）、
   `5f29ac6`（脚本 patch 表拍平）都是独立提交，提交说明写清“不改变行为/输出”，diff 也确实只动了对应文件。
   功能提交 `11300aa` 没有碰解码器、MIDI 组装、显示回放或 UI。
5. **测试分层清楚**：reader/loader 单测不依赖 libvgm，放在 `Tests/formats/`；两个合成资产分别覆盖
   “v2 DualOPL2 经 `0x105` 提升为 OPL3、port 1 第二 bank、节奏触发”（`dro_opl3.dro`）与
   “v1 DualOPL2 双芯片、`0x02/0x03` 选择器、两字节延迟”（`dro_dual_opl2.dro`），且断言 `currentSamples()` 为空。
6. **`totalTicks` 取解析流末尾而不是头部 `lengthMS`** 有明确理由与单测（`DroLoaderTest.cpp:536-546`），
   避免 `MidiSequenceBuilder` 提前截断结尾音符；与播放时长的差异作为 D8 记录而非夹带修掉。

## 三、问题清单

| 编号 | 内容 | 严重度 | 状态 |
|---|---|---|---|
| P2-1 | `DroLoaderTest.cpp:633-637` 的“v2 命令缺 data 字节”用例实际在 `scanInitBlock` 就被拒绝，没走到 `nextV2` 的 `size - position < 2` 分支 | 中 | ✅ `472d3c5` |
| P2-2 | 交付状态文档仍写“GUI 目视待确认 / M4 自动化部分完成”，用户已手动确认效果不错 | 中 | ✅ `e639129` |
| P3-1 | `plugin/CMakeLists.txt:711` 注释 “Tests/formats/ holds format loader tests (S98 today)” 已过时 | 低 | ✅ `e639129` |
| P3-2 | 缺一条 v2 OPL2 的 port 1（bit7）写被丢弃的断言，`dirtyold.dro` 的 71 条越界写正是这个形态 | 低 | ✅ `472d3c5` |
| P3-3 | 调研 §3 写“4 个 v2 OPL3 文件均写 `0x105 = 0x01`”，实测 v2 OPL3 是 3 个 | 低 | ✅ `e639129` |
| P3-4 | `docs/desgin/midi-output-design.md:827`（2026-10-19 决策日志）仍写 S98/DRO/GYM 不做；设计 §5 曾把它列进待更新清单 | 低 | ✅ `e639129`（历史行保留，决策记录表顶部补 2026-12-28 修订行） |
| P3-5 | 三处小可读性：`DroCommandReader.cpp:300-303` 的 `hardwareFor(2, ...)` 魔法版本号与多余守卫；`DroCommandReader.h:50-51` 硬件映射漏写 `0 = OPL2`；`DroCommandReader.cpp:64-68` 对 `< 0x10` 的 DRO 报 “not a DRO stream” | 低 | ✅ `1e0c7d7`（短头报 `truncated DRO header`，并加断言） |

### P2-1 “v2 命令缺 data 字节”的用例没有测到 `nextV2` 的截断检查

```633:637:plugin/Tests/formats/DroLoaderTest.cpp
		{
			auto image = makeV2Header (0, 0, { 0x08 });
			append (image, { 0x00 });		// a pair cut in half
			rejects (image, "a v2 command with its data byte missing is rejected");
		}
```

`makeV2Header` 生成 `0x1A + 1 = 0x1B` 字节，追加 1 字节后总长 `0x1C`，`dataOffset = 0x1B`。
构造函数里的 `scanInitBlock`（`DroCommandReader.cpp:271-298`）先执行：`command = 0x00` 不是延迟码，
`mapIndex = 0 < registerCount(1)`，随后 `pos + 1 >= size`（`0x1B + 1 >= 0x1C`）成立，
在 `:287` 就 `fail("truncated DRO initialization block")` 了；`nextV2` 的
`if (size - position < 2) return fail("truncated DRO command")`（`:408-411`）一次都没执行。
测试是绿的，但它证明的是“初始化块被截断”，不是它标题说的“v2 命令被截断”。
和 S98 review 的 P1-1 同类，之所以按 P2 而不是 P1：这里是单一边界检查、经核对实现本身正确，
且其余 7 个损坏输入用例确实走到了各自的分支；但下一个人删掉 `:408-411` 时测试仍会全绿。

**修法**：让初始化块扫描先正常结束，再留一个孤字节。例如：

```cpp
auto image = makeV2Header (2, 0, { 0x08 });
append (image, { 0x7A, 0x00, 0x00 });		// 合法短延迟之后多出一个孤字节
```

`scanInitBlock` 在 `0x7A`（`delayShort`）处 break，`nextV2` 读完 `(0x7A, 0x00)` 后 `position` 指向最后一个字节，
`size - position == 1` 才命中 `:408-411`。最好再断言一次错误文本（例如直接构造 `DroCommandReader` 并比较
`reader.error() == "truncated DRO command"`），把“打错分支”变成可见失败；如果只保留 `rejects()`，
至少让它过一个会提前失败的构造器，确保失败点不在构造阶段。

### P2-2 交付状态文档停在“等待用户目视”

用户于 2026-12-29 手动测试并确认“感觉效果还不错”，但以下四处仍写待确认：

- `docs/research/2026-12-28-dro-visualisation.md:6` 状态行：“M4 自动化冒烟完成、GUI 目视待用户确认”；
- `docs/research/2026-12-28-dro-visualisation.md:200`：“本轮未启动 GUI；界面目视（OPL2/OPL3 面板、MIDI 列表）由用户确认”；
- `docs/desgin/2026-12-28-dro-visualisation.md:6` 状态行：“M4 自动化语料冒烟完成、GUI 目视待用户确认”；
- `docs/desgin/2026-12-28-dro-visualisation.md:263` M4 行：“**自动化部分完成**……GUI 目视待用户确认”，
  以及 `:310` “未在自动化中完成、交给用户的项：GUI 目视确认（未启动窗口）”。

按项目约定，里程碑完成一项就回写状态表再提交。建议 M4 状态改为“**完成**（自动化 21/21；
GUI 目视于 2026-12-29 由用户手动确认）”，并同步调研文档两处，保留“自动化未开窗口”的事实描述即可。

### P3-1 CMake 注释仍写 “(S98 today)”

```711:711:plugin/CMakeLists.txt
# Tests/formats/ holds format loader tests (S98 today); they share the chip-test support header
```

现在该目录同时放 `S98Test.cpp` 和 `DroLoaderTest.cpp`。改成 `(S98, DRO)` 或直接删掉括号里的限定，
否则下一个人会以为 DRO 测试放在别处。

### P3-2 缺 v2 OPL2 丢弃 port 1 写的断言

`DroLoaderTest.cpp:445-455` 用 v1 的 `0x03` 选择器测了“单 OPL2 没有第二个芯片，selector 1 写被丢弃”；
但调研 §3 记录的真实语料事实是 v2 的 `dirtyold.dro` 有 71 条 **port 位（bit 7）** 写。两条路径最终都进
`routeSelector`，逻辑分支相同，但 v2 的“port 位 → selector”转换 + 单 OPL2 丢弃这个组合没有直接断言。
补一个几行的用例：`makeV2Header (0, 0, { 0x08 })`，流里写 `0x00, 0x55` 与 `0x80, 0x66`，断言只有 1 条写、
`port == 0`。这能把语料事实锁在 CI 里。

### P3-3 调研 §3 的 v2 OPL3 文件数写多了

`docs/research/2026-12-28-dro-visualisation.md:150` 列出 OPL3 共 5 个：`prehist.dro`、`wlove.dro`（v2，头写
`DualOPL2`，靠 `0x105` 检出）、`dune1.dro`、`samurai.dro`（v0）、`square.dro`（v2）。所以 v2 OPL3 是 **3 个**，
但 `:156` 写“**4 个** v2 OPL3 文件均写 `0x105 = 0x01`；`square.dro` 写 `0x104 = 0x04`（4-op）”。
本轮实测（解析 `test_file/dro`）：v2 OPL3 = `prehist.dro`、`wlove.dro`、`square.dro` 共 3 个，3 个都在初始化块
写 `0x105 = 0x01`，`square.dro` 另写 `0x104 = 0x04`。把 `:156` 改成“3 个 v2 OPL3 文件”即可（OPL2 16 / OPL3 5 的总数正确）。

### P3-4 `midi-output-design.md:827` 的历史日志

设计文档 §5（`docs/desgin/2026-12-28-dro-visualisation.md:223`）把 `midi-output-design.md` 的 `:275,623,660,827`
列为待更新位置，实际改了前三处，`:827` 是 2026-10-19 决策日志里的一行“S98/DRO/GYM、MIDI 文件、虚拟端口也不做”。
那行是带日期的历史记录，不改它本身没错；但要么在日志表顶部补一条 2026-12-28 的记录
（“S98 已于 12-27、DRO 已于 12-28 通过格式 loader 接入 MIDI”），要么别在设计文档里宣称更新过该行，
避免两份文档对“这里现在支持什么”给出不同答案。

### P3-5 三处小可读性

- `DroCommandReader.cpp:300-303`：

  ```cpp
  if (fileHardware == 1)
  {
  	resolvedHardware = hardwareFor (2, fileHardware, touchedOpl3, opl3Enable);
  }
  ```

  这里 `2` 是“版本参数”的魔法字面量，而函数处在只处理 v2 的分支里，`major` 本来就是 2。
  `hardwareFor` 对原始值 `0` 与 `>= 2` 的返回不依赖检测标志，因此可以直接
  `resolvedHardware = hardwareFor (major, fileHardware, touchedOpl3, opl3Enable);` 去掉 `fileHardware == 1` 这层
  重复判断；行为逐位相同（v2 raw 1 走检测分支，其余原样返回）。
- `DroCommandReader.h:50-51` 的镜像清单只写了 `1` 和 `2` 的含义，漏了 `0` = OPL2（`hardwareFor` 与
  `Hardware` 注释都有）；补上 `0` 这一项，清单才完整。
- `DroCommandReader.cpp:64-68`：签名正确但不足 `0x10` 字节的镜像也报 `"not a DRO stream"`，
  与真正非 DRO 文件同一句话（libvgm 的 `PlayerCanLoadFile` 用 `0xF1`/`0xF0` 区分“太小”与“签名不对”）。
  目前 `SongIrLoader` 丢弃 `error`（S98 review 保留的 P3-2），不影响功能；顺手把短文件单独报
  `"truncated DRO header"` 能让未来的分析失败提示更准确。

## 四、架构评估：能否长期迭代

**可以，而且这次验证了“加格式”的路径确实只有一处。** 关键点：

- `formats/dro` 不 include libvgm、JUCE 或 MIDI 头，只产出 `midi::ChipKind` + `RegisterWrite`；
  `DroSongLoader` 同样不知道“音符”是什么。下一个格式（GYM）只需 `formats/gym` + `SongIrLoader` 一行 +
  `TOYBOX_SONG_LOADER_SOURCES` 一处，三个目标自动共享；现有解码器/MIDI/显示/UI 不需要为格式改。
- 分派键仍是 libvgm 自己选的 `playerType`（`FCC_DRO`），播放与分析不会分叉；没有第二份 magic 嗅探或扩展名判断。
- 播放与显示/MIDI 读同一份 `SongIr`（`LibvgmSongInstance::prepare` 单次解析），DRO 没有引入第二份解析。
- 时基不变量（`tickRate = 1000`、下游按秒换算）经 S98 时已收口，DRO 只负责声明，1000 Hz 下的轮询步长与
  OPL 节奏门（100 tick）自动正确。
- 后续格式有两条已知的“需要改动”路线：仍在 libvgm 内的（GYM）是加 loader；不在 libvgm 内的（SPC/GSF）
  是新 backend + loader，芯片层需要新解码器。DRO 的交付没有给前者留障碍，也没有假装覆盖后者。

**继承而非本次引入的债**：`SongIrLoader` 丢弃 `error` 文本（S98 review P3-2 保留记录）；
DRO 播放时长读头部 `lengthMS` 而 `SongIr::totalTicks` 取解析流末尾（D8 记录，不改播放行为）；
OPL3 4-op 合并与 OPL3 节奏 `capturePatch` 未做（非目标，VGM 与 DRO 同样受影响）。

## 五、与 `code-quality.md` 的关键条对照

| 条款 | 评估 |
|---|---|
| §2 注释写为什么 | 通过：每条 quirk 引用被镜像代码行号与原因；头注释与实现的差异只解释一次 |
| §3 高内聚/低耦合 | 通过：格式层纯字节解析、loader 只做格式到 `SongIr` 的翻译，不跨层 |
| §4 可扩展 | 通过：`formats/<fmt>` + 表一行；CMake 源列表收成一份；`hardwareFor`/`routeSelector`/`addChips` 各一处 |
| §5 不留债 | 基本通过：P3-1、P3-5 是字段/注释级小账，顺手可清 |
| §7.5 核心断言、界面用眼睛 | 单测覆盖扎实；P2-1 一条负向用例打偏，需改；界面已由用户肉眼确认，待回写文档 |
| §8/§9 提交即最小可读单元、重构不夹带行为变更 | 通过：纯搬移、纯 CMake、纯脚本拍平各自独立提交且说明写清不变行为 |
| §12 位宽/枚举去实现里读 | 通过：版本启发式、头偏移、硬件对调、`regCmdCnt` 边界全部对照 `droplayer.cpp` 并有测试 |
| §13 一份数据一个来源 | 通过：路由/槽位/时基/`totalTicks` 各自唯一写入点；`error` 丢弃为既有债 |
| 文档一致性 | 未过：P2-2（M4 状态）、P3-3（v2 OPL3 计数）、P3-4（历史日志） |

## 六、建议修复顺序

1. **测试补强（一次只改测试）**：P2-1（让用例真的命中 `nextV2` 的截断分支，最好断言错误文本）+ P3-2
   （v2 OPL2 的 port 1 写丢弃断言）。
2. **文档/注释回写（不改行为）**：P2-2（M4 状态与用户确认记录，调研与设计各两处）、P3-3（v2 OPL3 计数）、
   P3-1（CMake 注释）、P3-4（历史日志或设计 §5 清单二选一）、P3-5（三处小可读性，可并入同一提交）。
3. 清洁构建 + 全量 `ctest` 后，按项目惯例先模拟 master 流水线再决定合入。

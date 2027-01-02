# 示波器面板 feature 完整代码审查（M6/M7 后）

> 分支：`feature/oscilloscope-panel`（HEAD `3a34a1c`，相对 `master` `3dd0668` 共 15 个提交、53 个文件、+8698/−84）
> 审查日期：2027-01-02
> 关联记录：`docs/review/2027-01-01-oscilloscope-panel-review.md`（M1–M5 审查，含 2 个 P2 与 10 个 P3 的修复记录）；本篇是加入 M6（每格 M/S、`scope.mutedDisplay`）与 M7（单格 Ctrl/Alt+滚轮、常驻读数、滚轮步进设置）之后的完整复审
> 对照文档：`docs/research/2027-01-01-oscilloscope-panel.md`、`docs/desgin/2027-01-01-oscilloscope-panel.md`（D1–D17 与 §4 模块设计）、`docs/desgin/2027-01-01-oscilloscope-panel-prototype.html`、`.codebuddy/rules/code-quality.md`
> 本轮基线（实测）：`ctest --test-dir build` **65/65 通过**（21.4 s）；`uv run --project tools toybox-build --test --no-deploy` 增量构建后全量 `ctest` 通过（3 分 47 秒，含构建与 `compile_commands.json` 更新）；颜色字面量自检（除 `Theme.cpp` 外无 `Colour (0x` / 非 `transparentBlack` 的 `Colours::`）输出为空；`git diff --check` 输出为空；新增源码无 TODO/FIXME。
>
> 结论：**没有发现 P1/P2 功能缺陷。** 音频路径逐样本不变，`render()` 仍只做算术 + 原子写；可听判定、逐轨捕获、主题颜色、设置默认值都收在单一来源；M6/M7 的交互（M/S 与 Mixer 双向同步、`zero`/`freeze`、Ctrl/Alt+滚轮方向与归一化门控、读数与悬停提示、换歌重置）都有脚本断言。
> 发现 **13 个 P3**，全部是规范、注释/文档过时、重复模板或测试缺口，均未影响当前行为；列在 §三，已按 §六 的顺序处理并在 §七 记录。

## 一、审查范围与方法

1. 逐文件读 `git diff 3dd0668..3a34a1c`：核心是 `TrackScope.{h,cpp}`、`PlaybackEngine.{h,cpp}`、`OscilloscopePanel.{h,cpp}`、`ScopeLayout.{h,cpp}`、`ContentSlot.{h,cpp}`、`SettingsOverlay.{h,cpp}`、`SettingsStore.{h,cpp}`、`SettingsDefaults.h`、`NumericSettings.cpp`、`Theme.{h,cpp}`、`Icons.{h,cpp}`、`IconButton.{h,cpp}`、`ChannelStrip.cpp`、`ChannelButtonMetrics.h` 与三个后端的 `chipIndex` 填写；以及 i18n（en / zh-Hans）、测试与 harness 脚本、设计/调研/审查文档。
2. 对照设计文档 D1–D17、§2.1–§2.3 的不变量、§4 的模块职责与 §7 测试计划；对照 `code-quality.md` 全文（重点 §1 命名、§2 注释、§3/§4 架构、§5 技术债、§6 可测试、§7 颜色、§10 跨型号、§12 常量、§13 单一来源）。
3. 实跑：`ctest --test-dir build --timeout 400 -j 4`（65/65，21.4 s）；随后 `uv run --project tools toybox-build --test --no-deploy` 增量构建并再跑全量 `ctest`，全部通过。
4. 静态自检：颜色字面量 grep（排除 `Theme.cpp`）为空；`git diff --check` 为空；新增源码 TODO/FIXME 扫描为空；审计 i18n 键是否被 `Source`/`Tests` 引用（结果见 R-4）。
5. 未做项：本轮没有改任何代码，因此没有新建干净 `build` 目录重编，也没有重跑 `uv run --project tools pytest`（上次交付时 50 passed）；按项目规则没有启动 GUI，界面结论来自 M7 已查看的 `build/shots/oscilloscope-*.png` 与 `settings-oscilloscope.png`；`dist/` 仍是 M7 验证阶段的构建（构建标识 `3c277bd4-dirty`），本审查文档提交后未重新发布。

## 二、值得保留的做法

1. **纯逻辑与绘制彻底分离**：`playback/TrackScope.{h,cpp}` 的 `detectPeakSpeedTrigger` / `detectRisingEdgeTrigger`（移植自 `reference/FamiStudio/FamiStudio/Source/Utils/OscilloscopeTriggers.cs:85-127`，已逐行核对非循环路径一致）、`computeTrace`、`colorSlot`、`ringCapacityFor`、`wheeledWindowMs` / `wheeledAmplitudeZoom` 都是可传参调用的纯函数；`ScopeLayout` 只算整数矩形。容量从 `settings::scope::maxWindowMs` 的取值范围推导（`ringCapacityFor`：`block + 3*maxWindow + 1` 再向上取 2 的幂），不从某首歌的观测样本数推。
2. **一处一个事实**：`PlaybackEngine::trackIsAudible()` 是唯一的 mute/solo 可听规则，`mixTracks()` 的 `effectiveGain`、`emitMidiForBlock()` 与面板的 `isTrackAudible()` 共用；面板不重算独奏规则、不保存本地 M/S 状态，每帧从 `TrackState` 原子量镜像到按钮。`TrackInfo::chipIndex` 由后端在生成轨道与芯片卡片的同一次构建中填写，UI 不按名称猜。设置默认/边界只在 `SettingsDefaults.h`，数值项统一进 `NumericSettings` 表，`keyboard.refreshHz` 与 `scope.refreshHz` 各管一个视图且旧键不保留兼容读取。
3. **主题四步法与约束**：`scopeTile` / `scopeGrid` / `scopeColors[32]` 在 `Palette` 末尾追加，`kLight`/`kDark` 同位置初始化，访问器 `scopeColor()` 负责双向回绕，`Theme.cpp:12-15` 用 `static_assert` 锁住 32 色与 `kScopeColorCount` 一致；除 `Theme.cpp` 外无颜色字面量。
4. **音频线程契约明确**：`mixTracks()` 只增加每块一次 `trackScopeWanted` 原子读与每轨一组原子写；`ScopeRing` 容量覆盖 3W + 一个最大块，写入顺序为样本先写、`written` 以 release 发布，读侧以 acquire 取计数。环的重建与清空（`installSong` / `resetState` / `stop` / `seekAllPlayersTo` / `setTrackScopeWanted(false→true)`）都在消息线程持锁并自增 generation，且 `render()` 持同一把 try-lock，二者不会并发改环；moved-from 的 `ScopeRing` 已显式清空容量并有断言。
5. **测试分层与断言质量**：`TrackScopeTest.cpp` 覆盖环、触发、显示管线、滚轮步进、颜色槽位与 FakeBackend 引擎捕获（增益/静音/独奏/声像、暂停/停止/seek/切页/采样率重建、generation）；`PlaybackCoreTest` 覆盖设置默认/round-trip/越界 clamp/手工文件非法枚举回退/旧 `ui.refreshHz` 忽略与 35 个示波器文案键的中文翻译；`UiButtonTest` 覆盖布局纯函数（12 轨 4×3、19 轨 5×4、窄宽、override 1–5、空网格）与两套主题 32 色互异、不透明、回绕；`vgm_app_test` 的 `oscilloscope-mute-solo.txt`（43 条）、`oscilloscope-wheel.txt`（54 条）、`oscilloscope-settings.txt`（55 条）直接读面板自身的数据，而不是另建一份状态。断言写的是“应当”，容差足够紧（如 `rmsOf` 容差 0.004–0.006 对 0.16% 的漏音量级）。
6. **可读的“为什么”注释**：如 `PlaybackEngine.cpp:579-581` 写明暂停恢复保留环是有意的显示取舍；`OscilloscopePanel.cpp:330-331` 写明逐轨覆盖值为何不放在 `Tile`（generation 重建会丢失）；`OscilloscopePanel.cpp:903-905` 写明 `isReversed` 与物理方向的换算；`SettingsOverlay.cpp:1749-1751` 写明 `changeItemText` 只更新下拉项、需要 `refresh()` 重选。
7. **交互语义有设计依据且覆盖边角**：Ctrl 优先于 Alt、忽略惯性事件与 `|deltaY| < 0.01`、归一化开启时 Alt 被消费但不改存储倍率、暂停时滚轮仍生效、seek/stop/切页/混音器重建保留单格状态、换歌（`songChanged`）全部重置、降级卡与空态不响应滚轮且无 M/S 按钮、M/S 按钮上冒泡的滚轮仍作用于该格——均能在脚本里找到对应断言。

## 三、问题清单（全部 P3，已修复，提交见 §七）

| # | 级别 | 位置 | 问题 | 建议 |
|---|---|---|---|---|
| R-1 | P3 规范/注释过时 | `plugin/Source/settings/SettingsStore.h:308-310` | 孤立注释仍写“范围在 `SettingsDefaults.h`（`settings::window`）”，但刷新率已改名为 `keyboard.refreshHz`，边界移到 `settings::keyboard` 且已进入 `NumericSettings` 表；它现在夹在 scope 声明与导出设置之间，指向错误 | 删除该注释，或改写为 `getKeyboardRefreshHz` 的说明并移回它上方 |
| R-2 | P3 文档过时/同步 | `docs/review/2027-01-01-oscilloscope-panel-review.md:3-7, 59-65` | 该文基线停在 M1–M5（`ea42c4b`、ctest 63/63、7 项设置），与 HEAD（M6/M7、65/65、10 项设置、mute-solo/wheel 脚本）脱节，且没有指向本篇 | 在旧文头部加一行“后续复审见 `2027-01-02-oscilloscope-panel-review.md`”，或在旧文末尾补一条历史说明；不要改写旧文当时的实测数字 |
| R-3 | P3 文档组织/引用 | `docs/desgin/2027-01-01-oscilloscope-panel.md:298`、`plugin/Source/backends/libvgm/LibvgmSongInstance.cpp:724` | `TrackInfo.chipIndex` 的“芯片分组来源”条目写在 §4.6 Theme 小节内（§4.6 标题在 :267），源码注释因此也引用 §4.6；按语义它属于后端/引擎模块 | 把该条移到 §4.2（`PlaybackEngine` / `SongBackend`），注释引用改为 §4.2；§4.6 只保留颜色槽位映射（`TrackScope.h` 对 §4.6 的引用仍成立） |
| R-4 | P3 技术债/孤儿文案键 | `plugin/assets/i18n/{en,zh-Hans}.lang` | 旧 Visualiser 占位页遗留的 10 个键在 `Source` 与 `Tests` 中均无引用（两语言各一份，`master` 上已存在）：`visualiser.title`、`visualiser.subtitle`、`visualiser.footer`、`visualiser.item.chip`、`visualiser.item.midi`、`visualiser.item.spectrum`、`visualiser.item.waveform`、`visualiser.scopeHint`、`visualiser.scope`、`visualiser.exportEmpty`；本分支删占位面板时清掉了 `visualiser.scopeIdle`，但没清这一组 | 按规则 §5 一次删掉，两语言同步；`PlaybackCoreTest` 的键完整性测试会兜底 |
| R-5 | P3 可维护性 | `plugin/Source/ui/SettingsOverlay.cpp:1394, 1610, 1698` | 示波器设置页 10 个行在构造函数、`resized()`、`refreshLanguage()`（以及 `refresh()`）各自按顺序枚举一遍；三个枚举下拉框各重复一遍 addItem / onChange / changeItemText / setSelectedId 四段（表本身在 :1325-1390） | 用行描述表（caption / control / 布局种类）驱动 `resized()` 与 `refreshLanguage()`；抽一个 `setUpEnumCombo` 泛型助手；加第 11 行时只改一处（届时 620 px 面板高度需改为可滚动或继续增高） |
| R-6 | P3 可维护性 | `plugin/Source/settings/SettingsStore.cpp:444-656, 1191-1280` | 17 个新访问器重复“clamp → 与当前值比较 → `file->setValue` → `saveIfNeeded` → 写错误串 → `broadcastChange`”模板；枚举拼写（`"peak"`、`"rising"`、`"off"`、`"chip"` 等）在 `toString` 与 `*FromString` 各写一遍 | 抽私有助手（如 `commit()`、`writeBool/writeInt/writeEnum`）；枚举改用一张 `{枚举值, 拼写}` 表同时生成两个方向，避免第五种模式加漏一侧；既有 setter 不强制统一（它们有不广播的旧语义） |
| R-7 | P3 健壮性/测试缺口 | `plugin/Source/backends/libvgm/LibvgmSongInstance.cpp:588-630` | 隐藏 T6W28 半片的兄弟查找：内层 `for (const auto& sibling : devices)` 会先匹配到 `device` 自身（type、`devCfg`、`instance & ~1u` 全相同），只因隐藏片 id 不在 `chipIndexById` 才继续；这个依赖是隐式的，改动首循环或插入顺序就会失效。另外仓库没有 T6W28 资产，`PlaybackEngineTest` 的 `chipIndex` 断言没有覆盖到这个分支 | 条件显式排除自身（`sibling.id != device.id` 或 `! isHiddenT6W28Half(sibling)`），查找可改按键 `(devCfg, instance & ~1u)` 一次映射；把隐藏半片归属规则提成纯函数并用合成 `PLR_DEV_INFO` 表加单测（规则 §10 要求跨型号验证） |
| R-8 | P3 一致性/单一来源 | `plugin/Source/playback/TrackScope.h:80`、`plugin/Source/settings/SettingsDefaults.h:113` | `TraceOptions::normalise = true`，而交付的 `settings::scope::normalise = false` 是同一偏好的两份默认值（前次审查 #11 已记录接受，但仍是给新调用者的陷阱） | 把结构体默认改为 `false` 与默认一致；或在 `TraceOptions` 注释里明确“默认值仅供测试构造，生产调用方必须从 `SettingsStore` 填满” |
| R-9 | P3 可读性/职责 | `plugin/Source/ui/OscilloscopePanel.cpp:272-481, 983-1134, 679-695` | `refresh()` 约 210 行，混住设置读取、模式判定、重建、逐轨/降级填充与布局/重绘；`paintTile()` 约 150 行，背景/标签/读数/曲线四段写在一个函数；`readoutText()`（含 `String::formatted` 与 `i18n::tr`）在每次绘制时对每格调用（:1067），悬停重绘会重算所有格，而不是在 `refresh()` 时算好（D16 计划本就是每帧重算文本） | 按阶段拆小函数（如 `applySettings()`、`classifyMode()`、`refreshFallbackTile()`、`refreshTrackTile()`、`paintTileBackground/Label/Readout/Trace()`）；读数文本写入 `Tile`，`paint` 只读 |
| R-10 | P3 可测试性 | `plugin/Source/ui/ContentSlot.cpp:1899` | 刷新率按视图切换的 `wantedRefreshHz()` 没有断言；harness 没有消息循环里的 `Timer`，旧审查 §7 已记录无法直接覆盖，但这段是纯选择逻辑 | 拆成纯函数（输入 `ContentView`、键盘/示波器刷新率，返回所选 Hz）并在 `vgm_core_test` 断言三种视图的取值，`ContentSlot` 只负责读数与 `startTimerHz` |
| R-11 | P3 一致性 | `plugin/Source/ui/ChannelStrip.cpp:196` | master 通道条的 solo 按钮 id 会成为 `mixer.track.-1.solo`（`trackIndex` 默认 -1），与同一处定义的 `mixer.master.mute` 不对称；按钮虽隐藏但 id 规则会误导后续脚本 | 写成 `master ? "mixer.master.solo" : "mixer.track." + index + ".solo"` |
| R-12 | P3 文档精确性 | `plugin/Source/playback/PlaybackEngine.h:239` | `hasTrackScopes()` 内联读非原子的 `trackScopesUsable`，注释没有像相邻的 `readTrackScope()` 那样写明“message thread only”，音频线程误用会构成数据竞争 | 在注释补“消息线程（与 `getTracks()` 相同）”，或把该字段改为原子量并说明只读 |
| R-13 | P3 命名/风格 | `plugin/Source/ui/OscilloscopePanel.cpp:936-1047` | `paint()`/`paintTile()` 里夹着未命名度量：`6.0f` 圆角、`0.5f` 内缩、`13.0f`/`12.5f`/`11.0f` 字号、`iconSize = 15`、`removeFromLeft (5)`、`> 12`、标签右侧 `+ 8`；同文件顶部已有 `kTile*` 命名块，风格不一致 | 把这些值与已有常量放在一起命名（如 `kTileIconSize`、`kNoticeCornerRadius`、字号常量），或复用 `theme::` 的既有字号约定 |

## 四、与 `code-quality.md` 关键条对照

| 条款 | 评估 | 说明 |
|---|---|---|
| §0 时间是充足的 | 通过 | 交付包含独立原型、设计文档、两种主题截图与多轮测试；没有“先这样”的补丁代码 |
| §1 名字说明意图 | 通过（R-13 轻微） | `windowMs` / `refreshHz` / `windowWheelStep` / `mutedDisplay` / `chipIndex` 均带单位或语义；仅绘制层留有一组局部魔法数 |
| §2 注释写为什么且只写一次 | 基本通过（R-1） | quirk 与取舍都有理由注释；R-1 是一处改名后遗留的过时注释 |
| §3 高内聚、低耦合 | 通过（R-9 建议拆分） | 领域算术全在 `playback::scope`，UI 不出现芯片名；`OscilloscopePanel` 通过回调与 `PlaybackEngine` 通信，不包含设置遮罩 |
| §4 可扩展 | 基本通过（R-5、R-6） | 视觉/文案/数值设置表与 `kPages` 注册都是一行；设置页的“行”与 `SettingsStore` 的 setter 仍有多处手写位置 |
| §5 不留技术债 | 部分（R-4） | 旧键 `ui.refreshHz` 直接改名不兼容是正面例子；孤儿文案键是遗留债 |
| §6 可测试（纯逻辑可调用） | 基本通过（R-7、R-10） | 触发、管线、布局、颜色槽位可断言；T6W28 归属与视图刷新率选择还埋在非纯函数里 |
| §7 颜色走主题 | 通过 | 四步法齐全、`static_assert` 锁数量、自检为空；`scopeColor` 双向回绕有测试 |
| §7.5 核心断言、界面用眼睛 | 通过 | 核心全断言；界面靠 `shot` 出图并已在 M6/M7 查看；本审查未重看截图（见 §一 未做项） |
| §10 位域/映射跨型号验证 | 部分（R-7） | `colorSlot` 的四种模式与 `chipIndex` 范围有断言；T6W28 隐藏半片的映射只有代码路径没有测试 |
| §12 常量从范围推 | 通过 | 环容量从 `maxWindowMs=100` 推；固定缓冲与步进范围都来自 `SettingsDefaults.h`，不从某首歌的观测值推 |
| §13 一份数据一个来源 | 基本通过（R-8） | 可听判定、芯片归属、设置默认、主题颜色都是单源；`TraceOptions` 的 `normalise` 默认值是唯一残留的双写 |
| §8/§9 提交可读、重构不夹带 | 通过 | 文档与实现分两个提交；M6/M7 作为 `feat(oscilloscope)` 单独一笔，未夹带无关重构 |

## 五、验证记录（2027-01-02 实测）

- `ctest --test-dir build --timeout 400 -j 4`：**65/65 通过**，21.38 s（`app` 23 项、`integration` 35 项、`unit` 5 项）。
- `uv run --project tools toybox-build --test --no-deploy`：增量构建成功；提示 `all registered tests passed`；`compile_commands.json` 已更新；未复制到 `dist`（`--no-deploy`）。
- 颜色字面量自检（`Theme.cpp` 之外）：无命中；`git diff --check 3dd0668..3a34a1c`：无输出；`TODO/FIXME` 扫描：无命中。
- 未做：干净 `build` 目录重编（本轮未改源码）；`uv run --project tools pytest` 重跑；启动 GUI 或重新截图；重新发布 `dist/`。

## 六、建议修复顺序

1. **文档/文案批（R-1、R-2、R-3、R-4）**：只改注释、设计/审查文档与语言文件，零行为风险。一个 `docs(...)` 提交即可（孤儿键可单独一个 `chore(i18n)` 提交，便于回滚）。
2. **小项批（R-11、R-12、R-13、R-8、R-10）**：各自独立且低风险；R-10 需要拆纯函数并补 `vgm_core_test` 断言，R-8 改默认值后确认 `TrackScopeTest` 仍全绿。
3. **结构批（R-5、R-6、R-9、R-7）**：按规则 §9 单独提交，标题写 `refactor` 时不得改变运行时行为；R-7 新增的 T6W28 合成设备表测试先写、先红后绿；R-9 拆分后所有 `oscilloscope-*.txt` 与截图产物应保持通过/等价。
4. 每批完成后执行 `uv run --project tools toybox-build --test --no-deploy` 与 `uv run --project tools pytest`（改动 `tools/` 时），并在本篇 §七 追加修复记录（提交号、改动、验证数字）。推送、触发 CI 与合并 master 仍等明确的用户指令；`dist/` 重新发布也等指令。

## 七、修复记录（2027-01-02）

13 条全部按 §六 的批次处理，分 8 个提交（未推送、未合并 master，`dist/` 未重新发布）：

| 条目 | 提交 | 处理内容 |
|---|---|---|
| 本篇 | `eb0d5c0` | 新增本审查文档 `docs/review/2027-01-02-oscilloscope-panel-review.md` |
| R-1、R-2、R-3 | `c3ddbbd` | R-1：删除 `SettingsStore.h` 中指向 `settings::window` 的孤立过时注释；R-2：M1–M5 审查文档头部加一行后续复审指向，不改写旧基线；R-3：设计文档 §4.6 的 `chipIndex` 条目移到 §4.2，`LibvgmSongInstance.cpp` 的引用改为 §4.2 |
| R-4 | `02713c5` | 删除 en / zh-Hans 中 10 个无引用的 `visualiser.*` 占位键；两语言键数均为 307，保持对称 |
| R-8、R-10、R-11、R-12、R-13 | `508d299` | R-8：`TraceOptions::normalise` 默认改为 `false` 与 `settings::scope::normalise` 一致，测试显式设 normalise 并断言默认值一致；R-10：新增纯函数 `refreshHzForView()`，`vgm_ui_test` 新增 `checkViewRefreshRate`（见下备注）；R-11：master solo id 改为 `mixer.master.solo`；R-12：`hasTrackScopes()` 注释补“消息线程”；R-13：`OscilloscopePanel` 绘制层的圆角/字号/图标/间距等魔法数命名为常量 |
| R-6 | `7fefa69` | `SettingsStore` 抽出 `commitStoredChange()`、`storeNumericPreference()`，三个示波器枚举各用一张 `{mode, spelling}` 表同时驱动 `toString` 与 `*FromString`（默认值为表首项）；读写/边界/回退行为不变 |
| R-9 | `49700b6` | `OscilloscopePanel::refresh()` 拆为 `applySettings` / `syncTilesWithEngine` / `frameSeconds` / `prepareHistory` / `refreshFallbackTile` / `refreshTrackTile` / `syncMuteSoloButtons` / `finishFrame`；`paintTile()` 拆为 `paintTileBackground` / `Glow` / `Label` / `Readout` / `Trace`；读数在 `refresh()` 写入 `Tile::readout`，绘制与 `scopeReadout.<n>` 查询都读同一个字段，切换语言时由 `refreshLanguage()` 重算 |
| R-5 | `fac8118` | `OscilloscopeSettingsPage` 用一行描述表（`Row`）驱动 `resized()` 与 `refreshLanguage()`，三个枚举下拉框共用 `setUpEnumCombo` / `selectEnumCombo` / `relabelEnumCombo`；组件 id、行顺序、几何、文案和 tooltip 保持不变 |
| R-7 | `3a686b6` | 新增纯函数 `chipCardIndices(devices)` 与文件级 `isHiddenT6W28Half()`：兄弟匹配只接受已有卡片条目的可见设备，显式排除隐藏设备自身与联动设备，不依赖遍历顺序；`describeSong()` 的卡片循环与 `addTrack` 的 `chipIndex` 读同一结果；`PlaybackEngineTest` 新增三条合成设备断言（隐藏半片在兄弟之前、两个 T6W28 对 + 普通 SN76496 + 联动设备、孤立隐藏半片与不同配置对象） |

验证：

- 每批改动后均执行 `uv run --project tools toybox-build --test --no-deploy`（增量构建 + 全量 `ctest`）；最终一次 **65/65 通过**，源码无编译错误。
- `build/plugin/vgm_mixer_test.exe plugin/Tests/assets/minimal.vgm 0.5` 直接运行确认新增断言真的执行：三条 T6W28/chip-card 检查均 `OK`，`Result: all checks passed`。
- 颜色字面量自检（除 `Theme.cpp` 外无 `Colour (0x` / 非 `transparentBlack` 的 `Colours::`）为空；`git diff --check 3a34a1c..HEAD` 为空；工作树干净。
- 未做：`uv run --project tools pytest`（未改 `tools/`）；启动 GUI 或重新截图（R-5 为纯几何/文案等价重构，由 `oscilloscope-settings.txt`、`language.txt` 等脚本覆盖）；重新发布 `dist/`。

备注（与 §三 建议的偏离，均为保持测试目标边界）：

- R-10 的断言放在 `vgm_ui_test`（`ContentView` 属于 `ui/`，`vgm_core_test` 按设计不链接 UI 源码），仍保持“纯函数 + 断言”的形态。
- R-7 的断言放在 `vgm_mixer_test`（`PlaybackEngineTest.cpp`，`vgm_core_test` 按设计不链接 libvgm），仍使用合成 `PLR_DEV_INFO` 设备表，不依赖 T6W28 资产。

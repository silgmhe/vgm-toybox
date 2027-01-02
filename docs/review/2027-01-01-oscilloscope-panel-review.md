# 示波器面板 feature 代码审查

> 分支：`feature/oscilloscope-panel`（`ea42c4b` + 修复提交，相对 `master` `3dd0668` 的 M1–M4 提交）
> 审查日期：2027-01-01
> 审查范围：`git diff 3dd0668..HEAD`（`TrackScope`、`PlaybackEngine` 逐轨捕获与 `chipIndex`、`OscilloscopePanel`、`ScopeLayout`、`Theme`、`SettingsStore` / `NumericSettings`、`OscilloscopeSettingsPage`、`ContentSlot` 接线、i18n 与测试/脚本）
> 对照文档：`docs/research/2027-01-01-oscilloscope-panel.md`、`docs/desgin/2027-01-01-oscilloscope-panel.md`、`.codebuddy/rules/code-quality.md`
> 本轮基线：干净构建（删除 `build/` 后 `uv run --project tools toybox-build --test --no-deploy`，MSVC 14.51 + Ninja Release）通过；`ctest` 63/63（68.5 s）；`vgm_chip_test` 1472 OK / 0 FAIL；`uv run --project tools pytest` 50 passed。
> 后续复审：M6/M7 之后的完整复审见 `docs/review/2027-01-02-oscilloscope-panel-review.md`（本文件保留当时的 M1–M5 记录与基线，不改写）。

## 一、结论

没有 P1 缺陷：音频输出逐样本不变，`render()` 仍只做算术 + 原子写、不分配不加锁，逐轨环的建立/重置都在消息线程且持锁；D1–D12 的要求逐条落在实现与测试中。

发现并修复了 2 个 P2（降级总混音环在停止/seek/换歌后不清空；`outputSampleRate()` 每帧取引擎锁）以及一批 P3（moved-from ring、颜色/枚举映射重复、调色板数量无断言、T6W28 归属依赖遍历顺序、部分历史与奇数窗口测试缺口、存储层非法值回退未测、暂停恢复接缝未写明、工具链 SDK `bin` 路径缺失）。修复后上述基线全绿，相关界面截图均已人工查看。

## 二、审查范围与方法

1. 逐文件读 diff，并用独立的 code-reviewer 子代理以“只读、不给风格偏好、只报有失败模式的缺陷”为条件复核。
2. 对照设计文档 D1–D12、§4 模块职责与规则 §0/§1/§5/§6/§7/§7.5/§12/§13 的各项不变量。
3. 实跑：干净构建 + 全量 `ctest`；`vgm_core_test`、`vgm_ui_test`、`vgm_mixer_test`（VRC7 19 轨、YM2610、OPL4、GYM、NSF、minimal）；`vgm_app_test` 的 `oscilloscope-basic` / `oscilloscope-settings` / `oscilloscope-states` / `language`；`tools pytest`。
4. 界面通过 `vgm_app_test` 的 `shot` 出图并实际查看（深/浅主题、2 列窄窗、混音器关闭降级、四种配色、示波器设置页、本地 19 轨 VRC7 多轨布局）。

## 三、值得保留的做法

1. **纯逻辑与绘制分离**：`playback/TrackScope.{h,cpp}` 把容量推导（从 `maxWindowMs` 取值范围推，不按观测样本数推）、触发检测、去均值/归一化/静音门限和颜色槽位都写成可传参调用的函数；`OscilloscopePanel` 只做布局、缓冲与描边，单测断言 ≥ 60 条。
2. **一个数据源**：逐轨样本只从 `mixTracks()` 的 `srcL/srcR` 取（增益与静音/独奏之后、声像之前）；`TrackInfo::chipIndex` 由后端在生成轨道与芯片卡片同一次构建中填写，“按芯片”配色与芯片卡片天然同数；设置页的选项 id ↔ 枚举映射收进表；`keyboard.refreshHz` 与 `scope.refreshHz` 各管一个视图，旧 `ui.refreshHz` 直接改名不保留兼容读取。
3. **主题四步法**：`scopeTile` / `scopeGrid` / `scopeColors[32]` 在 `Palette` 末尾追加，`kLight`/`kDark` 同位置初始化，访问器 `scopeColor()` 负责回绕；除 `Theme.cpp` 外颜色字面量自检为空；`Theme.cpp` 用 `static_assert` 锁住 32 色与 `kScopeColorCount` 一致。
4. **音频线程契约**：`mixTracks()` 只增加一次 `trackScopeWanted` 原子读取与每轨一组原子写；`render()` 无分配；`setTrackScopeWanted` / seek / stop / 换歌 / 重建都在消息线程持锁重置并把 generation 自增，面板据此清空每轨 `TraceState`。
5. **测试分层**：`TrackScopeTest.cpp`（纯函数 + FakeBackend 捕获 + moved-from ring）、`PlaybackCoreTest`（设置默认/边界/非法值/新旧 key 与中英文文案完整）、`UiButtonTest`（布局纯函数 + 两套主题 32 色）、`AppHarnessTest`（`scope*` 查询读的是面板本身）、`oscilloscope-*.txt`（空态、轨道数、列数、齿轮入口、七项设置生效与回读、静音/暂停/停止/seek/降级/窄窗）。

## 四、问题与处置

| # | 级别 | 位置 | 问题 | 处置 |
|---|---|---|---|---|
| 1 | P2 | `PlaybackEngine.cpp`（`readScope` 路径）、`OscilloscopePanel.cpp` 降级分支 | 混音器关闭时降级卡片读 `readScope()` 的固定环；该环在 stop/seek/换歌时只清逐轨环，不清总混音环，导致停止后仍显示旧波形（D9 要求回居中平直线） | 新增 `PlaybackEngine::resetMixScope()`（清零 `scopeSamples` 并复位 `scopeWrite`），在 `resetTrackScopes()`、`installSong()`、`resetState()` 中调用；`oscilloscope-states.txt` 增加“混音器关闭渲染后非平 → `engine stop` 后平”断言 |
| 2 | P2 | `OscilloscopePanel.cpp` `refresh()`、`PlaybackEngine::outputSampleRate()` | 每帧（30–60 Hz）调 `outputSampleRate()`，内部取引擎锁，与整个音频混音锁竞争，违背无锁轮询的初衷 | 面板在 generation 变化（换歌/采样率重建/模式切换）时缓存采样率到 `cachedSampleRate`；采样率变化必然经 `prepare()`→`rebuildPlayers()`→`installSong()` 递增 generation，因此不会漏更新 |
| 3 | P3 | `TrackScope.cpp` `ScopeRing` 移动构造/赋值 | moved-from ring 保留旧 `ringSize` 但 `samples` 已空，潜在空指针写 | 移动后把源对象的 `ringSize`/`indexMask`/`written` 清零；`TrackScopeTest.cpp` 增加 moved-from 读取/写入断言 |
| 4 | P3 | `SettingsOverlay.cpp` `OscilloscopeSettingsPage`、`KeyboardSettingsPage` | 下拉框 id↔枚举只有单向 helper，反向手写；键盘刷新率滑块的 range/suffix 与 `NumericSettings` 表重复一份 | 触发/配色改为表驱动（`kTriggerItems`/`kColorItems` + `itemIdForMode`/`modeForItemId`），四处在同一张表上取值；键盘刷新率滑块改为读 `numericSetting("keyboard.refreshHz")` 的边界、步长与后缀 |
| 5 | P3 | `Theme.cpp` / `TrackScope.h` | `Palette::scopeColors` 长度 32 与 `kScopeColorCount` 两处各自声明 | `Theme.cpp` 加 `static_assert`（`std::tuple_size<decltype(Palette::scopeColors)>` 等于 `kScopeColorCount`） |
| 6 | P3 | `LibvgmSongInstance.cpp` `describeSong` | T6W28 隐藏半片用“上一个生成的芯片条目”归属，依赖遍历顺序 | 改为芯片循环结束后再按同型号/同配置/同 instance 对找偶数半片的条目；其余联动设备仍随主芯片条目 |
| 7 | P3 | `Tests/TrackScopeTest.cpp` | 没覆盖部分历史（`W ≤ count < 3W`）与奇数窗口 | 增加部分历史（trigger off / peak，含居中窗口）与奇数 W（fallback 与触发对齐）断言 |
| 8 | P3 | `Tests/PlaybackCoreTest.cpp` | 只测了 `*FromString` 函数本身，没有走文件读取路径验证非法值回退与旧 key 不读 | 写入只含非法 `scope.*` 与旧 `ui.refreshHz` 的 XML，`reload()` 后断言默认回退、越界 clamp、旧 key 无效 |
| 9 | P3 | `PlaybackEngine::play()` | 暂停→恢复不清空环，恢复后前约 3W 个样本可能混入暂停前尾部，未写明 | 在 `play()` 写明这是有意的显示取舍，停止/seek 才是清空操作；不改变行为 |
| 10 | P3 | `OscilloscopePanel.{h,cpp}` | `IconButton` 构造时生成的 `btn.oscilloscope-settings` 随即被 `oscilloscope.settings` 覆盖（两重身份） | 接受：`IconButton` 统一自动生成 id，面板按设计文档/脚本使用点分稳定 id；`refreshLanguage()` 重设名称与 tooltip，无功能影响 |
| 11 | P3 | `TrackScope.h` `TraceOptions` 默认值与 `SettingsStore` 兜底默认 | 与 `SettingsDefaults.h` 的 `removeDc`/`normalise`/peak/family 默认存在字面量重复（与既有 `ThemeMode` 的 `fromString` 兜底同一模式） | 保留现状；面板始终从 store 填满全部字段，测试显式构造选项；后续若把枚举默认搬进 `SettingsDefaults` 需先拆开 `SettingsDefaults`→`TrackScope` 的包含方向 |
| 12 | P3 | `tools/src/toybox_tools/build.py` | 干净构建暴露：沙箱下 `vcvars` 找不到 `reg.exe`，虽已有 SDK include/lib 回退，但 SDK `bin/<ver>/<arch>`（`rc.exe`/`mt.exe`）没加入 `PATH`，全新 CMake 配置在编译器检测阶段失败（增量构建因缓存不触发） | `_augment_windows_sdk_environment()` 无论 `INCLUDE` 是否齐全都把 `bin/<ver>/<arch>` 前置进 `PATH`；`tools/tests/test_tool_helpers.py` 增加用例（50 passed） |

## 五、性能实测（对应设计 §7.6）

`build/plugin/vgm_mixer_test.exe "test_file/VRC7/08 City of Birthday.vgz"`（19 轨、2 芯片；`[5] render cost`，20 块 × 512 样本，默认 44.1 kHz）：

| 运行 | 混音（scope 关） | 混音（scope 开） | 差值 | starved blocks |
|---|---|---|---|---|
| 1 | 15.0 ms | 16.2 ms | +1.2 ms（+8.1%） | 0 |
| 2 | 15.6 ms | 17.0 ms | +1.4 ms（+8.5%） | 0 |
| 3 | 15.1 ms | 14.8 ms | −0.3 ms（噪声内） | 0 |

20 块对应约 0.23 s 音频，差值的量级（≤1.4 ms）与短样本计时噪声相当；即使按最坏 +1.4 ms 计，也只占实时预算约 0.6%。设计预期的迁移点 `< 2%` 未被稳定测得，因此只把 `starvedBlocks == 0` 写进断言，重复耗时作为记录而非硬门限。

## 六、验证记录（2027-01-01）

- 删除 `build/` 后执行 `uv run --project tools toybox-build --test --no-deploy`：成功（4 分 39 秒）；`ctest` **63/63**（68.5 s，含新增 `app.oscilloscope-basic`、`app.oscilloscope-settings`、`app.oscilloscope-states` 与扩充后的 `app.language`）。
- `vgm_chip_test`：**1472 OK / 0 FAIL**（与 v0.12.0 基线持平）。
- `uv run --project tools pytest`：**50 passed**（新增 SDK bin 路径用例）。
- `vgm_mixer_test` 抽测：VRC7 19 轨、YM2610（3 s）、OPL4（47 轨/1 芯片组）、GYM、minimal VGM、NSF 均通过（含 `chipIndex` 范围与“分组数 == 芯片卡片条目数”断言）。
- 界面截图查看：`oscilloscope-dark` / `-light` / `-narrow`（700×600，2 列 + 滚动条）/ `-fallback`（提示条 + 单张 Mix 卡片）/ `-by-chip` / `-single` / `-per-track` / `settings-oscilloscope`（七行设置、侧边栏选中 Oscilloscope）；本地 19 轨 VRC7 5×4 布局另图确认。

## 七、已知未做 / 留给后续

- 无头 harness 没有 `Timer`，`ContentSlot` 的“示波器可见时按 `scope.refreshHz` 驱动”无法用脚本直接断言（`wantedRefreshHz()` 逻辑见 `ContentSlot.cpp`，开关页/值链路已由脚本覆盖）；需要手动在 standalone 里观察 30 Hz 流畅度。
- 性能没有设置硬性百分比断言；只有 `starvedBlocks == 0` 门控，耗时差异因 20 块样本太短而波动。
- “有歌曲但无轨道”的空态分支已实现（`scopeNoTracks`）但仓库测试资产里没有零轨道歌曲，没有端到端脚本覆盖。
- 预先存在的未引用文案键（`visualiser.scopeHint` 等）不在本次范围，未清理。
- 本地 `dist/` 未用本分支重新发布（发版时统一构建）。

# `feature/optimisation` 键盘音域窗口修复审查（自动拓宽撕裂，方案 A）

> 范围：`4320e61..b61a70a`（4 个提交：`ab4e6b5` 设置页固定起始音可选项修复、`ff40a7e` 键盘可见窗口单值化与失效修正、`47302e3` 问题与设计文档、`b61a70a` 实机验收记录；13 个文件，+752/−192）。更早的键盘 32 色配色与标题栏主题已在 `docs/review/2027-01-02-optimisation-branch-review.md` 审查并修复，本轮不重复计项。
> 分支 HEAD：`b61a70a`（`feature/optimisation`，未推送）
> 审查日期：2027-01-02
> 对照文档：`docs/issue/2027-01-02-the-keyboard-that-tore-when-its-range-moved.md`、`docs/desgin/keyboard-low-range-design.md`、`docs/desgin/keyboard-labels-and-range-design.md`、`.codebuddy/rules/code-quality.md`
> 本轮基线（实测）：`ctest --test-dir build --timeout 400 -j 4` **67/67 通过**（19.61 s）；`vgm_keyboard_test` `all checks passed`；`vgm_app_test plugin/Tests/scripts/keyboard-range.txt` 与 `keyboard-colours.txt` 均 `all checks passed`；颜色字面量自检（除 `Theme.cpp` 外）为空；`git diff --check` 为空；新增代码无 TODO/FIXME。
>
> 结论：**核心修复方向正确，未发现 P1。** 窗口已从绘制期副作用变为 `KeyboardLayout` 的纯函数结果值，面板只持有一份窗口，表头与所有行读同一个值，行裁剪与脏区半径共享同一个由实际阴影推导的常量；撕裂根因和脏区越界两条都消除，纯函数与几何边界均有断言，实机验收通过。发现 **1 个 P2（功能缺陷，新暴露）** 与 **7 个 P3**：固定起始音生效时平移入口可点却不动窗口、只静默改写 `manualBase`（K-1）；其余为过时注释/死分支、失效规则分散在 4 个写入点、重命名残留、回归脚本只断言窗口值不断言绘制失效、两份被更新过的旧设计文档数值与实现不符、查询哨兵语义不一致。本轮未改任何代码。

## 一、审查范围与方法

1. 逐文件读 `git diff 4320e61..b61a70a`：`plugin/Source/ui/KeyboardLayout.{h,cpp}`、`KeyboardRowLayout.{h,cpp}`、`ContentSlot.{h,cpp}`、`SettingsOverlay.cpp`；测试 `KeyboardLayoutTest.cpp`、`AppHarnessTest.cpp`、`scripts/keyboard-range.txt`；文档 issue 与两份键盘设计文档。
2. 对照 issue 文档全文（§1 截图逐行证据、§2 根因、§4 方案 A、§5 里程碑、§8 实现记录）与 `code-quality.md`（重点 §1/§2/§3/§4/§5/§6/§7.5/§8/§9/§13）。
3. 对 `rowPaintReach = 10` 的推导逐项核对实现常量而不凭注释：卡片磁贴阴影 `kTileShadowBlur 6 + kTileShadowOffsetY 2 + 2 = 10`（`KeyboardRowPaint.cpp:31-32`、`SoftShadow.h:85`）；开关辉光 `compactGlowBlur 5 + accentGlowOffsetY 3 + 2 = 10`（`Theme.h:224,234`、`ButtonPaint.h:137`）；键盘床阴影 `5 + 1 + 2 = 8`（`ContentSlot.cpp:1065`）；离键箭头光晕 `7 + 0 + 2 = 9`，从已外伸 1 px 的方块算起横向 10 px（`ContentSlot.cpp:1309-1310`）。行距 48+2=50、键顶内缩 8，`rowPaintReach = 10` 恰停在邻行键盘起点，`KeyboardLayoutTest::testRowPaintReach()` 断言成立。
4. 实跑：
   - `ctest --test-dir build --timeout 400 -j 4`：67/67（`app` 25、`integration` 35、`unit` 5，另 2 项无标签），19.61 s；新增 `app.keyboard-range` 由 `Tests/scripts/*.txt` 的 `file(GLOB ... CONFIGURE_DEPENDS)` 自动收进 CTest（`plugin/CMakeLists.txt:1220`）。
   - `build/plugin/vgm_keyboard_test.exe`：`all checks passed`。
   - `build/plugin/vgm_app_test.exe plugin/Tests/scripts/keyboard-range.txt`、`keyboard-colours.txt`：均 `all checks passed`。
   - 用临时 harness 脚本（已清理）验证固定起始音 + Ctrl+滚轮：结果见 K-1。
5. 静态自检：颜色字面量 grep（排除 `Theme.cpp`）为空；`git diff --check` 为空；diff 内 TODO/FIXME 扫描为空；本轮改动文件均为 CRLF（与仓库一致）。
6. 未做项：本轮不改源码，未另做干净构建（构建配置与依赖未动；当前 binary 已含 `ab4e6b5`/`ff40a7e` 的代码，HEAD 仅多一笔文档验收记录）；未另跑截图/启动 GUI（实现阶段已看过 `keyboard-shot`/`keyboard-range` 截图并已由用户实机验收）；未推送 CI。

## 二、值得保留的做法

1. **窗口升级为纯函数的结果值**：`KeyboardWindow`（带 `operator==`/`!=` 与"字段由同一整数输入推导、浮点逐位相等"的理由）替代 `KeySpan`；`KeyboardRangeRequest` + `baseNoteFor()` + `windowForBase()` + `windowFor()` 把三股输入优先级、八度对齐、触顶截断全部收进 `KeyboardLayout`，渲染只读值（`KeyboardLayout.h:48-107`）。原 `KeyboardPanel::baseNote()/spanFor()/canShift()` 包装与 `lastSpan` 全部删除。
2. **绘制无副作用、表头与行读同一窗口**：`paintKeyboard()` 与 `paintShiftControls()` 都接收 `const KeyboardWindow&`；表头命中矩形改由纯函数 `shiftControlLayout(shiftControlsArea())` 计算（`ContentSlot.cpp:951-985`），不再由 `paint()` 写成员；`mouseDown`/`mouseMove` 与 `paint()` 用同一份布局。issue §2.3 列的四个同根症状（表头过期、平移读缓存、命中矩形副作用、每行重算）在这里一起消掉。
3. **窗口变化有唯一整面板出口**：`afterSnapshot()` 在累积新极值并 `relayout()` 后比较 `window != paintedWindow`，变了整面板重绘，行与表头一起更新；未变才走原有按行局部重绘。窗口只在低频事件（新极值、改设置、手动平移、改列宽）变化，整面板重绘代价可接受。
4. **脏区与裁剪单源**：`rowPaintReach` 从实际阴影外延推导（上述 4 项逐条写在注释里）并同时用于整行 `repaint()` 展开与逐行 `g.reduceClipRegion()`（`ContentSlot.cpp:382, 472-480`）；`testRowPaintReach()` 用真实 `layoutRows()` 断言上/下边界都恰停在邻行键盘。即使将来又有面板级状态漏进失效，一行也无法再画进邻行键盘。
5. **列布局单源**：`layOutColumns()` 被 `layoutRows()` 与 `keyboardColumnWidth()` 共用（`KeyboardRowLayout.cpp:7-56`），`testRowPaintReach()` 断言两者宽度一致，避免"面板算窗口的列宽"与"行实际画键盘的列宽"各写一份减法。
6. **查询读面板自己的值**：harness 的 `keyboardBase`/`keyboardWhiteKeys` 走 `ContentSlot::keyboardWindow()` → `KeyboardPanel::currentWindow()`，不是测试侧重算；`keyboard-range.txt` 覆盖初始 C2、播放后 C3 截断（40 键）、Ctrl+滚轮平移与触顶拒绝、固定起始音优先、回到自动保留手动基准、重载歌曲复位。文档中截图对应的具体数字（1076 px 下 54 / 47 键）在 `testWindow()` 里逐值钉住。
7. **设置页修复有原因注释与回归**：`ab4e6b5` 指出 JUCE `ComboBox::addItem` 拒收空文案导致固定起始音根本不可选，改为非空占位并由 `refresh()` 填真实音名（`SettingsOverlay.cpp:1202-1207`）；`keyboard-range.txt` 通过真实设置页选 1/2/0 并用 `keyboardBase` 验证生效，属于行为级回归。
8. **问题文档可追溯**：issue 把截图逐行证据、数值核对（溢出 22 px 中落入邻行键盘 14/32 ≈ 44%）、备选方案对比、决策与验收状态都写清了；`47302e3`、`b61a70a` 分开记录实现与实机验收，提交说明写"为什么"（规则 §8）。

## 三、问题清单

| # | 级别 | 位置 | 问题 | 建议 |
|---|---|---|---|---|
| K-1 | **P2** 功能缺陷（新暴露） | `plugin/Source/ui/ContentSlot.cpp:1348-1364`（`shiftOctaves`）、`:1001-1010`（箭头可用性）、`:592-600` / `:618-628`（两个平移入口）；`plugin/Source/ui/KeyboardLayout.cpp:107-110`；由 `plugin/Source/ui/SettingsOverlay.cpp:1202-1214`（`ab4e6b5`）变为用户可达 | 固定起始音（设置页选 C1/C2/C3）生效时，`baseNoteFor()` 让设置压过 `manualBase`，但平移入口仍按 `canShift(window)` 绘制为可用，`shiftOctaves()` 也照样执行并写入 `manualBase = window.base ± 12`。结果是：点击表头箭头、点击行内离键箭头或 Ctrl+滚轮**窗口完全不动**，却静默改掉了隐藏的手动基准；之后只要把起始音改回"自动"，窗口会跳到这个从未生效过的值。实测（`vrc7_song.nsf`，播放后自动基准 C3=60）：设固定起始音 C1(24) 后 `wheel view.keyboard 600 300 -0.5 ctrl`，`keyboardBase` 仍为 24；再改回"自动"得到 **`keyboardBase == 12`（C0）**，而不是歌曲观察范围 60 或切固定前的 24。该潜伏逻辑在 `ab4e6b5` 之前因下拉框只有"自动"一项而不可从 UI 触发；`keyboard-low-range-design.md` §3.4 还承诺"点它就能去看"，此处点它无效。 | 先定语义：按现有优先级（注释、`KeyboardRangeRequest` 文档与 `testWindow()` 一致选择"设置 > 手动"），则 `shiftOctaves()` 在 `getKeyboardStartNote() >= 0` 时直接返回且**不写** `manualBase`；表头箭头与离键箭头在固定起始音下画成禁用/不显示（与 `mouseDown` 用同一判定，避免"看起来能点"）；或在选择固定起始音时清除 `manualBase`，使回到"自动"能跟随歌曲。无论选哪种，在 `keyboard-range.txt` 补两条断言：固定起始音下滚轮/箭头后 `keyboardBase` 不变；随后回到"自动"的期望值（跟随歌曲或明确保留的基准）。现有脚本 `keyboard-range.txt:58-84` 目前把"回到自动 → 48"固化成了期望，需一并复核。 |
| K-2 | P3 注释与实现矛盾 | `plugin/Source/ui/ContentSlot.cpp:1346-1347` | `shiftOctaves()` 的注释仍写 "the setting and the song's observed range both yield to it until the next song"，但 `baseNoteFor()` 实现、`KeyboardLayout.h:76-80` 的优先级说明与 `KeyboardLayoutTest.cpp:132-134`（"the start-note setting beats both"）都是**固定起始音压过手动平移**。读注释的人会得到相反结论（也是 K-1 的根源之一）。 | 随 K-1 一并把注释改为"歌曲观察范围让位于手动平移；设置页的固定起始音压过两者"，并指回 `KeyboardRangeRequest` 的优先级说明，不重复展开。 |
| K-3 | P3 死分支/过期注释 | `plugin/Source/ui/ContentSlot.cpp:1181-1197`；对照 `plugin/Source/ui/KeyboardLayout.cpp:152-163` | `windowForBase()` 已用 `while` 修剪保证 `lastNote <= lastMusicalNote`，其注释还专门写了"invariant belongs here, where it can be asserted, rather than in a `continue` inside a paint loop"；但 `paintKeyboard()` 白键循环仍保留 `if (keyNote > lastMusicalNote) continue;`，且上方注释仍说"白键数是向上取整的估计，最后一一两个在这里丢掉"。这是过时补丁：对 `windowFor*` 产出的任何窗口都不可达，反而会掩盖将来不变量被破坏。黑键循环的同一检查（`:1208`）仍然必要（G8 的 G#8=128 不存在），保留即可。 | 删除白键循环里的 `continue` 与那段注释；把不变量交给测试：在 `KeyboardLayoutTest` 对宽度样本 × 所有八度对齐的 `base`（0..120 步长 12）断言 `noteForWhite(base, whiteKeys-1) == lastNote <= lastMusicalNote` 且每个白键都 ≤ 127；八度标签循环的 `break` 可保留为防御或同样处理并注明。 |
| K-4 | P3 失效规则分散、`paintedWindow` 多写者 | `plugin/Source/ui/ContentSlot.cpp:311-319, 541-542, 596-597, 1359-1363`；`:873-886`；字段注释 `:1419-1426` | "窗口变了 ⇒ 记下 `paintedWindow` 并整面板重绘"这条规则被抄在 4 个调用点：`afterSnapshot` 检查返回值后才做，`resized`、点起始音按钮、`shiftOctaves` 都丢弃 `refreshWindow()` 的返回值并各自补 `paintedWindow = window; repaint();`。`refreshWindow()` 的文档却称自己是 "the single place ... that knows a moved window needs the whole panel repainted"，与实现不符（规则 §13：同一语义多个写者，下次新增路径漏写一行就会每帧误判窗口移动或漏重绘）。另外 `afterSnapshot` 先 `repaintChangedRows()` 再判断 `windowMoved`，窗口移动那帧会同时发出若干局部重绘和一次整面板重绘（无害但多余）。 | 让 `refreshWindow()` 自己负责整条规则：算出新窗口，若 `changed` 则 `paintedWindow = window; repaint();`，返回是否变化；所有调用点只调用它（`resized`/`shiftOctaves`/点起始音原有无条件 `repaint()` 可保留，不影响正确性）。`afterSnapshot` 用返回值决定是否跳过局部重绘，但注意 `painted` 行签名仍需更新（可让 `repaintChangedRows()` 在窗口移动时只更新签名、不逐行 `repaint`，或保留它并说明多余请求会被合并）。 |
| K-5 | P3 重命名残留 | `plugin/Tests/KeyboardLayoutTest.cpp:11, 69-105, 184-199`；`plugin/Source/ui/KeyboardLayout.cpp:153` | `KeySpan` 改名为 `KeyboardWindow` 后，测试函数仍叫 `testSpans()`/`testShifts()`、局部变量仍叫 `span`、断言文案仍写 "a span never runs past the MIDI range"/"the last key of a span"，文件头注释也还说 "the span never describes a key past the top"；`KeyboardLayout.cpp:153` 注释仍写 "a span could describe C9"。名字还在描述已经不存在的概念（规则 §1/§2）。 | 统一改为 window：测试函数如 `testWindowShape()`/`testWindowShifts()`（或保留 `testWindow()` 合并）、局部变量与断言文案里的 span 改为 window；同步 `KeyboardLayout.cpp:153` 注释。 |
| K-6 | P3 回归覆盖缺口 | `plugin/Tests/scripts/keyboard-range.txt`；`docs/issue/2027-01-02-the-keyboard-that-tore-when-its-range-moved.md:145, 175, 199` | 新增自动化只断言 `keyboardWindow()` 的 `base`/`whiteKeys`——这些值在**修复前**的代码里也是对的（撕裂错在绘制失效，不在窗口计算）。所以如果将来有人删掉 `afterSnapshot` 里的整面板重绘、把 `paintedWindow` 写错或去掉行裁剪，现有 `ctest` 仍全绿，撕裂会静默回归。issue §4.2.6 承诺"保留一个 shot 场景（跨越八度切换的前后）人工看一次"，§8 也号称有 `keyboard-range` 截图，但仓库里只有本次临时脚本产生的 `build/shots/keyboard-range.png`，没有可复跑的脚本；`keyboard-range.txt` 也只用单一音域的 `vrc7_song.nsf`。 | 补一个已提交的截图脚本（例如 `keyboard-range-shot.txt`，按 `keyboard-shot.txt` 的方式用真实歌曲在极值音符前后各 `shot` 一次），加入 `_toybox_shot_scripts` 或至少在 issue §8 写明所用的资产与复跑命令；若能把"窗口是否变化 → 是否需要整面板失效"抽成可调用的小纯函数（输入旧/新窗口与行变化位），补一条单测会更可靠。 |
| K-7 | P3 文档过时（本轮触及的两份设计） | `docs/desgin/keyboard-low-range-design.md:3, 141, 166`；`docs/desgin/keyboard-labels-and-range-design.md:40, 46-54, 115, 124`；`docs/issue/2027-01-02-the-keyboard-that-tore-when-its-range-moved.md:177-185` | `47302e3` 在这两份设计文档顶部各加了一行"2027-01-02 窗口归属更新"，使它们读起来像当前设计，但正文仍有与代码不符的数字/模型：low-range 文档状态行与 Q8 写"极窄时键宽降到 16 px"，实际 `minKeyWidth = 10.0f`（`KeyboardLayout.cpp:92`，`cc8e762` 起）；第 8.2 节仍以固定 20 px 不缩、按 `keysWidth/20` 取整描述，未提 `minWhiteKeys = 14` 下限与 `whiteKeys` 按 `width/20` 取整的实际公式；labels 文档仍写"白键最小宽度 20 px（由 16 提高）… 上限 7 个八度、下限 3 个"、16 px 抖动阈值表，与 `whiteKeysFor()`/`octavesFor()`/B8 截断的现行模型不一致。另外 issue §6 涉及文件表漏了 `SettingsOverlay.cpp`（附带修复）与 `ContentSlot.h`（新增查询）。 | 在这两份旧设计文档的更新行补一句"以下 §8/Q 表为 2026-10 决策记录；现行键宽下限 10 px、白键数取整与 B8 截断以 `KeyboardLayout` 为准"，或直接更新状态行数字与旧段落；issue §6 表补上两个文件，免得接手者只读 §6 找不到设置页改动。 |
| K-8 | P3 查询哨兵语义不一致 | `plugin/Source/ui/ContentSlot.cpp:1890-1898`；`plugin/Tests/AppHarnessTest.cpp:1211-1233`；`plugin/Tests/scripts/keyboard-range.txt:16-20` | `keyboardColourSlotForTrack()` 在"当前不是键盘视图"时返回特殊值 `-2`，而 `keyboardWindow()` 返回默认构造窗口（`base = 36`、`whiteKeys = 28`）；默认 `base` 恰好等于初始真实值 C2(36)，因此脚本里 `assert engine keyboardBase == 36` 单独看无法区分"视图已切到键盘、尚未播放"与"视图没切过去、读到哨兵"。目前紧跟的 `keyboardWhiteKeys == 41`（默认 28 ≠ 41）会兜住，但同类查询两种约定并存，下一个使用者容易写弱断言。 | 与 `-2` 的约定统一：非键盘视图时返回带哨兵值的窗口（如 `base = -1`/`whiteKeys = -1`）或让 harness 先断言当前视图；用一条"不在键盘视图时查询为哨兵"的脚本断言把语义钉住，同时更新 `ContentSlot.h:130-133` 的文档。 |

既有观察（非本轮引入，不计入清单）：(a) `windowForBase(width, base)` 假定 `base` 是八度对齐且在 0..127 内；生产调用方都受约束（`getKeyboardStartNote()` 限 0..108、`manualBase` 限 0..115、观察音高 0..127），但公开纯函数在 `base > 127` 时会得到负 `whiteKeys` 并把负 `k` 传进 `noteForWhite()`（`offsets[k % 7]` 负下标）；建议随 K-3 的边界测试加一条 `jassert`/钳制。(b) `KeyboardSettingsPage::refresh()` 把存储值 0..23 映射到下拉项 C1(24)（`SettingsOverlay.cpp:1333`），现有 UI 只写 24/36/48，手改设置文件时会显示错项。(c) issue §2 的源码行号是修复前快照，作为证据记录合理，不计漂移。

## 四、与 `code-quality.md` 关键条对照

| 条款 | 评估 | 说明 |
|---|---|---|
| §0 时间是充足的 | 通过 | 先有 issue 文档（证据/根因/备选/决策），再实现、测试、文档与实机验收；没有"先这样"的临时补丁进入主干（附带修设置页下拉框也单独成提交并带回归） |
| §1 名字说明意图 | 基本通过（K-5） | `KeyboardWindow` / `KeyboardRangeRequest` / `rowPaintReach` / `keyboardColumnWidth` / `shiftControlLayout` 都说明意图；测试与注释仍残留 `span` 旧名 |
| §2 注释写为什么且只写一次 | 基本通过（K-2、K-3） | 优先级、触顶截断、阴影到达值、`ComboBox` 空文案坑都有理由；`shiftOctaves` 注释与优先级相反，白键 `continue` 的注释描述已被删除的旧规则 |
| §3 高内聚、低耦合 | 通过 | 窗口算术全在 `KeyboardLayout`，列布局算术全在 `KeyboardRowLayout`，面板只持有值并做失效决策，绘制函数不再改状态；`ContentSlot.h` 只为暴露窗口值而包含 `KeyboardLayout.h`，未引入反向依赖 |
| §4 可扩展：加东西只改一处 | 基本通过（K-4） | 新增窗格/键宽规则只需改 `KeyboardLayout`；列布局只有 `layOutColumns` 一处减法；但"窗口移动 → 整面板重绘 + 记录 `paintedWindow`"这条规则散在 4 个调用点，新增失效入口时容易漏（K-4） |
| §5 不留技术债 | 基本通过（K-3） | 旧 `lastSpan`/`baseNote`/`spanFor`/命中矩形成员/`kRowReach` 与重复键域常量都已删除；白键循环里被替代的 `continue` 补丁还在（K-3） |
| §6 可测试：纯逻辑可调用 | 通过 | 窗口解析、截断、优先级、平移许可、列宽一致性、脏区边界全是可传参调用的函数并已断言；失效与绘制仍靠截图/实机，见 K-6 |
| §7 颜色一律走主题 | 通过 | 本轮无新增颜色；既有颜色字面量自检为空 |
| §7.5 核心断言、界面用眼睛 | 基本通过（K-6） | 核心算术断言充分；界面改动已由实现阶段截图与用户实机验收，但回归截图的复跑入口没有入库（K-6） |
| §8/§9 提交可读、重构不夹带 | 通过 | `ab4e6b5` 设置修复单独提交；`ff40a7e` 标题为 `fix` 且在正文写清删除了什么旧路径、行为变化与验证方式；`47302e3`/`b61a70a` 分开记录实现与验收；提交说明均解释"为什么" |
| §10 位域/通道映射跨型号 | 不适用 | 本轮不涉及位域/通道映射 |
| §12 常量从范围推 | 通过 | `rowPaintReach` 由各阴影的 `blur + offset + 2` 推导并经测试与几何绑定，不是从 24 拍脑袋降下来的；`minWhiteKeys`/`minKeyWidth` 由设计下限定义 |
| §13 一份数据一个来源 | 基本通过（K-1 潜伏状态、K-4） | 窗口、列布局、脏区半径、表头布局都收成单源；`paintedWindow` 有 4 个写入点，`manualBase` 在固定起始音下会被无效平移悄悄改写（K-1） |

## 五、验证记录（2027-01-02 实测）

- `ctest --test-dir build --timeout 400 -j 4`：**67/67 通过**，19.61 s（`app` 25 项 17.28 s、`integration` 35 项 56.54 s、`unit` 5 项 2.58 s，另 2 项无标签）；新增 `app.keyboard-range` 在列。
- `build/plugin/vgm_keyboard_test.exe`：`all checks passed`（含 `testWindow()`、`testRowPaintReach()`）。
- `build/plugin/vgm_app_test.exe plugin/Tests/scripts/keyboard-range.txt`：`all checks passed`（初始 C2/41 键、播放后 C3/40 键、Ctrl+滚轮平移与触顶拒绝、起始音设置优先级、回到自动、重载复位）。
- `build/plugin/vgm_app_test.exe plugin/Tests/scripts/keyboard-colours.txt`：`all checks passed`（键盘 32 色回归未受影响）。
- K-1 临时 harness 探测（固定 C1 后向下滚轮再回自动）：`engine.keyboardBase == 24` 通过、`engine.keyboardBase == 9999` **失败（was: 12）**——证明确实存在静默改写与跳转。
- 颜色字面量自检（`Theme.cpp` 之外）：无命中；`git diff --check`：无输出；diff 内 TODO/FIXME：无命中。
- 未做：干净 `build` 重编（本轮不改代码与构建配置，当前 binary 已含本轮代码提交）；启动 GUI / 新截屏（实现阶段截图与用户实机验收已记录在 issue §5/§8）；推送 `feature/optimisation` / 触发 CI / 合并 `master`（等用户明确指令）。

## 六、建议修复顺序

1. **K-1 + K-2（行为与优先级）**：先定"固定起始音下平移入口是否禁用/是否清 `manualBase`"，改 `shiftOctaves()`、`paintShiftControls()` 与行内箭头绘制条件，同步注释；在 `keyboard-range.txt` 补固定起始音下滚轮/箭头与回自动的断言，重跑 `vgm_app_test keyboard-range.txt` 与 `ctest`。
2. **K-4 + K-3 + K-5 + K-8（结构收口）**：`refreshWindow()` 统一负责"变化 → 记 `paintedWindow` + 整面板重绘"；删白键循环死 `continue` 并在 `KeyboardLayoutTest` 补全八度边界不变量断言；清掉测试/注释里的 `span` 旧名；统一非键盘视图查询的哨兵语义与文档。完成后跑 `uv run --project tools toybox-build --test --no-deploy` + 全量 `ctest`。
3. **K-6 + K-7（回归入口与文档）**：补可复跑的 `keyboard-range-shot.txt`（或说明现有验证的边界），同步两份键盘设计文档的过时数字与 issue §6 文件表；截图人工复核一次并在 issue §8 回写脚本路径。
4. 修复完成、全量测试通过后再由用户决定是否更新 `dist/`、推送 `feature/optimisation` 触发远端 CI 与合入 `master`（不自行合并/推送）。

## 七、修复记录（2027-01-02）

8 条全部处理（1 个 P2 + 7 个 P3），分 3 个提交（未推送、未合并 `master`；`dist/` 已重新发布）：

| 条目 | 提交 | 处理内容 |
|---|---|---|
| K-1、K-2 | `fe1f480` | 新增 `KeyboardPanel::manualShiftAllowed()`（唯一判据：`getKeyboardStartNote() < 0`），`shiftOctaves()` 在固定起始音下直接返回且**不写** `manualBase`；表头箭头禁用（`paintShiftControls`）、悬停置 `-1`（`mouseMove`）、离键箭头不再绘制（`paintKeyboard`）；注释改为"观察范围让位于手动平移、固定起始音压过两者"。`keyboard-range.txt` 在固定起始音下补 Ctrl+滚轮断言（`keyboardBase` 保持 24、41 键），回到自动仍为 48；原始复现场景（播放 C3=60 → 固定 C1=24 → 滚轮 → 自动）实测回到 60 而不是 12。 |
| K-4 | `fe1f480` | `refreshWindow()` 成为 `paintedWindow` 唯一写入点，并在窗口变化时自己 `repaint()` 整面板；`resized`/起始音按钮/`shiftOctaves` 不再写 `paintedWindow`（保留无条件 `repaint()` 覆盖表头状态色）；`afterSnapshot` 把返回值传给 `repaintChangedRows(updateOnly)`，窗口移动那帧仍更新行签名但不逐个发局部重绘；字段与函数注释同步。 |
| K-3 | `fe1f480` | 删除 `paintKeyboard` 白键循环的 `if (keyNote > lastMusicalNote) continue;` 与过期注释、删除八度标签循环同款 `break`；黑键循环保留守卫并注明 G8 的 G#8(128) 不存在。`windowForBase` 加 `base` 八度对齐/范围 `jassert` 并在头文件写明前提；`KeyboardLayoutTest::testWindowInvariants()` 覆盖 8 个宽度 × 11 个八度基准（0..120），断言每个白键都不超过 MIDI 127、末键即 `lastNote` 且不超过 127。 |
| K-5 | `fe1f480` | `testSpans`→`testWindowShapes`、`testShifts`→`testWindowShifts`，局部变量与断言文案 `span`→`window`，文件头注释与 `KeyboardLayout.cpp` 注释同步。 |
| K-6 | `d26a387` | 新增 `plugin/Tests/scripts/keyboard-range-shot.txt` 并加入 `_toybox_shot_scripts`（不注册为 ctest）：播放中固定 MIDI 36 窗口与回到自动后的 MIDI 60 窗口（41→40 白键）各截一张（`build/shots/keyboard-range-before.png` / `keyboard-range-after.png`）。注意空键盘页会被 harness `shot` 拒绝，故先播放产生通道行再切窗口；两张图已人工查看：所有行与表头同窗口、无撕裂、固定起始音下表头箭头为禁用态、自动窗口箭头为可用态。 |
| K-7 | 本提交 | 两份旧设计文档顶部补"现行规则/算法（取代旧稿）"说明并把状态行 16 px 数字改为 10 px（`low-range` §8/Q8 同步注明现行下限 10 px）；`labels` 文档标注 20 px/3–7 八度/16 px 阈值为 2026-10 记录、现行以 `KeyboardLayout.cpp` 的 `whiteKeysFor()`/`octavesFor()`/`windowForBase()` 为准；issue §6 文件表补 `SettingsOverlay.cpp`、`ContentSlot.h` 与截图脚本，§8 补评审后续修复记录。 |
| K-8 | `fe1f480` | `ContentSlot::keyboardWindow()` 在非键盘视图返回 `base = -1, whiteKeys = -1, lastNote = -1, keyWidth = 0` 哨兵（与 `keyboardColourSlotForTrack()` 的 `-2` 约定一致），更新 `ContentSlot.h` 文档与 harness 帮助行；`keyboard-range.txt` 末尾切到 `view.mixer` 断言 `keyboardBase == -1`、`keyboardWhiteKeys == -1`，切回键盘后恢复 60/40。 |
| 审查文档 | 本提交 | 本篇追加 §七 修复记录 |

与 §六 顺序的差异：K-1/K-2/K-3/K-4/K-5/K-8 同在 `ContentSlot.cpp` 与相关测试中，无法在不拆 hunk 的前提下干净拆成多个提交，故合为一个 `fix(keyboard)` 提交，提交说明单列"行为变更"段并给出验证证据（规则 §9）；K-6 截图脚本单独提交；文档与审查记录最后提交，使文档中的提交号与已落地代码一致。

修复后验证：

- `uv run --project tools toybox-build --test --no-deploy`：configure + 构建 + 全量测试通过。
- `ctest --test-dir build --timeout 400 -j 4`：**67/67 通过**（`app` 25、`integration` 35、`unit` 5，另 2 项无标签）。
- `vgm_keyboard_test`：`all checks passed`；新增的窗口不变量断言每组 88 条（8 宽度 × 11 基准）通过。
- `vgm_app_test plugin/Tests/scripts/keyboard-range.txt`：`all checks passed`（含固定起始音下滚轮不动窗口、回自动为 48、非键盘视图 `-1` 哨兵、切回键盘 60/40）。
- 原始 K-1 复现脚本（播放→固定 C1→向下滚轮→自动）：`keyboardBase` 依次 60 → 24 → 24 → **60**，`all checks passed`。
- `vgm_app_test plugin/Tests/scripts/keyboard-range-shot.txt`：`all checks passed`，产出 `build/shots/keyboard-range-before.png`、`keyboard-range-after.png` 并人工查看无撕裂。
- 颜色字面量自检（除 `Theme.cpp` 外）为空；`git diff --check` 为空；`KeyboardLayout*` / `KeyboardLayoutTest.cpp` / `ContentSlot.cpp` 中 `span`/`KeySpan` 旧名 0 命中。
- `dist/` 已用 `uv run --project tools toybox-build` 重新发布（见最终交付记录）；未推送、未合并 `master`。

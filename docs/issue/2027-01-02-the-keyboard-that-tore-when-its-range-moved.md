# 键盘自动拓宽音域时的撕裂

> 现象：播放中某个音符超出当前键盘显示范围时，键盘自动拓宽/平移，但有几行键盘的上半截和下半截显示成**两种不同的音域**，拼成两个错位的键盘；另一些行整行停在旧音域。调整一下窗口大小就恢复正常。
>
> 结论：可见音域窗口（起始音 + 可见白键数）是**面板级共享状态**，它变化时没有进入局部重绘的判定；而整行重绘的脏矩形又越过行边界，把相邻行**只重画一条**，新窗口与旧像素拼进了同一行。
>
> 状态：已按方案 A 实现（2027-01-02），实机验收通过；实现记录见 §八。

## 一、现象与证据

### 1.1 截图怎么读

用户截图 1080×403，是窗口内容的缩放抓取（行距 48+2=50 logical → 约 31.6 px，缩放系数 ≈ 0.633）。
换算回 logical：这一列键盘列宽约 **1076 px**，白键宽 19.9 px，正好容纳 `round(1076/20) = 54` 个白键。

截图里同时存在两种窗口：

| 状态 | 起始音 | 可见白键 | 白键像素范围（截图坐标） |
|---|---|---|---|
| **A（宽）** | C2（未触顶） | 54 | x ≈ 266..947 |
| **B（窄）** | C3（触 B8 上限截断，块居中） | 47 | x ≈ 311..902 |

两种状态白键的**宽度相同**（19.9 px），只是起始音差一个八度：47 个白键时块被居中，所以整体右移约 45 px（logical 71 px），B8 截断使总宽少了 7 个键。

逐行扫描键盘区域（每行键盘高 32 logical ≈ 20 px），把每行分成「上/下」两段看它属于 A 还是 B：

| 屏幕行（PCM） | 键盘内容（截图 y） | 判定 |
|---|---|---|
| PCM1（行 0） | 整行 A | 本轮重绘，新窗口 |
| PCM2（行 1） | 上 9 px A / 下 11 px B | 上半截来自上一行脏区溢出，下半截是旧像素 |
| PCM3（行 2） | 上 10 px B / 下 9 px A | 上半截是旧像素，下半截来自下一行脏区溢出 |
| PCM4–PCM6（行 3–5） | 整行 A | 本轮重绘，新窗口 |
| PCM7（行 6） | 上 9 px A / 下 11 px B | 同 PCM2，来自 PCM6 的溢出 |
| PCM8–PCM9（行 7–8） | 整行 B | 未参与本轮任何重绘，整行旧窗口 |
| PCM10（行 9） | 上 10 px B / 下 9 px A | 同 PCM3，来自 PCM11 的溢出 |
| PCM11–PCM12（行 10–11） | 整行 A | 本轮重绘，新窗口 |

用户红框标出的正是 PCM2、PCM3 与 PCM7–PCM10 —— 与这张表的六行异常完全一致。

### 1.2 触发条件

- 只在 `observedMin/observedMax` 被新出现的极值音符改写、进而**起始音或可见白键数变化**的那一帧发生（本例：出现 C2 的低音，起始音 C3→C2，截断解除，47→54 个白键）；
- 同一帧里恰好有若干行发生整行重绘（`active` 变化、音量跨过静音阈值、静音/独奏切换等），其余行没有整行重绘；
- 拖动/缩放窗口 → `ContentSlot::KeyboardPanel::resized()`（`ContentSlot.cpp:520`）→ `repaint()` 整面板 → 所有行用同一新窗口重画 → 恢复。

## 二、根因

### 2.1 共享窗口没有进入失效判定

```text
afterSnapshot()                       ContentSlot.cpp:264
  ├─ held 逻辑、更新 observedMin/Max    :298-307
  ├─ relayout() / syncScrollBar()      :310-311
  └─ repaintChangedRows()              :312
```

- `baseNote()`（`ContentSlot.cpp:988-1020`）由「设置页起始音 → 手动平移 `manualBase` → 歌曲 `observedMin/Max`」按优先级决定起始音；
- `spanFor(area)`（`:1024-1028`）用它调用 `keyboard::spanFor(width, base)`（`KeyboardLayout.cpp:105-134`）得到 `KeySpan`；
- `paintKeyboard()`（`:1048`）每画一行都重新算一次；
- **`repaintChangedRows()`（`:329-397`）只看每行的 `RowSignature`**（`KeyboardRowLayout.h:97-115`：active/analysing/muted/soloed/note/volumeStep/waveKind/dutyStep/shapeParameter/waveSize），里面没有任何字段表示「面板级窗口变了」。

于是窗口变化的那一帧，各行的重绘结果取决于它们各自的通道事件：

- **整行变了**（`wholeRow`，`:373-376`）：整行重画 → 新窗口；
- **仅音符变了**（`change.note`，`:381-385`）：只重画 `row.note` 与 `row.keys`——`row.keys` 高 32、外扩 `kColumnReach = 6` 覆盖整个键盘高度 → 该行整条键盘是新窗口；
- **什么都没变**：一行都不重画 → 旧窗口。

所以即使不考虑溢出，也已经会出现「有的行新窗口、有的行旧窗口」的整行级错位。

### 2.2 整行重绘的脏矩形溢出到相邻行（水平拼接的撕裂）

这解释了截图中同一行上/下半截分属两个窗口：

- `kRowReach = 24`（`ContentSlot.cpp:39`）；
- 整行重绘：`repaint (row.area.expanded (kRowReach))`（`:375`）；
- 行几何（`KeyboardRowLayout.h:24,28,55`）：行高 48、行间距 2 → 行顶相距 **50**；键盘在行内垂直居中、高 32（`row.keys` 覆盖行顶 +8 .. +40）。

```text
           ┌─ 本行 top - 24（脏区上沿）
           │  覆盖上一行底部 22 px：上一行键盘 top+26..+40（底部 14 px）
本行 top ──┼─ 0
           │  48（本行区域）
本行 keys ─┤─ 8 .. 40（高 32）
下一行 top ┤─ 50
           │  50 .. 72：覆盖下一行顶部 22 px → 下一行键盘 top+8..+22（顶部 14 px）
           └─ 本行 top + 72（脏区下沿）
```

`paint()`（`:455-503`）对每个与脏区相交的行都调用 `paintChannelRow`，**并不把一行的绘制裁剪到本行范围**；JUCE 按脏区裁剪 Graphics，于是相邻行只在这个溢出条带里被重画。重画时 `paintKeyboard()` 读的是**当前**（新）窗口，而条带外的旧像素还是旧窗口 → 同一行出现上下两套音域。

数值核对（logical）：溢出条带 = 22 px，其中落在邻行键盘内的 = **14 px / 32 px ≈ 44%**；截图上测得的分界线约在 20 px 键盘的 9–10 px 处 ≈ 45%，吻合。

把截图里的行代入「哪些行整行重绘」即可完全复现：

| 源行（整行重绘） | 溢出到上邻行键盘底部 | 溢出到下邻行键盘顶部 |
|---|---|---|
| PCM1（行 0） | — | PCM2 顶部 14 px（A） |
| PCM4（行 3） | PCM3 底部 14 px（A） | PCM5（已整行重绘，无差别） |
| PCM6（行 5） | — | PCM7 顶部 14 px（A） |
| PCM11（行 10） | PCM10 底部 14 px（A） | PCM12（已整行重绘） |
| 其余整行行 PCM5、PCM12 | 邻行已被覆盖 | — |

PCM8、PCM9 既没有自身重绘，也不与任何整行脏区重叠 → 整行停留在旧窗口 B。全部六行异常（PCM2/3/7/8/9/10）与截图逐像素对应。

### 2.3 同一根因的其它症状

1. **表头起始音与箭头状态过期。** `paint()` 先调用 `paintShiftControls()`（`:428`），后画行（`:455`）；`paintShiftControls()` 读 `lastSpan.base`（`:931`），而 `lastSpan` 只在 `paintKeyboard()` 里赋值（`:1049`）——即上一帧**最后一个被画的行**的窗口，首帧甚至是默认值。自动扩窗后表头没有失效（表头只在悬停/鼠标移出时重绘），左上角显示的仍是旧起始音、左右箭头可用状态也不对。
2. **平移操作读绘制期缓存。** `shiftOctaves()`（`:1350-1360`）与 `canShift()`（`:1030-1033`）都基于 `lastSpan`；如果某行在视口外/被裁剪，`lastSpan` 可能是陈旧值。
3. **表头命中矩形由绘制写入。** `paintShiftControls()` 在绘制过程中写 `shiftLeftRect / shiftRightRect / autoRect`（`:925-929`），`mouseDown`（`:574-576`）依赖"最后一次绘制"的结果；同样属于"绘制函数修改状态"。
4. **每行都重算窗口。** 所有行等宽，窗口相同；但 `spanFor(area)` 在每行 `paintKeyboard()` 里重算，还顺带改写成员 `lastSpan`，导致「当前窗口」这个语义有 `baseNote()`、`spanFor(area)`、`lastSpan` 三个读取/计算点，没有单一来源。

## 三、现有约束

1. **所有行必须共享同一个 x ↔ 音高映射。** `keyboard-low-range-design.md` §2 已否决「每行独立音域」（两行的 C3 落在不同 x，无法横向比较）与「逐音符实时平移」；修复必须保持共享窗口。
2. **窗口的三股输入与优先级**：设置页起始音（自动 / C1 / C2 / C3）> 手动平移 `manualBase` > 歌曲观察范围（`observedMin/Max`，只扩不缩；跨度过大时取中位数居中）。`resetRange()` 在换歌时清空观察与手动状态（`:208-213`）。
3. **键宽与截断规则**：`whiteKeys = max(14, round(width/20))`、`keyWidth = max(10, width/whiteKeys)`，再按 MIDI 127 上限删掉触顶键（`KeyboardLayout.cpp:88-133`）；截断后块居中绘制（`ContentSlot.cpp:1060-1065`）。
4. `RowSignature` / `compareRow` 的局部判定本身是对的（`KeyboardLayoutTest.cpp:390-503` 已覆盖）；缺的是「面板级状态变化 → 失效」这一层。

## 四、方案

### 4.1 先回答「把 128 键直接画好」行不行

**字面上把 128 键同时画进一列不可行**：0..127 共 75 个白键，20 px 白键需要 1500 px。截图这列约 1076 logical px，硬塞 75 个白键每键只剩约 14 px（低于 16/20 px 的设计下限，八度标签要隔一个才画、音名圆盘和键宽都要压缩）；普通 1280 宽窗口的键盘列只有 ~750 px，每键 ~10 px，已到 `minKeyWidth` 下限，标签全部消失。键盘的用途是让人看清「哪个键在响、是什么音」，压到不可读就失去意义。

**但模型直觉是对的**：把 128 键当作一把**坐标固定的琴**，屏幕只显示它的一个**窗口**；窗口变化时只移动窗口，不重排琴键。现在的 `spanFor(width, base)` 在数学上已经是窗口模型（`base` + 可见白键数，按 127 截断），撕裂的根因不在「动态算窗口」本身，而在：

- 窗口由**面板共享的可变状态**在绘制时现算，却不在失效判定里；
- 行重绘的脏区越界，让邻行用新窗口画了一截。

所以不需要把 75 个白键都画出来，只需要把「窗口」从绘制细节提升为**一个显式的、单一来源的值**。

### 4.2 方案 A（推荐）：固定 128 键模型 + 单一窗口值 + 粗粒度失效 + 行裁剪

1. **窗口是一个纯函数的结果。** 在 `KeyboardLayout` 增加：
   - `KeyboardWindow { int base; int whiteKeys; float keyWidth; int lastNote; }`（由原 `KeySpan` 改名，带 `operator==`/`operator!=`）；
   - `KeyboardRangeRequest { int startNoteSetting; int manualBase; int observedMin; int observedMax; }`；
   - `baseNoteFor (width, request)`、`windowFor (width, request)`、`windowForBase (width, base)`：把原 `baseNote()` 的优先级、`octavesFor()`、截断与布局收进来；纯函数、无状态、可单测。
   - `canShift (const KeyboardWindow&, int direction)` 继续基于窗口值。
2. **面板只存一份当前窗口。** 删掉 `lastSpan`、`spanFor(area)` 和 paint 过程中的 `baseNote()` 读取。`KeyboardPanel` 增加 `refreshWindow()`：从设置/手动/观察范围 + 当前键盘列宽（`keyboard::keyboardColumnWidth`）算一次 `window`，存放成员；`setSnapshot()`、`resized()`、`shiftOctaves()`、恢复自动（点起始音按钮）时调用。
3. **窗口变化 = 整面板重绘。** `afterSnapshot()` 中比较 `window != paintedWindow`：变了就 `repaint()` 整面板并更新 `paintedWindow`；否则走原有按行局部重绘路径。窗口只在歌曲出现新极值、改设置、点箭头/Ctrl+滚轮、改列宽时变化，属于低频事件，整面板重绘 12–13 行的代价可以接受。这样「面板级共享状态」只有一个失效出口，以后再加同类状态时不会重犯。
4. **表头与行读同一个窗口。** `paintShiftControls(g, area, window)`：显示 `midiNoteName(window.base, ...)`；箭头可用性用 `canShift(window, dir)`；「自动」状态判断不变。表头的三个命中矩形改由纯布局函数 `shiftControlLayout(shiftControlsArea())` 计算，不再在 `paint()` 里写成员。
5. **行绘制裁剪到行条带，脏区收敛到真实阴影半径。** `paint()` 对每一行 `g.reduceClipRegion(row.area.expanded(rowPaintReach))`，`rowPaintReach`（`KeyboardRowLayout.h`，值 10）由各阴影外延推导（卡片 6+2+2=10、键盘床 5+1+2=8、开关辉光 5+3+2=10、箭头光晕 9/10），替换原 24；整行脏区向邻行溢出 8 px，正好停在邻行键盘起点（行距 50 − 行高 48 + 键顶内缩 8），不再半画邻行键盘。
6. **测试与验收。**
   - 单测（`KeyboardLayoutTest.cpp`）：窗口纯函数的边界（0/127 截断、触顶删键与居中、自动/手动/设置优先级、跨度过大取中位数、窗口相等比较、`canShift`）；可加一条「请求输入相同则窗口字节相等」的幂等断言。
   - harness：新增可查询的窗口状态（类似现有 `assert engine keyboardSlot.<track>`），脚本触发极值音符变化后断言所有行/表头解析出同一个窗口；并保留一个 `shot` 场景（跨越八度切换的前后）人工看一次。
   - 全量 `ctest`、`vgm_keyboard_test`、既有 keyboard 脚本不回归。

### 4.3 方案 B（最小止血，不推荐作为最终形态）

只在 `afterSnapshot()` 里记住上次的起始音/白键数，变化时 `repaint()` 整面板（约 5 行）。
可见的撕裂与表头过期会消失，但保留 `lastSpan` 与绘制副作用、每行重算窗口、脏区越界三处结构债；下次新增共享状态还会踩同一个坑。若需要立刻发布可以先止血，再按 A 整理。

### 4.4 方案 C（交互策略变更）：不再自动调整窗口

- 去掉播放中的自动适配；窗口只由设置页起始音（或首次加载时的 C2）决定，超范围用箭头提示、手动平移。
- 最稳定、永不跳；代价是宽音域歌曲要手动翻页，且直接推翻 `keyboard-low-range-design.md` 的 Q2（只扩不缩）与 Q4（默认自动），后半段低音会看不到。除非明确改变产品决定，否则不建议。

### 4.5 方案对比

| | 彻底消除撕裂 | 表头/命中矩形一致 | 结构优雅 | 交互变化 | 改动量 |
|---|---|---|---|---|---|
| **A** | 是（根因 + 脏区） | 是 | 窗口成为显式单一值；绘制无副作用；失效有唯一出口 | 无 | 中：`KeyboardLayout`、`KeyboardPanel`、`KeyboardLayoutTest`、harness |
| B | 是（仅当前症状） | 否 | 绘制副作用与越界脏区仍在 | 无 | 极小 |
| C | 自动变化不存在 | 部分 | 简单但需改设计决定 | 有（失去自动适配） | 中 |

**建议采用 A**，保留现有音域交互策略（只扩不缩、设置/手动覆盖、箭头提示）。

## 五、里程碑（实现状态）

| 里程碑 | 内容 | 可数验收 | 状态 |
|---|---|---|---|
| **M1** 窗口纯函数 | `KeyboardWindow` / `KeyboardRangeRequest` / `baseNoteFor()` / `windowFor()` / `windowForBase()`；原 `baseNote`、截断收进 `KeyboardLayout` | `KeyboardLayoutTest` 新增窗口边界与优先级断言全绿；旧 `spanFor`/`canShift` 用例迁移后不回归 | **完成** |
| **M2** 单一窗口 + 失效 | `KeyboardPanel` 保存 `window`/`paintedWindow`；窗口变化整面板重绘；删 `lastSpan`、paint 中 `baseNote/spanFor`；表头读 `window`、命中矩形移出 paint | 单测覆盖窗口值的相等/优先级；`ctest` 全绿；harness 断言窗口变化与平移/设置路径经过同一个 `keyboardWindow()` | **完成** |
| **M3** 脏区与裁剪 | 行绘制按行条带裁剪；`rowPaintReach` = 10（具名并写清来源）；整行重绘不再触及邻行键盘 | 单测断言 `rowPaintReach` 重叠边界与 `keyboardColumnWidth` 与布局一致；截图复核阴影无裁切 | **完成** |
| **M4** 回归与文档 | 极值音符/平移/设置 harness 脚本 `keyboard-range.txt`；更新键盘设计文档与本 issue | 脚本通过、`shot` 人工复核、全量 `ctest` 通过；文档与代码一致 | **完成**（实机验收通过） |

## 六、涉及文件

| 文件 | 改动 |
|---|---|
| `plugin/Source/ui/KeyboardLayout.{h,cpp}` | 窗口值、纯函数窗口计算、`canShift` 接口 |
| `plugin/Source/ui/ContentSlot.{h,cpp}` | `KeyboardPanel` 单一窗口、失效出口、删 `lastSpan`、表头纯化、行裁剪与脏区半径；`keyboardWindow()` harness 查询（非键盘视图返回 `-1` 哨兵） |
| `plugin/Source/ui/SettingsOverlay.cpp` | 附带修复：固定起始音下拉项用非空占位（`ab4e6b5`），`refresh()` 仍写真实音名 |
| `plugin/Tests/KeyboardLayoutTest.cpp` | 窗口纯函数与失效判定单测（含全八度边界不变量） |
| `plugin/Tests/scripts/`、`plugin/Tests/AppHarnessTest.cpp` | 极值音符窗口一致性脚本 `keyboard-range.txt`、可复跑截图脚本 `keyboard-range-shot.txt` 与窗口查询（M2/M4） |
| `docs/desgin/keyboard-labels-and-range-design.md`、`keyboard-low-range-design.md` | 窗口归属与失效方式的设计更新（M4） |

## 七、决策

2027-01-02：采用**方案 A**，保留现有音域交互（自动只扩不缩、手动平移、起始音设置、箭头提示）；窗口变化时低频整面板重绘。

## 八、实现记录（2027-01-02）

- `KeyboardLayout.{h,cpp}`：`KeySpan` → `KeyboardWindow`（带 `operator==`/`!=`）；新增 `KeyboardRangeRequest`、`baseNoteFor`、`windowFor`、`windowForBase`；`canShift` 改收 `KeyboardWindow`。
- `KeyboardRowLayout.{h,cpp}`：列布局抽为 `layOutColumns` 供 `layoutRows` 与 `keyboardColumnWidth` 共用；新增 `rowPaintReach = 10`（逐项写明阴影来源与「不越界到邻行键盘」的推导）。
- `ContentSlot.{h,cpp}`：`KeyboardPanel` 持有 `window` / `paintedWindow` / `keyboardWidth`，`refreshWindow()` 是唯一解析点；`afterSnapshot` 在窗口变化时整面板重绘；`resized`/`shiftOctaves`/点起始音后同步；paint 每行按 `rowPaintReach` 裁剪；删除 `lastSpan`、`baseNote`、`spanFor(area)`、面板内 `canShift` 包装与三处表头矩形成员，表头改由 `shiftControlLayout(shiftControlsArea())` 纯计算并用 `window` 绘制；删除 `kRowReach` 与重复的键域常量。新增 `ContentSlot::keyboardWindow()` 供 harness 读取。
- `Tests/KeyboardLayoutTest.cpp`：迁移旧 `spanFor` 用例到 `windowForBase`；新增窗口值测试（空输入 C2、优先级、截断 47/54 白键、值相等、偏移居中、canShift）；新增 `rowPaintReach` 与 `keyboardColumnWidth` 断言。
- `Tests/AppHarnessTest.cpp` + `Tests/scripts/keyboard-range.txt`：新增 `assert engine keyboardBase` / `keyboardWhiteKeys`，脚本覆盖初始 C2、播放后 C3 截断 40 键、Ctrl+滚轮平移（含顶部拒绝）、起始音设置覆盖与回到自动、重载歌曲复位。脚本可被 ctest 自动发现（只用仓库资产 `vrc7_song.nsf`）。
- **附带修复**：`SettingsOverlay.cpp` 的 `settings.keyboard.startNote` 三个固定起始项此前用空字符串 `addItem`，JUCE `ComboBox::addItem` 拒收空文案，导致下拉框实际只有「自动」一项、固定起始音无法选择；改为非空占位文案，真实音名仍由 `refresh()` 按 Middle C 设置写入。
- 验证：`vgm_keyboard_test` 全部断言通过；`keyboard-range.txt`、`keyboard-colours.txt` 通过；全量 `ctest` **67/67 通过**（含新增的 `app.keyboard-range`）；`keyboard-shot.txt` 与 `keyboard-range` 截图各行键盘/表头一致、阴影完整；颜色字面量自检与 `git diff --check` 为空。
- **评审后续修复（2027-01-02，见 `docs/review/2027-01-02-keyboard-range-window-review.md` §七）**：固定起始音生效时平移入口不再可点/静默改写 `manualBase`（表头箭头禁用、离键箭头隐藏）；`refreshWindow()` 成为 `paintedWindow` 唯一写入点并负责窗口变化时的整面板重绘；删除白键循环中已被 `windowForBase()` 不变量取代的死 `continue`、补充全八度边界单测；统一 `span` 旧名；非键盘视图的 `keyboardWindow()` 返回 `-1` 哨兵；新增可复跑截图脚本 `plugin/Tests/scripts/keyboard-range-shot.txt`（输出 `build/shots/keyboard-range-before.png` / `-after.png`）；两份旧键盘设计文档标注 16 px / 3–7 八度等为 2026-10 决策记录并指向现行 `KeyboardLayout` 规则。
- 未改：交互策略不变；实机（真实窗口）反复触发大跨度音符的验收已由用户确认通过。

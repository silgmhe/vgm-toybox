# 设置页的下拉框菜单为什么偏大：菜单尺寸藏在控件高度里

> 现象：设置（Settings）遮罩里，**Keyboard 与 Mixer 页**的下拉框弹出菜单比别的页面更“大”——菜单项更高、字也更大；其他设置页以及混音台/选曲/Transport 的下拉框看起来正常。问题早于本轮 feature 与 Review 修复，不是新引入的。
>
> 结论：逻辑链是「**ComboBox 控件高度 → Label 高度 → PopupMenu 标准行高 → 弹出字号（按行高自动缩放）**」。设置页的 10 个下拉框是普通 `juce::ComboBox`，走 JUCE 默认选项（行高 = 控件高 − 2）；其他面板全部是 `SyncedComboBox`，它在 `showPopup()` 里绕开默认选项，自己把行高压成 `max(18, 高 − 6)`。这个规则只写在子类里，于是设置页（尤其 32 px 高的 Keyboard / Mixer 页下拉框）一直用 30 px / 17 px 的大菜单。
>
> 状态：已修复（`7acd72e` 统一弹出菜单行高规则、`312c653` 收紧 Keyboard / Mixer 的下拉框控件高度；`ctest` 68/68，`dist/` 已更新，2027-01-02）。

## 一、现象与第一印象

用户反馈：“SettingOverlay 中的下拉框菜单大小好像偏大了（之前就有这个问题，不是 Review 修复引入）”。第一轮对比只看弹出菜单本身时，容易以为只是“设置页的下拉框没有用 SyncedComboBox 的紧凑设置”，但把每个页面的控件高度列出来后，问题其实是**两件事叠加**：

1. 普通 `ComboBox` 与 `SyncedComboBox` 的弹出菜单用了两套行高规则；
2. 设置页里 Keyboard / Mixer 的 `ComboBox` 控件本身是 32 px 高，而 Oscilloscope 是 26 px、Language 28 px、Export 24 px——**控件高度不同，弹出菜单会跟着变**。

第一轮只统一了规则（行高 = 控件高 − 6），其他页面立刻正常，Keyboard / Mixer 仍然偏大——于是才追到第二层原因。

## 二、排查过程

### 2.1 对比“谁在下拉框上”

全仓搜索 `ComboBox`：

| 位置 | 类型 | 控件高度 |
|---|---|---|
| 设置页 10 个下拉框（Keyboard / Mixer / Oscilloscope / Language / Export） | 普通 `juce::ComboBox` | Keyboard/Mixer 32，Language 28，Oscilloscope 26，Export 24 |
| 混音台每轨输出 / MIDI 下拉框 | `SyncedComboBox` | 26 |
| 歌曲选择下拉框 | `SyncedComboBox` | 22 |
| Transport 循环 / 淡变下拉框 | `SyncedComboBox` | 30 |

**所有其他下拉框都是 `SyncedComboBox`，只有设置页用普通 `ComboBox`。** 第一嫌疑是两条不同的弹出菜单构造路径。

### 2.2 两条路径差在哪里

`ComboBox::showPopup()` 最后调用：

```cpp
menu.showMenuAsync (lf.getOptionsForComboBoxPopupMenu (*this, *label), ...);
```

而 `ToyboxLookAndFeel` 没有重写 `getOptionsForComboBoxPopupMenu()`，于是继承 JUCE `LookAndFeel_V2` 的默认实现：

```cpp
return PopupMenu::Options().withTargetComponent (&box)
                           ...
                           .withStandardItemHeight (label.getHeight());   // ← 关键
```

`ToyboxLookAndFeel::positionComboBoxText()` 又把关闭态 `Label` 设成高度 = `box.getHeight() - 2`（`plugin/Source/ui/ToyboxLookAndFeel.cpp`）。所以普通 `ComboBox` 的标准行高 = **控件高度 − 2**。

`SyncedComboBox::showPopup()`（`plugin/Source/ui/SyncedComboBox.cpp`）绕开了 `getOptionsForComboBoxPopupMenu()`，自己建菜单并写死：

```cpp
.withStandardItemHeight (juce::jmax (18, getHeight () - 6))
```

于是同一类控件出现两套行高规则：设置页 `h - 2`，其他面板 `max(18, h - 6)`。

### 2.3 JUCE 如何把行高变成“菜单看起来的大小”

`LookAndFeel_V4::getIdealPopupMenuItemSizeWithOptions()`：

- `idealHeight = standardItemHeight`；
- `idealWidth = 文字宽 + idealHeight * 2`（行越高，左右留白越宽）。

`LookAndFeel_V4::drawPopupMenuItem()`：

- 取 `getPopupMenuFont()`（`ToyboxLookAndFeel` 未重写，父类 `LookAndFeel_V2::getPopupMenuFont()` 默认 **17 px**；关闭态文字则是 `getComboBoxFont()` 的 12.5 px）；
- 实际绘制字号再被行高限制：`maxFontHeight = (itemHeight - 2) / 1.3`。

因此：

| 控件高度 | 默认行高（`h-2`） | 实际绘制字号上限 |
|---|---|---|
| 32 px（Keyboard/Mixer） | 30 px | 17 px（不缩） |
| 28 px（Language） | 26 px | 17 px |
| 26 px（Oscilloscope） | 24 px | 17 px |
| 24 px（Export） | 22 px | ~15.4 px |
| 26 px（混音台 strip，`h-6`） | 20 px | ~13.8 px |
| 22 px（选曲，`h-6`） | 18 px | ~12.3 px |
| 30 px（Transport，`h-6`） | 24 px | 17 px |

所以设置页的菜单不仅**更高**（30 px 行 vs 18–24 px），也**更宽**（每行多 `2 × 行高` 的左右留白），而且 30 px 行不触发 JUCE 缩字，直接以 17 px 绘制——看起来就是“整个菜单偏大”。

另外确认：`ToyboxLookAndFeel::getComboBoxFont()` 返回 12.5 px，所以不是关闭态文字大；问题只在弹出菜单。

## 三、第一次修复（`7acd72e`）

把规则从 `SyncedComboBox` 收进公共处：

- 新增 `plugin/Source/ui/ComboPopup.h` 的 `comboPopupItemHeight(comboHeight) = max(18, comboHeight - 6)`；
- `ToyboxLookAndFeel` 重写 `getOptionsForComboBoxPopupMenu()`，在基类选项上 `.withStandardItemHeight(comboPopupItemHeight(box.getHeight()))`；
- `SyncedComboBox::showPopup()` 改为调用同一个 helper；
- `vgm_ui_test` 增加 `checkComboPopupHeight()` 断言。

这之后，Oscilloscope / Language / Export 的菜单立刻正常（行高与字体都进入紧凑区间），**但 Keyboard / Mixer 仍然偏大**：因为它们的控件高 32 → `32 - 6 = 26 px` → `(26 - 2) / 1.3 = 18.46 > 17`，字号仍是完整 17 px，行高仍是 26 px；而 Oscilloscope 是 26 → 20 px → 13.85 px。也就是说第二次问题不再是规则不统一，而是**控件本身比其他设置页高 6–8 px**。

## 四、第二次修复（`312c653`）

Keyboard / Mixer 页用「caption 在上、控件在下」的堆叠布局，`layoutStackedSettingsRows()` 把所有控件都放在 `kFooterHeight = 32` 的行里，下拉框和滑块、开关一样高 32 px。Oscilloscope 页的两列布局则把下拉框设成 26 px。

修复方式：保留 32 px 行高与行距（不改变页面纵向节奏），只在堆叠布局中把 `SettingsRowKind::combo` 的控件**垂直居中到 `kSettingsComboHeight = 26`**（与 Oscilloscope 页下拉框一致）；滑块与开关仍占满 32 px 行高。

结果：

- Keyboard / Mixer 的关闭态下拉框从 32 px 变 26 px；
- `comboPopupItemHeight(26) = 20 px`，JUCE 按 `(20 - 2) / 1.3` 把弹出字号缩到约 13.85 px，与 Oscilloscope 页一致；
- 其他页面与混音台、选曲、Transport 的弹出菜单规则不变。

## 五、验证

- `uv run --project tools toybox-build --test`：**ctest 68/68 通过**（含 `checkComboPopupHeight()` 的 32/30/28/26/24/22/16 边界断言）；
- 重跑 `mixer-meters-shot.txt` 与 `keyboard-colours-shot.txt`，人工查看 `settings-keyboard-dark.png`、`settings-mixer-dark.png`，下拉框高度与滑块/文字框对齐；
- `dist/` 已发布（2027-01-02 21:18，Standalone / VST3 / AAX）。

## 六、避免再踩的坑

1. **ComboBox 的控件高度是弹出菜单的输入，不只是外观。** JUCE 默认把 `standardItemHeight` 定为关闭态 `Label` 高度（本项目里是控件高 − 2），而弹出字号又由行高按 `(itemHeight - 2) / 1.3` 上限决定，菜单宽度还随行高增加 `2 × 行高` 的留白。改 ComboBox 高度时，一定要同时检查它的弹出菜单。
2. **同一个视觉控件不要有两套规则。** “紧凑行高”原先只写在 `SyncedComboBox::showPopup()` 里，普通 `ComboBox` 完全看不到它；这类规则应放在共享策略/LookAndFeel 入口（`ComboPopup.h` + `ToyboxLookAndFeel::getOptionsForComboBoxPopupMenu()`），并让 `SyncedComboBox` 复用同一个 helper。
3. **页面间菜单大小不一致时，先比较控件高度，再查 PopupMenu 配置。** 本次第一轮修复后其他页正常、Keyboard/Mixer 仍大，就是因为 32 px 与 26/28/24 px 的控件高度差，被 `h - 6` 和自动缩字放大成了明显差异。
4. **弹出菜单字体是全局的。** `getPopupMenuFont()` 默认 17 px，若直接改它，会同时影响顶部 File/View/Options/Theme 菜单和所有右键菜单；能用行高控制时不要轻易动全局字体。
5. **测试能测规则，不能替代眼睛。** `checkComboPopupHeight()` 锁住了 `comboPopupItemHeight()` 的数值；弹出窗口无法在无头截图里打开，最终仍要靠真实下拉菜单确认观感——但“菜单高/字大”的根因（控件高度与行高规则）是可推导、可断言的。

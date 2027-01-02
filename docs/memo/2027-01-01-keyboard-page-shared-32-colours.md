# 键盘页复用示波器的 32 色变化调色板：备忘

> 日期：2027-01-01
> 状态：**已实现**（键盘页复用 32 色，见 `docs/desgin/2027-01-02-keyboard-colours.md`，提交记录见 `feature/optimisation`）
> 关联：`docs/desgin/2027-01-01-oscilloscope-panel.md` §4.6（D7 配色）、`docs/desgin/2027-01-02-keyboard-colours.md`（落地设计）、`docs/research/2027-01-02-keyboard-32-colours.md`（调研）
>
> 落地后的实际 API 名称：`playback::ColorMode` / `playback::kChannelColorCount` / `playback::channelColorSlot()`（`playback/ChannelColors.{h,cpp}`），以及 `Palette::channelColors` / `theme::channelColor()`；`scopeTile`/`scopeGrid` 仍是示波器专用表面色。下文保留当时的方案记录与旧名称，供追溯。

## 一、这次已经落下的地基

示波器 feature 在 `Theme` 里为每套主题新增 **32 个固定变化色**（`Palette::scopeColors[32]`，Light/Dark 各一组），并通过 `theme::scopeColor(index)` 按 `index % 32` 取色；示波器的「按通道类型 / 按芯片 / 单色 / 每个通道独立颜色」四种模式都只从这 32 色取色，不允许在绘制处写色值。

## 二、以后键盘页可以怎么用

用户提出：后续键盘页也可以加上「颜色变化」。当时的想法是直接复用这份 32 色，而不是再定义第二套调色板。

- 键盘行现在（2026-12-01 版本）使用主题的 `primaryText` / `secondaryText` / `accent` 等角色色，不按通道/芯片区分颜色；
- 可考虑的用途（**都还没定**）：按芯片分组给行着色、按通道类型着色、或按音高/音符着色；
- 无论最终选哪种，首选 `theme::scopeColor(index)` 取色；若真的需要键盘专属语义（例如音高色带），仍应放进 `Theme` 的 `Palette`（两套主题同位置初始化），不要出现字面量颜色，也不要在键盘面板里按芯片名硬编码颜色。

## 三、实现时要注意

1. **只有一个调色板**：如果键盘用 `scopeColors`，把访问器名字/注释写清楚它现在是「主题的 32 色变化调色板，示波器在用，键盘将来复用」，不要再复制第二组 32 色；
2. **可读性**：键盘行比示波器格子窄，颜色不能是唯一标识——图标、通道名、波形形状仍要保留；浅色/深色两套主题都要检查对比度；
3. **不改示波器现有槽位映射**：`family` 占用槽位 0–6、`single` 用槽位 0、`chip` 按芯片卡片条目序号、`track` 按轨道序号；键盘如果复用，应该有自己的索引规则，并在设计文档写清，不能悄悄改示波器的映射；
4. **等真实需求再启动**：本备忘只是保留方案，不提前加键盘设置项、不改键盘渲染。

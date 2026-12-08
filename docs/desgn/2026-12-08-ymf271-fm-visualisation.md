# YMF271（OPX）：48 个槽行，按槽静音

> 2026-12-08。上一版把「一个 group = 一条通道」，sync 1 的两条声部因此挤在一行里，没法按轨区分。
> 这一版改成 **MDPlayer 的模型：一行 = 一个 slot**（12 组 × 4 槽 = 48 行），并给内核加了**按槽静音**。

## 一、为什么行必须是 slot

| sync | 一个 group 的四个 slot | 可听声部 |
|---|---|---|
| 0 | 1 个 4 算子声部 | 1（算法决定哪几个算子进混音） |
| 1 | 2 个 2 算子声部（bank 0+2、1+3） | 2 |
| 2 | 3 算子 + 1 个 PCM | 2 |
| 3 | 4 个 PCM slot | 4 |

「组」只在 sync 0 里等于一个声部。sync 1 的两条声部同时响时，组行只能显示其中一条——听众无法区分、
也无法单独静音。**slot 是唯一在播放中改 sync 也不会失效的身份。**

行名 `组-槽`（`1-1 … 12-4`），角色由当前 sync + 算法决定：

- **CAR**：进混音，可听、可独奏；
- **MOD**：只做相位调制（`ymf271.c` 的算法 switch 里该算子没有 `outputN =` 赋值），按键与音高都有，
  但**独奏是静音**——它本来就没有独立的混音项；
- **PCM**：采样槽（sync 3 的四个、sync 2 的第四个）。

界面上 MOD 行在波形格写 `MOD`，PCM 行暂时只有 C4 命中标记（M5 才画采样）。

## 二、内核：按槽静音（vendored libvgm）

组掩码只有 12 位（每组一位），48 个 slot 表达不了，所以：

1. `libs/libvgm/emu/cores/ymf271.c`
   - `DeviceChannels` **12 → 48**（一行一个 slot）。
   - 新增 `SlotMute`（64 位）与 `ymf271_set_slot_mute`，挂在 `DEVRW_SLOTMUTE` 上。
   - `slot_mix_attenuation()` 只把**该槽在混音里的项**缩放为 0：调制输出照旧，
     所以静音一个调制器不会改变载波的音色；静音一个载波会让它所在声部少一个分量。
   - PCM 路径同样在音量后清零，样本继续走位置——取消静音是接着播，不是重头。
   - 组静音（`YMF271Group.Muted`，12 位）保留，供其它宿主使用。
2. `libs/libvgm/emu/EmuStructs.h`：新增 `DEVRW_SLOTMUTE`（0x82）。
3. `vgmplayer.cpp::RefreshMuting`：`DEVID_YMF271` 特例——`chnMute[0]` 是槽 0–31、`chnMute[1]` 是槽 32–47。
   这芯片没有链接设备，第二个字本来是空的。
4. 我们的隔离层：`ymf271RowMuteOptions(row)` 把**行号**换成**内核槽号**（`bank*12+group`）再取反。
   这一层翻译写错过一次：行 3 打成了槽 3，结果独奏静音、别的声部在别的轨下响——症状只有「静音」，
   没有报错。现在只有 `Ymf271Tables.h` 一处做这个换算。

## 三、解码器：一行一个槽

- `channelState(row)`：`row/4` 是组、`row%4` 是 bank；PCM 槽返回一击标记，FM 槽返回自己的音高/电平，
  并把 `audible` 置为「该算法让这个算子进混音，且 TL/电平不是静音」。`audible` 是 patch 的属性，
  不是「此刻有没有按键」，所以 MOD 行在音符之间也标 MOD。
- `voicePatch` 只挂在 **CAR** 槽上，按 `(group, pair)` 缓存；一次寄存器变化重建一次，行只在
  `voicePatch` 身份变化时重绘。
- `capturePatch(row)`：sync 0 取 4 个 bank，sync 2 取 3 个，**sync 1 取该行所在的一对（0+2 或 1+3）**；
  PCM 槽返回 false。patch 的第一个字节是 sync 模式（内核只对已知模式的组复制 synced 寄存器）。
- MIDI：`NoteExtractor` 现在要求 `gate && audible`，所以调制器不再产生重复音符；面板仍显示它的按键。

## 四、播放中改 sync

行集与 sync 无关：**永远 48 行**，改的只是每行「此刻是什么」。已验证：

- 合成用例 `testOpxSyncChangeKeepsTheRows`：sync 0 时 slot 1 是算子、slot 4 是载波；切成 sync 3 后
  slot 1 变成采样、`capturePatch` 返回 false；行数始终 48。
- 真实素材 22 首 **264 个 group 全都只用一种模式**，50 ms 之后没有任何 sync 写入——所以现有曲子
  踩不到，但实现不依赖这一点。

## 五、里程碑

| # | 内容 | 可数验收 | 状态 |
|---|---|---|---|
| M1 | 48 槽行 + `组-槽` 命名 + role | 22 首全部 48 行；`01 Title Demo` 显示 `1-1 … 4-3`；PCM 行无 `MOD` | **完成** |
| M2 | 按槽静音（内核 + 播放器 + 隔离） | 独奏 `2-3` → rms 0.01398；独奏 `1-1` → 0；全混音 0.04862 | **完成** |
| M3 | sync 1 / 2 各自成 patch | `testOpxSyncOnePairsAreSeparatePatches`（pair A = bank 0+2、pair B = 1+3）；sync 2 取 3 bank | **完成** |
| M4 | 播放中改 sync | `testOpxSyncChangeKeepsTheRows` | **完成** |
| M5 | PCM 槽的波形 | 用 `0x85` ROM 量周期、画采样、标真音高 | 未开始 |
| M6 | 48 个播放器实例的开销 | 测量混音器开启时每首歌的 CPU/内存；必要时按组合并播放器并只按槽静音 | 未开始 |

## 六、已知限制

1. **PCM 槽仍是 C4 一击**，没有波形（M5）。
2. **一个 group 的 4 个算子现在各占一行**：4 算子声部因此有 1 个 CAR 行 + 3 个 MOD 行；
   MOD 行独奏是静音，界面已标 `MOD`。
3. **调制器被静音时只去掉它的混音项**：它的相位调制仍作用于载波（与芯片行为一致，
   但意味着「静音调制器」听不出变化——它本来就没有声音）。
4. **sync 2 的上游问题**：`ymf271.c` 的 3 算子混音把两个声道都写进 `mixp[i*2+0]`（右声道拿不到）。
   这是 vendored 代码的既有行为，本次未改，也没有素材覆盖。
5. **行数从 12 变 48**：旧会话里 YMF271 的轨道设置按新编号会错位。

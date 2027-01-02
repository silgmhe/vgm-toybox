<h1 align="center">VGMToybox</h1>

<p align="center">
  <img src="plugin/assets/icon/vgmtoybox-256.png" width="96" alt="VGMToybox 图标">
</p>

<p align="center"><a href="README.md">English</a> | 简体中文</p>

一个 chiptune 音乐播放器，既是 **VST3 / AU 插件**（另有面向 Pro Tools 开发者版的未签名 AAX 构建），也是独立程序。播放由 [libvgm](https://github.com/ValleyBell/libvgm.git)（`.vgm`、`.vgz`、`.s98`、`.dro`、`.gym`）与 [NSFPlay](https://bbbradsmith.github.io/nsfplay/)（`.nsf`）驱动。

每个芯片声道都有自己的混音条，播放页还能把音乐实时画成钢琴键盘或逐轨示波器。最多 64 路立体声输出总线让一首曲子可以一次录成分轨；插件还能按轨道输出 MIDI，采集到的采样与波表周期可以导出，或直接拖进其它乐器。

## 构建

第三方库以源码形式随仓库提供，放在 `libs/` 下，没有子模块需要拉取。JUCE（`plugin/CMakeLists.txt` 中的 `JUCE_TAG`）与 zlib（`libs/libvgm/utils/CMakeLists.txt` 中的 `LIBVGM_ZLIB_TAG`）由 CPM 在配置阶段拉取并缓存；zlib 用于 `.vgz` 与压缩的 GYMX 数据。

### Windows

需要 Visual Studio 2019/2022/2026，安装 **使用 C++ 的桌面开发** 工作负载，以及 CMake。Ninja 是可选的：CMake 在 Windows 上默认使用 Visual Studio 生成器（走 MSBuild）；如果已经安装了 Ninja，也可以从 `x64 Native Tools Command Prompt for VS` 里使用它（这个命令提示符会配好 Ninja 所需的 MSVC 环境）。

**MinGW 编译不了。** JUCE 8 及以后的版本在 Windows 上只支持 MSVC，所以本项目同样不能用 MinGW 工具链编译 —— 报错出现在 JUCE 自己的源码里，还没走到我们的代码。

```powershell
# MSBuild（Windows 上默认的 Visual Studio 生成器）
cmake -S . -B build -A x64
cmake --build build --config Release

# 或者用 Ninja，需在 "x64 Native Tools Command Prompt for VS" 中执行
cmake -S . -B build -G Ninja -DCMAKE_BUILD_TYPE=Release
cmake --build build
```

首次配置时 CPM 会通过 git 拉取固定版本的 JUCE 与 zlib（之后走源码缓存）。如果访问 GitHub 有困难，可以在配置前给 git 设置代理环境变量，例如在 PowerShell 中：

```powershell
$env:HTTP_PROXY  = "http://127.0.0.1:7890"   # 换成你的代理地址
$env:HTTPS_PROXY = "http://127.0.0.1:7890"
$env:http_proxy  = "http://127.0.0.1:7890"   # 小写变量给 CMake 的镜像探测（libcurl）用
$env:https_proxy = "http://127.0.0.1:7890"
cmake -S . -B build -A x64
```

（bash 用 `export ...`，cmd 用 `set ...`。）git 与 CPM 读取的是这些环境变量，而不是 Windows 的系统代理设置；传 `-DHTTP_PROXY`/`-DHTTPS_PROXY` 无效。默认镜像已经会先试 GitHub、再试 Gitee；要换其它镜像可传 `-DJUCE_REPOSITORY=<url>` 或 `-DLIBVGM_ZLIB_REPOSITORY=<url>`。产物落在 `build\plugin\VGMToybox_artefacts\Release\`：

| 产物 | 说明 |
|---|---|
| `VST3\VGMToybox.vst3` | 插件 |
| `Standalone\VGMToybox.exe` | 同一套引擎的独立程序 |
| `AAX\VGMToybox.aaxplugin` | Pro Tools 格式 —— 未签名，只能在开发者版里加载 |

默认静态链接 C/C++ 运行时（`CMAKE_MSVC_RUNTIME_LIBRARY=MultiThreaded`，即 `/MT`），所以可执行文件不依赖 VC++ Redistributable 或 zlib DLL；想改用运行时 DLL 可在配置时加 `-DCMAKE_MSVC_RUNTIME_LIBRARY=MultiThreadedDLL`。

AAX 与输出总线数是构建期常量，在配置阶段写进缓存：

```powershell
cmake -S . -B build -A x64 -DTOYBOX_BUILD_AAX=OFF -DTOYBOX_OUTPUT_BUSES=16
cmake --build build --config Release
```

### macOS

需要 Xcode 命令行工具、CMake 与 Ninja：

```bash
xcode-select --install
brew install cmake ninja
```

```bash
cmake -B build -G Ninja -DCMAKE_BUILD_TYPE=Release -DCMAKE_OSX_ARCHITECTURES="x86_64;arm64"
cmake --build build --parallel
```

去掉 `CMAKE_OSX_ARCHITECTURES` 就是本机构建；通用包是为了把 bundle 交给别人用。最低版本是 **macOS 10.15**，arm64 那一半是 11.0 —— 由 `CMakeLists.txt` 里的 `CMAKE_OSX_DEPLOYMENT_TARGET` 指定，因为不写的话它会跟着构建机的 SDK 走。

产物落在 `build/plugin/VGMToybox_artefacts/Release/`：`VST3/VGMToybox.vst3`、`AU/VGMToybox.component`、`AAX/VGMToybox.aaxplugin`（未签名，仅供 Pro Tools 开发者版）与 `Standalone/VGMToybox.app`。

### Linux

JUCE 必须先有这些头文件才能编译，运行期还需要 ALSA：

```bash
sudo apt install ninja-build libasound2-dev libx11-dev libxext-dev libxinerama-dev \
  libxrandr-dev libxcursor-dev libfreetype6-dev libfontconfig1-dev libgl1-mesa-dev
```

```bash
cmake -B build -G Ninja -DCMAKE_BUILD_TYPE=Release
cmake --build build --parallel
```

产物落在 `build/plugin/VGMToybox_artefacts/Release/`：`VST3/VGMToybox.vst3` 与 `Standalone/VGMToybox`。

在你能接受的最老发行版上构建 —— glibc 向后兼容，链接它的版本就是下限。发布包正是因此在 `ubuntu:22.04` 容器里构建。

### 测试

控制台测试是 `EXCLUDE_FROM_ALL`，先构建统一的测试 bundle 目标，再跑 `ctest`：

```bash
cmake --build build --target console_tests
ctest --test-dir build --output-on-failure
```

用 Visual Studio 生成器时，`cmake --build` 加 `--config Release`，`ctest` 加 `-C Release`。

`plugin/CMakeLists.txt` 为每个程序和每个窗口脚本（`app.<脚本名>`，来自 `plugin/Tests/scripts/`）
各注册一项，带标签与超时，所以 `ctest -R app.` 只重跑窗口脚本。`vgm_mixer_test` 是做逐样本校验的
那个：它把一首真实的曲子渲染两遍，所以只有存在歌曲时才注册 —— 仓库自带
`plugin/Tests/assets/minimal.vgm`，`-DTOYBOX_TEST_SONG=<file>` 可换成更大的曲子。

仓库还带一个由 uv 管理的开发者工具工作区 `tools/`：在 Windows 上，
`uv run --project tools toybox-build --test` 用 MSVC + Ninja 配置、构建、发布到 `dist/` 并运行
CTest；`uv run --project tools pytest` 校验生成的测试资产。完整列表见 `tools/README.md`。

## 使用方法

### 支持的格式

| 扩展名 | 引擎 | 说明 |
|---|---|---|
| `.vgm`、`.vgz` | libvgm | Video Game Music 日志；`.vgz` 是 gzip 压缩的 `.vgm` |
| `.s98` | libvgm | PC-98 音频日志 |
| `.dro` | libvgm | DOSBox 原始 OPL 捕获 |
| `.gym` | libvgm | Genesis YM2612 日志（原始格式与 GYMX 压缩格式） |
| `.nsf` | NSFPlay | NES 音乐：2A03（两个脉冲、三角、噪声、DPCM）以及 VRC6、VRC7、FDS、MMC5、Sunsoft 5B 与 N163 扩展芯片 |

歌曲可以用 **文件 → 打开歌曲...** 打开、直接拖到窗口里，或作为命令行参数交给独立程序。NSF
头部没有时长且驱动会一直循环，所以 **设置 → NSF** 里设定歌曲长度（默认 5 分钟）、输出增益
（默认 +8 dB），以及是否启用硬件的非线性混音（默认关闭：各声道线性相加；开启时每个声道按主机
的混音曲线叠加，声音取决于其它声道在播什么）。**设置 → VGM** 中“自动识别无音轨并释放其播放实例”
仅对 libvgm 播放的 VGM/VGZ 生效，用于在多芯片大日志上节省内存。

### 视图

播放页的上方固定显示曲目信息与芯片静音卡片，下方固定显示走带控制；**视图** 菜单（Ctrl+1/2/3）
切换中间的内容区：

- **混音器（Mixer）**——每个芯片声道一条混音条：电平、声像、静音/独奏、通道图标、输出总线选择器
  与 MIDI 通道选择器。每根左右声道电平柱上方画一条细的峰值保持线（默认保持 1 秒后以 24 dB/s
  回落，超过 0 dBFS 变为警示色）；点击电平表、暂停/停止或换歌都会把它直接归零，并且在出现新的更高峰值
  之前横线保持隐藏。声相弧线与推子
  填充使用该条目的通道色（共用 32 色调色板），声相居中时不画弧线；Master 条保持强调色。Master 条
  有总电平、静音、输出与合并后的 MIDI。标题栏可以开关混音器（关闭后改用单一普通播放器，CPU 占用
  更低）、切换混音器的音频去直流，并提供 *Spread outputs* 与 *Merge to master* 路由快捷操作。
  混音器上方的芯片卡片可以整颗芯片静音。**设置 → 混音器** 可选条目配色（按通道类型 / 按芯片 /
  单色 / 每个通道独立，默认每个通道独立）、峰值保持时间（0–3000 ms）与回落速度（6–120 dB/s）。
- **键盘（Keyboard）**——每个声道一行，按芯片分组：声道名、静音/独奏、当前音高、波形/波表预览、
  点亮当前音的实时钢琴键盘以及电平表。波形、按下的琴键、悬停环与电平条使用该行的通道色，
  与示波器共用同一套 32 色主题调色板。**设置 → 键盘** 可选最低键、关音延迟、中央 C 记法、
  键盘配色（按通道类型 / 按芯片 / 单色 / 每个通道独立，默认每个通道独立）、刷新率，以及
  超范围音符的箭头提示。能报告逐通道状态的芯片填充各行，其余显示提示。
- **示波器（Oscilloscope）**——每条轨道一格，显示该轨道经过增益与静音/独奏之后、声像之前的
  实时波形。每格带 M/S 按钮与常驻读数（如 `33 ms · 1.00×`）；Ctrl+滚轮 调该格窗口长度
  （10–100 ms），Alt+滚轮 调可视化振幅（0.25× 到上限，默认 32×）。齿轮按钮打开
  **设置 → 示波器**：列数、默认窗口长度、触发方式（峰值 / 上升沿 / 关闭）、配色（按通道类型 /
  按芯片 / 单色 / 每个通道独立，每套主题 32 色）、刷新率（10–60 Hz）、去直流（仅显示）、
  幅度归一化、滚轮步进百分比、最大振幅放大倍数（1–64×），以及静音/独奏排除后的显示（归零平直线
  或冻结最后一帧）。混音器关闭时显示一张合并的「总混音」波形。暂停时保持最后一帧；停止与 seek
  清空。

### MIDI 输出

在插件里，每条混音条的 MIDI 选择器把该通道的音符送到宿主的 MIDI 输出（默认关闭，可选通道
1–16）；Master 条的选择器输出所有可听且启用了 MIDI 的轨道的合并结果。混音器标题栏可选择新歌
默认的通道分配：每轨一个通道、全部合并到 Ch1、或关闭 MIDI。有音高的通道发 note 与 pitch bend；
无音高的通道（噪声、采样）只发固定的单次触发音符。静音/独奏对 MIDI 的作用与音频完全一致；
混音器关闭时不发任何 MIDI。MIDI 输出仅限实时，不支持导出 MIDI 文件，也不使用输入 MIDI。

### 导出

- **文件 → 导出 → All PCM Samples...** 会把当前歌曲采集到的全部 PCM/DPCM 采样与波表周期写成
  WAV 文件，放进一个文件夹。菜单项保留历史名称；带存储波表的芯片除了采样外也会输出自己的周期
  波形。**设置 → 导出** 可以限制采样长度、选择导出采样率（默认跟随宿主，或使用芯片自身采样率），
  并控制波表拖拽产生的临时文件的清理。
- **键盘**页的 **Export snapshot** 按钮打开一个对话框，导出该页显示的波表/采样形状：面向波表
  合成器的单周期波表，或面向采样器的 A4 循环采样，可选位深与固定渲染音高。
- 键盘页上的波形预览还可以直接 **拖入** 波表合成器或采样器，或拖到文件夹里保存快照。拖拽时会在
  临时目录写一个 WAV；清理默认关闭。

### 设置

**设置** 遮罩用侧边栏集中管理偏好：**外观**（主题、界面字体）、**常规**（启动行为、设置文件夹、
重绘诊断）、**语言**、**MIDI**（弯音范围、发送弯音、按采样根音移调）、**NSF**、**VGM**、**键盘**、
**示波器**、**混音器**（条目配色、峰值保持时间与回落速度）、**FM**（FM 音符在显示与导出时的
渲染方式）、**导出**，以及独立版才有的 **音频**（音频/MIDI 设备对话框）。多数开关也会从同一份存储值出现在 **选项** 与 **主题** 菜单中。

独立版窗口的原生标题栏以及“选择字体”和 Audio/MIDI 设置对话框会跟随所选主题：Windows 11 使用调色板的
标题栏底色、标题文字与边框色，Windows 10 切换系统的深/浅色标题栏，macOS 切换原生深/浅外观。Linux 上
标题栏由窗口管理器绘制，跟随其主题而不是应用主题。

### 独立程序

`VGMToybox` 会播放启动时交给它的文件，所以命令行、快捷方式、资源管理器，任何把文件递过去的方式都能加载并开始播放：

```powershell
.\dist\Standalone\VGMToybox.exe "C:\music\Some Song.vgm"
```

它的文件位于 `%APPDATA%\VGMToybox`（macOS 上是 `~/Library/Application Support/VGMToybox`，
Linux 上是 `~/.config/VGMToybox`）：`settings.xml` 存放与插件共用的偏好，
`standalone-state.xml` 存放只有独立程序才有的音频设备、窗口位置和最后一次插件状态。
旧版本留下的 `VGMToybox.settings` 会在首次启动时迁移为这个新文件名。

### 从资源管理器打开

用 Windows 自己的对话框把格式关联到这个程序一次即可。**程序从不写注册表** —— 没有安装器、没有 shell 扩展、没有辅助脚本 —— 关联完全由你自己建立、修改和撤销：

1. 右键一首曲子，选 **打开方式** → **选择其他应用**；
2. 选 `VGMToybox.exe`（第一次要靠 *更多应用* → *在这台电脑上查找其他应用* 找到它）；
3. 勾选 **始终使用此应用**；`.vgz`、`.s98`、`.dro`、`.gym`、`.nsf` 想要的话照做一遍。

Windows 按用户保存这个选择，改在 *设置* → *应用* → *默认应用* 里 —— 删掉文件夹就什么都不剩。另有两点：关联记的是路径，移动或替换可执行文件后双击会失效（留一份、升级时换那个文件）；启动时用不上交给它的曲子，程序会往 `%TEMP%\vgmtoybox-startup.log` 写一行说明 —— 正常启动什么都不写。

默认情况下，双击的曲子会**交给已经打开的那个窗口**：它替换掉正在播的曲子，并把窗口提到前面，第二个进程直接退出、不画窗口。*设置* → *常规* → **复用已打开的窗口** 关掉之后，每次双击都会开自己的窗口 —— 想两首曲子对比时正是要这个。

- **macOS** 永远不会给一个正在运行的 app 开第二份：Finder 把文档交给已经打开的那个，所以那里没有可切换的东西，设置页会把这件事写出来而不是给一个假开关。`.app` 已经声明了六种格式，*打开方式* 里能看到它（未签名，第一次要从右键菜单选 *打开*）。
- **Linux** 没有接这条路径（JUCE 的跨进程投递在那里是空实现），所以设置项不显示，每次启动都是独立进程。
- 没能用上的投递会在 `%TEMP%\vgmtoybox-second-instance.log` 留一行，和上面那次启动日志同一个意图。

### 关闭到系统托盘

*设置* → *常规* → **关闭窗口后留在系统托盘** 改变窗口 × 的行为：窗口消失、曲子继续播放，通知区域里留下一个 VGMToybox 图标。左键点图标把窗口叫回来；右键菜单提供 Show Window、Play/Pause、Stop、Loop、Fade 和 Quit。右键菜单在 Windows 上是 Win32 系统菜单、macOS 上是 NSMenu；Linux 的托盘协议没有可挂接的原生菜单，因此仍用 JUCE 菜单。Quit 才是真正退出，保存状态的路径与原来点 × 相同。该开关默认关闭，升级不会改变现有行为；图标本身在打开开关后第一次点 × 时才出现。

Linux 上没有通知区域的桌面无法显示图标，而且 JUCE 的 X11 后端不会报告这种失败；设置页会用红色文字说明这一点，这个开关在 Linux 上属于尽力而为。

### 更改界面语言

*设置* → *语言* 在窗口和工具提示上切换内置的英文与简体中文，并列出放进
`%APPDATA%\VGMToybox\i18n` 的每个翻译文件（macOS 上是
`~/Library/Application Support/VGMToybox/i18n`，Linux 上是 `~/.config/VGMToybox/i18n`）。
**打开文件夹** 会创建并打开它；**重新扫描** 会读取窗口打开期间新增或修改的文件。
`id:` 与内置语言相同的文件会和内置语言并排出现，作为独立选项；它没有翻译的条目会先回退到
对应语言的内置包，再回退到英文 —— 所以一份翻译可以只从几行开始。

文件是 UTF-8，以两行元数据开头；键名与英文包相同（*设置* → *语言* 会显示还缺多少个）：

```text
language: 简体中文
id: zh-Hans

"menu.file.open" = "打开歌曲...";
"transport.play"  = "播放";
```

插件版与独立版共用同一个文件夹和同一个已选语言。

### 更改界面字体

*设置* → *外观* → **字体** 显示窗口当前使用的字体族。**选择...** 打开字体选择器，列出系统已安装的字体，
第一行保留 **系统 UI**；搜索框可过滤列表，上方的两行示例会跟随选中的字体。选择会保存；设置页会提示需要
重新打开窗口（独立版需重启）才能生效，因为 JUCE 已经用旧字体排好了当前的标签。保存的字体族被卸载后，
窗口会回退到系统 UI 字体，并在该行显示缺失的字体名。

### 弯音

芯片发出的细微音高——颤音、滑音、各通道之间的失谐——都会变成 MIDI 弯音，而一个弯音值只有在接收乐器的
弯音范围下才有意义。MIDI 没有查询这个范围的方式，所以在 *设置* → *MIDI* 里指定：每侧 1 到 24 个半音，
默认 12。引擎会在演奏前用 RPN 0 把这个值告诉要用到的每个通道（General MIDI 音源读取的那条消息），
并按它换算每一个弯音值。

关掉 **发送弯音** 就完全不发弯音：音符落在最近的半音上，一个 `0xE0` 都不会发出——给不认弯音轮的音源用。
范围一行会变灰但保留数值，开关打开时还是原来的值。播放中关掉开关时，引擎会给被自己带偏的通道补发一次
居中消息，免得这个模式把残留的颤音当成永久的失谐。

**按采样根音移调**（默认开启）会把从采样自身字节测得的根音加到寄存器要求的移调上；关闭后按文档化的
参考速率公式放置采样声部。切换会重新加载当前歌曲并保持位置。

### 在 DAW 里

把 bundle 复制到插件目录并重新扫描：

| | 插件目录 |
|---|---|
| Windows | `C:\Program Files\Common Files\VST3\` |
| macOS | `~/Library/Audio/Plug-Ins/VST3/` 与 `~/Library/Audio/Plug-Ins/Components/` |
| Linux | `~/.vst3/` |

如果装过本项目早期的 `VGMPlay.vst3`，先删掉它：插件编号是刻意保持不变的，宿主会把两个 bundle 当成同一个插件。

### 把分轨录进 DAW

多输出路由就是为了这一件事：一次把每种芯片录到各自的轨道上，而不是逐个 solo。

![把 VGMToybox 的各路输出录进 DAW](docs/assets/multitrack-recording-in-daw.png)

1. **启用额外总线**：在宿主里为这个插件实例打开其余总线。插件声明 64 路立体声总线，默认只有 `Out 1/2` 是通的 —— 和 Kontakt 一样的那一步。
2. **分配通道条**：点混音条标题栏的 *spread outputs*（第 1 条 → `Out 1/2`，第 2 条 → `Out 3/4`，…），不合适的再逐条在输出选择器里改 —— 或者全部送到 master 总线，路由不动。
3. **每条总线在宿主里开一条轨，录制。** 每个芯片声道落到自己的轨道上，路由选择会被记成下次加载曲子时的默认值。

每条通道条都由引擎单独渲染——libvgm 后端为每个通道跑一个播放实例，NSF 后端则用一份仿真渲染所有
声道——所以分轨加起来正好等于你听到的混音 —— `vgm_mixer_test` 保证这个求和是逐样本一致的。

### 关闭 mixer

改用单一普通播放器：VGM 系文件走 libvgm 原本的混音，NSF 走单份仿真。其单位增益求和与 mixer 的
一致，CPU 占用更低。

## 许可证

VGMToybox 以 **GNU Affero 通用公共许可证 v3.0 或更高版本**（AGPL-3.0-or-later）发布，完整条款见 [LICENSE](LICENSE)。

选择 AGPL 的决定性原因是 JUCE 的双许可政策：JUCE 同时提供 AGPLv3 和商业许可证，本项目使用 AGPLv3 这一路径，因此插件与独立程序作为组合作品按 AGPL 分发。若取得 JUCE 商业许可证，才可以在其他许可证下分发。

### 上游项目

VGMToybox 建立在以下上游项目之上。它们各自的许可证适用于其代码；下表只是概览，不能替代各源码树中的许可证原文。

| 上游项目 | 提供什么 | 许可证 |
|---|---|---|
| [libvgm](https://github.com/ValleyBell/libvgm) | VGM/VGZ/S98/DRO/GYM 解码、芯片仿真与播放 | 按文件：BSD-3-Clause、GPL-2.0 / GPL-2.0-or-later、LGPL-2.1-or-later、MIT；见各文件头 |
| [JUCE](https://github.com/juce-framework/JUCE) 8.0.9 | VST3/AU/AAX 与独立程序框架、UI 和宿主集成 | AGPLv3 或商业；本项目使用 AGPLv3 |
| [nsfplay](https://bbbradsmith.github.io/nsfplay/) | NSF 解码：6502、APU 与 DPCM，以及扩展芯片 | "You may reuse this code without restriction"（见 `libs/nsfplay/README-nsfplay.txt`） |
| [zlib](https://zlib.net/) 1.3.1 | `.vgz` 与压缩 GYMX 数据使用的 DEFLATE | zlib |
| [CPM.cmake](https://github.com/cpm-cmake/CPM.cmake) | 仅构建期依赖管理，不随二进制分发 | MIT |

libvgm 与 nsfplay 以源码形式放在 `libs/` 下，由根 `CMakeLists.txt` 构建；JUCE 的版本固定在
`plugin/CMakeLists.txt` 的 `JUCE_TAG`，zlib 固定在 `libs/libvgm/utils/CMakeLists.txt` 的
`LIBVGM_ZLIB_TAG`，两者都在配置阶段由 CPM 拉取。

## 关于作者

如果你喜欢，欢迎关注：

1. MIDIshow: <https://www.midishow.com/u/Silgm>
1. Bilibili: <https://space.bilibili.com/249486555>

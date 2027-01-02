<h1 align="center">VGMToybox</h1>

<p align="center">
  <img src="plugin/assets/icon/vgmtoybox-256.png" width="96" alt="The VGMToybox icon">
</p>

<p align="center"><a href="README.zh-CN.md">简体中文</a> | English</p>

A chiptune music player as a **VST3 / AU plugin** (plus an unsigned AAX build for Pro Tools
developer builds) and a standalone application. Playback runs on
[libvgm](https://github.com/ValleyBell/libvgm.git) for `.vgm`, `.vgz`, `.s98`, `.dro` and `.gym`,
and on [NSFPlay](https://bbbradsmith.github.io/nsfplay/) for `.nsf`.

Every chip channel gets its own mixer strip, and the play page can also show the music as a live
piano keyboard or a per-track oscilloscope. Up to 64 stereo output buses let a song be recorded as
stems in one pass; the plugin emits per-track MIDI, and captured samples and wavetable cycles can
be exported or dragged into another instrument.

## Building

The third-party libraries are vendored as source under `libs/`, so there are no submodules to fetch.
JUCE (`JUCE_TAG` in `plugin/CMakeLists.txt`) and zlib (`LIBVGM_ZLIB_TAG` in
`libs/libvgm/utils/CMakeLists.txt`) are fetched by CPM at configure time and cached afterwards;
zlib serves `.vgz` and compressed GYMX data.

### Windows

Visual Studio 2019/2022/2026 with the **Desktop development with C++** workload and CMake. Ninja is
optional: CMake's default Visual Studio generator builds with MSBuild, or - if you have Ninja
installed - you can use it from an `x64 Native Tools Command Prompt for VS` (the prompt sets up the
MSVC environment that Ninja needs).

**MinGW will not work.** JUCE 8 and later support MSVC on Windows and nothing else, so this project
cannot be built with a MinGW toolchain either - the errors start inside JUCE's own sources, before the
compiler ever reaches ours.

```powershell
# MSBuild (Visual Studio generator, the default on Windows)
cmake -S . -B build -A x64
cmake --build build --config Release

# or Ninja, from an "x64 Native Tools Command Prompt for VS"
cmake -S . -B build -G Ninja -DCMAKE_BUILD_TYPE=Release
cmake --build build
```

The first configure downloads the pinned JUCE and zlib through CPM (git); the source is cached
afterwards. If GitHub is slow or unreachable, give git a proxy through the environment before
configuring. For example in PowerShell:

```powershell
$env:HTTP_PROXY  = "http://127.0.0.1:7890"   # replace with your proxy address
$env:HTTPS_PROXY = "http://127.0.0.1:7890"
$env:http_proxy  = "http://127.0.0.1:7890"   # lowercase: CMake's mirror probe uses libcurl
$env:https_proxy = "http://127.0.0.1:7890"
cmake -S . -B build -A x64
```

(use `export ...` in bash or `set ...` in cmd). git and CPM read these environment variables rather
than the Windows system proxy setting; `-DHTTP_PROXY`/`-DHTTPS_PROXY` do not work. The default
mirrors already try GitHub and then Gitee; a different mirror can be selected with
`-DJUCE_REPOSITORY=<url>` or `-DLIBVGM_ZLIB_REPOSITORY=<url>`.
The artefacts land under `build\plugin\VGMToybox_artefacts\Release\`:

| Artefact | What it is |
|---|---|
| `VST3\VGMToybox.vst3` | the plugin |
| `Standalone\VGMToybox.exe` | the same engine as a standalone application |
| `AAX\VGMToybox.aaxplugin` | Pro Tools - unsigned, so developer builds only |

The C/C++ runtime is linked statically by default (`CMAKE_MSVC_RUNTIME_LIBRARY=MultiThreaded`, `/MT`),
so the executables need no VC++ Redistributable or zlib DLL. Add
`-DCMAKE_MSVC_RUNTIME_LIBRARY=MultiThreadedDLL` to configure if you prefer the runtime DLLs.

The AAX bundle and the output bus count are build-time constants, so they are set in the cache at
configure time:

```powershell
cmake -S . -B build -A x64 -DTOYBOX_BUILD_AAX=OFF -DTOYBOX_OUTPUT_BUSES=16
cmake --build build --config Release
```

### macOS

The Xcode command line tools, CMake and Ninja:

```bash
xcode-select --install
brew install cmake ninja
```

```bash
cmake -B build -G Ninja -DCMAKE_BUILD_TYPE=Release -DCMAKE_OSX_ARCHITECTURES="x86_64;arm64"
cmake --build build --parallel
```

Drop `CMAKE_OSX_ARCHITECTURES` for a native build; the universal one is for handing the bundle to
somebody else. The floor is **macOS 10.15**, and 11.0 for the arm64 half - `CMAKE_OSX_DEPLOYMENT_TARGET`
in `CMakeLists.txt` sets it, because left unsaid it follows the SDK of whatever machine builds it.

The bundles land in `build/plugin/VGMToybox_artefacts/Release/`: `VST3/VGMToybox.vst3`,
`AU/VGMToybox.component`, `AAX/VGMToybox.aaxplugin` (unsigned, for Pro Tools developer builds) and
`Standalone/VGMToybox.app`.

### Linux

JUCE needs these headers before it builds at all, and ALSA at runtime:

```bash
sudo apt install ninja-build libasound2-dev libx11-dev libxext-dev libxinerama-dev \
  libxrandr-dev libxcursor-dev libfreetype6-dev libfontconfig1-dev libgl1-mesa-dev
```

```bash
cmake -B build -G Ninja -DCMAKE_BUILD_TYPE=Release
cmake --build build --parallel
```

The bundles land in `build/plugin/VGMToybox_artefacts/Release/`: `VST3/VGMToybox.vst3` and
`Standalone/VGMToybox`.

Build on the oldest distribution you care about - glibc is backwards compatible, so the version it
links against becomes the floor. The release packages come out of an `ubuntu:22.04` container for
exactly that reason.

### Tests

The console tests are `EXCLUDE_FROM_ALL`, so build the shared bundle target, then run `ctest`:

```bash
cmake --build build --target console_tests
ctest --test-dir build --output-on-failure
```

With the Visual Studio generator, pass `--config Release` to `cmake --build` and `-C Release` to
`ctest`.

`plugin/CMakeLists.txt` registers one test per program and one per window script (`app.<script>`,
from `plugin/Tests/scripts/`), with labels and timeouts, so `ctest -R app.` reruns just the window
scripts. `vgm_mixer_test` is the sample-exact one: it renders a real song twice, so its test only
exists when a song does - the repository ships `plugin/Tests/assets/minimal.vgm`, and
`-DTOYBOX_TEST_SONG=<file>` points it at a bigger one.

The same tree carries a uv-managed developer workspace in `tools/`: on Windows,
`uv run --project tools toybox-build --test` configures with MSVC + Ninja, builds, publishes to
`dist/` and runs CTest; `uv run --project tools pytest` checks the generated test assets. See
`tools/README.md` for the full list.

## Using it

### Supported formats

| Extension | Engine | Notes |
|---|---|---|
| `.vgm`, `.vgz` | libvgm | Video Game Music logs; `.vgz` is a gzip-compressed `.vgm` |
| `.s98` | libvgm | PC-98 sound logs |
| `.dro` | libvgm | DOSBox raw OPL captures |
| `.gym` | libvgm | Genesis YM2612 logs (raw and GYMX-compressed) |
| `.nsf` | NSFPlay | NES music: 2A03 (two pulse, triangle, noise, DPCM) and the VRC6, VRC7, FDS, MMC5, Sunsoft 5B and N163 expansion chips |

A song can be opened with **File → Open Song...**, dragged onto the window, or passed to the
standalone on the command line. An NSF has no length in its header and loops until stopped, so
**Settings → NSF** sets the song length (5 minutes by default), the output gain (+8 dB by default)
and whether to use the hardware's non-linear mixer (off by default: channels sum flat; on: each
channel goes through the console's mixing curve and depends on what the others play). **Settings →
VGM** has the libvgm/VGZ-only option to skip tracks that never sound and their emulation, which
saves memory on large multi-chip logs.

### Views

The play page keeps the song information and chip mute card above, and the transport below the
content area. **View** (Ctrl+1/2/3) switches the content area between:

- **Mixer** - one strip per chip channel: level and pan, mute and solo, a channel glyph, output-bus
  selector and MIDI channel selector. Each L/R meter draws a thin peak-hold line above the bar
  (held for 1 s then falling at 24 dB/s by default, turning to the warning colour above 0 dBFS);
  clicking a meter, pausing or stopping and changing song clear it to zero, and the line stays
  hidden until a new peak rises above it. The pan arc and fader
  fill take the strip's channel colour from the shared 32-colour palette; centred pan draws no
  arc, and the master strip keeps the accent. The master strip has master level, mute, output and
  merged MIDI. The header switches the mixer on/off (off uses one plain player and less CPU),
  toggles the mixer's audio DC blocker, and offers *Spread outputs* and *Merge to master* routing
  shortcuts. The chip card above the mixer mutes a whole chip at a time. **Settings → Mixer** picks
  the strip colouring (channel type / chip / single / one per channel, default one per channel),
  the peak-hold time (0-3000 ms) and the peak fall speed (6-120 dB/s).
- **Keyboard** - one row per channel, grouped by chip: channel name, mute/solo, current note,
  waveform/table preview, a live piano keyboard with the sounding key lit, and a level meter. The
  waveform, lit keys, hover ring and level meter take the row's channel colour from the same
  32-colour palette as the oscilloscope. **Settings → Keyboard** picks the lowest key, note-off
  delay, middle C naming, keyboard colours (channel type / chip / single / one per channel,
  default one per channel), refresh rate, and whether out-of-range notes draw an arrow at the
  keyboard edge. Chips that report per-channel state fill their rows; others show a notice.
- **Oscilloscope** - one tile per track showing that track's live waveform after gain and
  mute/solo, before pan. Each tile has M/S buttons and a readout (`33 ms · 1.00×`); Ctrl+wheel
  changes that tile's window (10-100 ms), Alt+wheel its visual amplitude (0.25x up to the
  configured ceiling, 32x by default). The gear button opens **Settings → Oscilloscope**: grid
  columns, default window, trigger mode (peak / rising edge / off), colouring (channel type / chip
  / single / one per channel, 32 colours per theme), refresh rate (10-60 Hz), remove DC offset
  (display only), normalise amplitude, wheel step percentages, maximum amplitude zoom (1-64x) and
  what muted or solo-excluded tiles show (a flat line or a frozen last frame). With the mixer off
  it shows one combined "Mix" waveform instead. Paused playback holds the last frame; Stop and seek
  clear it.

### MIDI output

In the plugin, each mixer strip's MIDI selector sends that channel's notes to the host's MIDI
output (Off by default, or channels 1-16); the master strip's selector sends the merged output of
every audible, MIDI-enabled track. The mixer header selects the channeling new songs start with:
one channel per track, everything on Ch1, or MIDI off. Melodic channels send notes plus pitch
bend; channels without pitch (noise, samples) send fixed one-shot notes. Mute and solo apply to
MIDI exactly as to audio, and no MIDI is emitted while the mixer is off. MIDI output is real-time
only - there is no MIDI file export, and incoming MIDI is not used.

### Exporting

- **File → Export → All PCM Samples...** writes every captured PCM/DPCM sample and wavetable cycle
  in the current song as WAV files into a folder. The item keeps its historical name; chips with
  stored waveform tables contribute their cycles alongside the captured samples. **Settings →
  Export** limits sample length, picks the export sample rate (host rate by default, or the chip's
  own) and controls cleanup of the temporary files created by wavetable dragging.
- On the **Keyboard** page, **Export snapshot** opens a dialog for the wavetable/sample shapes
  shown there: single-cycle wavetables for wavetable synths, or a looped sample at A4 for a
  sampler, with selectable bit depth and fixed render pitch.
- A waveform preview on the Keyboard page can also be **dragged** straight into a wavetable synth
  or sampler, or onto a folder to save the snapshot. The drag writes a temporary WAV; cleanup is
  off by default.

### Settings

The **Settings** overlay gathers the preferences in one sidebar: **Appearance** (theme, interface
font), **General** (startup behaviour, settings folder, paint diagnostics), **Language**, **MIDI**
(pitch bend range, send pitch bend, sample-root transpose), **NSF**, **VGM**, **Keyboard**,
**Oscilloscope**, **Mixer** (strip colouring, peak-hold time and fall speed), **FM** (how FM notes
are rendered for display and export), **Export**, and in the standalone **Audio** (the audio/MIDI
device dialog). Most switches also appear in the **Options**
and **Theme** menus from the same stored values.

In the standalone the window's native title bar and its Choose Font / Audio-MIDI Settings dialogs
follow the chosen theme: Windows 11 uses the palette's caption, title and border colours, Windows
10 switches the system's dark/light caption, and macOS switches the native dark/light appearance.
On Linux the title bar belongs to the window manager and follows its theme, not the app theme.

### The standalone

`VGMToybox` plays the file it is started with, so anything that hands it one - a command line, a
shortcut, Explorer - loads it and starts the transport:

```powershell
.\dist\Standalone\VGMToybox.exe "C:\music\Some Song.vgm"
```

Its files live under `%APPDATA%\VGMToybox` (`~/Library/Application Support/VGMToybox` on macOS,
`~/.config/VGMToybox` on Linux): `settings.xml` holds the preferences shared with the plugin, and
`standalone-state.xml` holds the audio device, window position and last plugin state that only a
standalone has. An older `VGMToybox.settings` is moved to that name on first launch.

### Opening songs from Explorer

Associate the formats with the application once, through Windows' own dialog. **The program never
touches the registry** - no installer, no shell extension, no helper script - so the association is
yours to create, change and undo:

1. right-click a song and choose **Open with** → **Choose another app**;
2. pick `VGMToybox.exe` (*More apps* → *Look for another app on this PC* finds it the first time);
3. tick **Always use this app**, and repeat for `.vgz`, `.s98`, `.dro`, `.gym` and `.nsf` if you want those too.

Windows keeps the choice per user, and *Settings* → *Apps* → *Default apps* is where it is edited -
deleting the folder removes all of it. Two things worth knowing: a recorded association stores a
path, so moving or replacing the executable breaks the double click (keep one copy and replace that
file when upgrading); and a launch that cannot use the song it was handed writes one line to
`%TEMP%\vgmtoybox-startup.log` - a launch that works writes nothing.

By default the song goes into the window that is already open: the running window replaces what it
is playing and comes to the front, and the second process exits without drawing anything. *Settings*
→ *General* → **Reuse the running window** turns that off, and then every double-click starts a
window of its own - which is what you want when two songs are meant to be compared.

- **macOS** never starts a second copy of a running application: the Finder hands the document to
  the one that is open, so there is nothing to switch and the page states the behaviour instead. The
  `.app` declares the six formats, so *Open With* offers it (unsigned, so the first launch needs
  *Open* from the context menu).
- **Linux** is not wired up - JUCE's cross-process hand-over has no implementation there - so the
  setting is not shown and every launch is its own process.
- A hand-over that could not be used leaves one line in `%TEMP%\vgmtoybox-second-instance.log`, in
  the same spirit as the startup log above.

### Closing to the system tray

*Settings* → *General* → **Keep running in the system tray** changes what the window's close
button does: the window disappears, the song keeps playing, and a VGMToybox icon stays in the
notification area. Left-click the icon to bring the window back; right-click it for Show Window,
Play/Pause, Stop, Loop, Fade and Quit. The context menu is the system menu on
Windows (Win32) and macOS (NSMenu); Linux falls back to JUCE's menu because its tray protocol has
no native menu to attach. Quit is the real exit and saves state through the same path a close
used to take. The option is off by default, so nothing changes
until you ask for it; the icon itself appears on the first close that the setting swallows.

On Linux a desktop without a notification area cannot show the icon, and JUCE's X11 backend
reports no failure to detect - the switch says so in red, and the feature is best-effort there.

### Changing the language

*Settings* → *Language* switches the window and its tooltips between the built-in English and
Simplified Chinese packs, and lists every translation file in `%APPDATA%\VGMToybox\i18n`
(`~/Library/Application Support/VGMToybox/i18n` on macOS, `~/.config/VGMToybox/i18n` on Linux).
**Open Folder** creates and reveals that folder; **Rescan** picks up files added or edited while
the window is open. A file whose `id:` matches a built-in language is offered as a separate choice
beside it, and the strings it leaves out fall back to that built-in pack and then to English - so a
translation can start with a handful of lines.

A file is UTF-8 and begins with two metadata lines; the keys are the ones the English pack uses
(the Language page says how many are still missing):

```text
language: 简体中文
id: zh-Hans

"menu.file.open" = "打开歌曲...";
"transport.play"  = "播放";
```

The plugin and the standalone share the folder and the stored choice.

### Changing the interface font

*Settings* → *Appearance* → **Font** shows the family the window is drawn with. **Choose...**
opens a picker that lists the installed system fonts and keeps **System UI** as the first row;
the search box filters the list and the two sample lines follow the highlighted row. The choice
is saved, and the page notes that the window has to be reopened (restart the standalone) because
JUCE has already laid out the current labels with the old face. If the saved family is no longer
installed, the window falls back to the system UI font and the row names the missing family.

### Pitch bend

Every fine pitch a chip produces - vibrato, slides, the detuning between channels - becomes MIDI pitch
bend, and a bend value only means something relative to the receiving instrument's bend range. MIDI has
no way to ask a synth for that range, so *Settings* → *MIDI* states it: 1 to 24 semitones each way, 12
by default. The engine declares it as RPN 0 on every channel it plays (the message a General MIDI synth
reads) and scales each bend by it.

**Send pitch bend** off drops bends altogether: notes land on their nearest semitone and no `0xE0` goes
out at all, for an instrument that ignores or misreads the wheel. The range row greys out but keeps its
value, so turning the switch back on restores what was there. Turning it off mid-song sends one centring
message to a channel this engine left off-centre, so the mode does not inherit the last vibrato as a
permanent detune.

**Transpose by the sample's root** (on by default) adds the root measured from a sampled voice's own
bytes to the transposition its registers ask for; turning it off places sampled voices by the
documented reference-rate formula instead. The switch reloads the current song and keeps its position.

### In a DAW

Copy the bundle into the plugin folder and rescan:

| | Plugin folder |
|---|---|
| Windows | `C:\Program Files\Common Files\VST3\` |
| macOS | `~/Library/Audio/Plug-Ins/VST3/` and `~/Library/Audio/Plug-Ins/Components/` |
| Linux | `~/.vst3/` |

If an older `VGMPlay.vst3` from this project is installed, delete it first: the plugin codes are
deliberately unchanged, so a host would see the two bundles as the same plugin.

### What a project keeps

Since 0.1.0 the plugin's state carries the song **as data**, not as a path: the file is embedded in
the project (compressed), so the project opens on a machine that never saw it, together with the
mixer settings, the per-track values and the routing. The transport is not part of it: a project
always opens **stopped at the top of the song**, so opening one never makes sound on its own. Two
limits are worth knowing:

- a song over 16 MB is not embedded - the project still restores every setting and the status line
  says the song has to be loaded again;
- projects saved with 0.0.5 or older used a different format (a path, no snapshot). This version
  refuses that format rather than guessing: the instance comes up empty and says so in the status
  line, and the song is loaded once more by hand.

### Recording stems into a DAW

The multi-output routing exists for one workflow: record every chip on its own track in a single pass
instead of soloing chips one by one.

![Recording the output buses of VGMToybox into a DAW](docs/assets/multitrack-recording-in-daw.png)

1. **Enable the extra buses** for the plugin instance in the host. The plugin declares 64 stereo buses
   and only `Out 1/2` is active until you do - the same step Kontakt users know.
2. **Route the strips**: click *spread outputs* in the mixer header (track 1 → `Out 1/2`, track 2 →
   `Out 3/4`, …), then fix individual strips in their output selector where that does not fit - or
   send everything to the master bus and leave the routing alone.
3. **Arm one host track per bus and record.** Each chip channel lands on its own track, and the routing
   is remembered as the default for the next song you load.

Every strip is rendered separately by the engine - the libvgm backend runs one player per channel,
while the NSF backend renders all its channels from a single emulation - so the stems add up to
exactly the mix you would have heard - `vgm_mixer_test` proves that sum is sample-exact.

### Mixer off

Uses one plain player instead: libvgm's plain mix for VGM-family files, or the single NSF emulation.
Its unity-gain sum matches the mixer's, at lower CPU.

## Licence

VGMToybox is distributed under the **GNU Affero General Public License v3.0 or later**
(AGPL-3.0-or-later); the full text is in [LICENSE](LICENSE).

The decisive reason is JUCE's dual-licensing policy. JUCE is available under the AGPLv3 or a
commercial JUCE licence; this project uses the AGPLv3 option, so the plugin and the standalone are
distributed under the AGPL as a combined work. A JUCE commercial licence would be needed for a
distribution under different terms.

### Upstream projects

VGMToybox builds on the following upstream projects. Their own licences apply to their code; this
table is an overview, not a replacement for the licence text in each source tree.

| Upstream | What it provides | Licence |
|---|---|---|
| [libvgm](https://github.com/ValleyBell/libvgm) | VGM/VGZ/S98/DRO/GYM decoding, chip emulation and playback | Per-file: BSD-3-Clause, GPL-2.0 / GPL-2.0-or-later, LGPL-2.1-or-later, MIT; see the file headers |
| [JUCE](https://github.com/juce-framework/JUCE) 8.0.9 | VST3/AU/AAX and standalone framework, UI and host integration | AGPLv3 or commercial; this project uses the AGPLv3 option |
| [nsfplay](https://bbbradsmith.github.io/nsfplay/) | NSF decoding: the 6502, the APU and DPCM, and the expansion chips | "You may reuse this code without restriction" (see `libs/nsfplay/README-nsfplay.txt`) |
| [zlib](https://zlib.net/) 1.3.1 | DEFLATE for `.vgz` and compressed GYMX data | zlib |
| [CPM.cmake](https://github.com/cpm-cmake/CPM.cmake) | build-only dependency manager; not shipped | MIT |

libvgm and nsfplay are vendored under `libs/` and built by the root `CMakeLists.txt`; JUCE is
pinned by `JUCE_TAG` in `plugin/CMakeLists.txt` and zlib by `LIBVGM_ZLIB_TAG` in
`libs/libvgm/utils/CMakeLists.txt`, both fetched by CPM at configure time.

## Subscribe

If you like it, subscribe here:

1. MIDIshow: <https://www.midishow.com/u/Silgm>
1. Bilibili: <https://space.bilibili.com/249486555>

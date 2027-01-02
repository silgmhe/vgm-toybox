# tools/ — VGM Toybox Python workbench

One uv-managed Python project for every developer tool and test-asset generator. Nothing here is
linked into the plugin; the product source is `plugin/` and `libs/`.

The project has no runtime third-party dependencies (standard library only); `pytest` is a dev
dependency for the generator regression tests. `uv.lock` is committed so the environment is
reproducible.

## Commands (run from the repository root)

| Command | What it does |
|---|---|
| `uv run --project tools toybox-assets` | Regenerate every generated asset under `plugin/Tests/assets/` |
| `uv run --project tools toybox-assets psg dro` | Regenerate only the named assets (`--list` shows keys; `--out DIR` writes elsewhere) |
| `uv run --project tools pytest` | Assert every generator still reproduces the committed asset bytes exactly |
| `uv run --project tools toybox-build --test` | Windows/MSVC: configure, build, update `dist/` and run CTest |
| `uv run --project tools toybox-proxy` | Print the local proxy (WinINet via `winreg`, never `reg.exe`; environment vars only when no system proxy is enabled) and whether it is listening; add `--url` for just the URL, `--json` for both sources |
| `uv run --project tools toybox-rip-baseline --only C219,MSM5232` | Record `vgm_mixer_test` note counts / PASS-FAIL per rip directory |
| `uv run --project tools toybox-qsound-probe` | Write `test_file/QSound/99 ADPCM probe.vgm` |
| `python tools/rf5c_forensic.py <song.vgz>` | Read-only RF5C164 timeline forensics (standalone, independent parser) |
| `python tools/segapcm_forensic.py <song.vgz>` | Read-only SegaPCM register forensics (standalone, independent parser) |

The two forensic scripts stay at `tools/` root on purpose: they are independent implementations
whose value is disagreeing with the product parser when it is wrong, so they must not share code
with the plugin or with each other.

The old PowerShell/Batch entry points (`build.ps1`, `build.bat`, `plugin/Tests/assets/make_*.ps1`,
`tools/*.ps1`) were replaced by this workspace. Dated research, review, memo and design records may
still name them as history; the current equivalents are the commands in the table above.

## Proxy lookup (`toybox-proxy`)

`toybox-proxy` reads the WinINet manual proxy from
`HKCU\Software\Microsoft\Windows\CurrentVersion\Internet Settings` through Python's `winreg` -
never `reg.exe` or PowerShell, which a restricted shell may block - and falls back to
`HTTPS_PROXY`/`HTTP_PROXY`/`ALL_PROXY` (and their lowercase spellings) when no system proxy is
enabled. It prints the resolved URL, its source and whether its port accepts connections.
`--url` prints only the URL (empty when none) for shell scripts; `--json` keeps both sources
separately. `toybox-build` imports the same helpers from `toybox_tools.proxy`, so the build and
the CLI cannot disagree about the registry value.

## Asset generators

`plugin/Tests/assets/` keeps only the generated binaries; the generators live in
`src/toybox_tools/assets/make_*.py`. Each module documents why its asset exists in its docstring
and exposes `generate() -> dict[filename, bytes]`. `toybox_tools.assets.GENERATORS` maps the
command-line key (`psg`, `dro`, `s98`, `song`, …) to the module, and `resolve()` also accepts the
module name (`make_psg_song`) and the `minimal` alias for `song`.

## Build tool (`toybox-build`)

Windows MSVC + Ninja build, replacing the old `build.ps1`/`build.bat`. Options mirror the old
script: `--arch x64|x86|arm64`, `--config Release|Debug|RelWithDebInfo|MinSizeRel`, `--clean`,
`--proxy URL`, `--no-proxy`, `--no-plugin`, `--target NAME` (repeatable), `--test`,
`--test-song FILE`, `--clang`, `--no-deploy`. `--help` lists them with descriptions. It locates
Visual Studio through `vswhere.exe`, loads the `vcvars` environment, checks the backend-isolation
rule, configures CMake/Ninja, copies the VST3/standalone/AAX artefacts into `dist/` (unless
`--no-deploy`), writes `compile_commands.json` to the repository root and (with `--test`) builds
`console_tests` and runs CTest. CI (`.github/workflows/GHA.yml`) uses plain CMake with Ninja on
every platform - `.github/scripts/init-msvc.ps1` loads the MSVC environment under PowerShell on
Windows, bash drives macOS/Linux - and runs the asset-generator regression test once on an
Ubuntu job.

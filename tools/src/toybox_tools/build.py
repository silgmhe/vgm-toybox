"""Windows MSVC + Ninja build, publish to dist/ and optional console test gate.

This is the Python replacement for the old build.ps1/build.bat. Run it through the uv workspace:

    uv run --project tools toybox-build                # release build for x64
    uv run --project tools toybox-build --test         # build console_tests and run CTest
    uv run --project tools toybox-build --config Debug --clean
    uv run --project tools toybox-build --no-deploy    # build only; leave dist/ untouched

It sets up the MSVC environment (vswhere + vcvars), exports the Windows system proxy for
dependency downloads (CPM/git do not read the WinINet settings), configures and builds with
CMake + Ninja, copies the VST3/standalone/AAX artefacts into dist/, writes compile_commands.json
to the repository root and prints the standalone's DLL dependencies. See --help for all options.
"""

from __future__ import annotations

import argparse
import ctypes
import json
import os
import re
import shutil
import socket
import subprocess
import sys
from pathlib import Path
from urllib.parse import urlsplit

from .paths import repo_root


class ToolError(RuntimeError):
    """A failure that should end the build with a readable message instead of a traceback."""


def step(title: str) -> None:
    print(f"\n=== {title} ===")


def warn(message: str) -> None:
    print(f"warning: {message}", file=sys.stderr)


def cmake_path(path: Path) -> str:
    """A forward-slash absolute path; CMake handles this form on Windows."""
    return path.resolve().as_posix()


def run_native(program: str, arguments: list[str]) -> None:
    command = [program, *arguments]
    print("+ " + subprocess.list2cmdline(command))
    try:
        result = subprocess.run(command, check=False)
    except OSError as error:
        raise ToolError(f"'{program}' failed to start: {error}") from error
    if result.returncode != 0:
        raise ToolError(f"'{program}' failed with exit code {result.returncode}")


# --- MSVC environment -------------------------------------------------------------------------

def _vswhere_installation() -> str:
    program_files_x86 = os.environ.get("PROGRAMFILES(X86)", r"C:\Program Files (x86)")
    vswhere = Path(program_files_x86) / "Microsoft Visual Studio" / "Installer" / "vswhere.exe"
    if not vswhere.is_file():
        raise ToolError("vswhere.exe not found - please install Visual Studio 2019/2022/2026 with the C++ workload.")

    def query(extra: list[str]) -> str:
        result = subprocess.run(
            [str(vswhere), "-latest", "-products", "*", *extra, "-property", "installationPath"],
            stdout=subprocess.PIPE,
            stderr=subprocess.PIPE,
            text=True,
            encoding="utf-8",
            errors="replace",
        )
        if result.returncode != 0:
            return ""
        for line in result.stdout.splitlines():
            if line.strip():
                return line.strip()
        return ""

    vs_path = query(["-requires", "Microsoft.VisualStudio.Component.VC.Tools.x86.x64"])
    if not vs_path:
        vs_path = query([])
    if not vs_path:
        raise ToolError("No Visual Studio installation with C++ tools found.")
    return vs_path


def initialize_msvc_environment(target_arch: str, build_dir: Path) -> None:
    if os.name != "nt":
        raise ToolError("toybox-build sets up MSVC and therefore requires Windows; on macOS/Linux invoke CMake directly.")

    vs_path = _vswhere_installation()

    # arm64 comes in two shapes: the ARM64 build tools running natively on an arm64 host, or the
    # x64_arm64 cross tools that vcvarsall sets up on an x64 host. vcvars64/vcvars32 cover the rest.
    if target_arch == "x86":
        vcvars_name, vcvars_args = "vcvars32.bat", ""
    elif target_arch == "arm64":
        native_arm64 = (
            os.environ.get("PROCESSOR_ARCHITECTURE") == "ARM64"
            or os.environ.get("PROCESSOR_ARCHITEW6432") == "ARM64"
        )
        if native_arm64:
            vcvars_name, vcvars_args = "vcvarsarm64.bat", ""
        else:
            vcvars_name, vcvars_args = "vcvarsall.bat", " x64_arm64"
    else:
        vcvars_name, vcvars_args = "vcvars64.bat", ""

    vcvars = Path(vs_path) / "VC" / "Auxiliary" / "Build" / vcvars_name
    if not vcvars.is_file():
        raise ToolError(
            f"'{vcvars}' not found - is the C++ workload (and, for --arch arm64, the ARM64 build tools) installed?"
        )

    print(f"Visual Studio: {vs_path}")
    print(f"vcvars       : {vcvars}{vcvars_args}")

    # vcvars*.bat can only be run by cmd.exe - dump its environment and import it.
    build_dir.mkdir(parents=True, exist_ok=True)
    env_bat = build_dir / "_msvc_env.bat"
    bat_lines = [
        "@echo off",
        f'call "{vcvars}"{vcvars_args} >nul',
        "if errorlevel 1 exit /b 1",
        "set",
    ]
    env_bat.write_text("\r\n".join(bat_lines) + "\r\n", encoding="ascii")

    result = subprocess.run(["cmd.exe", "/c", str(env_bat)], stdout=subprocess.PIPE, stderr=subprocess.PIPE)
    if result.returncode != 0:
        raise ToolError(f"Failed to initialize the MSVC environment via '{vcvars}'.")

    env_text = result.stdout.decode("mbcs", errors="replace")
    for line in env_text.splitlines():
        if "=" not in line or line.startswith("="):
            continue
        name, value = line.split("=", 1)
        if not name:
            continue
        # Python's os.environ is case-insensitive on Windows, but keeping PATH uppercase keeps
        # shutil.which / child processes on the same key as the inherited environment.
        os.environ["PATH" if name.upper() == "PATH" else name] = value

    if shutil.which("cl.exe") is None:
        raise ToolError("cl.exe is not available after initializing the MSVC environment.")

    _augment_windows_sdk_environment(target_arch)


def _windows_kits_root() -> str:
    """KitsRoot10 from the registry (e.g. ``D:\\Windows Kits\\10\\``), or an empty string."""
    if os.name != "nt":
        return ""
    try:
        import winreg

        paths = (
            r"SOFTWARE\WOW6432Node\Microsoft\Windows Kits\Installed Roots",
            r"SOFTWARE\Microsoft\Windows Kits\Installed Roots",
        )
        for path in paths:
            try:
                with winreg.OpenKey(winreg.HKEY_LOCAL_MACHINE, path) as key:
                    value, _ = winreg.QueryValueEx(key, "KitsRoot10")
                    if isinstance(value, str) and value:
                        return value
            except OSError:
                continue
    except ImportError:
        pass
    return ""


def _augment_windows_sdk_environment(target_arch: str) -> None:
    """Add the Windows SDK directories when vcvars left them out.

    vcvars*.bat discovers the SDK through reg.exe. In a restricted shell (or when reg.exe is
    blocked) it still returns success but leaves INCLUDE with only the MSVC directories, and cl
    then fails on crtdbg.h / stddef.h. The KitsRoot10 registry value and the versioned Include /
    Lib directories are enough to restore what vcvars would have appended. The SDK's tool bin
    directory (rc.exe, mt.exe) is also missing from PATH for the same reason, which only shows up
    on a fresh configure when CMake detects the resource compiler - so it is added unconditionally,
    even when INCLUDE already looks complete.
    """
    kits_root = _windows_kits_root()
    if not kits_root:
        return
    include_root = Path(kits_root) / "Include"
    if not include_root.is_dir():
        return

    versions = sorted(
        (
            child.name
            for child in include_root.iterdir()
            if child.is_dir() and (child / "ucrt" / "crtdbg.h").is_file()
        ),
        key=lambda name: tuple(int(part) for part in name.split(".") if part.isdigit()),
    )
    if not versions:
        return

    version = versions[-1]

    bin_dir = Path(kits_root) / "bin" / version / target_arch
    path_entries = [entry for entry in os.environ.get("PATH", "").split(os.pathsep) if entry]
    if bin_dir.is_dir() and not any(Path(entry) == bin_dir for entry in path_entries):
        os.environ["PATH"] = os.pathsep.join([str(bin_dir), *path_entries])

    include_value = os.environ.get("INCLUDE", "")
    if any((Path(entry) / "crtdbg.h").is_file() for entry in include_value.split(";") if entry):
        return

    include_dirs = [
        str(include_root / version / name)
        for name in ("ucrt", "shared", "um", "winrt", "cppwinrt")
        if (include_root / version / name).is_dir()
    ]
    lib_dirs = [
        str(Path(kits_root) / "Lib" / version / name / target_arch)
        for name in ("ucrt", "um")
        if (Path(kits_root) / "Lib" / version / name / target_arch).is_dir()
    ]

    os.environ["INCLUDE"] = ";".join(entry for entry in (include_value, *include_dirs) if entry)
    os.environ["LIB"] = ";".join(entry for entry in (os.environ.get("LIB", ""), *lib_dirs) if entry)
    os.environ["WindowsSdkDir"] = kits_root if kits_root.endswith("\\") else kits_root + "\\"
    os.environ["WindowsSDKVersion"] = version + "\\"
    os.environ["WindowsSDKLibVersion"] = version + "\\"
    os.environ["UniversalCRTSdkDir"] = os.environ["WindowsSdkDir"]
    os.environ["UCRTVersion"] = version


# --- dependency download proxy ----------------------------------------------------------------

def parse_proxy_endpoint(proxy_url: str) -> tuple[str, int] | None:
    """Return (host, port) for a proxy URL or host:port string, or None when malformed."""
    candidate = proxy_url if "://" in proxy_url else f"http://{proxy_url}"
    try:
        parts = urlsplit(candidate)
        host = parts.hostname
        port = parts.port
    except ValueError:
        return None
    if not host or port is None or port <= 0:
        return None
    return host, port


def proxy_from_windows_registry() -> str:
    """Read the WinINet manual proxy setting (HTTP/HTTPS server preferred)."""
    if os.name != "nt":
        return ""
    try:
        import winreg

        with winreg.OpenKey(winreg.HKEY_CURRENT_USER, r"Software\Microsoft\Windows\CurrentVersion\Internet Settings") as key:
            enabled, _ = winreg.QueryValueEx(key, "ProxyEnable")
            if not enabled:
                return ""
            server, _ = winreg.QueryValueEx(key, "ProxyServer")
    except OSError:
        return ""
    if not isinstance(server, str) or not server:
        return ""

    if "=" in server:
        # "http=host:port;https=host:port"
        parts: dict[str, str] = {}
        for entry in server.split(";"):
            if "=" in entry:
                name, value = entry.split("=", 1)
                parts[name.strip().lower()] = value.strip()
        server = parts.get("https") or parts.get("http") or ""
    if server and "://" not in server:
        server = f"http://{server}"
    return server


def proxy_listening(proxy_url: str, timeout: float = 0.5) -> bool:
    """True when something accepts a TCP connection at the proxy's host and port.

    A stale registry entry that outlives the proxy is worse than none: every download then fails
    with an error that looks like the network's fault. Half a second of connect time tells
    "the proxy is running" from "a stale setting".
    """
    endpoint = parse_proxy_endpoint(proxy_url)
    if endpoint is None:
        return False
    try:
        with socket.create_connection(endpoint, timeout=timeout):
            return True
    except OSError:
        return False


def initialize_network_proxy(proxy_arg: str, disabled: bool) -> None:
    if disabled:
        print("proxy usage disabled by --no-proxy")
        return

    proxy_url = proxy_arg or proxy_from_windows_registry()
    if not proxy_url:
        return
    if not proxy_listening(proxy_url):
        # All dependencies are usually cached; a stale proxy must not turn a no-op build into a
        # failure, and a real download will report its own error when it tries to go direct.
        print(f"proxy {proxy_url} is not listening - downloading directly")
        return

    print(f"using proxy {proxy_url} for dependency downloads")
    for name in ("HTTP_PROXY", "HTTPS_PROXY", "http_proxy", "https_proxy", "ALL_PROXY", "all_proxy"):
        os.environ[name] = proxy_url


# --- source checks ----------------------------------------------------------------------------

def check_vendored_libraries(root: Path) -> None:
    # libvgm and nsfplay are source in this repository (no submodules), so a missing one means an
    # incomplete checkout - there is nothing to fetch.
    for library in ("libs/libvgm", "libs/nsfplay"):
        if not (root / library).is_dir():
            raise ToolError(f"The vendored library '{library}' is missing - it is part of this repository.")


def check_backend_isolation(root: Path) -> None:
    """The playback core must stay free of format engine headers.

    Everything outside Source/backends/ is format agnostic - a stray include would silently put
    libvgm back into the UI, so it fails the build instead.
    """
    engine_header = re.compile(r'#include\s+"(stdtype\.h|player/|emu/|utils/|vgm/)')
    offenders: list[str] = []
    source_root = root / "plugin" / "Source"
    for path in sorted(source_root.rglob("*")):
        if not path.is_file() or path.suffix not in (".h", ".cpp"):
            continue
        if "backends" in path.relative_to(source_root).parts:
            continue
        text = path.read_text(encoding="utf-8", errors="replace")
        for line_number, line in enumerate(text.splitlines(), 1):
            if engine_header.search(line):
                offenders.append(f"  {path}:{line_number}: {line.strip()}")

    if offenders:
        print("\n".join(offenders))
        raise ToolError("A file outside plugin/Source/backends/ includes a format engine header.")


# --- clang-cl re-check ------------------------------------------------------------------------

def invoke_clang_unit(compiler: str, command_line: str, working_directory: str) -> subprocess.CompletedProcess:
    # One complete command line is handed to CreateProcess so it reaches the compiler exactly as
    # CMake wrote it. Passing a Python argument list instead loses the quotes around defines such as
    #   -DJucePlugin_Desc="Chiptune player (VGM, VGZ, S98, DRO, GYM)"
    # which turns one argument into four files that do not exist.
    executable = f'"{compiler}"' if " " in compiler else compiler
    creationflags = getattr(subprocess, "CREATE_NO_WINDOW", 0)
    return subprocess.run(
        f"{executable} {command_line}",
        cwd=working_directory,
        shell=False,
        capture_output=True,
        text=True,
        errors="replace",
        creationflags=creationflags,
    )


def invoke_clang_check(root: Path, compile_db: Path) -> None:
    """Re-check the plugin sources with clang-cl /Zs (parse and type check only).

    clang is stricter in places MSVC is not. It is optional: when clang-cl is not installed the
    check is skipped and the build result is unchanged.
    """
    compiler = shutil.which("clang-cl.exe") or shutil.which("clang-cl")
    if not compiler:
        print("clang-cl not found - skipping the clang check")
        return
    if not compile_db.is_file():
        warn("no compile_commands.json - skipping the clang check")
        return

    try:
        database = json.loads(compile_db.read_text(encoding="utf-8"))
    except (OSError, json.JSONDecodeError) as error:
        warn(f"cannot read compile_commands.json ({error}) - skipping the clang check")
        return

    # One entry per file: the same source appears once per target that compiles it, and the flags
    # differ only by target-specific defines.
    unit_pattern = re.compile(r"[\\/]plugin[\\/](Source|Tests)[\\/]")
    units: dict[str, dict] = {}
    for entry in database:
        file_name = entry.get("file", "")
        if unit_pattern.search(file_name):
            units.setdefault(file_name.lower(), entry)
    if not units:
        warn("compile_commands.json lists no plugin sources - skipping the clang check")
        return

    root_prefix = cmake_path(root) + "/"
    print(f"checking {len(units)} translation unit(s), nothing written")
    failed: list[tuple[str, list[str]]] = []

    for entry in sorted(units.values(), key=lambda item: item.get("file", "")):
        source = entry.get("file", "")
        command = entry.get("command") or ""
        if not command:
            warn(f"no compile command for '{source}' - skipped")
            continue

        # The build's own command line, minus the compiler (invoke_clang_unit starts clang itself)
        # and minus the outputs; the quoting is left exactly as CMake wrote it.
        unit_command = re.sub(r"^\s*\S+", "", command, count=1)
        unit_command = re.sub(r"\s+/Fo\S+", "", unit_command)
        unit_command = re.sub(r"\s+/Fd\S+", "", unit_command)
        unit_command = re.sub(r"\s+-c(?=\s|$)", "", unit_command)
        unit_command += " /Zs"

        relative = source[len(root_prefix):] if source.startswith(root_prefix) else source
        print(f"  {relative}")

        result = invoke_clang_unit(compiler, unit_command, entry.get("directory", str(root)))
        if result.returncode != 0:
            diagnostics = (result.stderr or "") + (result.stdout or "")
            errors = [line for line in diagnostics.splitlines() if ": error" in line][:4]
            if not errors:
                errors = [f"clang-cl exited with {result.returncode}"]
            failed.append((relative, errors))

    if failed:
        for relative, errors in failed:
            print(f"  {relative}")
            for error in errors:
                print(f"    {error}")
        raise ToolError(f"clang rejects {len(failed)} file(s) that MSVC accepted - the macOS build would fail here")

    print(f"  {len(units)} file(s) accepted by clang")


# --- executable checks ------------------------------------------------------------------------

class _VS_FIXEDFILEINFO(ctypes.Structure):
    _fields_ = [
        ("dwSignature", ctypes.c_uint32),
        ("dwStrucVersion", ctypes.c_uint32),
        ("dwFileVersionMS", ctypes.c_uint32),
        ("dwFileVersionLS", ctypes.c_uint32),
        ("dwProductVersionMS", ctypes.c_uint32),
        ("dwProductVersionLS", ctypes.c_uint32),
        ("dwFileFlagsMask", ctypes.c_uint32),
        ("dwFileFlags", ctypes.c_uint32),
        ("dwFileOS", ctypes.c_uint32),
        ("dwFileType", ctypes.c_uint32),
        ("dwFileSubtype", ctypes.c_uint32),
        ("dwFileDateMS", ctypes.c_uint32),
        ("dwFileDateLS", ctypes.c_uint32),
    ]


def exe_file_version(path: Path) -> tuple[int, int, int, int] | None:
    """The FILEVERSION from the executable's version resource, or None when absent."""
    if os.name != "nt":
        return None
    try:
        from ctypes import wintypes

        version = ctypes.WinDLL("version", use_last_error=True)
        version.GetFileVersionInfoSizeW.argtypes = [wintypes.LPCWSTR, ctypes.POINTER(wintypes.DWORD)]
        version.GetFileVersionInfoSizeW.restype = wintypes.DWORD
        version.GetFileVersionInfoW.argtypes = [wintypes.LPCWSTR, wintypes.DWORD, wintypes.DWORD, ctypes.c_void_p]
        version.GetFileVersionInfoW.restype = wintypes.BOOL
        version.VerQueryValueW.argtypes = [
            ctypes.c_void_p,
            wintypes.LPCWSTR,
            ctypes.POINTER(ctypes.c_void_p),
            ctypes.POINTER(wintypes.UINT),
        ]
        version.VerQueryValueW.restype = wintypes.BOOL

        ignored = wintypes.DWORD(0)
        size = version.GetFileVersionInfoSizeW(str(path), ctypes.byref(ignored))
        if not size:
            return None
        buffer = ctypes.create_string_buffer(size)
        if not version.GetFileVersionInfoW(str(path), 0, size, buffer):
            return None
        value = ctypes.c_void_p()
        length = wintypes.UINT(0)
        if not version.VerQueryValueW(buffer, "\\", ctypes.byref(value), ctypes.byref(length)):
            return None
        if length.value < ctypes.sizeof(_VS_FIXEDFILEINFO):
            return None
        info = _VS_FIXEDFILEINFO.from_address(value.value or 0)
        if info.dwSignature != 0xFEEF04BD:
            return None
        return (
            (info.dwFileVersionMS >> 16) & 0xFFFF,
            info.dwFileVersionMS & 0xFFFF,
            (info.dwFileVersionLS >> 16) & 0xFFFF,
            info.dwFileVersionLS & 0xFFFF,
        )
    except (OSError, ValueError):
        return None


def check_version_resource(root: Path, build_dir: Path, exe_path: Path) -> None:
    """Catch a stale generated .rc after bumping the project version.

    The Windows version resource is generated once and is not refreshed by a reconfigure: bumping
    project(... VERSION ...) and building incrementally leaves JuceLibraryCode/VGMToybox_resources.rc
    at the old version, so the exe's file version disagrees with the About box and VST3 module info.
    """
    cmake_lists = (root / "CMakeLists.txt").read_text(encoding="utf-8", errors="replace")
    match = re.search(r"project\s*\(\s*vgmtoybox\s+VERSION\s+([0-9][0-9.]*)", cmake_lists)
    declared = match.group(1) if match else None
    built = exe_file_version(exe_path)
    if not declared or not built:
        return

    declared_parts = [int(part) for part in declared.split(".") if part != ""]
    while len(declared_parts) < 4:
        declared_parts.append(0)
    if tuple(declared_parts[:4]) != built:
        stale_rc = build_dir / "plugin" / "VGMToybox_artefacts" / "JuceLibraryCode" / "VGMToybox_resources.rc"
        built_text = ".".join(str(part) for part in built)
        raise ToolError(
            f"The standalone says file version {built_text}, but CMakeLists.txt says {declared} - "
            f"the generated resources are stale. Delete '{stale_rc}' and build again (or run with --clean)."
        )


def print_dll_dependencies(exe_path: Path) -> None:
    dumpbin = shutil.which("dumpbin.exe") or shutil.which("dumpbin")
    if not dumpbin:
        return

    print("DLL dependencies:")
    result = subprocess.run(
        [dumpbin, "/nologo", "/dependents", str(exe_path)],
        stdout=subprocess.PIPE,
        stderr=subprocess.STDOUT,
        text=True,
        errors="replace",
    )
    if result.returncode != 0:
        warn("dumpbin could not list the DLL dependencies")
        return

    dependencies = [m.group(1) for m in (re.match(r"^\s+(\S+\.dll)\s*$", line) for line in result.stdout.splitlines()) if m]
    for dll in dependencies:
        print(f"  {dll}")

    unexpected = [dll for dll in dependencies if re.match(r"^(VCRUNTIME|MSVCP|api-ms-win|ucrt|zlib|libiconv)", dll)]
    if unexpected:
        warn("unexpected non-system dependencies: " + ", ".join(unexpected))
    else:
        print("no VC++ runtime / zlib / iconv dependency - only Windows system DLLs")


# --- dist copy --------------------------------------------------------------------------------

def _first(matches: list[Path]) -> Path | None:
    ordered = sorted(matches)
    return ordered[0] if ordered else None


def copy_artefacts(build_dir: Path, dist_dir: Path, no_deploy: bool) -> tuple[Path | None, Path | None, Path | None]:
    """Copy VST3/standalone/AAX into dist/; return the source paths that were found.

    --no-deploy points the artefacts directory at a path that does not exist, so the whole copy
    block is skipped: the standalone cannot be overwritten while it is running, and that is
    exactly when a build is wanted.
    """
    artefacts_dir = build_dir / "no-deploy" if no_deploy else build_dir / "plugin" / "VGMToybox_artefacts"
    vst3_bundle: Path | None = None
    standalone_app: Path | None = None
    aax_bundle: Path | None = None

    if not artefacts_dir.is_dir():
        return vst3_bundle, standalone_app, aax_bundle

    vst3_bundle = _first([path for path in artefacts_dir.rglob("VGMToybox.vst3") if path.is_dir()])
    if vst3_bundle is not None:
        vst3_target = dist_dir / "VST3"
        vst3_target.mkdir(parents=True, exist_ok=True)
        try:
            shutil.copytree(vst3_bundle, vst3_target / vst3_bundle.name, dirs_exist_ok=True)
        except OSError as error:
            raise ToolError(
                f"Could not copy the VST3 bundle to '{vst3_target}' - a host (DAW) is probably still using it. "
                f"Close it and run the script again. ({error})"
            ) from error

    standalone_app = _first(
        [
            path
            for path in artefacts_dir.rglob("VGMToybox.exe")
            if path.is_file() and "VST3" not in str(path.parent)
        ]
    )
    if standalone_app is not None:
        standalone_target = dist_dir / "Standalone"
        standalone_target.mkdir(parents=True, exist_ok=True)
        try:
            shutil.copy2(standalone_app, standalone_target / standalone_app.name)
        except OSError as error:
            raise ToolError(
                f"Could not copy the standalone application to '{standalone_target}' - VGMToybox.exe is probably "
                f"still running. Close it and run the script again. ({error})"
            ) from error

    aax_bundle = _first([path for path in artefacts_dir.rglob("VGMToybox.aaxplugin") if path.is_dir()])
    if aax_bundle is not None:
        aax_target = dist_dir / "AAX"
        aax_target.mkdir(parents=True, exist_ok=True)
        try:
            shutil.copytree(aax_bundle, aax_target / aax_bundle.name, dirs_exist_ok=True)
        except OSError as error:
            raise ToolError(
                f"Could not copy the AAX bundle to '{aax_target}' - Pro Tools is probably still using it. "
                f"Close it and run the script again. ({error})"
            ) from error

    return vst3_bundle, standalone_app, aax_bundle


# --- main workflow ----------------------------------------------------------------------------

def build(args: argparse.Namespace) -> None:
    root = repo_root()
    build_dir = root / "build"
    dist_dir = root / "dist"
    compile_db = root / "compile_commands.json"

    if args.clean:
        step("Cleaning")
        for path in (build_dir, dist_dir):
            if path.exists():
                shutil.rmtree(path)
                print(f"removed {path}")
        if compile_db.exists():
            compile_db.unlink()
            print(f"removed {compile_db}")

    step("Initializing the MSVC environment")
    initialize_msvc_environment(args.arch, build_dir)

    step("Setting up dependency downloads")
    initialize_network_proxy(args.proxy, args.no_proxy)

    step("Checking the vendored libraries")
    check_vendored_libraries(root)

    runtime_lib = "MultiThreadedDebug" if args.config == "Debug" else "MultiThreaded"
    step(f"Configuring ({args.arch}, {args.config}, static runtime {runtime_lib})")

    step("Checking the backend isolation")
    check_backend_isolation(root)

    cmake_options = [
        f"-DCMAKE_BUILD_TYPE={args.config}",
        f"-DCMAKE_MSVC_RUNTIME_LIBRARY={runtime_lib}",
        f"-DCMAKE_INSTALL_PREFIX={cmake_path(dist_dir)}",
        "-DCMAKE_EXPORT_COMPILE_COMMANDS=ON",
    ]
    if args.no_plugin:
        cmake_options.append("-DTOYBOX_BUILD_PLUGIN=OFF")
        print("plugin build disabled by --no-plugin")

    test_song = Path(args.test_song) if args.test_song else root / "plugin" / "Tests" / "assets" / "minimal.vgm"
    if test_song.is_file():
        cmake_options.append(f"-DTOYBOX_TEST_SONG={cmake_path(test_song)}")
    else:
        # Clear the cached value as well: leaving the previous song in the cache would make the
        # tests keep loading a file this run never found.
        cmake_options.append("-DTOYBOX_TEST_SONG=")
        warn(f"no test song at '{test_song}' - the tests that need one will skip")

    run_native("cmake", ["-S", cmake_path(root), "-B", cmake_path(build_dir), "-G", "Ninja", *cmake_options])

    step("Building")
    run_native("cmake", ["--build", cmake_path(build_dir)])

    targets: list[str] = []
    for value in args.target:
        for name in value.split(","):
            name = name.strip()
            if name and name not in targets:
                targets.append(name)
    if args.test and "console_tests" not in targets:
        targets.append("console_tests")

    if targets:
        step("Building extra targets: " + ", ".join(targets))
        run_native("cmake", ["--build", cmake_path(build_dir), "--target", *targets])

    step("Creating the distribution folder")
    dist_dir.mkdir(parents=True, exist_ok=True)
    vst3_bundle, standalone_app, aax_bundle = copy_artefacts(build_dir, dist_dir, args.no_deploy)

    step("Updating compile_commands.json")
    generated_db = build_dir / "compile_commands.json"
    if generated_db.is_file():
        shutil.copy2(generated_db, compile_db)
        print(f"wrote {compile_db} (all sources: plugin, libvgm, nsfplay, for clangd)")
    else:
        warn(f"'{generated_db}' not found - clangd will not have a compilation database.")

    if args.clang:
        step("Checking with clang")
        invoke_clang_check(root, compile_db)

    step("Result")
    exe_path = standalone_app
    if exe_path is not None:
        print(f"executable : {exe_path} ({exe_path.stat().st_size:,} bytes)")
    if vst3_bundle is not None:
        print(f"VST3       : {dist_dir / 'VST3' / 'VGMToybox.vst3'}")
    if standalone_app is not None:
        print(f"standalone : {dist_dir / 'Standalone' / 'VGMToybox.exe'}")
    if aax_bundle is not None:
        print(f"AAX        : {dist_dir / 'AAX' / 'VGMToybox.aaxplugin'}")
    print(f"dist folder: {dist_dir}")
    if args.no_deploy:
        print("artefacts  : not copied to dist (--no-deploy; build/plugin/VGMToybox_artefacts has the fresh build)")
    print()

    if exe_path is not None:
        check_version_resource(root, build_dir, exe_path)
        print_dll_dependencies(exe_path)

    if args.test:
        step("Running the console tests")
        ctest = shutil.which("ctest.exe") or shutil.which("ctest")
        if not ctest:
            raise ToolError("ctest was not found - it ships with CMake, which the build already needs")

        ctest_args = ["--test-dir", cmake_path(build_dir), "--output-on-failure"]
        version_run = subprocess.run([ctest, "--version"], stdout=subprocess.PIPE, stderr=subprocess.STDOUT, text=True, errors="replace")
        first_line = version_run.stdout.splitlines()[0] if version_run.stdout.splitlines() else ""
        version_match = re.match(r"\d+\.\d+", re.sub(r"^[^0-9]*", "", first_line))
        if version_match:
            # --output-junit arrived in CMake 3.21; older ctests still run, just without the report.
            parts = tuple(int(part) for part in version_match.group(0).split("."))
            if parts >= (3, 21):
                ctest_args += ["--output-junit", cmake_path(build_dir / "test-results.xml")]

        run_native(ctest, ctest_args)
        print("  all registered tests passed")


def parse_args(argv: list[str] | None) -> argparse.Namespace:
    parser = argparse.ArgumentParser(
        prog="toybox-build",
        description="Build VGM Toybox with MSVC + Ninja, statically linked, and publish it to dist/.",
    )
    parser.add_argument("--arch", choices=["x64", "x86", "arm64"], default="x64", help="target architecture (default: x64)")
    parser.add_argument(
        "--config",
        choices=["Release", "Debug", "RelWithDebInfo", "MinSizeRel"],
        default="Release",
        help="CMake build configuration (default: Release)",
    )
    parser.add_argument("--clean", action="store_true", help="delete build/, dist/ and compile_commands.json first")
    parser.add_argument("--proxy", default="", metavar="URL", help="proxy URL for dependency downloads (default: Windows system proxy)")
    parser.add_argument("--no-proxy", action="store_true", help="do not use any proxy for dependency downloads")
    parser.add_argument("--no-plugin", action="store_true", help="configure with TOYBOX_BUILD_PLUGIN=OFF (skip the JUCE plugin)")
    parser.add_argument(
        "--target",
        action="append",
        default=[],
        metavar="NAME",
        help="extra CMake target(s) to build after the default ones (repeat or comma-separate; tests are EXCLUDE_FROM_ALL)",
    )
    parser.add_argument("--test", action="store_true", help="build console_tests and run CTest; fails when a test fails")
    parser.add_argument(
        "--test-song",
        default="",
        metavar="FILE",
        help="song for the mixer test and window scripts (default: plugin/Tests/assets/minimal.vgm)",
    )
    parser.add_argument("--clang", action="store_true", help="re-check the plugin sources with clang-cl /Zs after building")
    parser.add_argument("--no-deploy", action="store_true", help="build only; do not copy the artefacts into dist/")
    return parser.parse_args(argv)


def main(argv: list[str] | None = None) -> int:
    args = parse_args(argv)
    try:
        build(args)
    except ToolError as error:
        print(f"\nerror: {error}", file=sys.stderr)
        return 1
    return 0


if __name__ == "__main__":
    raise SystemExit(main())

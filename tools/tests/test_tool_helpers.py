"""Pure helpers of the build and baseline tools."""

from __future__ import annotations

import argparse
import os

import pytest

from toybox_tools import build, capture_rip_baseline
from toybox_tools.paths import repo_root


def test_repo_root_contains_cmake_and_assets() -> None:
    root = repo_root()
    assert (root / "CMakeLists.txt").is_file()
    assert (root / "plugin" / "Tests" / "assets").is_dir()


@pytest.mark.parametrize(
    ("text", "expected"),
    [
        ("127.0.0.1:7897", ("127.0.0.1", 7897)),
        ("http://127.0.0.1:8081", ("127.0.0.1", 8081)),
        ("https://proxy.example:443", ("proxy.example", 443)),
        ("not a proxy", None),
        ("", None),
    ],
)
def test_parse_proxy_endpoint(text: str, expected: tuple[str, int] | None) -> None:
    assert build.parse_proxy_endpoint(text) == expected


def test_sdk_bin_directory_is_added_to_path_even_when_include_exists(
    tmp_path, monkeypatch
) -> None:
    """rc.exe lives in the SDK bin directory; vcvars can miss it when reg.exe is blocked.

    CMake's fresh compiler detection needs rc.exe on PATH even when INCLUDE already has the SDK
    headers, so the bin directory is added before the early return.
    """
    kits = tmp_path / "Kits"
    version = "10.0.99999.0"
    include_dir = tmp_path / "inc"
    include_dir.mkdir()
    (include_dir / "crtdbg.h").write_text("", encoding="utf-8")
    (kits / "Include" / version / "ucrt").mkdir(parents=True)
    (kits / "Include" / version / "ucrt" / "crtdbg.h").write_text("", encoding="utf-8")
    bin_dir = kits / "bin" / version / "x64"
    bin_dir.mkdir(parents=True)

    monkeypatch.setattr(build, "_windows_kits_root", lambda: str(kits))
    monkeypatch.setenv("INCLUDE", str(include_dir))
    monkeypatch.setenv("PATH", str(tmp_path / "other"))

    build._augment_windows_sdk_environment("x64")

    assert str(bin_dir) in os.environ["PATH"].split(os.pathsep)


def test_backend_isolation_check_passes_on_the_repository() -> None:
    build.check_backend_isolation(repo_root())


def test_build_arguments_cover_the_old_script_switches() -> None:
    args = build.parse_args(
        ["--arch", "arm64", "--config", "Debug", "--clean", "--no-proxy", "--no-plugin",
         "--target", "vgm_chip_test,vgm_app_test", "--test", "--clang", "--no-deploy"]
    )
    assert args.arch == "arm64"
    assert args.config == "Debug"
    assert args.clean and args.no_proxy and args.no_plugin and args.test and args.clang and args.no_deploy
    assert args.target == ["vgm_chip_test,vgm_app_test"]


def test_mixer_executable_is_found_after_a_build(tmp_path) -> None:
    plugin_dir = tmp_path / "build" / "plugin"
    plugin_dir.mkdir(parents=True)
    exe = plugin_dir / "vgm_mixer_test.exe"
    exe.write_bytes(b"")
    assert capture_rip_baseline.find_mixer_test(tmp_path) == exe


def test_mixer_executable_accepts_the_extensionless_name(tmp_path) -> None:
    plugin_dir = tmp_path / "build" / "plugin"
    plugin_dir.mkdir(parents=True)
    exe = plugin_dir / "vgm_mixer_test"
    exe.write_bytes(b"")
    assert capture_rip_baseline.find_mixer_test(tmp_path) == exe


def test_mixer_executable_missing_explains_itself(tmp_path) -> None:
    with pytest.raises(RuntimeError, match="build vgm_mixer_test first"):
        capture_rip_baseline.find_mixer_test(tmp_path)


def test_notes_pattern_sums_every_reported_track() -> None:
    output = "  FM 1: 3 note(s)\n  SSG 1: 5 note(s)\nResult: all checks passed\n"
    notes = sum(int(found) for found in capture_rip_baseline.NOTES_PATTERN.findall(output))
    assert notes == 8
    assert "all checks passed" in output

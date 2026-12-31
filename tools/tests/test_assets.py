"""The committed test assets must be exactly what their generators produce.

This is the guard the PowerShell scripts never had: if someone edits a generator (or a shared
helper) without regenerating the binary - or edits a binary by hand - the test fails with the
file that drifted and the command that fixes it.
"""

from __future__ import annotations

import pytest

from toybox_tools.assets import ALIASES, GENERATORS, generate, main, resolve
from toybox_tools.make_qsound_adpcm_probe import build_probe
from toybox_tools.paths import repo_root

ASSET_DIR = repo_root() / "plugin" / "Tests" / "assets"
GENERATED_SUFFIXES = {".vgm", ".nsf", ".dro", ".s98", ".gym"}


@pytest.mark.parametrize("key", sorted(GENERATORS))
def test_generator_reproduces_committed_asset(key: str) -> None:
    outputs = generate(key)
    assert outputs, f"generator '{key}' produced no files"

    for filename, data in outputs.items():
        committed = ASSET_DIR / filename
        assert committed.is_file(), f"{filename} is not committed in plugin/Tests/assets"
        assert data == committed.read_bytes(), (
            f"{filename} differs from the committed asset; run `uv run --project tools toybox-assets {key}`"
        )


def test_registry_matches_committed_assets() -> None:
    produced: dict[str, str] = {}
    for key in GENERATORS:
        for filename in generate(key):
            assert filename not in produced, f"{filename} is produced by both {produced[filename]} and {key}"
            produced[filename] = key

    committed = {
        path.name
        for path in ASSET_DIR.iterdir()
        if path.is_file() and path.suffix in GENERATED_SUFFIXES
    }
    assert set(produced) == committed


def test_resolve_accepts_keys_aliases_and_module_names() -> None:
    assert resolve("psg") == ("psg", "make_psg_song")
    assert resolve("make_psg_song") == ("psg", "make_psg_song")
    assert resolve("minimal") == ("song", "make_song")
    assert "minimal" in ALIASES
    with pytest.raises(KeyError):
        resolve("does-not-exist")


def test_cli_writes_selected_assets_to_an_output_directory(tmp_path, capsys) -> None:
    exit_code = main(["dro", "--out", str(tmp_path)])
    assert exit_code == 0

    assert sorted(path.name for path in tmp_path.iterdir()) == ["dro_dual_opl2.dro", "dro_opl3.dro"]
    assert (tmp_path / "dro_opl3.dro").read_bytes() == (ASSET_DIR / "dro_opl3.dro").read_bytes()
    assert "dro_opl3.dro" in capsys.readouterr().out


def test_cli_reports_unknown_generator(tmp_path, capsys) -> None:
    exit_code = main(["no-such-asset", "--out", str(tmp_path)])
    assert exit_code == 2
    assert "unknown asset generator" in capsys.readouterr().err


def test_list_prints_every_registered_key(capsys) -> None:
    assert main(["--list"]) == 0
    output = capsys.readouterr().out
    for key in GENERATORS:
        assert key in output.split()


def test_qsound_adpcm_probe_is_a_454_byte_vgm() -> None:
    image = build_probe()
    assert len(image) == 454
    assert image[:4] == b"Vgm "
    assert image[0x04:0x08] == (454 - 4).to_bytes(4, "little")
    assert image[0x9C:0xA0] == (40_000_000).to_bytes(4, "little")
    assert image[0xA0:0xA3] == bytes((0x67, 0x66, 0x8F))

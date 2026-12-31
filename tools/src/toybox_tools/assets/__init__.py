"""Generated test-asset registry and the ``toybox-assets`` command line.

The generators live in this package as ``make_*.py`` modules; each exposes ``generate()`` and
returns ``{file name: bytes}``. ``GENERATORS`` maps the short asset key (used on the command
line, e.g. ``uv run --project tools toybox-assets psg dro``) to its module. Modules are
imported lazily so naming one asset does not import the other twenty-nine.
"""

from __future__ import annotations

import argparse
import importlib
import sys
from pathlib import Path

from ..paths import repo_root

GENERATORS: dict[str, str] = {
    "apu_percussion": "make_apu_percussion",
    "ay8910": "make_ay8910_song",
    "c140": "make_c140_song",
    "c352": "make_c352_song",
    "dac": "make_dac_song",
    "dro": "make_dro_song",
    "es5503": "make_es5503_song",
    "fds": "make_fds_song",
    "fm_alg0": "make_fm_alg0_song",
    "fme7": "make_fme7_song",
    "ga20": "make_ga20_song",
    "gym": "make_gym_song",
    "k053260": "make_k053260_song",
    "k054539": "make_k054539_song",
    "loop": "make_loop_song",
    "mmc5": "make_mmc5_song",
    "n163": "make_n163_song",
    "opl4": "make_opl4_song",
    "opx": "make_opx_song",
    "psg": "make_psg_song",
    "qsound": "make_qsound_song",
    "s98": "make_s98_song",
    "segapcm": "make_segapcm_song",
    "song": "make_song",
    "vrc6": "make_vrc6_song",
    "vrc7": "make_vrc7_song",
    "wswan": "make_wswan_song",
    "x1": "make_x1_song",
    "ym2608": "make_ym2608_song",
    "ym2610": "make_ym2610_song",
    "ymz280b": "make_ymz280b_song",
}

ALIASES: dict[str, str] = {
    "minimal": "song",
}


def resolve(name: str) -> tuple[str, str]:
    """Return ``(key, module)`` for an asset key, alias, or generator module name."""
    key = ALIASES.get(name, name)
    if key in GENERATORS:
        return key, GENERATORS[key]

    for candidate_key, module in GENERATORS.items():
        if module == name:
            return candidate_key, module

    raise KeyError(name)


def generate(name: str) -> dict[str, bytes]:
    """Run one generator by key, alias, or module name and return its files."""
    _, module_name = resolve(name)
    module = importlib.import_module(f".{module_name}", __name__)
    return module.generate()


def main(argv: list[str] | None = None) -> int:
    parser = argparse.ArgumentParser(
        prog="toybox-assets",
        description="Regenerate the generated test assets under plugin/Tests/assets.",
    )
    parser.add_argument(
        "names",
        nargs="*",
        help="asset keys or generator module names (default: all; see --list)",
    )
    parser.add_argument(
        "--out",
        type=Path,
        default=None,
        help="output directory (default: <repo>/plugin/Tests/assets)",
    )
    parser.add_argument("--list", action="store_true", help="list the asset keys and exit")
    args = parser.parse_args(argv)

    if args.list:
        for key, module in GENERATORS.items():
            print(f"{key:16} {module}")
        return 0

    out_dir: Path = args.out if args.out is not None else repo_root() / "plugin" / "Tests" / "assets"

    selected: list[str] = []
    seen: set[str] = set()
    for name in args.names or list(GENERATORS):
        try:
            key, _ = resolve(name)
        except KeyError:
            print(f"unknown asset generator '{name}' - use --list to see the names", file=sys.stderr)
            return 2
        if key not in seen:
            seen.add(key)
            selected.append(key)

    out_dir.mkdir(parents=True, exist_ok=True)
    for key in selected:
        for filename, data in generate(key).items():
            path = out_dir / filename
            path.write_bytes(data)
            print(f"wrote {path} ({len(data)} bytes)")

    return 0

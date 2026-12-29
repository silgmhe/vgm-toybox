"""Records what every rip in a set of directories says about itself.

Runs vgm_mixer_test over each *.vgz and writes one line per file:

    <dir>/<nn>: notes=<sum> PASS|FAIL

The whole corpus takes about three minutes, which is too long for one command in the tooling, so
pass --only to run a subset in chunks. --append keeps the previous chunks.

The note count is the number that matters for the MIDI side: it is what the decoders produced.
PASS/FAIL covers the engine-level checks too, which is how a mixer regression would show up.

Examples (from the repository root, after building vgm_mixer_test):

    uv run --project tools toybox-rip-baseline --clear
    uv run --project tools toybox-rip-baseline --only C219,MSM5232,K007232 --append
    uv run --project tools toybox-rip-baseline --only K005289 --append
"""

from __future__ import annotations

import argparse
import re
import subprocess
import sys
from pathlib import Path

from .paths import repo_root

NOTES_PATTERN = re.compile(r"(\d+) note\(s\)")


def find_mixer_test(repo: Path) -> Path:
    """The built mixer gate, with or without the Windows .exe suffix."""
    candidates = [repo / "build" / "plugin" / "vgm_mixer_test.exe", repo / "build" / "plugin" / "vgm_mixer_test"]
    for candidate in candidates:
        if candidate.is_file():
            return candidate

    raise RuntimeError(f"missing {candidates[0]} - build vgm_mixer_test first")


def run_case(exe: Path, song: Path, seconds: int, sample_rate: int) -> tuple[int, str]:
    """Run one song and return (sum of note counts, 'PASS' or 'FAIL')."""
    result = subprocess.run(
        [str(exe), str(song), str(seconds), str(sample_rate)],
        stdout=subprocess.PIPE,
        stderr=subprocess.STDOUT,
        text=True,
        encoding="utf-8",
        errors="replace",
    )
    output = result.stdout
    notes = sum(int(found) for found in NOTES_PATTERN.findall(output))
    verdict = "PASS" if "all checks passed" in output else "FAIL"
    return notes, verdict


def main(argv: list[str] | None = None) -> int:
    parser = argparse.ArgumentParser(
        prog="toybox-rip-baseline",
        description="Record vgm_mixer_test note counts and PASS/FAIL per rip directory.",
    )
    parser.add_argument("--root", default="test_file", help="directory under the repository root (default: test_file)")
    parser.add_argument(
        "--out",
        default="build/baseline_rips.txt",
        help="output file relative to the repository root (default: build/baseline_rips.txt)",
    )
    parser.add_argument("--only", default="", help="comma-separated directory names to run instead of all of them")
    parser.add_argument("--seconds", type=int, default=6, help="seconds passed to vgm_mixer_test (default: 6)")
    parser.add_argument("--sample-rate", type=int, default=44100, help="sample rate passed to vgm_mixer_test (default: 44100)")
    parser.add_argument("--append", action="store_true", help="keep existing lines in the output file")
    parser.add_argument("--clear", action="store_true", help="delete the output file before recording")
    args = parser.parse_args(argv)

    try:
        repo = repo_root()
        exe = find_mixer_test(repo)
    except RuntimeError as error:
        print(f"error: {error}", file=sys.stderr)
        return 1

    root_path = Path(args.root)
    root_dir = root_path if root_path.is_absolute() else repo / root_path
    if args.only:
        dirs = [name.strip() for name in args.only.split(",") if name.strip()]
    else:
        dirs = sorted(entry.name for entry in root_dir.iterdir() if entry.is_dir()) if root_dir.is_dir() else []

    lines: list[str] = []
    for directory in dirs:
        path = root_dir / directory
        if not path.is_dir():
            print(f"warning: no such directory: {path}", file=sys.stderr)
            continue

        for song in sorted(path.glob("*.vgz"), key=lambda item: item.name):
            notes, verdict = run_case(exe, song, args.seconds, args.sample_rate)
            lines.append(f"{directory}/{song.name[:2]}: notes={notes} {verdict}")

    out_path = Path(args.out)
    target = out_path if out_path.is_absolute() else repo / out_path
    if args.clear and target.exists():
        target.unlink()

    result: list[str] = []
    if args.append and target.is_file():
        for existing in target.read_text(encoding="utf-8", errors="replace").splitlines():
            if existing.strip():
                result.append(existing)
    result.extend(lines)

    target.parent.mkdir(parents=True, exist_ok=True)
    target.write_text("\n".join(result) + ("\n" if result else ""), encoding="utf-8", newline="\n")
    print(f"{len(lines)} file(s) recorded in {args.out}")
    return 0

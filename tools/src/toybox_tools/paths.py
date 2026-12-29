"""Find the repository root from the editable package or the current directory."""

from __future__ import annotations

from pathlib import Path


def repo_root() -> Path:
    """The directory holding CMakeLists.txt and plugin/Tests/assets."""
    starts = [Path(__file__).resolve().parent, Path.cwd().resolve()]
    for start in starts:
        for parent in (start, *start.parents):
            if (parent / "CMakeLists.txt").is_file() and (parent / "plugin" / "Tests" / "assets").is_dir():
                return parent

    raise RuntimeError(
        "cannot find the VGM Toybox repository root "
        "(expected CMakeLists.txt and plugin/Tests/assets above the working directory)"
    )

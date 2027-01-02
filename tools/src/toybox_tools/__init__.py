"""Python workbench for VGM Toybox developer tools.

Run anything from the repository root with ``uv run --project tools ...``:

- ``toybox-assets``            regenerate the generated test assets
- ``toybox-build``             build the plugin/app and publish to ``dist/`` (Windows MSVC)
- ``toybox-proxy``             read the local proxy (WinINet via winreg, no reg.exe)
- ``toybox-rip-baseline``      record note counts and pass/fail for rip directories
- ``toybox-qsound-probe``      write the synthetic QSound ADPCM probe song

The read-only forensic scripts (``tools/rf5c_forensic.py`` and ``tools/segapcm_forensic.py``)
stay standalone on purpose: they are independent implementations that must not share parser
code with the product.
"""

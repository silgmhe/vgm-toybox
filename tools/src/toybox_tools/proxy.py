"""Read the local HTTP proxy without invoking reg.exe or PowerShell.

The agent environment blocks ``reg.exe``, so shelling out to ``reg query`` fails even though the
setting itself is readable. Python's ``winreg`` module reads the same WinINet values in-process:

    HKCU\\Software\\Microsoft\\Windows\\CurrentVersion\\Internet Settings
      ProxyEnable (DWORD), ProxyServer (string)

``toybox-build`` imports the helpers from here, and the CLI exists so a shell (or an agent) can
ask the same question without keeping a second parser. The WinINet setting (the machine's local
proxy) wins; environment variables are the fallback when no system proxy is enabled, and ``--json``
reports both:

    uv run --project tools toybox-proxy
    uv run --project tools toybox-proxy --url
    uv run --project tools toybox-proxy --json
"""

from __future__ import annotations

import argparse
import json
import os
import socket
from dataclasses import asdict, dataclass
from typing import Mapping
from urllib.parse import urlsplit

# Environment overrides come first, in the usual HTTP tool order; the full set of spellings is
# here because Windows and Unix tools disagree about case.
ENV_NAMES = ("HTTPS_PROXY", "https_proxy", "HTTP_PROXY", "http_proxy", "ALL_PROXY", "all_proxy")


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


def proxy_from_registry_server(enabled: object, server: object) -> str:
    """Turn the two WinINet values into a proxy URL, or '' when disabled or unusable.

    Kept separate from ``winreg`` so the ``"http=host:port;https=host:port"`` parsing can be
    tested without a Windows registry.
    """
    if not enabled:
        return ""
    if not isinstance(server, str) or not server:
        return ""

    if "=" in server:
        # Per-protocol form: "http=host:port;https=host:port".
        parts: dict[str, str] = {}
        for entry in server.split(";"):
            if "=" in entry:
                name, value = entry.split("=", 1)
                parts[name.strip().lower()] = value.strip()
        server = parts.get("https") or parts.get("http") or ""
    if server and "://" not in server:
        server = f"http://{server}"
    return server


def proxy_from_windows_registry() -> str:
    """Read the WinINet manual proxy setting (HTTP/HTTPS server preferred)."""
    if os.name != "nt":
        return ""
    try:
        import winreg

        with winreg.OpenKey(
            winreg.HKEY_CURRENT_USER,
            r"Software\Microsoft\Windows\CurrentVersion\Internet Settings",
        ) as key:
            enabled, _ = winreg.QueryValueEx(key, "ProxyEnable")
            server, _ = winreg.QueryValueEx(key, "ProxyServer")
    except OSError:
        return ""
    return proxy_from_registry_server(enabled, server)


def proxy_from_environment(environ: Mapping[str, str] | None = None) -> str:
    """The first non-empty proxy environment variable, or ''."""
    values = os.environ if environ is None else environ
    for name in ENV_NAMES:
        value = values.get(name, "").strip()
        if value:
            return value
    return ""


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


@dataclass(frozen=True)
class ProxyInfo:
    """What the resolver found and, when checked, whether the proxy accepts connections."""

    url: str
    source: str  # "environment", "windows-registry" or ""
    environment: str
    registry: str
    listening: bool | None  # None when nothing was found or --no-check was passed


def detect_proxy(
    check_listening: bool = True,
    environ: Mapping[str, str] | None = None,
) -> ProxyInfo:
    """Resolve the local proxy: the WinINet setting first, then environment overrides."""
    registry = proxy_from_windows_registry()
    environment = proxy_from_environment(environ)
    url = registry or environment
    source = "windows-registry" if registry else ("environment" if environment else "")
    listening = proxy_listening(url) if check_listening and url else None
    return ProxyInfo(url=url, source=source, environment=environment, registry=registry, listening=listening)


def main(argv: list[str] | None = None) -> int:
    parser = argparse.ArgumentParser(
        prog="toybox-proxy",
        description="Read the local proxy from the Windows registry (winreg, not reg.exe) and the "
        "environment, then check whether it is listening.",
    )
    output = parser.add_mutually_exclusive_group()
    output.add_argument("--url", action="store_true", help="print only the resolved proxy URL (nothing when none)")
    output.add_argument("--json", action="store_true", help="print a JSON object with both sources and the listening check")
    parser.add_argument("--no-check", action="store_true", help="skip the TCP listening check")
    args = parser.parse_args(argv)

    info = detect_proxy(check_listening=not args.no_check and not args.url)

    if args.url:
        if info.url:
            print(info.url)
        return 0

    if args.json:
        print(json.dumps(asdict(info), indent=2))
        return 0

    if not info.url:
        print("proxy: (none)")
        return 0

    print(f"proxy: {info.url}")
    print(f"source: {info.source}")
    if info.listening is None:
        print("listening: not checked")
    else:
        print(f"listening: {'yes' if info.listening else 'no'}")
    return 0


if __name__ == "__main__":
    raise SystemExit(main())

"""Local proxy lookup (toybox-proxy): parsing, resolution order and CLI output."""

from __future__ import annotations

import json

import pytest

from toybox_tools import proxy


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
    assert proxy.parse_proxy_endpoint(text) == expected


@pytest.mark.parametrize(
    ("enabled", "server", "expected"),
    [
        (0, "127.0.0.1:7897", ""),
        (1, "", ""),
        (1, "127.0.0.1:7897", "http://127.0.0.1:7897"),
        (1, "http://127.0.0.1:7897", "http://127.0.0.1:7897"),
        (1, "http=127.0.0.1:7897;https=127.0.0.1:8081", "http://127.0.0.1:8081"),
        (1, "socks=127.0.0.1:1080", ""),
        (1, None, ""),
    ],
)
def test_registry_value_is_parsed_without_winreg(enabled: object, server: object, expected: str) -> None:
    assert proxy.proxy_from_registry_server(enabled, server) == expected


def test_environment_prefers_https_over_http() -> None:
    environ = {"HTTP_PROXY": "http://127.0.0.1:8081", "HTTPS_PROXY": "http://127.0.0.1:7897"}
    assert proxy.proxy_from_environment(environ) == "http://127.0.0.1:7897"
    assert proxy.proxy_from_environment({"https_proxy": " http://127.0.0.1:7897 "}) == "http://127.0.0.1:7897"
    assert proxy.proxy_from_environment({}) == ""


def test_detect_prefers_registry_then_environment(monkeypatch: pytest.MonkeyPatch) -> None:
    checked: list[str] = []
    monkeypatch.setattr(proxy, "proxy_from_windows_registry", lambda: "http://127.0.0.1:7897")
    monkeypatch.setattr(proxy, "proxy_listening", lambda url: checked.append(url) or True)

    both = proxy.detect_proxy(environ={"HTTPS_PROXY": "http://127.0.0.1:1733"})
    assert both.url == "http://127.0.0.1:7897"
    assert both.source == "windows-registry"
    assert both.environment == "http://127.0.0.1:1733"
    assert both.listening is True
    assert checked == ["http://127.0.0.1:7897"]

    monkeypatch.setattr(proxy, "proxy_from_windows_registry", lambda: "")
    from_env = proxy.detect_proxy(environ={"HTTPS_PROXY": "http://127.0.0.1:1733"})
    assert from_env.url == "http://127.0.0.1:1733"
    assert from_env.source == "environment"

    no_check = proxy.detect_proxy(check_listening=False, environ={})
    assert no_check.url == ""
    assert no_check.listening is None


def test_cli_url_json_and_human_output(capsys, monkeypatch: pytest.MonkeyPatch) -> None:
    monkeypatch.setattr(proxy, "proxy_from_windows_registry", lambda: "http://127.0.0.1:7897")
    monkeypatch.setattr(proxy, "proxy_from_environment", lambda environ=None: "")
    monkeypatch.setattr(proxy, "proxy_listening", lambda url: True)

    assert proxy.main(["--url"]) == 0
    assert capsys.readouterr().out == "http://127.0.0.1:7897\n"

    assert proxy.main(["--json"]) == 0
    data = json.loads(capsys.readouterr().out)
    assert data["url"] == "http://127.0.0.1:7897"
    assert data["source"] == "windows-registry"
    assert data["listening"] is True

    assert proxy.main([]) == 0
    assert capsys.readouterr().out.splitlines() == [
        "proxy: http://127.0.0.1:7897",
        "source: windows-registry",
        "listening: yes",
    ]


def test_cli_without_proxy_prints_nothing_for_url(capsys, monkeypatch: pytest.MonkeyPatch) -> None:
    monkeypatch.setattr(proxy, "proxy_from_windows_registry", lambda: "")
    monkeypatch.setattr(proxy, "proxy_from_environment", lambda environ=None: "")

    assert proxy.main(["--url"]) == 0
    assert capsys.readouterr().out == ""
    assert proxy.main([]) == 0
    assert capsys.readouterr().out == "proxy: (none)\n"

#!/usr/bin/env python3
"""Unit tests for platforms/linux/omarchy/finput-omarchy-theme."""

from __future__ import annotations

import json
import os
import re
import subprocess
import sys
import tempfile
from pathlib import Path

ROOT = Path(__file__).resolve().parent.parent
SCRIPT = ROOT / "platforms" / "linux" / "omarchy" / "finput-omarchy-theme"
HEX_RE = re.compile(r"^#[0-9A-F]{6}$")
PALETTE_KEYS = {
    "canvas",
    "ink",
    "card",
    "soft",
    "accent",
    "onAccent",
    "line",
    "tint",
    "stage",
    "gridDot",
    "rail",
    "railOn",
    "railSoft",
    "railActive",
    "railMark",
    "candidateEdge",
    "mark",
}


def rel_luminance(hx: str) -> float:
    def ch(v: int) -> float:
        s = v / 255.0
        return s / 12.92 if s <= 0.03928 else ((s + 0.055) / 1.055) ** 2.4

    r = int(hx[1:3], 16)
    g = int(hx[3:5], 16)
    b = int(hx[5:7], 16)
    return 0.2126 * ch(r) + 0.7152 * ch(g) + 0.0722 * ch(b)


def contrast(c1: str, c2: str) -> float:
    l1, l2 = rel_luminance(c1), rel_luminance(c2)
    hi, lo = (l1, l2) if l1 >= l2 else (l2, l1)
    return (hi + 0.05) / (lo + 0.05)


def run_sync(
    args: list[str], env: dict[str, str], via_bash: bool = True
) -> subprocess.CompletedProcess[str]:
    cmd = ["bash", str(SCRIPT), *args] if via_bash else [str(SCRIPT), *args]
    return subprocess.run(
        cmd,
        env=env,
        capture_output=True,
        text=True,
        check=False,
    )


def assert_valid_manifest(path: Path, expected_radius: int) -> dict:
    assert path.is_file() and not path.is_symlink(), f"Expected regular file: {path}"
    data = json.loads(path.read_text(encoding="utf-8"))
    assert data["apiVersion"] == 1
    assert data["id"] == "omarchy"
    assert data["kind"] == "theme"
    assert data["platforms"] == ["omarchy"]
    assert data["chrome"]["cornerRadius"] == expected_radius
    for side in ("dark", "light"):
        pal = data["palettes"][side]
        assert set(pal.keys()) == PALETTE_KEYS, f"Missing/extra keys: {set(pal.keys()) ^ PALETTE_KEYS}"
        for k, v in pal.items():
            assert HEX_RE.match(v), f"Invalid hex for {k}: {v}"
        assert contrast(pal["accent"], pal["onAccent"]) >= 4.5, (
            f"Low accent contrast: {pal['accent']} vs {pal['onAccent']}"
        )
        assert contrast(pal["soft"], pal["card"]) >= 4.2, (
            f"Low soft contrast: {pal['soft']} vs {pal['card']}"
        )
        assert contrast(pal["railSoft"], pal["rail"]) >= 3.8, (
            f"Low railSoft contrast: {pal['railSoft']} vs {pal['rail']}"
        )
    assert data["palettes"]["dark"] == data["palettes"]["light"]
    for side in ("dark", "light"):
        sw = data["swatch"][side]
        assert len(sw) == 2 and all(HEX_RE.match(c) for c in sw)
    return data


def test_dark_and_light_and_fallback_parser() -> None:
    with tempfile.TemporaryDirectory(prefix="finput-omarchy-test-") as td:
        tmp = Path(td)
        cfg_file = tmp / "finput" / "finput_settings.json"
        cfg_file.parent.mkdir(parents=True)
        cfg_file.write_text(
            json.dumps({"ColorScheme": "Ink", "ColorSeed": 3, "PageSize": 5}) + "\n",
            encoding="utf-8",
        )
        env = {**os.environ, "FINPUT_CONFIG": str(cfg_file), "XDG_STATE_HOME": str(tmp / "state")}

        # 1. Dark theme with bare hex, single quotes, and trailing comments
        dark_toml = tmp / "gruvbox.toml"
        dark_toml.write_text(
            """
mode = "dark"
accent = #7daea3  # sage accent
selection = '#504945'
muted = "#665c54" # comment
background = "#282828"
dark_background = "#1e1e1e"
darker_background = "#161616"
lighter_background = "#3c3836"
foreground = "#d4be98"
bright_foreground = "#d4be98"
light_foreground = "#bdae93"
""".strip()
            + "\n",
            encoding="utf-8",
        )
        out_path = cfg_file.parent / "themes" / "omarchy" / "theme.json"
        res = run_sync(
            ["gruvbox", "--colors", str(dark_toml), "--rounding", "8", "--no-omarchy-cli"],
            env,
        )
        assert res.returncode == 0, res.stderr
        data = assert_valid_manifest(out_path, expected_radius=8)
        assert data["palettes"]["dark"]["card"] == "#282828"
        assert data["palettes"]["dark"]["accent"] == "#7DAEA3"
        assert "Gruvbox" in data["description"]["en"]
        assert "Gruvbox" in data["description"]["zh"]
        # Default run must NOT overwrite finput_settings.json
        assert json.loads(cfg_file.read_text(encoding="utf-8"))["ColorScheme"] == "Ink"

        # 2. Light theme with high-contrast check and rounding=0 + --activate
        light_toml = tmp / "catppuccin-latte.toml"
        light_toml.write_text(
            """
mode = "light"
accent = "#1e66f5"
selection = "#ccd0da"
muted = "#acb0be"
background = "#eff1f5"
dark_background = "#e3e4e8"
darker_background = "#d7d8dc"
lighter_background = "#dce0e8"
foreground = "#4c4f69"
light_foreground = "#5c5f77"
bright_foreground = "#4c4f69"
""".strip()
            + "\n",
            encoding="utf-8",
        )
        res = run_sync(
            [
                "catppuccin-latte",
                "--colors",
                str(light_toml),
                "--rounding",
                "0",
                "--no-omarchy-cli",
                "--activate",
            ],
            env,
        )
        assert res.returncode == 0, res.stderr
        data = assert_valid_manifest(out_path, expected_radius=0)
        assert data["palettes"]["light"]["card"] == "#EFF1F5"
        assert data["palettes"]["light"]["accent"] == "#1E66F5"
        assert "Catppuccin Latte" in data["description"]["en"]
        updated_cfg = json.loads(cfg_file.read_text(encoding="utf-8"))
        assert updated_cfg["ColorScheme"] == "omarchy"
        assert updated_cfg["ColorSeed"] == 0
        assert updated_cfg["PageSize"] == 5

        # 3. Minimal colors.toml + bright yellow accent + rounding clamping
        minimal_toml = tmp / "minimal.toml"
        minimal_toml.write_text(
            'background = "#101218"\nforeground = "#E6EAF2"\naccent = "#FFD60A"\n',
            encoding="utf-8",
        )
        res = run_sync(
            ["--colors", str(minimal_toml), "--rounding", "99", "--no-omarchy-cli"],
            env,
            via_bash=False,
        )
        assert res.returncode == 0, res.stderr
        data = assert_valid_manifest(out_path, expected_radius=28)
        assert rel_luminance(data["palettes"]["dark"]["onAccent"]) < 0.2

        # 4. Missing colors.toml returns non-zero cleanly
        res = run_sync(["--colors", str(tmp / "missing.toml")], env)
        assert res.returncode != 0


def main() -> int:
    test_dark_and_light_and_fallback_parser()
    print("omarchy_theme tests passed")
    return 0


if __name__ == "__main__":
    raise SystemExit(main())

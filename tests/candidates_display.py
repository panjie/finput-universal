#!/usr/bin/env python3
"""finput-candidates must leave quietly when $DISPLAY names no X server.

Qt aborts the process while loading the xcb plugin, so every start would
leave a core dump behind. Run through tests/isolated.py.
"""

import os
import socket
import subprocess
import sys

binary = sys.argv[1]


def listening(number):
    """Whether an X server listens on this display number."""
    for name in (f"\0/tmp/.X11-unix/X{number}", f"/tmp/.X11-unix/X{number}"):
        try:
            with socket.socket(socket.AF_UNIX, socket.SOCK_STREAM) as probe:
                probe.connect(name)
            return True
        except OSError:
            pass
    return False


def run(label, extra, *args):
    env = dict(os.environ, **extra)
    env.pop("QT_QPA_PLATFORM", None)
    result = subprocess.run([binary, *args], env=env, capture_output=True,
                            text=True, timeout=10)
    assert result.returncode == 1, f"{label}: exit {result.returncode}\n{result.stderr}"
    assert not result.stdout and not result.stderr, f"{label}: {result.stderr}"


number = next(n for n in range(99, 200) if not listening(n))
dead = f":{number}"
gnome = dict(XDG_CURRENT_DESKTOP="GNOME", XDG_SESSION_TYPE="wayland")
run("GNOME Wayland with a dead XWayland",
    dict(gnome, WAYLAND_DISPLAY="wayland-test", DISPLAY=dead))
run("voice overlay", dict(gnome, WAYLAND_DISPLAY="wayland-test", DISPLAY=dead),
    "--voice-overlay")
run("xcb requested", dict(gnome, WAYLAND_DISPLAY="wayland-test", DISPLAY=dead,
                          QT_QPA_PLATFORM="xcb"))
run("neither Wayland nor X", dict(XDG_CURRENT_DESKTOP="Hyprland", DISPLAY=dead))
print("PASS")

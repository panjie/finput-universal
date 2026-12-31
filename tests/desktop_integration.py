#!/usr/bin/env python3
"""Repeatable live Wayland desktop integration test for Finput + Fcitx5.

Creates its own focused Qt 6 Wayland window(s) and verifies focus via Hyprland
before every injected keystroke. Exits immediately if focus moves elsewhere.
"""

import json
import os
import subprocess
import sys
import time
from PySide6.QtCore import QTimer
from PySide6.QtWidgets import QApplication, QLineEdit, QVBoxLayout, QWidget


def active_pid() -> int | None:
    out = subprocess.check_output(["hyprctl", "activewindow", "-j"], text=True)
    return json.loads(out).get("pid")


def fcitx(*args: str) -> str:
    return subprocess.check_output(["fcitx5-remote", *args], text=True).strip()


def group_methods() -> set[str]:
    group = fcitx("-q")
    info = subprocess.check_output([
        "busctl", "--user", "--json=short", "call", "org.fcitx.Fcitx5",
        "/controller", "org.fcitx.Fcitx.Controller1", "InputMethodGroupInfo", "s", group,
    ], text=True)
    return {name for name, _ in json.loads(info)["data"][1]}


def wait_im(expected: str, timeout: float = 1.0) -> str:
    deadline = time.monotonic() + timeout
    last = ""
    while time.monotonic() < deadline:
        last = fcitx("-n")
        if last == expected:
            return last
        QApplication.processEvents()
        time.sleep(0.03)
    return last


class TrackedEdit(QLineEdit):
    def __init__(self, name: str):
        super().__init__()
        self.name = name
        self.preedits: list[str] = []
        self.commits: list[str] = []

    def inputMethodEvent(self, ev):
        if ev.preeditString():
            self.preedits.append(ev.preeditString())
        if ev.commitString():
            self.commits.append(ev.commitString())
        super().inputMethodEvent(ev)


def main() -> int:
    app = QApplication(sys.argv)
    if app.platformName() != "wayland":
        print(f"SKIP/FAIL: expected wayland platform, got {app.platformName()}", file=sys.stderr)
        return 2

    win = QWidget()
    win.setWindowTitle("Finput • Desktop Integration Test")
    layout = QVBoxLayout(win)
    normal = TrackedEdit("normal")
    normal.setPlaceholderText("Normal text field")
    secret = TrackedEdit("password")
    secret.setPlaceholderText("Password field")
    secret.setEchoMode(QLineEdit.Password)
    layout.addWidget(normal)
    layout.addWidget(secret)
    win.resize(520, 140)
    win.show()
    normal.setFocus()

    def ensure_focus(widget: QLineEdit) -> None:
        QApplication.processEvents()
        if not widget.hasFocus() or active_pid() != os.getpid():
            raise RuntimeError(
                f"Focus lost before input (widget.hasFocus={widget.hasFocus()}, "
                f"active_pid={active_pid()}, self={os.getpid()})"
            )

    def send_keys(widget: QLineEdit, keys: list[str]) -> None:
        ensure_focus(widget)
        args: list[str] = []
        for k in keys:
            args.extend(["-k", k, "-s", "25"])
        subprocess.run(["wtype", *args], check=True)
        pump(0.18)

    def send_ctrl(widget: QLineEdit, key: str) -> None:
        ensure_focus(widget)
        subprocess.run(["wtype", "-M", "ctrl", "-k", key, "-m", "ctrl"], check=True)
        pump(0.22)

    def pump(seconds: float) -> None:
        end = time.monotonic() + seconds
        while time.monotonic() < end:
            QApplication.processEvents()
            time.sleep(0.015)

    def check(cond: bool, msg: str) -> None:
        if not cond:
            raise AssertionError(msg)

    code = 0

    def run_tests() -> None:
        nonlocal code
        try:
            # Wait up to 2s for Hyprland to focus the newly created window.
            deadline = time.monotonic() + 2.0
            while time.monotonic() < deadline:
                QApplication.processEvents()
                if normal.hasFocus() and active_pid() == os.getpid():
                    break
                time.sleep(0.05)
            ensure_focus(normal)

            methods = group_methods()
            check({"finput", "finput-en", "finput-ja"} <= methods, "missing Finput modes")
            start = "keyboard-us" if "keyboard-us" in methods else "finput-en"
            via = "pinyin" if "pinyin" in methods else "finput"
            fcitx("-s", start)
            check(wait_im(start) == start, f"switch to {start}")
            fcitx("-s", "finput")
            check(wait_im("finput") == "finput", f"switch {start} -> finput")
            send_keys(normal, list("nihao") + ["space"])
            check(normal.text() == "你好", f"expected '你好', got {normal.text()!r}")
            check(bool(normal.preedits), "expected Chinese preedit")
            print(f"PASS 1: {start} -> finput -> 你好", flush=True)

            ensure_focus(normal)
            fcitx("-s", via)
            check(wait_im(via) == via, f"switch to {via}")
            fcitx("-s", "finput-ja")
            check(wait_im("finput-ja") == "finput-ja", f"switch {via} -> finput-ja")
            normal.preedits.clear()
            send_keys(normal, list("nihongo") + ["space", "Return"])
            check(normal.text() == "你好日本語", f"expected '你好日本語', got {normal.text()!r}")
            check("にほんご" in normal.preedits, f"missing kana preedit: {normal.preedits}")
            check("日本語" in normal.preedits, f"missing kanji preview: {normal.preedits}")
            print(f"PASS 2: {via} -> finput-ja -> 日本語 (with kana + kanji preview)", flush=True)

            # 3. Switch to finput-en -> type ok (raw passthrough)
            fcitx("-s", "finput-en")
            check(wait_im("finput-en") == "finput-en", "switch -> finput-en")
            normal.preedits.clear()
            send_keys(normal, list("ok"))
            check(normal.text() == "你好日本語ok", f"expected '你好日本語ok', got {normal.text()!r}")
            check(not normal.preedits, f"unexpected preedit in English: {normal.preedits}")
            print("PASS 3: finput-ja -> finput-en -> ok", flush=True)

            # 4. Shortcuts: Ctrl+' returns to finput-ja, Ctrl+; toggles finput <-> finput-ja, Ctrl+' -> finput-en
            send_ctrl(normal, "apostrophe")
            check(wait_im("finput-ja") == "finput-ja", f"Ctrl+' return expected finput-ja, got {fcitx('-n')}")
            send_ctrl(normal, "semicolon")
            check(wait_im("finput") == "finput", f"Ctrl+; expected finput, got {fcitx('-n')}")
            send_ctrl(normal, "semicolon")
            check(wait_im("finput-ja") == "finput-ja", f"Ctrl+; expected finput-ja, got {fcitx('-n')}")
            send_ctrl(normal, "apostrophe")
            check(wait_im("finput-en") == "finput-en", f"Ctrl+' expected finput-en, got {fcitx('-n')}")
            print("PASS 4: Ctrl+; and Ctrl+' stay synced with Fcitx5 IM entries", flush=True)

            # 5. Composing guard: Ctrl+; while composing must not switch language or lose preedit
            fcitx("-s", "finput")
            check(wait_im("finput") == "finput", "switch -> finput for composing test")
            before = normal.text()
            send_keys(normal, list("ni"))
            send_ctrl(normal, "semicolon")
            check(fcitx("-n") == "finput", f"shortcut switched while composing: {fcitx('-n')}")
            send_keys(normal, ["Escape"])
            check(normal.text() == before, f"Escape altered committed text: {normal.text()!r}")
            print("PASS 5: Composing shortcut guard + Escape cancel", flush=True)

            # 6. Password field passthrough while finput is active
            secret.setFocus()
            pump(0.25)
            ensure_focus(secret)
            fcitx("-s", "finput")
            pump(0.15)
            send_keys(secret, list("nihao"))
            check(secret.text() == "nihao", f"password field got {secret.text()!r}")
            check(not secret.preedits, f"password field showed preedit: {secret.preedits}")
            print("PASS 6: Password field passthrough", flush=True)

            print("ALL DESKTOP INTEGRATION CHECKS PASSED", flush=True)
        except Exception as exc:
            print(f"FAIL: {exc}", file=sys.stderr, flush=True)
            code = 1
        finally:
            win.close()
            app.exit(code)

    QTimer.singleShot(350, run_tests)
    return app.exec()


if __name__ == "__main__":
    sys.exit(main())

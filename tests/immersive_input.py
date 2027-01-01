"""Exercise real draft recovery in the disposable Sway session only."""
import json
import os
from pathlib import Path
import subprocess as sp
import sys
import time

from desktop_integration import QApplication, TrackedEdit, active_pid, fcitx, wait_im
from desktop_session import active_window

home = Path.home()
config = Path(os.environ['FINPUT_CONFIG'])
if not (os.getenv('FINPUT_TEST_SWAY') and home.parent == Path('/tmp')
        and home.name.startswith('finput-test.') and config == home / 'settings.json'
        and Path(os.environ['SWAYSOCK']).parent == home):
    raise RuntimeError('Run via bash tests/headless.sh immersive_input')
draft = home / 'state/finput/immersive-draft.txt'
wrong = home / 'wrong-target'
app = QApplication([])
edit = TrackedEdit('target')
edit.show()
edit.setFocus()
me = os.getpid()


def pump(seconds):
    end = time.monotonic() + seconds
    while time.monotonic() < end:
        app.processEvents()
        time.sleep(.01)


def key(pid, name):
    if active_pid() != pid or (pid == me and not edit.hasFocus()):
        raise RuntimeError('Lost test focus')
    sp.run(['wtype', '-k', name], check=True)
    pump(.12)


def focus(pid):
    sp.run(['swaymsg', '-q', f'[pid={pid}] focus'], check=True)
    pump(.35)
    assert active_pid() == pid


def launch(text):
    focus(me)
    fcitx('-s', 'finput')
    assert wait_im('finput') == 'finput'
    pump(.4)
    assert edit.hasFocus() and active_pid() == me
    output = active_window()["output"]
    held = sp.Popen(['wtype', '-P', 'Caps_Lock', '-s', '720', '-p', 'Caps_Lock'])
    pump(1.4)
    assert held.wait(timeout=2) == 0
    pid = active_pid()
    for _ in range(60):
        if pid and pid != me:
            break
        pump(.1)
        pid = active_pid()
    assert pid and pid != me and Path(f'/proc/{pid}/exe').resolve() == Path(os.environ['FINPUT_SETTINGS'])
    assert active_window()["output"] == output, "editor switched output"
    assert active_window()["fullscreen"], "editor did not enter fullscreen"
    assert b'--immersive' in Path(f'/proc/{pid}/cmdline').read_bytes()
    fcitx('-s', 'finput-en')
    assert wait_im('finput-en') == 'finput-en'
    for char in text:
        key(pid, char)
    pump(.7)
    return pid


if 'decoy' in sys.argv:
    edit.textChanged.connect(lambda _: wrong.touch())
    sys.exit(app.exec())

original = config.read_bytes()
try:
    config.write_text(json.dumps(dict(ImmersiveEnabled=True, SwitchShortcut='CapsLock')))
    pump(.7)
    editor = launch('abc')
    assert draft.read_text() == 'abc'
    key(editor, 'Escape')
    pump(1)
    assert edit.text() == 'abc' and not draft.exists(), (active_pid(), me, edit.text(), draft.exists())
    editor = launch('xyz')
    assert draft.read_text() == 'xyz'
    decoy = sp.Popen([sys.executable, __file__, 'decoy'])
    try:
        pump(.8)
        focus(decoy.pid)
        focus(editor)
        key(editor, 'Escape')
        pump(.5)
        assert active_pid() == decoy.pid, (active_pid(), decoy.pid, me, editor)
        pump(5.5)
        assert active_pid() == editor and draft.read_text() == 'xyz'
        assert edit.text() == 'abc' and not wrong.exists()
        sp.run(['swaymsg', '-q', f'[pid={editor}] kill'], check=True)
        pump(.7)
        assert draft.exists()
    finally:
        decoy.terminate()
        decoy.wait(timeout=3)
    editor = launch('')
    key(editor, 'Escape')
    pump(1)
    assert edit.text() == 'abcxyz' and not draft.exists() and not wrong.exists()
    print('PASS immersive commit, wrong-focus timeout, draft recovery and single delivery')
finally:
    config.write_bytes(original)

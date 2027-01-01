"""Check actual editor contents via autosave in a disposable Code profile."""
import json
import os
from pathlib import Path
import shlex
import shutil
import subprocess as sp
import time

from desktop_session import active_window

home = Path.home()
if not (os.getenv('FINPUT_TEST_SWAY') and home.parent == Path('/tmp')
        and home.name.startswith('finput-test.') and Path(os.environ['SWAYSOCK']).parent == home):
    raise RuntimeError('Run via bash tests/headless.sh vscode_input')
args = shlex.split(os.getenv('FINPUT_CODE', 'code'))
if not shutil.which(args[0]):
    print('SKIP VS Code unavailable (set FINPUT_CODE to the editor command)')
    raise SystemExit(0)
profile = home / 'code-profile'
(profile / 'User').mkdir(parents=True)
(profile / 'User/settings.json').write_text(json.dumps({
    'files.autoSave': 'afterDelay', 'files.autoSaveDelay': 200,
    'workbench.startupEditor': 'none', 'telemetry.telemetryLevel': 'off',
    'update.mode': 'none', 'workbench.tips.enabled': False,
}))
target = home / 'finput-check.txt'
target.touch()
args.extend(['--user-data-dir', str(profile), '--extensions-dir', str(home / 'extensions'),
             '--disable-extensions', '--skip-welcome', '--skip-release-notes',
             '--disable-gpu', '--ozone-platform=wayland', '--enable-wayland-ime',
             '--wayland-text-input-version=3', '--password-store=basic', str(target)])
proc = sp.Popen(args, stdout=sp.DEVNULL)
try:
    for _ in range(300):
        win = active_window()
        if target.name in win.get('title', ''):
            break
        time.sleep(.15)
    else:
        raise RuntimeError(f'Editor failed to open test document: {win}')
    time.sleep(1)
    sp.run(['fcitx5-remote', '-s', 'finput'], check=True)
    time.sleep(.3)
    for k in [*'nihao', 'space']:
        current = active_window()
        if current.get('pid') != win['pid'] or target.name not in current.get('title', ''):
            raise RuntimeError('Test editor lost focus')
        sp.run(['wtype', '-k', k], check=True)
        time.sleep(.15)
    for _ in range(40):
        if target.read_text().strip() == '你好':
            break
        time.sleep(.1)
    else:
        raise AssertionError(f'Unexpected editor contents: {target.read_text()!r}')
    print('PASS Code autosave 你好')
finally:
    if proc.poll() is None:
        proc.terminate()
        try:
            proc.wait(timeout=5)
        except sp.TimeoutExpired:
            proc.kill()
            proc.wait()

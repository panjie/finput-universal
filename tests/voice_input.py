"""Voice shortcuts, private offline ASR and Qt commit with a fixed ALSA speech fixture."""
import os
import subprocess
import time
from desktop_integration import QApplication, TrackedEdit, active_pid, fcitx, wait_im

if os.environ.get('FINPUT_CASE') != 'voice_input' or not os.getenv('FINPUT_TEST_SWAY'):
    raise RuntimeError('Run bash tests/headless.sh voice_input')
app = QApplication([])
edit = TrackedEdit('voice')
edit.show()
edit.setFocus()


def pump(seconds):
    end = time.monotonic() + seconds
    while time.monotonic() < end:
        app.processEvents()
        time.sleep(.01)


def send(*keys):
    if active_pid() != os.getpid() or not edit.hasFocus():
        raise RuntimeError('Voice test lost focus')
    p = subprocess.Popen(['wtype', *keys])
    while p.poll() is None:
        pump(.02)
    assert p.returncode == 0


def expect(count):
    for _ in range(300):
        pump(.1)
        if len(edit.commits) >= count:
            break
    assert len(edit.commits) == count, edit.commits
    assert 'front' in edit.commits[-1].lower() and 'center' in edit.commits[-1].lower(), edit.commits


pump(.65)
fcitx('-s', 'finput')
assert wait_im('finput') == 'finput'
send('-P', 'Alt_R', '-s', '900', '-p', 'Alt_R')
expect(1)
toggle = ['-M', 'ctrl', '-M', 'alt', '-k', 'space', '-m', 'alt', '-m', 'ctrl']
pump(.3)
send(*toggle)
pump(.9)
send(*toggle)
expect(2)
print('PASS', subprocess.check_output([os.environ['FINPUT_VOICE'], '--check'], text=True).strip(),
      'Right Alt and Ctrl+Alt+Space', edit.commits)

"""Run only via gnome-client.sh in the private headless GNOME session."""
import os
from pathlib import Path
import re
import subprocess
import time

from gi.repository import Gio, GLib

home = Path.home()
if not (home.parent == Path('/tmp') and home.name.startswith('finput-gnome.')
        and os.environ['XDG_RUNTIME_DIR'] == str(home)
        and os.environ['WAYLAND_DISPLAY'] == 'wayland-test'):
    raise SystemExit('Run tests/gnome-client.sh')

bus = Gio.bus_get_sync(Gio.BusType.SESSION, None)
service = 'org.gnome.Mutter.RemoteDesktop'


def call(path, interface, method, args=None):
    return bus.call_sync(service, path, interface, method, args, None,
                         Gio.DBusCallFlags.NONE, 3000, None).unpack()


session, = call('/org/gnome/Mutter/RemoteDesktop', service, 'CreateSession')


def action(method, args=None):
    call(session, service + '.Session', method, args)


def key(sym):
    for pressed in (True, False):
        action('NotifyKeyboardKeysym', GLib.Variant('(ub)', (sym, pressed)))
        time.sleep(0.06)


def exercise(name, command):
    trace = home / name
    env = dict(os.environ, WAYLAND_DEBUG='client', GDK_BACKEND='wayland', QT_QPA_PLATFORM='wayland')
    with trace.open('w') as log:
        editor = subprocess.Popen(command, env=env, stdout=subprocess.PIPE, stderr=log, text=True)
        try:
            for _ in range(100):
                if re.search(r'wl_keyboard#\d+\.enter', trace.read_text()):
                    break
                time.sleep(0.05)
            else:
                raise RuntimeError(f'{name} did not receive keyboard focus')
            time.sleep(0.8)  # The toolkit initializes its input context asynchronously.
            subprocess.run(['fcitx5-remote', '-s', 'finput'], check=True)
            time.sleep(0.4)
            if subprocess.check_output(["fcitx5-remote", "-n"], text=True).strip() != "finput":
                raise RuntimeError("Finput did not activate")
            for letter in 'nihao':
                key(ord(letter))
            time.sleep(0.5)
            events = trace.read_text()
            anchors = re.findall(r'set_anchor_rect\((-?\d+, -?\d+),', events)
            if '.get_popup(' not in events or len(set(anchors)) < 2:
                raise RuntimeError(f'{name} popup did not follow caret: {anchors}')
            if name == 'Qt6' and len({point.split(', ')[1] for point in anchors}) < 2:
                raise RuntimeError(f'popup did not follow the moved field: {anchors}')
            key(32)
            time.sleep(0.3)
            key(0xff0d)
            committed, _ = editor.communicate(timeout=4)
            if committed.strip() != '你好':
                raise RuntimeError(f'{name} committed {committed!r}')
            print(f'PASS {name} 你好, anchors {anchors[0]} -> {anchors[-1]}')
        finally:
            if editor.poll() is None:
                editor.kill()
                editor.wait()


action('Start')
try:
    key(0xff1b)  # Leave the startup overview.
    time.sleep(1)
    exercise('GTK4', ['zenity', '--entry'])
    exercise('Qt6', [home / 'qt-entry'])
finally:
    action('Stop')

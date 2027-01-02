"""Run only via gnome-client.sh in the private headless GNOME session."""
import json
import math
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


def shell_frames(start):
    events = (home / 'shell').read_text()[start:]
    return re.findall(r'FinputFrame (-?\d+) (-?\d+) (\d+) (\d+) (\d+) (\d+) (\w+)', events)


def check_card():
    config = Path(os.environ['FINPUT_CONFIG'])
    original = config.read_text()

    def change(settings):
        start = len((home / 'shell').read_text())
        config.write_text(settings)
        time.sleep(0.55)
        frames = shell_frames(start)
        if not frames:
            raise RuntimeError('Shell did not repaint changed settings')
        return frames[-1]

    dark = change(original.replace('Light', 'Dark'))
    change(original.replace('Light', 'System'))
    start = len((home / 'shell').read_text())
    subprocess.run(['gsettings', 'set', 'org.gnome.desktop.interface',
                    'color-scheme', 'prefer-dark'], check=True)
    time.sleep(0.55)
    system = shell_frames(start)
    if not system or system[-1][-1] != dark[-1]:
        raise RuntimeError('Shell system dark preference did not reach the renderer')
    blue = change(original.replace('{', '{"ColorScheme":"GNOME",'))
    start = len((home / 'shell').read_text())
    subprocess.run(['gsettings', 'set', 'org.gnome.desktop.interface',
                    'accent-color', 'purple'], check=True)
    time.sleep(0.65)
    purple = shell_frames(start)
    if not purple or purple[-1][-1] == blue[-1]:
        raise RuntimeError('GNOME accent change did not repaint candidates')
    single = change(original.replace('"PageSize":3', '"PageSize":7'))
    light = change(original)
    if int(light[3]) <= int(single[3]) or dark[-1] == light[-1]:
        raise RuntimeError('Expected two rows and distinct theme pixels')
    print(f'PASS card heights {single[3]} -> {light[3]}, dark/light repaint')


def controls(target=''):
    result = bus.call_sync('org.gnome.Shell', '/org/finput/Position', 'org.finput.Position',
                           'TestControls', GLib.Variant('(s)', (target,)), None,
                           Gio.DBusCallFlags.NONE, 2000, None)
    return json.loads(result.unpack()[0])


def check_controls():
    status = controls()
    assert status['visible'] and 'finput-ja' in status['entries'], status
    for target, label in [('finput-ja', 'あ'), ('finput-en', 'EN'), ('finput', '中')]:
        controls("open")
        time.sleep(0.2)
        controls(target)
        time.sleep(0.45)
        current = subprocess.check_output(['fcitx5-remote', '-n'], text=True).strip()
        assert current == target and controls()['mode'] == label, (current, controls())
    print('PASS GNOME menu switched ja/en/zh')
    voice = subprocess.Popen([os.environ['FINPUT_POPUP'], '--voice-overlay'],
                             stdin=subprocess.PIPE, text=True)
    try:
        def send(**message):
            print(json.dumps(message), file=voice.stdin, flush=True)
            time.sleep(0.45)
            return controls()

        top = send(cmd='state', state='recording_hold', position='top', lang='zh')
        assert top['overlay'] and top['recording'] and not top['reactive'], top
        assert top['y'] < 100 and abs(top['x'] + top['width'] / 2 - 640) < 1, top
        send(cmd='levels', bands=[0.4] * 16, rms=0.2)
        bottom = send(cmd='state', state='transcribing', position='bottom')
        assert bottom['overlay'] and not bottom['recording'] and bottom['y'] > 600, bottom
        assert not send(cmd='hide')['overlay']
        assert send(cmd='state', state='preview', text='test')['overlay']
    finally:
        voice.stdin.close()
        voice.wait(timeout=3)
    time.sleep(0.2)
    assert not controls()['overlay']
    print('PASS GNOME voice top/bottom, recording indicator, fade and disconnect')


def exercise(name, command, fallback=False):
    shell_log = home / 'shell'
    start = len(shell_log.read_text())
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
            if name == 'GTK4' and os.environ.get('FINPUT_GNOME_PANEL') == 'shell':
                check_controls()
            for letter in 'nihao':
                key(ord(letter))
            time.sleep(0.5)
            events = trace.read_text()
            anchors = re.findall(r'set_anchor_rect\((-?\d+, -?\d+),', events)
            shell = os.environ.get('FINPUT_GNOME_PANEL') == 'shell' and not fallback
            if shell:
                frames = shell_frames(start)
                anchors = [f'{x}, {y}' for x, y, w, h, *_ in frames if int(h) > 28]
                if len(set(anchors)) < 2:
                    raise RuntimeError('missing Shell candidate frames')
            elif '.get_popup(' not in events or len(set(anchors)) < 2:
                raise RuntimeError(f'{name} popup did not follow caret: {anchors}')
            if name == 'Qt6' and len({point.split(', ')[1] for point in anchors}) < 2:
                raise RuntimeError(f'popup did not follow the moved field: {anchors}')
            if shell:
                if name == 'GTK4':
                    check_card()
                x, y, _, _, px, py = map(int, frames[-1][:6])
                action('NotifyPointerMotionRelative', GLib.Variant('(dd)', (x + 38 - px, y + 60 - py)))
                time.sleep(0.25)
                for pressed in (True, False):
                    action('NotifyPointerButton', GLib.Variant('(ib)', (272, pressed)))
            else:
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


def languages():
    """Switch Japanese and English with the same keys a user would press."""
    for name, typed, keys, expected in [('finput-ja', 'nihongo', [32, 0xff0d, 0xff0d], '日本語'),
                                         ('finput-en', 'hello', [0xff0d], 'hello')]:
        editor = subprocess.Popen([home / 'qt-entry'], env=dict(os.environ, QT_QPA_PLATFORM='wayland'),
                                  stdout=subprocess.PIPE, text=True)
        try:
            time.sleep(1.5)
            subprocess.run(['fcitx5-remote', '-s', name], check=True)
            time.sleep(0.4)
            if subprocess.check_output(['fcitx5-remote', '-n'], text=True).strip() != name:
                raise RuntimeError(f'{name} did not activate')
            for letter in typed:
                key(ord(letter))
            time.sleep(0.5)
            for sym in keys:
                key(sym)
            time.sleep(0.3)
            committed, _ = editor.communicate(timeout=4)
            if committed.strip() != expected:
                raise RuntimeError(f'{name} committed {committed!r}, expected {expected!r}')
            print(f'PASS {name} {committed.strip()}')
        finally:
            if editor.poll() is None:
                editor.kill()
                editor.wait()
    subprocess.run(['fcitx5-remote', '-s', 'finput'], check=True)


def monitor_test(scale):
    service = 'org.gnome.Mutter.DisplayConfig'
    proxy = Gio.DBusProxy.new_for_bus_sync(Gio.BusType.SESSION, 0, None, service,
                                         '/org/gnome/Mutter/DisplayConfig', service, None)
    serial, outputs, _, _ = proxy.GetCurrentState()
    assert len(outputs) == 2
    config = []
    edge = round(2880 / scale)
    for i, output in enumerate(sorted(outputs, key=lambda a: -a[1][0][1])):
        mode = output[1][0]
        config.append((edge if i else 0, 0, 1. if i else scale, 0, not i,
                       [(output[0][0], mode[0], {})]))
    proxy.ApplyMonitorsConfig('(uua(iiduba(ssa{sv}))a{sv})', serial, 1, config, {})
    time.sleep(1)
    editor = subprocess.Popen([home / 'qt-entry'], env=dict(os.environ, QT_QPA_PLATFORM='wayland'))
    try:
        time.sleep(1)
        subprocess.run(['fcitx5-remote', '-s', 'finput'], check=True)
        time.sleep(0.4)
        for letter in 'nihao':
            key(ord(letter))
        time.sleep(2.4)
        log = home / 'shell'
        samples = [list(map(int, line.split('MonitorSample ')[1].split()))
                   for line in log.read_text().splitlines() if 'MonitorSample ' in line]
        assert len(samples) == 3, samples
        # The initial field sits at (10, 10) and moves down 70 logical pixels.
        # Reject an unscaled/stale first frame, even if later frames recover.
        cards = [int(y) for x, y, w, h, *_ in shell_frames(0) if int(h) > 28]
        assert 70 in [y - cards[0] for y in cards], cards
        for cx, cy, x, y, w, h, density in samples[:2]:
            assert edge <= cx == x and y > cy and density == 1, samples
        cx, cy, x, y, w, h, density = samples[-1]
        assert cx < edge and x + w <= edge and y + h <= cy, samples
        assert density == math.ceil(scale), samples
        # Remove the secondary monitor during composition, without typing.
        serial = proxy.GetCurrentState()[0]
        proxy.ApplyMonitorsConfig('(uua(iiduba(ssa{sv}))a{sv})', serial, 1, config[:1], {})
        time.sleep(0.8)
        single = re.findall(r'SingleOutput (\d+) (\d+) (\d+) (\d+)', log.read_text())
        assert single, 'missing placement after display change'
        x, y, w, h = map(int, single[-1])
        assert x + w <= edge and y + h <= round(1800 / scale), single
        before = len(log.read_text())
        other = subprocess.Popen(['zenity', '--entry'])
        try:
            time.sleep(1)
            after = log.read_text()[before:]
            assert 'MonitorHidden' in after and 'FinputFrame' not in after.split('MonitorHidden')[-1], after
        finally:
            other.terminate()
            other.wait()
        print(f'PASS monitors {scale}x/1x, focus, samples {samples}')
    finally:
        editor.terminate()
        editor.wait()


action('Start')
try:
    if os.environ.get("FINPUT_GNOME_PANEL") == "shell":
        action("NotifyPointerMotionRelative", GLib.Variant("(dd)", (200, 200)))
    key(0xff1b)  # Leave the startup overview.
    time.sleep(1)
    if 'FINPUT_MONITOR_SCALE' in os.environ:
        monitor_test(float(os.environ['FINPUT_MONITOR_SCALE']))
        raise SystemExit(0)
    languages()
    exercise('GTK4', ['zenity', '--entry'])
    exercise('Qt6', [home / 'qt-entry'])
    if os.environ.get('FINPUT_GNOME_PANEL') == 'shell':
        subprocess.run(['gnome-extensions', 'disable', 'finput-position@finput'], check=True)
        time.sleep(0.5)
        exercise('Fallback', ['zenity', '--entry'], fallback=True)
finally:
    action('Stop')

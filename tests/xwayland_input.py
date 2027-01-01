"""Manual Hyprland/XWayland first-key test. Send input only to our own editor."""
import ctypes as C
import os
import statistics
import subprocess
import time

from desktop_integration import QApplication, TrackedEdit, active_pid, fcitx, wait_im


def pump(seconds):
    end = time.monotonic() + seconds
    while time.monotonic() < end:
        QApplication.processEvents()
        time.sleep(0.0005)


def run():
    app = QApplication(['finput-xwayland-test', '-platform', 'xcb'])
    edit = TrackedEdit('normal')
    edit.setWindowTitle('Finput XWayland first-key test')
    edit.resize(500, 100)
    edit.show()
    edit.setFocus()
    x = C.CDLL('libX11.so.6')
    xt = C.CDLL('libXtst.so.6')
    x.XOpenDisplay.argtypes = [C.c_char_p]
    x.XOpenDisplay.restype = C.c_void_p
    display = C.c_void_p(x.XOpenDisplay(None))
    if not display:
        raise RuntimeError('Cannot open X display')
    x.XKeysymToKeycode.restype = C.c_ubyte
    keys = {c: x.XKeysymToKeycode(display, C.c_ulong(ord(c))) for c in 'nihao'}
    keys['Esc'] = x.XKeysymToKeycode(display, C.c_ulong(0xff1b))
    if not all(keys.values()):
        raise RuntimeError('XKB key mapping missing')

    def focused():
        app.processEvents()
        window, revert = C.c_ulong(), C.c_int()
        x.XGetInputFocus(display, C.byref(window), C.byref(revert))
        return edit.hasFocus() and window.value == int(edit.winId()) and active_pid() == os.getpid()

    def send(c):
        if not focused():
            raise RuntimeError('Test window lost focus')
        start = time.monotonic()
        for pressed in (1, 0):
            xt.XTestFakeKeyEvent(display, keys[c], pressed, C.c_ulong(0))
        x.XFlush(display)
        return start

    original = None
    try:
        pump(0.35)
        if not focused() and not os.getenv("FINPUT_TEST_SWAY"):
            subprocess.run(["hyprctl", "dispatch", f'hl.dsp.focus({{ window = "pid:{os.getpid()}" }})'], check=True)
        deadline = time.monotonic() + 2
        while not focused():
            if time.monotonic() >= deadline:
                raise RuntimeError('No XWayland focus')
            pump(0.02)
        pump(0.35)
        if not focused():
            raise RuntimeError("Test window lost focus")
        # Initialize XWayland’s virtual keyboard before measuring mode changes.
        xt.XTestFakeKeyEvent(display, keys["Esc"], 0, C.c_ulong(0))
        x.XSync(display, 0)
        pump(.1)
        original = fcitx('-n')
        for switch in ('steady', 'confirmed', 'immediate'):
            durations = []
            for i in range(10):
                if not focused():
                    raise RuntimeError('Test window lost focus')
                if switch != 'steady':
                    fcitx('-s', 'finput-en')
                    if wait_im('finput-en') != 'finput-en':
                        raise RuntimeError(f"English switch failed: {focused()=} {fcitx('-n')=} {i=}")
                if not focused():
                    raise RuntimeError('Test window lost focus')
                fcitx('-s', 'finput')
                if switch != 'immediate' and wait_im('finput') != 'finput':
                    raise RuntimeError(f"Finput switch failed: {focused()=} {fcitx('-n')=} {i=} {switch=}")
                edit.preedits.clear()
                times = []
                for key in 'nihao':
                    # Account for the focus check when scheduling the next press.
                    if times:
                        pump(times[-1] + 0.007 - time.monotonic())
                    times.append(send(key))
                durations.extend(1000*(b-a) for a, b in zip(times, times[1:]))
                pump(0.25)
                if edit.text() or not edit.preedits or edit.preedits[-1].replace(' ', '') != 'nihao':
                    raise AssertionError(f'switch={switch} round={i} preedit={edit.preedits!r} raw={edit.text()!r}')
                send('Esc')
                pump(0.04)
            print(f'PASS switch={switch}, 10/10, median interval {statistics.median(durations):.2f}ms')
    finally:
        if original and focused():
            fcitx('-s', original)
        edit.close()
        x.XCloseDisplay(display)


if __name__ == '__main__':
    run()

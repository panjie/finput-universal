"""Manual foot/Hyprland check for leftover pixels below a terminal.

Requires grim, wtype and Pillow. Keep the background still. Capturing a frame
can itself cause a repaint, so also check the physical display without grim.
"""
import io
import json
import subprocess as sp
import time

from PIL import Image, ImageChops


def check():
    terminal = sp.Popen([
        'foot', '--app-id=finput-check', '--title=Finput edge test', '--',
        'python', '-c', r"""
import time, tty
tty.setraw(0)
time.sleep(1.25)
print('\033[2J\033[999;1H\033[2A\033[15GABC> ', end='', flush=True)
time.sleep(20)
"""], stderr=sp.DEVNULL)

    def focus():
        win = json.loads(sp.check_output(['hyprctl', 'activewindow', '-j']))
        if win.get('pid') != terminal.pid or win.get('class') != 'finput-check':
            raise RuntimeError('Test window lost focus')
        return win

    def key(name):
        focus()
        sp.run(['wtype', '-k', name], check=True)
        time.sleep(.05)

    def capture():
        focus()
        data = sp.check_output(['grim', '-s', '1', '-g', region, '-t', 'ppm', '-'])
        return Image.open(io.BytesIO(data)).convert('RGB')

    try:
        time.sleep(.9)
        # A tiled terminal can occupy the full monitor height. Leave room
        # below our own window to measure the overlapping popup.
        focus()
        for command, options in [
            ('fullscreen', 'mode="fullscreen",action="unset",'),
            ('float', 'action="on",'),
            ('resize', 'x=960,y=640,relative=false,'),
            ('center', ''),
        ]:
            focus()
            sp.run(['hyprctl', 'dispatch',
                    f'hl.dsp.window.{command}({{{options}window="pid:{terminal.pid}"}})'],
                   check=True, stdout=sp.DEVNULL)
        time.sleep(.65)
        win = focus()
        x, y = win['at']
        region = f"{x+135},{y+win['size'][1]+3} 430x64"
        sp.run(['fcitx5-remote', '-s', 'finput'], check=True)
        time.sleep(.35)
        for action in ['Escape', 'space']:
            before = capture()
            for letter in 'nihao':
                key(letter)
            time.sleep(.18)
            visible = capture()
            mask = ImageChops.difference(before, visible).convert('L').point(
                lambda v: 255 if v > 30 else 0)
            covered = mask.histogram()[255]
            assert covered > 1000, 'Popup did not extend below the window'
            key(action)
            # Keep the early sample to catch transient rendering delays.
            samples = []
            start = time.monotonic()
            for delay in (0, .1, .2):
                time.sleep(max(0, start + delay - time.monotonic()))
                diff = ImageChops.difference(before, capture()).convert('L')
                samples.append(sum(diff.histogram(mask)[18:]))
            print(action, 'changed pixels at ~50/150/250 ms', samples, 'of', covered)
            assert max(samples) < covered * .01
    finally:
        terminal.terminate()
        terminal.wait(timeout=3)


if __name__ == '__main__':
    check()

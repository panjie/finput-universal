"""Manual test of Finput with a disposable Neovim buffer on Wayland."""
import json
from pathlib import Path
import subprocess as sp
import tempfile
import time


def command(*args):
    return sp.check_output(args, text=True).strip()


def run():
    with tempfile.TemporaryDirectory() as tmp:
        output = Path(tmp) / 'buffer'
        p = sp.Popen(['foot', '--title=Finput Neovim test', '--', 'nvim', '--clean', '-i', 'NONE',
                      '-n', '-c', 'startinsert', '-c',
                      "autocmd TextChangedI * call writefile(getline(1,'$'), 'buffer')"],
                     cwd=tmp, stderr=sp.DEVNULL)

        def focus():
            if json.loads(command('hyprctl', 'activewindow', '-j')).get('pid') != p.pid:
                raise RuntimeError('Neovim test lost focus')

        try:
            time.sleep(.9)
            focus()
            print('foot focus', command('fcitx5-remote', '-n'))
            command('fcitx5-remote', '-s', 'finput')
            time.sleep(.25)
            for key in [*'nihao', 'space']:
                focus()
                command('wtype', '-k', key)
                time.sleep(.08)
            time.sleep(.35)
            assert output.read_text().strip() == '你好'
            print('Neovim PASS')
        finally:
            p.terminate()
            p.wait(timeout=5)


if __name__ == '__main__':
    run()

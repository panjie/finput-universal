"""Manual Hyprland IME smoke test with disposable Chromium and Electron profiles."""
import json
from pathlib import Path
import subprocess as sp
import tempfile
import time


def command(*args):
    return sp.check_output(args, text=True).strip()


def run(program):
    with tempfile.TemporaryDirectory(ignore_cleanup_errors=True) as tmp:
        base = Path(tmp)
        page = base / 'test.html'
        page.write_text("""<!doctype html><meta charset="utf-8"><title>FinputReady</title>
            <body style="padding:100px"><textarea id="edit" autofocus></textarea>
            <script>
            const editBox=document.getElementById("edit");
            setTimeout(()=>{editBox.focus();document.title="FinputReadyFocused"},450);
            editBox.addEventListener("compositionupdate",e=>document.title="FinputPre"+e.data);
            editBox.oninput=e=>{if(!e.isComposing) document.title="FinputText"+editBox.value};
            editBox.addEventListener("compositionend",e=>document.title="FinputEnd"+e.data);
            </script>""")
        args = [program, '--user-data-dir='+str(base/'profile'), '--ozone-platform=wayland',
                '--enable-wayland-ime', '--wayland-text-input-version=3', '--no-first-run',
                '--no-default-browser-check', '--disable-background-networking']
        if program.startswith('electron'):
            main = base / 'main.js'
            main.write_text("""const {app,BrowserWindow}=require('electron');
                let win;
                app.whenReady().then(()=>{
                  win=new BrowserWindow({width:640,height:420});
                  win.loadFile(__dirname+'/test.html');
                });""")
            args.append(str(main))
        else:
            args.append('--app='+page.as_uri())
        p = sp.Popen(args, stderr=sp.DEVNULL, stdout=sp.DEVNULL)

        def title():
            win = json.loads(command('hyprctl', 'activewindow', '-j'))
            if win.get('pid') != p.pid:
                raise RuntimeError('Test window lost focus')
            return win['title']

        def key(name):
            title()
            command('wtype', '-k', name)
            time.sleep(.09)

        try:
            for _ in range(100):
                time.sleep(.1)
                if p.poll() is not None:
                    raise RuntimeError('Application failed to start')
                if json.loads(command('hyprctl', 'activewindow', '-j')).get('pid') == p.pid:
                    if 'FinputReadyFocused' in title():
                        break
            assert 'FinputReadyFocused' in title()
            command('fcitx5-remote', '-s', 'finput')
            time.sleep(.3)
            for c in 'nihao':
                key(c)
            time.sleep(.75)
            preview = title()
            key('space')
            time.sleep(.75)
            result = title()
            print(program, preview, result, flush=True)
            assert 'FinputPre' in preview and '你好' in result
        finally:
            if p.poll() is None:
                p.terminate()
                p.wait(timeout=5)


if __name__ == '__main__':
    targets = ['chromium', 'electron39']
    if Path('/opt/google/chrome/chrome').exists():
        targets.append('/opt/google/chrome/chrome')
    for target in targets:
        run(target)

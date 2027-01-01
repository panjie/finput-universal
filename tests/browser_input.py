"""Manual Hyprland IME smoke test with disposable Chromium and Electron profiles."""
from desktop_session import active_window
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
            editBox.focus();
            if (document.activeElement === editBox) document.title="FinputReadyFocused";
            editBox.addEventListener("compositionupdate",e=>document.title="FinputPre"+e.data);
            editBox.oninput=e=>{if(!e.isComposing) document.title="FinputText"+editBox.value};
            editBox.addEventListener("compositionend",e=>document.title="FinputEnd"+e.data);
            </script>""")
        args = [program, '--disable-gpu', '--user-data-dir='+str(base/'profile'), '--ozone-platform=wayland',
                '--enable-wayland-ime', '--wayland-text-input-version=3', '--no-first-run',
                '--no-default-browser-check', '--disable-background-networking', '--password-store=basic']
        if program.startswith('electron'):
            main = base / 'main.js'
            main.write_text("""const {app,BrowserWindow}=require('electron');
                let win;
                app.whenReady().then(()=>{
                  win=new BrowserWindow({width:640,height:420,webPreferences:{backgroundThrottling:false}});
                  win.loadFile(__dirname+'/test.html');
                });""")
            args.append(str(main))
        else:
            args.append('--app='+page.as_uri())
        p = sp.Popen(args, stderr=sp.DEVNULL, stdout=sp.DEVNULL)

        def title():
            win = active_window()
            if win.get('pid') != p.pid:
                raise RuntimeError('Test window lost focus')
            return win['title']

        def key(name):
            title()
            command('wtype', '-k', name)
            time.sleep(.09)

        try:
            for _ in range(400):
                time.sleep(.1)
                if p.poll() is not None:
                    raise RuntimeError('Application failed to start')
                if active_window().get('pid') == p.pid:
                    if 'FinputReadyFocused' in title():
                        break
            assert 'FinputReadyFocused' in title(), title()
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
                try:
                    p.wait(timeout=5)
                except sp.TimeoutExpired:
                    p.kill()
                    p.wait()


if __name__ == '__main__':
    targets = ['chromium', 'electron39']
    if Path('/opt/google/chrome/chrome').exists():
        targets.append('/opt/google/chrome/chrome')
    failures = []
    for target in targets:
        try:
            run(target)
        except Exception as error:
            failures.append((target, repr(error)))
    if failures:
        raise RuntimeError(failures)

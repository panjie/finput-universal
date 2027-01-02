import os
from pathlib import Path
import subprocess
import sys
import tempfile

build = Path.cwd()
libdir = subprocess.check_output(['pkg-config', '--variable=libdir', 'Fcitx5Core'], text=True).strip()
with tempfile.TemporaryDirectory() as home:
    env = dict(os.environ, HOME=home, XDG_STATE_HOME=home+'/state', XDG_CONFIG_HOME=home+'/config',
               XDG_DATA_HOME=home+'/share', XDG_CACHE_HOME=home+'/cache',
               XDG_RUNTIME_DIR=home, XDG_DATA_DIRS=str(build/'share')+':/usr/share',
               FCITX_ADDON_DIRS=f'{build}:{libdir}/fcitx5', FINPUT_DATA=str(build/'data'),
               FINPUT_CONFIG=home+'/settings.json',
               FINPUT_ENGINE=str(build/'finput-cli'), FINPUT_PROFILE=home+'/profile')
    # A desktop that exports FINPUT_GNOME_PANEL must not change these cases.
    for name in ('DBUS_SESSION_BUS_ADDRESS', 'DISPLAY', 'WAYLAND_DISPLAY', 'FINPUT_POPUP',
                 'FINPUT_GNOME_PANEL'):
        env.pop(name, None)
    # The worker suite replays 180 edit sequences and multiple cold starts.
    default_timeout = 60 if Path(sys.argv[1]).name == 'worker-test' else 15
    timeout = int(env.get("FINPUT_TEST_TIMEOUT", default_timeout))
    sys.exit(subprocess.run(sys.argv[1:], env=env, timeout=timeout).returncode)

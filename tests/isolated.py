import os
from pathlib import Path
import subprocess
import sys
import tempfile

build = Path.cwd()
with tempfile.TemporaryDirectory() as home:
    env = dict(os.environ, HOME=home, XDG_STATE_HOME=home+'/state', XDG_CONFIG_HOME=home+'/config',
               XDG_DATA_HOME=home+'/share', XDG_CACHE_HOME=home+'/cache',
               XDG_RUNTIME_DIR=home, XDG_DATA_DIRS=str(build/'share')+':/usr/share',
               FCITX_ADDON_DIRS=str(build)+':/usr/lib/fcitx5', FINPUT_DATA=str(build/'data'),
               FINPUT_CONFIG=home+'/settings.json',
               FINPUT_ENGINE=str(build/'finput-cli'), FINPUT_PROFILE=home+'/profile')
    for name in ('DBUS_SESSION_BUS_ADDRESS', 'DISPLAY', 'WAYLAND_DISPLAY', 'FINPUT_POPUP'):
        env.pop(name, None)
    timeout = int(env.get("FINPUT_TEST_TIMEOUT", 15))
    sys.exit(subprocess.run(sys.argv[1:], env=env, timeout=timeout).returncode)

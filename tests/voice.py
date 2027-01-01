"""Exercise the real addon and dictation process without opening a microphone."""
import os
from pathlib import Path
import subprocess
import sys
import tempfile

home = Path.home()
if home.parent != Path(tempfile.gettempdir()) or os.environ.get("FINPUT_CONFIG") != str(home / "settings.json"):
    raise RuntimeError("Run via CTest with an isolated HOME")
import runpy
import shutil

helper = home / 'finput-voice'
shutil.copy2(sys.argv[2], helper)
assets = runpy.run_path(str(helper))
models = assets['ROOT']
models.mkdir(parents=True)
os.environ.update(PATH=str(home) + ':' + os.environ['PATH'], FINPUT_VOICE=str(helper))
# A foreign model must never satisfy the Finput readiness check.
foreign = Path(os.environ['XDG_DATA_HOME']) / 'voxtype/models'
foreign.mkdir(parents=True)
(foreign / 'ggml-small.bin').touch()
assert subprocess.run([helper, '--check']).returncode != 0
sense, qwen = assets['MODELS']
for key, files in assets['FILES'].items():
    if key == qwen:
        continue
    for name, (size, sha) in files.items():
        path = models / key / name
        path.parent.mkdir(parents=True, exist_ok=True)
        with path.open('wb') as f:
            f.truncate(size)
(models / 'active').write_text(sense)
assert subprocess.run([helper, '--select', qwen]).returncode != 0
assert (models / 'active').read_text() == sense
assert subprocess.run([helper, '--install', qwen, '--from-dir', home]).returncode != 0
assert (models / 'active').read_text() == sense
for name, code in {
    'pw-record': """
import os, sys, time
assert '--raw' in sys.argv and '16000' in sys.argv
with open(os.path.expanduser('~/starts'), 'a') as f:
    f.write('x')
os.write(1, b'\\x80\\x02' * 16000)
time.sleep(10)
""",
    'finput-asr': """
import os, sys
assert sys.argv[1] == os.environ['XDG_DATA_HOME'] + '/finput/voice'
assert sys.argv[2:] == ['sense-voice-small-int8', 'ja']
assert len(sys.stdin.buffer.read()) == 32000
print('テスト')
"""
}.items():
    path = home / name
    path.write_text('#!/usr/bin/env python3\n' + code)
    path.chmod(0o700)
subprocess.run([sys.argv[1], 'voice'], check=True)
assert (home / 'starts').read_text() == 'xxxx'

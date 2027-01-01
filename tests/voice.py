"""Exercise the real addon and dictation process without opening a microphone."""
import os
from pathlib import Path
import subprocess
import sys
import tempfile

home = Path.home()
if home.parent != Path(tempfile.gettempdir()) or os.environ.get("FINPUT_CONFIG") != str(home / "settings.json"):
    raise RuntimeError("Run via CTest with an isolated HOME")
models = Path(os.environ['XDG_DATA_HOME']) / 'voxtype/models'
models.mkdir(parents=True)
(models / 'ggml-small.bin').touch()
os.environ.update(PATH=str(home) + ':' + os.environ['PATH'], FINPUT_VOICE=sys.argv[2],
                  VOXTYPE_LANGUAGE='cloud-test')
for name, code in {
    'pw-record': """
import os, sys, time
assert '--raw' in sys.argv and '16000' in sys.argv
with open(os.path.expanduser('~/starts'), 'a') as f:
    f.write('x')
os.write(1, b'\\x80\\x02' * 16000)
time.sleep(10)
""",
    'voxtype': """
import os, sys, wave
args = sys.argv
assert 'VOXTYPE_LANGUAGE' not in os.environ
assert args[args.index('--source')+1] == 'local'
assert args[args.index('--local-engine')+1] == 'whisper'
assert args[args.index('--language')+1] == 'ja'
with wave.open(args[-1]) as audio:
    assert audio.getframerate() == 16000 and audio.getnchannels() == 1
    assert audio.getnframes() == 16000
print('Processing 16000 samples...\\n\\nテスト')
"""
}.items():
    path = home / name
    path.write_text('#!/usr/bin/env python3\n' + code)
    path.chmod(0o700)
subprocess.run([sys.argv[1], 'voice'], check=True)
assert (home / 'starts').read_text() == 'xxxx'

"""Exercise finput-voice asset management and the persistent Fcitx voice daemon protocol."""
import json
import os
from pathlib import Path
import runpy
import shutil
import subprocess
import sys
import tempfile

home = Path.home()
if home.parent != Path(tempfile.gettempdir()) or os.environ.get("FINPUT_CONFIG") != str(home / "settings.json"):
    raise RuntimeError("Run via CTest with an isolated HOME")

helper = home / 'finput-voice'
shutil.copy2(sys.argv[2], helper)
assets = runpy.run_path(str(helper))
models = assets['ROOT']
models.mkdir(parents=True)
os.environ.update(PATH=str(home) + ':' + os.environ['PATH'], FINPUT_VOICE=str(helper))

# 1. A foreign model must never satisfy the Finput readiness check.
foreign = Path(os.environ['XDG_DATA_HOME']) / 'voxtype/models'
foreign.mkdir(parents=True)
(foreign / 'ggml-small.bin').touch()
assert subprocess.run([helper, '--check']).returncode != 0

# 2. Populate SenseVoice and verify --status, --status-json, --select, --inspect-import, --delete.
sense, qwen = assets['MODELS']
for key, files in assets['FILES'].items():
    if key == qwen:
        continue
    for name, (size, _sha) in files.items():
        path = models / key / name if name else models / key
        path.parent.mkdir(parents=True, exist_ok=True)
        with path.open('wb') as f:
            f.truncate(size)
(models / 'active').write_text(sense + '\n')

status_json = json.loads(subprocess.check_output([helper, '--status-json'], text=True))
by_id = {m['id']: m for m in status_json['models']}
assert by_id[sense]['installed'] and by_id[sense]['active']
assert not by_id[qwen]['installed'] and not by_id[qwen]['active']

assert subprocess.run([helper, '--select', qwen]).returncode != 0
assert (models / 'active').read_text().strip() == sense
assert subprocess.run([helper, '--install', qwen, '--from-dir', home]).returncode != 0
assert (models / 'active').read_text().strip() == sense

# Inspect local import directory detection
import_dir = home / 'import_probe'
(import_dir / 'qwen3-asr' / 'tokenizer').mkdir(parents=True)
(import_dir / 'qwen3-asr' / 'tokenizer' / 'tokenizer_config.json').write_text('{}')
inspected = subprocess.check_output([helper, '--inspect-import', import_dir], text=True).splitlines()
assert inspected == [qwen], inspected

# Delete SenseVoice and verify cleanup
subprocess.run([helper, '--delete', sense], check=True)
status_after_del = json.loads(subprocess.check_output([helper, '--status-json'], text=True))
assert not any(m['installed'] for m in status_after_del['models'])
assert not (models / 'active').exists()

# Restore SenseVoice for daemon test
for key, files in assets['FILES'].items():
    if key == qwen:
        continue
    for name, (size, _sha) in files.items():
        path = models / key / name if name else models / key
        path.parent.mkdir(parents=True, exist_ok=True)
        with path.open('wb') as f:
            f.truncate(size)
(models / 'active').write_text(sense + '\n')

# 3. Mock persistent finput-asr --daemon verifying start/stop/cancel protocol with Fcitx5 addon.
mock_asr = home / 'finput-asr'
mock_asr.write_text("""#!/usr/bin/env python3
import json, os, socket, sys

assert sys.argv[1:] == ['--daemon']
sock = socket.socket(fileno=0)
starts_path = os.path.expanduser('~/starts')
buf = b''
active_seq = None

def send_msg(obj):
    sock.sendall((json.dumps(obj, ensure_ascii=False) + '\\n').encode())

while True:
    data = sock.recv(4096)
    if not data:
        break
    buf += data
    while b'\\n' in buf:
        raw, buf = buf.split(b'\\n', 1)
        if not raw.strip():
            continue
        cmd = json.loads(raw.decode())
        kind = cmd.get('cmd')
        if kind == 'start':
            assert cmd['lang'] == 'ja', cmd
            active_seq = cmd['seq']
            with open(starts_path, 'a') as f:
                f.write('x')
            send_msg({'type': 'ready', 'seq': active_seq})
            send_msg({'type': 'draft', 'seq': active_seq, 'text': 'てすと'})
        elif kind == 'stop':
            seq = cmd['seq']
            if seq == active_seq:
                send_msg({'type': 'done', 'seq': seq, 'text': 'テスト', 'lang': 'ja'})
                active_seq = None
        elif kind == 'cancel':
            if cmd['seq'] == active_seq:
                active_seq = None
""")
mock_asr.chmod(0o700)
os.environ['FINPUT_ASR'] = str(mock_asr)

subprocess.run([sys.argv[1], 'voice'], check=True)
assert (home / 'starts').read_text() == 'xxxx'

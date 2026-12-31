import os
from pathlib import Path
import struct
import subprocess
import sys
import tempfile

test, lib, cli = sys.argv[1:]
with tempfile.TemporaryDirectory() as work:
    data = Path(work)
    pinyin = 'nihao\tni hao\t你好\n'.encode()
    (data/'finput_zh_prediction.tsv').write_bytes(f'niha\t{len(pinyin)}\n\n'.encode()+pinyin)
    pool = 'にほんご\0日本語\0'.encode()
    lattice = data/'finput-ja-v1.bin'
    lattice.write_bytes(struct.pack('<4s4I', b'FJA1', 2, 1, 1, len(pool)) +
                        bytes(8) + struct.pack('<4I', 1, 0, 0, 1) +
                        struct.pack('<IHHh', 14, 1, 1, 100) + pool)
    (data/'finput-ja-s9.bin').write_bytes(b'truncated')
    (data/'finput-zh-v1.safetensors').write_bytes(b'invalid header')
    subprocess.run([test, work, lib], check=True)
    lattice.write_bytes(b'FJA1')
    result = subprocess.run([cli, '--models'], text=True, capture_output=True,
                            env=dict(os.environ, FINPUT_DATA=work, FINPUT_PROFILE=work+'/profile'))
    assert result.returncode == 2 and result.stdout.strip() == 'zh=0 zh_rerank=0 ja_lattice=0 ja_s9=0', result

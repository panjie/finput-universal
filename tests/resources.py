"""Check the full import path with local fixtures, including digest failure."""
from pathlib import Path
import tempfile
import sys
import struct

sys.path.insert(0, str(Path(__file__).resolve().parents[1]/'tools'))
from full import WEIGHTS, obtain
from prepare import prepare, DICT, japanese

with tempfile.TemporaryDirectory() as tmp:
    root = Path(tmp)
    data = root/'deployed'
    source = root/'source'
    source.mkdir()
    # Avoid single-entry tables in the native Rime dictionary compiler.
    japanese(source/'finput_japanese.dict.yaml')
    for name, row in [('finput_zh_zi', '你\tni\t100\n好\thao\t100\n我\two\t100'),
                      ('finput_zh_wanxiang', '你好\tni hao\t100\n我好\two hao\t80')]:
        (source/(name+'.dict.yaml')).write_text(
            f"---\nname: {name}\nversion: '1'\nsort: by_weight\nuse_preset_vocabulary: false\n...\n{row}\n")
    pool = 'にほんご\0日本語\0'.encode()
    (source/'finput-ja-v1.bin').write_bytes(
        struct.pack('<4s4I', b'FJA1', 2, 1, 1, len(pool)) +
        bytes(8) + struct.pack('<4I', 1, 0, 0, 1) +
        struct.pack('<IHHh', 14, 1, 1, 100) + pool)
    prepare(data, Path(sys.argv[1]), source)
    assert (data/'finput_zh.dict.yaml').read_bytes() == (DICT/'finput_zh.dict.yaml').read_bytes()
    assert (data/'finput-ja-v1.bin').read_bytes() == (source/'finput-ja-v1.bin').read_bytes()
    (source/WEIGHTS[0]).write_bytes(b'invalid')
    for action in [lambda: obtain(root/'cache', WEIGHTS, False, source),
                   lambda: prepare(data, Path(sys.argv[1]), source)]:
        try:
            action()
        except ValueError as err:
            assert 'SHA-256' in str(err)
        else:
            raise AssertionError('invalid weight accepted')
    assert not (data/WEIGHTS[0]).exists()

"""Build isolated Rime resources. Never deploy to the active Rime profile."""
import argparse
from full import SOURCES, WEIGHTS, verify
import tempfile
from pathlib import Path
import re
import shutil
import subprocess

SRC = Path(__file__).resolve().parents[1] / 'resources'
DICT = SRC / 'dicts'
roman = {}
for keys, kana in re.findall(r'\{"([^"]+)", "([^"]+)"\}', (SRC/'lua/finput_kana.lua').read_text()):
    roman.update(zip(kana.split(), keys.split(), strict=True))


def encode(reading):
    result = ''
    while reading:
        first, following = reading[0], reading[1:2]
        pair = reading[:2]
        if first == 'ん':
            result += "n'" if following and following in 'あいうえおやゆよなにぬねのん' else 'n'
        elif first == 'っ' and roman.get(following, ' ')[0] in 'bcdfghjkmprstvwz':
            result += roman[following][0]
        elif len(pair) == 2 and pair in roman:
            result += roman[pair]
            reading = reading[1:]
        elif first in roman:
            result += roman[first]
        elif first in '0123456789':
            result += first
        else:
            return None
        reading = reading[1:]
    return result


def japanese(path):
    entries = {}
    for file in sorted(DICT.glob('*.tsv')):
        if file.name == 'finput_en.tsv':
            continue
        for line in file.read_text().splitlines():
            if not line.strip() or line.startswith('#'):
                continue
            word, reading, *_ = line.split('\t')
            code = encode(reading)
            if code:
                entries[word, code] = 100000
    with path.open('w') as out:
        print("---\nname: finput_japanese\nversion: '1'\nsort: by_weight\nuse_preset_vocabulary: false\n...", file=out)
        for (word, code), weight in entries.items():
            print(word, code, weight, sep='\t', file=out)
    print(f'{len(entries)} Japanese entries', flush=True)


def deploy(data, system, full):
    data.mkdir(parents=True, exist_ok=True)
    for file in ['default.yaml', 'pinyin.yaml', 'key_bindings.yaml', 'punctuation.yaml']:
        shutil.copyfile(system/file, data/file)
    (data/'default.custom.yaml').write_text(
        'patch:\n  schema_list: [{schema: finput_zh}, {schema: finput_ja}]\n  switcher/hotkeys: []\n')
    for file in [*(SRC/'schemas').glob('*.yaml'), SRC/'finput_options.yaml',
                 DICT/'finput_en.tsv', *DICT.glob('*.yaml')]:
        shutil.copyfile(file, data/file.name)
    (data/"opencc").mkdir(exist_ok=True)
    for pattern in ["s2t.json", "t2s.json", "*.ocd2"]:
        for file in (system.parent/"opencc").glob(pattern):
            shutil.copyfile(file, data/"opencc"/file.name)
    shutil.copytree(SRC/'lua', data/'lua', dirs_exist_ok=True)
    if full:
        for name in [*WEIGHTS, 'finput_zh_prediction.tsv', 'finput_japanese_symbols.txt',
                     'finput_completion_categories.tsv']:
            source = full/name
            if source.is_file():
                if name in WEIGHTS:
                    verify(source, SOURCES[name]['sha256'])
                shutil.copyfile(source, data/name)
        if (data/'finput-zh-v1.safetensors').exists() or (data/'finput-ja-s9.bin').exists():
            options = data/'finput_options.yaml'
            options.write_text(options.read_text().replace('finput/rerank: false', 'finput/rerank: true'))
        for name in ['finput_zh_zi.dict.yaml', 'finput_zh_wanxiang.dict.yaml',
                     'finput_japanese.dict.yaml', 'finput-ja-v1.bin']:
            shutil.copyfile(full/name, data/name)
    else:
        path = data/'finput_zh.dict.yaml'
        path.write_text(path.read_text().replace('finput_zh_zi', 'cn_dicts/8105')
                        .replace('finput_zh_wanxiang', 'cn_dicts/base'))
        (data/'cn_dicts').mkdir(exist_ok=True)
        for name in ['8105.dict.yaml', 'base.dict.yaml']:
            shutil.copyfile(system/'cn_dicts'/name, data/'cn_dicts'/name)
        japanese(data/'finput_japanese.dict.yaml')
        (data/'finput-ja-v1.bin').unlink(missing_ok=True)
    (data/'build').mkdir(exist_ok=True)
    subprocess.run(['rime_deployer', '--build', data, data, data/'build'], check=True)
    for name in ['finput_zh.table.bin', 'finput_japanese.table.bin',
                 'finput_zh.prism.bin', 'finput_ja.prism.bin']:
        if not (data/'build'/name).is_file():
            raise RuntimeError(f'missing index: {name}')


def prepare(data, system, full):
    # Deploy into a fresh tree so a failed rebuild can't leave mixed indexes.
    data.mkdir(parents=True, exist_ok=True)
    with tempfile.TemporaryDirectory(dir=data.parent) as tmp:
        stage = Path(tmp)
        deploy(stage, system, full)
        for src in stage.rglob('*'):
            if src.is_file():
                target = data/src.relative_to(stage)
                target.parent.mkdir(parents=True, exist_ok=True)
                src.replace(target)
        for name in [*WEIGHTS, 'finput-ja-v1.bin', 'finput_zh_prediction.tsv',
                     'finput_japanese_symbols.txt', 'finput_completion_categories.tsv']:
            if not full or not (full/name).is_file():
                (data/name).unlink(missing_ok=True)


if __name__ == '__main__':
    parser = argparse.ArgumentParser()
    parser.add_argument('--out', type=Path, default=Path('build/data'))
    parser.add_argument('--system', type=Path, default=Path('/usr/share/rime-data'))
    parser.add_argument('--full', type=Path, help='original prepared Finput data directory')
    args = parser.parse_args()
    prepare(args.out.resolve(), args.system, args.full)

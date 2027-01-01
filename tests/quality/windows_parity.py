"""Compare the pinned Windows Lua filters with the Linux port on ONE Linux host."""
import argparse
from concurrent.futures import ThreadPoolExecutor
import hashlib
import os
from pathlib import Path
import subprocess
import tempfile

from corpora import DEVELOPMENT, ROOT, rows

REV = '2cf0e2cf18a4b64ee5de753a8eaec2bbb5306787'


def prepare(repo, build, data):
    def read(path):
        return subprocess.check_output(['git', '-C', repo, 'show', f'{REV}:{path}'])

    def verify(path, local):
        if read(path).replace(b'\r\n', b'\n') != local.read_bytes().replace(b'\r\n', b'\n'):
            raise ValueError(f'Windows source mismatch: {path}')

    project = ROOT.parents[1]
    for source, _, _ in DEVELOPMENT:
        verify(f"tests/engine/{source}.tsv", ROOT / f"{source}.tsv")
    for path in (project / 'tools/builders').glob('*.cs'):
        verify('tools/' + path.name, path)
    for path in (project / 'resources/schemas').glob('*.yaml'):
        verify('schemas/' + path.name, path)
        verify('schemas/' + path.name, build / 'data' / path.name)
    for path in (project / 'resources/dicts').glob('*'):
        if path.name != 'basic_ja.tsv':
            verify(('tools/' if path.name.startswith('Japanese') else 'dicts/') + path.name, path)
    for name in ('finput_zh.dict.yaml', 'finput_zh_it.dict.yaml', 'finput_en.tsv'):
        verify('dicts/' + name, build / 'data' / name)
    for name, script in [('finput-zh-v1.safetensors', 'ChineseModel'),
                         ('finput-zh-rerank-v1.safetensors', 'ChineseModel'),
                         ('finput-ja-s9.bin', 'JapaneseReranker')]:
        digest = hashlib.sha256((build / 'data' / name).read_bytes()).hexdigest()
        if digest not in read(f'scripts/Prepare-{script}.ps1').decode('utf-8').lower():
            raise ValueError(f'Unexpected model digest: {name}')
    verify('third_party/shuntelligence/s9.hpp', project / 'third_party/shuntelligence/s9.hpp')
    verify('native/ja_lm.hpp', project / 'core/model/ja_lm.hpp')
    for root in (project / 'resources', build / 'data'):
        verify('lua/finput_zh_correction.lua', root / 'lua/finput_zh_correction.lua')

    (data / 'lua').mkdir(parents=True)
    for path in (build / 'data').iterdir():
        if path.name != 'lua':
            (data / path.name).symlink_to(path)
    names = subprocess.check_output(['git', '-C', repo, 'ls-tree', '--name-only',
                                     REV + ':lua'], text=True).splitlines()
    if set(names) != {p.name for p in (build / 'data/lua').glob('*.lua')}:
        raise ValueError('Lua module inventory differs')
    for name in names:
        if (project / 'resources/lua' / name).read_bytes() != (build / 'data/lua' / name).read_bytes():
            raise ValueError(f'Stale build: {name}')
        source = read('lua/' + name).decode('utf-8').replace('\r\n', '\n')
        # Lua 5.5 loop variables are immutable. Keep Windows relative data/profile paths.
        if name == 'finput_words.lua':
            source = source.replace('for c in stream:iter() do\n    local key = c.start',
                                    'for candidate in stream:iter() do\n    local c = candidate\n    local key = c.start')
        elif name == 'finput_en_lexicon.lua':
            source = source.replace('    line = line:gsub', '    local line = line:gsub')
        (data / 'lua' / name).write_text(source, encoding='utf-8')


def replay(build, data, mode, cases):
    with tempfile.TemporaryDirectory() as folder:
        home = Path(folder)
        (home / 'data').symlink_to(data)
        env = dict(os.environ, HOME=folder, FINPUT_DATA=str(data),
                   FINPUT_PROFILE=str(home / 'profile'), FINPUT_CONFIG=str(home / 'settings.json'))
        result = subprocess.run([build / 'ranking-test', build / 'libfinput-model.so', mode],
                                cwd=home, env=env, input=''.join(cases), encoding='utf-8',
                                stdout=subprocess.PIPE, check=True, timeout=1200)
        output = {}
        for case, line in zip(cases, result.stdout.splitlines(), strict=True):
            key, rank, first = line.split('\t', 2)
            if key != case.split('\t', 1)[0] or not 0 <= int(rank) <= 30:
                raise ValueError(line)
            output[key] = int(rank), first
        return output


def main():
    parser = argparse.ArgumentParser(description=__doc__)
    parser.add_argument('windows', type=Path)
    parser.add_argument('--build', type=Path, default=Path('build/desktop'))
    parser.add_argument('--jobs', type=int, default=4)
    parser.add_argument('--learning-only', action='store_true')
    args = parser.parse_args()
    build = args.build.resolve()
    if args.jobs < 1:
        parser.error('jobs must be positive')
    with tempfile.TemporaryDirectory() as tmp, ThreadPoolExecutor(args.jobs) as pool:
        memory = Path(tmp) / 'windows-memory.lua'
        memory.write_bytes(subprocess.check_output([
            'git', '-C', args.windows, 'show', REV + ':lua/finput_memory.lua']))
        subprocess.run(['lua', ROOT / 'learning_parity.lua', build / 'data/lua', memory],
                       cwd=tmp, env=dict(os.environ, FINPUT_PROFILE=tmp), check=True)
        if args.learning_only:
            return
        reference = Path(tmp) / 'data'
        prepare(args.windows, build, reference)
        for source, language, count in DEVELOPMENT:
            cases = []
            for key, group, domain, kind, context, keys, expected in rows(source):
                row = [key, language or group, kind if language else domain,
                       '' if language else kind, context, keys, expected]
                cases.append('\t'.join(row) + '\n')
            if len(cases) != count:
                raise ValueError(source)
            for mode in ('off', 'on'):
                results = []
                for data in (reference, build / 'data'):
                    parts = [cases[i::args.jobs] for i in range(min(args.jobs, count))]
                    batches = pool.map(lambda part: replay(build, data, mode, part), parts)
                    results.append({k: v for batch in batches for k, v in batch.items()})
                old, new = results
                diff = [k for k in old if old[k] != new[k]]
                path = build / f'parity-{source}-{mode}.tsv'
                with path.open('w', encoding='utf-8') as report:
                    print('id', 'ref_rank', 'ref_first', 'linux_rank', 'linux_first', sep='\t', file=report)
                    for key in sorted(diff):
                        print(key, *old[key], *new[key], sep='\t', file=report)
                print(source, mode, count, 'first changed', sum(old[k][1] != new[k][1] for k in diff),
                      'rank changed', sum(old[k][0] != new[k][0] for k in diff),
                      'worse', sum(0 < old[k][0] < (new[k][0] or 31) for k in diff), flush=True)


if __name__ == '__main__':
    main()

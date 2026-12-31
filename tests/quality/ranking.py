"""Compare reranking on/off with independent, empty learning databases."""
from pathlib import Path
import os
import subprocess
import sys
import tempfile

root = Path(__file__).resolve().parent
runner, lib, suite = sys.argv[1:]
sources = {
    'ranking': [('ranking-cases', None, 60), ('chinese-quality-curated', 'zh', 49),
                ('chinese-blind-4d', 'zh', 19), ('japanese-blind-4d', 'ja', 30)],
    'blind': [('chinese-blind-4d', 'zh', 1000), ('japanese-blind-4d', 'ja', 1000)],
}

baseline = {}
if suite == 'ranking':
    for line in (root / 'baseline.tsv').read_text(encoding='utf-8').splitlines():
        if line.startswith('#'):
            continue
        name, key, off, on = line.split('\t')
        baseline[name, key] = {'off': int(off), 'on': int(on)}

failures = []
for source, language, count in sources[suite]:
    cases = {}
    for line in (root / (source + '.tsv')).read_text(encoding='utf-8-sig').splitlines():
        if not line or line.startswith('#'):
            continue
        key, family, domain, kind, context, keys, expected = line.split('\t')
        lang, category, prefix = (language, kind, '') if language else (family, domain, kind)
        if (not key or key in cases or lang not in ('zh', 'ja') or not category
                or not keys or not keys.isascii() or not all(expected.split('|'))
                or (not language and bool(prefix) != bool(context))):
            raise ValueError(line)
        if suite == 'ranking' and source.endswith('-blind-4d') and (source, key) not in baseline:
            continue
        cases[key] = [key, lang, category, prefix, context, keys, expected]
    if len(cases) != count:
        raise ValueError(f'{source}: expected {count} cases, got {len(cases)}')
    payload = ''.join('\t'.join(row) + '\n' for row in cases.values())
    for mode in ('off', 'on'):
        with tempfile.TemporaryDirectory() as profile:
            result = subprocess.run([runner, lib, mode], input=payload, encoding='utf-8',
                                    stdout=subprocess.PIPE, check=True,
                                    env=dict(os.environ, FINPUT_PROFILE=profile,
                                             FINPUT_CONFIG=profile+'/settings.json'))
        rows = result.stdout.splitlines()
        if len(rows) != count:
            raise RuntimeError(f'{source}: incomplete replay')
        ranks = {}
        for key, line in zip(cases, rows):
            actual, rank, first = line.split('\t', 2)
            if actual != key or not 0 <= int(rank) <= 30:
                raise ValueError(line)
            ranks[key] = int(rank)
            if suite == 'ranking':
                before = baseline[source, key][mode]
                if before and (not ranks[key] or ranks[key] > before):
                    failures.append(f'{source}/{key} {mode}: {before} -> {rank}, '
                                    f'first={first!r}, expected={cases[key][-1]}')
        report = source.replace('-blind-4d', '-regression') if suite == 'ranking' else source
        Path(f'{report}-{mode}.tsv').write_text(result.stdout, encoding='utf-8')
        for lang in sorted({row[1] for row in cases.values()}):
            values = [ranks[k] for k in cases if cases[k][1] == lang]
            print(report, lang, mode, 'top1', values.count(1), 'top30',
                  len(values)-values.count(0), 'of', len(values), flush=True)

if failures:
    raise SystemExit('Rank regressions (0 = missing from top 30):\n' + '\n'.join(failures))

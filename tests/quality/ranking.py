"""Compare reranking on/off with independent, empty learning databases."""
from pathlib import Path
import os
import subprocess
import sys
import tempfile

from corpora import DEVELOPMENT, ROOT, TOTAL, check, rows

runner, lib, suite = sys.argv[1:]
sources = {
    'ranking': [('ranking-cases', None, 60), ('chinese-quality-curated', 'zh', 49),
                ('chinese-blind-4d', 'zh', 19), ('japanese-blind-4d', 'ja', 30)],
    'development': DEVELOPMENT,
    'validation': [('validation', None, TOTAL)],
    'blind': [('blind', None, TOTAL)],
}

check()
baseline = {}
if suite == 'ranking':
    for line in (ROOT / 'baseline.tsv').read_text(encoding='utf-8').splitlines():
        if line.startswith('#'):
            continue
        name, key, off, on = line.split('\t')
        baseline[name, key] = {'off': int(off), 'on': int(on)}

failures = []
for source, language, count in sources[suite]:
    cases = {}
    for key, family, domain, kind, context, keys, expected in rows(source):
        if suite in ('validation', 'blind'):
            lang, category, prefix = family, kind, ''
        elif language:
            lang, category, prefix = language, kind, ''
        else:
            lang, category, prefix = family, domain, kind
            if bool(prefix) != bool(context):
                raise ValueError(key)
        if (not key or key in cases or lang not in ('zh', 'ja') or not category
                or not keys or not keys.isascii() or not all(expected.split('|'))):
            raise ValueError(key)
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
        output = result.stdout.splitlines()
        if len(output) != count:
            raise RuntimeError(f'{source}: incomplete replay')
        ranks = {}
        for key, line in zip(cases, output):
            actual, rank, first = line.split('\t', 2)
            if actual != key or not 0 <= int(rank) <= 30:
                raise ValueError("Invalid replay result")
            ranks[key] = int(rank)
            if suite == 'ranking':
                before = baseline[source, key][mode]
                if before and (not ranks[key] or ranks[key] > before):
                    failures.append(f'{source}/{key} {mode}: {before} -> {rank}, '
                                    f'first={first!r}, expected={cases[key][-1]}')
        report = source.replace('-blind-4d', '-regression') if suite == 'ranking' else source
        if suite != 'blind':
            Path(f'{report}-{mode}.tsv').write_text(result.stdout, encoding='utf-8')
        for lang in sorted({row[1] for row in cases.values()}):
            categories = ['all']
            if suite in ('validation', 'blind'):
                categories += sorted({row[2] for row in cases.values() if row[1] == lang})
            for category in categories:
                values = [ranks[k] for k, row in cases.items()
                          if row[1] == lang and category in ('all', row[2])]
                print(report, lang, mode, category, 'top1', values.count(1), 'top30',
                      len(values)-values.count(0), 'of', len(values), flush=True)
            if lang == 'zh':
                typos = [ranks[k] for k, row in cases.items()
                         if row[1] == lang and row[2] in ('typo', 'swap', 'omission')]
                if typos:
                    print(report, lang, mode, 'typo target top5',
                          sum(1 <= r <= 5 for r in typos), 'of', len(typos), flush=True)

if failures:
    raise SystemExit('Rank regressions (0 = missing from top 30):\n' + '\n'.join(failures))

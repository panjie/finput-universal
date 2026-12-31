"""Check suite selection and output isolation without evaluating held-out inputs."""
from pathlib import Path
import subprocess
import sys
import tempfile
from unittest.mock import patch

import corpora

corpora.check()

# Reintroduce a validation item under different punctuation in a copied row.
original = corpora.rows
sample = next(original('validation'))
for index in (2, 5, 6):
    def contaminated(name):
        data = list(original(name))
        if name == 'blind':
            data[0][index] = '[' + sample[index] + ']'
        return data

    with patch.object(corpora, 'rows', contaminated):
        try:
            corpora.check()
        except ValueError as error:
            if 'overlap' not in str(error):
                raise
        else:
            raise AssertionError('cross-split overlap was accepted')

with tempfile.TemporaryDirectory() as tmp:
    folder = Path(tmp)
    runner = folder / 'mock'
    runner.write_text("""#!/usr/bin/env python3
import sys
for line in sys.stdin:
    print(line.split('\\t')[0], 1, 'mock-candidate', sep='\\t')
""", encoding='utf-8')
    runner.chmod(0o700)
    for suite in ('blind', 'validation', 'development'):
        result = subprocess.run([sys.executable, corpora.ROOT / 'ranking.py', runner, '-', suite],
                                cwd=folder, capture_output=True, text=True, check=True)
        if 'mock-candidate' in result.stdout + result.stderr:
            raise AssertionError('candidate leaked to console')
        if suite == 'blind' and list(folder.glob('*.tsv')):
            raise AssertionError('blind suite wrote individual results')
        sources = corpora.DEVELOPMENT if suite == 'development' else [(suite, None, corpora.TOTAL)]
        for name, _, count in sources:
            for mode in ('off', 'on'):
                if name == 'blind':
                    for lang, groups in corpora.COUNTS.items():
                        n = sum(groups.values())
                        if f'blind {lang} {mode} all top1 {n} top30 {n} of {n}' not in result.stdout:
                            raise AssertionError('missing blind summary')
                elif len((folder / f'{name}-{mode}.tsv').read_text().splitlines()) != count:
                    raise AssertionError('incorrect report size')

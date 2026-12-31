"""Validate split boundaries without running the engine or reporting answers."""
from collections import Counter
from pathlib import Path
import unicodedata

ROOT = Path(__file__).resolve().parent
DEVELOPMENT = [('ranking-cases', None, 60), ('chinese-quality-curated', 'zh', 49),
               ('chinese-blind-4d', 'zh', 1000), ('japanese-blind-4d', 'ja', 1000)]
COUNTS = {'zh': {'full': 24, 'initials': 12, 'mixed-pinyin': 24, 'swap': 18, 'omission': 18},
          'ja': {'sentence': 16, 'context': 8, 'quoted': 8}}
TOTAL = sum(sum(counts.values()) for counts in COUNTS.values())


def rows(name):
    for line in (ROOT / (name + '.tsv')).read_text(encoding='utf-8-sig').splitlines():
        if line and not line.startswith('#'):
            yield line.split('\t')


def normalized(value):
    return ''.join(c for c in unicodedata.normalize('NFKC', value).casefold()
                   if c.isalnum())


def check():
    seen = {}

    def register(split, lang, family, keys, expected):
        for field, value in [('family', family), ('input', keys),
                             *(('answer', v) for v in expected.split('|'))]:
            token = lang, field, normalized(value)
            if not token[-1]:
                raise ValueError(f'{split}: empty {field}')
            previous = seen.setdefault(token, split)
            if previous != split:
                raise ValueError(f'{lang} {field} overlap between {previous} and {split}')

    for name, language, count in DEVELOPMENT:
        data = list(rows(name))
        if len(data) != count:
            raise ValueError(name)
        for key, group, _, _, _, keys, expected in data:
            register('development', language or group, group if language else key, keys, expected)

    for split in ('validation', 'blind'):
        counts = {lang: Counter() for lang in COUNTS}
        ids, inputs = set(), set()
        for key, lang, family, kind, context, keys, expected in rows(split):
            item = lang, context, keys
            if (not key or key in ids or item in inputs or lang not in counts
                    or not keys.isascii() or not keys.isprintable()
                    or bool(context) != (kind in ('quoted', 'context'))):
                raise ValueError(f'{split}: invalid or duplicate case')
            ids.add(key)
            inputs.add(item)
            register(split, lang, family, keys, expected)
            counts[lang][kind] += 1
        if counts != COUNTS:
            raise ValueError(f'{split}: unexpected category counts {counts}')


if __name__ == '__main__':
    check()

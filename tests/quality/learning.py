"""Check persistence across CLI restarts, including the learning opt-out."""
from pathlib import Path
import json
import os
import subprocess
import sys
import tempfile


def run(keys, *expected):
    result = subprocess.run([sys.argv[1]], input=keys, encoding='utf-8',
                            capture_output=True, check=True, env=env)
    if result.stderr:
        raise RuntimeError(result.stderr)
    remaining = result.stdout.splitlines()
    for line in expected:
        if line not in remaining:
            raise AssertionError(f'{line!r} missing from {result.stdout!r}')
        remaining = remaining[remaining.index(line)+1:]


for enabled in (False, True):
    with tempfile.TemporaryDirectory() as profile:
        config = Path(profile) / 'settings.json'
        env = dict(os.environ, FINPUT_PROFILE=profile, FINPUT_CONFIG=str(config))
        config.write_text(json.dumps(dict(PersonalLearning=enabled, CandidateRerank=False)))
        run('hecha\n:2\n:ja\nkikai\n:2\n', '1. 喝茶', '2. 核查', 'commit 核查',
            '1. 機会', '2. 機械', 'commit 機械')
        # Re-enable reading to detect accidental writes while learning was off.
        config.write_text(json.dumps(dict(PersonalLearning=True, CandidateRerank=False)))
        run('hecha\n:ja\nkikai\n', '1. 核查' if enabled else '1. 喝茶',
            '1. 機械' if enabled else '1. 機会')

        if enabled:
            run('hecha\n:forget\n:esc\n:ja\nkikai\n:forget\n:esc\n',
                '1. 核查', '1. 機械')
            run('hecha\n:ja\nkikai\n', '1. 喝茶', '1. 機会')

with tempfile.TemporaryDirectory() as profile:
    env = dict(os.environ, FINPUT_PROFILE=profile, FINPUT_CONFIG=profile+'/settings.json')
    (Path(profile) / 'rime.lua').write_bytes(Path(__file__).with_name('memory.lua').read_bytes())
    run('hecha\n:ja\nkikai\n', '1. 喝茶', '2. 核查', '1. 機会', '2. 機械')
    if not (Path(profile) / 'memory-test.ok').exists():
        raise AssertionError('Lua memory regression did not finish')

with tempfile.TemporaryDirectory() as profile:
    env = dict(os.environ, FINPUT_PROFILE=profile, FINPUT_CONFIG=profile+'/settings.json')
    run('vvabcvvshijie\n:space\n:zh\nkaifavv1.0vvbanben\n:space\n',
        'commit abc世界', 'commit 开发1.0版本')
    run(':ja\nkaerinihonwokatta\n:space\n:enter\n',
        '1. 帰りに本を買った', 'commit 帰りに本を買った')

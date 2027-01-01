"""Offline release discovery, build staging, activation and failure recovery."""
import importlib.util
from pathlib import Path
import os
import subprocess as sp
import tempfile
from unittest.mock import patch

spec = importlib.util.spec_from_file_location('updates', Path(__file__).resolve().parents[1] / 'scripts/auto-update.py')
updates = importlib.util.module_from_spec(spec)
spec.loader.exec_module(updates)
assert updates.latest('') is None
refs = '\n'.join('a' * 40 + '\trefs/tags/' + name
                 for name in ('v2.1.0', 'v2.10.1', 'v3.0.0-dev', 'v3.0.0^{}', 'v12.0.0/extra'))
assert updates.latest(refs)[0] == 'v2.10.1'

with tempfile.TemporaryDirectory() as tmp:
    base = Path(tmp)
    updates.PREFIX = base / 'installed'
    updates.UNITS = base / 'units'
    tools = base / 'tools'
    tools.mkdir()
    os.environ.update(HOME=tmp, XDG_CACHE_HOME=tmp, PATH=str(tools) + ':' + os.environ['PATH'],
                      GIT_CONFIG_NOSYSTEM='1', GIT_CONFIG_GLOBAL='/dev/null')
    for name, script in {
        'systemctl': """echo "$*" >> "$HOME/log"
if [ "$2" = start ] && [ -f "$HOME/fail" ]; then
    rm "$HOME/fail"
    exit 1
fi""",
        'pgrep': 'test -f "$HOME/busy"',
        'fcitx5-remote': 'echo finput-ja',
    }.items():
        tool = tools / name
        tool.write_text('#!/bin/sh\n' + script + '\n')
        tool.chmod(0o700)

    repo = base / 'remote'
    repo.mkdir()
    updates.REMOTE = str(repo)
    (repo / 'CMakeLists.txt').write_text("""cmake_minimum_required(VERSION 3.20)
project(finput VERSION 1.0.0 LANGUAGES NONE)
enable_testing()
add_test(NAME smoke COMMAND ${CMAKE_COMMAND} -E true)
install(PROGRAMS ok DESTINATION bin RENAME finput-cli)
install(PROGRAMS ok DESTINATION bin RENAME finput-engine)
install(PROGRAMS ok DESTINATION bin RENAME finput-settings)
install(PROGRAMS ok DESTINATION bin RENAME finput-candidates)
install(PROGRAMS ok DESTINATION lib/fcitx5 RENAME libfinput.so)
""")
    (repo / 'ok').write_text('#!/bin/sh\nexit 0\n')
    def git(*args):
        sp.run(['git', '-C', repo, *args], check=True)
    git('init', '-q')
    git('add', '.')
    git('-c', 'user.name=Test', '-c', 'user.email=test@example.invalid', 'commit', '-qm', 'fixture')
    git('tag', 'v1.0.0')
    updates.PREFIX.mkdir()
    updates.build(base / 'initial', 'v1.0.0', updates.latest(updates.output(
        'git', 'ls-remote', '--tags', '--refs', repo))[1], base, updates.PREFIX)
    (updates.PREFIX / '.finput-release').write_text('v0.1.0')
    for name in ('finput_zh_zi.dict.yaml', 'finput_zh_wanxiang.dict.yaml',
                 'finput_japanese.dict.yaml', 'finput-ja-v1.bin', 'finput-ja-s9.bin',
                 'finput-zh-v1.safetensors', 'finput-zh-rerank-v1.safetensors'):
        (base / name).touch()
    updates.enable(base)
    assert 'Persistent=true' in (updates.UNITS / updates.TIMER).read_text()
    updates.update(base, True)
    assert updates.current() == 'v0.1.0'
    (base / 'busy').touch()
    try:
        updates.update(base, False)
    except RuntimeError as error:
        assert 'Close Finput' in str(error)
    else:
        raise AssertionError('Busy session should defer the update')
    assert not list(base.glob('.finput-backup-*'))
    (base / 'busy').unlink()
    (base / 'fail').touch()
    try:
        updates.update(base, False)
    except sp.CalledProcessError:
        assert not (base / 'fail').exists()
    else:
        raise AssertionError('Service start failure was ignored')
    assert updates.current() == 'v0.1.0'
    updates.update(base, False)
    assert updates.current() == 'v1.0.0'
    with patch.object(updates, 'build', side_effect=AssertionError('unexpected rebuild')):
        updates.update(base, False)
    old = next(p for p in base.glob('.finput-backup-*')
               if (p / '.finput-release').read_text() == 'v0.1.0')
    updates.switch(old)
    assert updates.current() == 'v0.1.0'

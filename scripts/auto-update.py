#!/usr/bin/env python3
"""Opt-in release updates for the per-user Finput installation on Omarchy."""
import argparse
import fcntl
import os
from pathlib import Path
import re
import shutil
import subprocess as sp
import tempfile
import time

ROOT = Path(__file__).resolve().parents[1]
REMOTE = 'https://github.com/panjie/finput-universal.git'
PREFIX = Path.home() / '.local/opt/finput'
STATE = Path(os.getenv('XDG_STATE_HOME') or Path.home() / '.local/state') / 'finput'
UNITS = Path(os.getenv('XDG_CONFIG_HOME') or Path.home() / '.config') / 'systemd/user'
SERVICE = 'omarchy-fcitx5.service'
TIMER = 'finput-update.timer'
TAG = re.compile(r'v(0|[1-9]\d*)\.(0|[1-9]\d*)\.(0|[1-9]\d*)', re.ASCII)


def run(*args, **kwargs):
    return sp.run(args, check=True, **kwargs)


def output(*args):
    return run(*args, stdout=sp.PIPE, text=True, timeout=60).stdout.strip()


def version(tag):
    match = TAG.fullmatch(tag)
    if not match:
        raise ValueError(f'Invalid version {tag!r}')
    return tuple(map(int, match.groups()))


def latest(refs):
    tags = {}
    for line in refs.splitlines():
        oid, ref = line.split()
        tag = ref.removeprefix('refs/tags/')
        if TAG.fullmatch(tag) and re.fullmatch('[0-9a-f]{40}', oid):
            tags[tag] = oid
    if tags:
        tag = max(tags, key=version)
        return tag, tags[tag]


def current():
    marker = PREFIX / '.finput-release'
    if marker.exists():
        return marker.read_text().strip()
    installed = PREFIX / 'share/finput/finput-version'
    if installed.is_file():
        return installed.read_text().strip()
    return 'v' + re.search(r'project\(finput VERSION ([0-9.]+)', (ROOT / 'CMakeLists.txt').read_text())[1]


def validate(prefix):
    for rel in ('bin/finput-cli', 'bin/finput-settings', 'bin/finput-candidates',
                'bin/finput-engine', 'lib/fcitx5/libfinput.so'):
        if not os.access(prefix / rel, os.X_OK):
            raise RuntimeError(f'Incomplete user installation: {prefix / rel}')
    with tempfile.TemporaryDirectory() as tmp:
        env = dict(os.environ, FINPUT_DATA=str(prefix / 'share/finput'),
                   FINPUT_PROFILE=tmp + '/profile', FINPUT_CONFIG=tmp + '/settings.json')
        run(prefix / 'bin/finput-cli', '--models', env=env, timeout=30)


def build(source, tag, oid, data, destination):
    run('git', 'init', '-q', source)
    run('git', '-C', source, 'fetch', '--depth=1', '--no-tags', REMOTE,
        f'refs/tags/{tag}:refs/tags/{tag}', timeout=300)
    if output('git', '-C', source, 'rev-parse', 'refs/tags/' + tag) != oid:
        raise RuntimeError('Release tag changed during download')
    run('git', '-C', source, 'checkout', '--detach', 'refs/tags/' + tag)
    out = source / 'build/desktop'
    run('cmake', '-S', source, '-B', out, '-DCMAKE_BUILD_TYPE=Release',
        '-DCMAKE_INSTALL_PREFIX=' + str(PREFIX), '-DCMAKE_INSTALL_LIBDIR=lib',
        '-DFINPUT_FULL_DATA=' + str(data), '-DBUILD_TESTING=ON')
    run('cmake', '--build', out, '--parallel', '2')
    run('ctest', '--test-dir', out, '--no-tests=error', '--output-on-failure')
    run('cmake', '--install', out, '--prefix', destination)
    (destination / '.finput-release').write_text(tag + '\n')


def require_idle():
    run('systemctl', '--user', 'is-active', '--quiet', SERVICE)
    if sp.run(['pgrep', '-u', str(os.getuid()), '-x', 'finput-settings|finput-voice']).returncode != 1:
        raise RuntimeError('Close Finput settings, dictation or immersive editor before updating')


def switch(other):
    # Atomic exchange on one filesystem. Never delete the old prefix.
    if PREFIX.is_symlink() or other.is_symlink() or PREFIX.parent != other.parent:
        raise RuntimeError('Expected sibling installation directories')
    validate(other)
    require_idle()
    mode = output('fcitx5-remote', '-n')
    exchange = ('mv', '--exchange', '--no-copy', '-T', PREFIX, other)
    swapped = False
    try:
        run('systemctl', '--user', 'stop', SERVICE)
        run(*exchange)
        swapped = True
        run('systemctl', '--user', 'start', SERVICE)
        for _ in range(30):
            time.sleep(.2)
            if sp.run(['fcitx5-remote', '-n'], stdout=sp.DEVNULL, timeout=3).returncode == 0:
                break
        else:
            raise RuntimeError('Fcitx did not become ready')
        run('systemctl', '--user', 'is-active', '--quiet', SERVICE)
        validate(PREFIX)
        if mode in ('finput', 'finput-ja', 'finput-en'):
            run('fcitx5-remote', '-s', mode, timeout=5)
    except BaseException:
        if swapped:
            sp.run(['systemctl', '--user', 'stop', SERVICE])
            run(*exchange)
        run('systemctl', '--user', 'start', SERVICE)
        raise
    print(f'Backup: {other}')


def enable(data):
    validate(PREFIX)
    for name in ('finput_zh_zi.dict.yaml', 'finput_zh_wanxiang.dict.yaml',
                 'finput_japanese.dict.yaml', 'finput-ja-v1.bin', 'finput-ja-s9.bin',
                 'finput-zh-v1.safetensors', 'finput-zh-rerank-v1.safetensors'):
        if not (data / name).is_file():
            raise RuntimeError(f'Missing prepared resource: {data / name}')
    def quote(path):
        value = str(path)
        if any(ord(c) < 32 for c in value):
            raise ValueError('Invalid path')
        return '"' + value.replace('\\', '\\\\').replace('"', '\\"').replace('%', '%%') + '"'
    UNITS.mkdir(parents=True, exist_ok=True)
    (UNITS / 'finput-update.service').write_text(f"""[Unit]
Description=Build and install stable Finput releases
[Service]
Type=oneshot
ExecStart=:/usr/bin/python3 {quote(Path(__file__).resolve())} run --data {quote(data)}
TimeoutStartSec=1h
Nice=10
NoNewPrivileges=true
Environment=GIT_TERMINAL_PROMPT=0
""")
    (UNITS / TIMER).write_text("""[Unit]
Description=Check for Finput releases every day
[Timer]
OnCalendar=*-*-* 04:00:00
RandomizedDelaySec=20min
Persistent=true
[Install]
WantedBy=timers.target
""")
    run('systemctl', '--user', 'daemon-reload')
    run('systemctl', '--user', 'enable', '--now', TIMER)


def update(data, check_only):
    release = latest(output('git', 'ls-remote', '--tags', '--refs', REMOTE, 'v*'))
    if not release or version(release[0]) <= version(current()):
        print('No newer stable tag')
        return
    tag, oid = release
    print(current(), '->', tag, oid, flush=True)
    if check_only:
        return
    require_idle()
    validate(PREFIX)
    if not data.is_dir():
        raise RuntimeError(f'Missing prepared resources: {data}')
    cache = Path(os.getenv('XDG_CACHE_HOME') or Path.home() / '.cache') / 'finput'
    cache.mkdir(parents=True, exist_ok=True)
    with tempfile.TemporaryDirectory(prefix='finput-build-', dir=cache) as tmp:
        destination = Path(tempfile.mkdtemp(prefix='.finput-backup-', dir=PREFIX.parent))
        try:
            build(Path(tmp), tag, oid, data, destination)
            validate(destination)
        except BaseException:
            shutil.rmtree(destination)
            raise
        # From this point the directory may contain the live installation.
        switch(destination)


def main():
    parser = argparse.ArgumentParser(description=__doc__)
    parser.add_argument('action', choices=['check', 'run', 'enable', 'disable', 'rollback'])
    parser.add_argument('--data', type=Path, default=ROOT / 'build/full-input')
    parser.add_argument('--backup', type=Path)
    args = parser.parse_args()
    if args.action == 'disable':
        run('systemctl', '--user', 'disable', '--now', TIMER)
        return
    if args.action == 'enable':
        enable(args.data.resolve())
        return
    if args.action == 'check':
        update(args.data, True)
        return
    locks = STATE / 'backups'
    locks.mkdir(parents=True, exist_ok=True)
    with (locks / '.update.lock').open('a') as lock:
        fcntl.flock(lock, fcntl.LOCK_EX | fcntl.LOCK_NB)
        if args.action == 'rollback':
            if not args.backup or not args.backup.name.startswith('.finput-backup-'):
                parser.error('Pass --backup with a trusted Finput backup directory')
            if sp.run(['systemctl', '--user', 'is-enabled', '--quiet', TIMER]).returncode == 0:
                run('systemctl', '--user', 'disable', '--now', TIMER)
            switch(args.backup.absolute())
        else:
            update(args.data.resolve(), False)


if __name__ == '__main__':
    main()

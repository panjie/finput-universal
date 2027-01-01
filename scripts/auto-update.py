#!/usr/bin/env python3
"""GitHub Release updater for the per-user Finput installation on Linux."""
import argparse
import fcntl
import hashlib
import json
import os
from pathlib import Path
import platform
import re
import shutil
import signal
import stat
import subprocess as sp
import sys
import tarfile
import tempfile
import time
import urllib.error
from urllib.parse import urlparse
import urllib.request

ROOT = Path(__file__).resolve().parents[1]
REPO = 'panjie/finput-universal'
API_URL = f'https://api.github.com/repos/{REPO}/releases/latest'
TRUSTED_HOSTS = {
    'api.github.com',
    'github.com',
    'objects.githubusercontent.com',
    'release-assets.githubusercontent.com',
}
PREFIX = Path.home() / '.local/opt/finput'
STATE = Path(os.getenv('XDG_STATE_HOME') or Path.home() / '.local/state') / 'finput'
UNITS = Path(os.getenv('XDG_CONFIG_HOME') or Path.home() / '.config') / 'systemd/user'
SERVICE = 'omarchy-fcitx5.service'
TIMER = 'finput-update.timer'
TAG = re.compile(r'v(0|[1-9]\d*)\.(0|[1-9]\d*)\.(0|[1-9]\d*)', re.ASCII)
SHA256_RE = re.compile(r'^[0-9a-f]{64}$')
USER_AGENT = 'Finput-Updater/1.0'
ALLOWED_TOP_DIRS = ('bin', 'lib', 'share')
ARCH_META = {'.PKGINFO', '.BUILDINFO', '.MTREE', '.INSTALL'}


class CancelledError(RuntimeError):
    pass


def _handle_term(_signum, _frame):
    raise CancelledError('cancelled')


def run(*args, **kwargs):
    return sp.run(args, check=True, **kwargs)


def output(*args):
    return run(*args, stdout=sp.PIPE, text=True, timeout=60).stdout.strip()


def version(tag):
    match = TAG.fullmatch(tag)
    if not match:
        raise ValueError(f'Invalid version {tag!r}')
    return tuple(map(int, match.groups()))


def is_trusted_url(url, allow_local=False):
    parsed = urlparse(url)
    if allow_local and parsed.scheme == 'http' and parsed.hostname in ('127.0.0.1', 'localhost'):
        return True
    return parsed.scheme == 'https' and (parsed.hostname or '').lower() in TRUSTED_HOSTS


def fetch_bytes(url, allow_local=False, timeout=30):
    if not is_trusted_url(url, allow_local=allow_local):
        raise RuntimeError(f'Untrusted release URL: {url}')
    req = urllib.request.Request(url, headers={
        'User-Agent': USER_AGENT,
        'Accept': 'application/vnd.github+json',
    })
    with urllib.request.urlopen(req, timeout=timeout) as resp:
        final_url = resp.geturl()
        if not is_trusted_url(final_url, allow_local=allow_local):
            raise RuntimeError(f'Untrusted redirect URL: {final_url}')
        return resp.read()


def emit_progress(enabled, phase, *fields):
    if enabled:
        rest = ' '.join(str(f) for f in fields)
        print(f'PROGRESS {phase}' + (f' {rest}' if rest else ''), flush=True)


def download_file(url, destination, allow_local=False, timeout=180, progress=False):
    if not is_trusted_url(url, allow_local=allow_local):
        raise RuntimeError(f'Untrusted download URL: {url}')
    req = urllib.request.Request(url, headers={'User-Agent': USER_AGENT})
    with urllib.request.urlopen(req, timeout=timeout) as resp, destination.open('wb') as out:
        final_url = resp.geturl()
        if not is_trusted_url(final_url, allow_local=allow_local):
            raise RuntimeError(f'Untrusted redirect URL: {final_url}')
        total = int(resp.headers.get('Content-Length') or 0)
        received = 0
        last_pct = -1
        emit_progress(progress, 'downloading', 0, 0, total)
        while True:
            chunk = resp.read(65536)
            if not chunk:
                break
            out.write(chunk)
            received += len(chunk)
            pct = min(100, int(received * 100 / total)) if total > 0 else 0
            if pct != last_pct:
                last_pct = pct
                emit_progress(progress, 'downloading', pct, received, total)


def sha256_file(path):
    h = hashlib.sha256()
    with path.open('rb') as src:
        for block in iter(lambda: src.read(1024 * 1024), b''):
            h.update(block)
    return h.hexdigest()


def parse_checksums(text):
    sums = {}
    for line in text.splitlines():
        line = line.strip()
        if not line or line.startswith('#'):
            continue
        parts = line.split(None, 1)
        if len(parts) != 2:
            continue
        digest = parts[0].lower()
        name = Path(parts[1].strip().lstrip('*')).name
        if SHA256_RE.fullmatch(digest) and name:
            sums[name] = digest
    return sums


def select_linux_asset(release, arch=None):
    if not isinstance(release, dict):
        return None
    if release.get('draft') or release.get('prerelease'):
        return None
    tag = (release.get('tag_name') or '').strip()
    if not TAG.fullmatch(tag):
        return None
    machine = arch or platform.machine()

    assets = release.get('assets') or []
    by_name = {a.get('name', ''): a for a in assets if isinstance(a, dict) and a.get('name')}

    chosen = None
    if machine == 'x86_64':
        patterns = (
            re.compile(r'^finput(?:-[v0-9.]+)?-linux-x86_64\.tar\.(?:zst|gz|xz)$'),
            re.compile(r'^fcitx5-finput-.*-x86_64\.pkg\.tar\.zst$'),
        )
        for pat in patterns:
            matches = sorted(name for name in by_name if pat.fullmatch(name))
            if matches:
                chosen = by_name[matches[0]]
                break

    checksum_asset = None
    inline_digest = ''
    if chosen:
        checksum_asset = (
            by_name.get(chosen['name'] + '.sha256')
            or by_name.get('SHA256SUMS')
            or by_name.get('SHA256SUMS.txt')
        )
        raw_digest = chosen.get('digest') or ''
        if isinstance(raw_digest, str) and raw_digest.lower().startswith('sha256:'):
            cand = raw_digest.split(':', 1)[1].strip().lower()
            if SHA256_RE.fullmatch(cand):
                inline_digest = cand

    return {
        'tag': tag,
        'release_name': (release.get('name') or tag).strip(),
        'release_notes': (release.get('body') or '').strip(),
        'release_url': (release.get('html_url') or f'https://github.com/{REPO}/releases/tag/{tag}').strip(),
        'name': chosen['name'] if chosen else '',
        'size': int(chosen.get('size') or 0) if chosen else 0,
        'url': (chosen.get('browser_download_url') or '') if chosen else '',
        'checksum_url': checksum_asset.get('browser_download_url') if checksum_asset else '',
        'digest': inline_digest,
    }


def fetch_latest_release(api_url=None):
    url = api_url or os.getenv('FINPUT_UPDATE_API') or API_URL
    allow_local = urlparse(url).hostname in ('127.0.0.1', 'localhost')
    try:
        raw = fetch_bytes(url, allow_local=allow_local)
    except urllib.error.HTTPError as exc:
        if exc.code == 404:
            return None, allow_local
        raise
    payload = json.loads(raw.decode('utf-8'))
    return select_linux_asset(payload), allow_local


def current():
    marker = PREFIX / '.finput-release'
    if marker.exists():
        return marker.read_text().strip()
    installed = PREFIX / 'share/finput/finput-version'
    if installed.is_file():
        return installed.read_text().strip()
    sibling_ver = Path(__file__).resolve().parents[1] / 'share/finput/finput-version'
    if sibling_ver.is_file():
        return sibling_ver.read_text().strip()
    ver_file = ROOT / 'VERSION'
    if ver_file.is_file():
        return 'v' + ver_file.read_text().strip().lstrip('v')
    cmake = ROOT / 'CMakeLists.txt'
    if cmake.is_file():
        match = re.search(r'project\(finput VERSION ([0-9.]+)', cmake.read_text())
        if match:
            return 'v' + match[1]
    return 'v0.1.0'


def can_self_update(release):
    if not release or not release.get('name') or not release.get('url'):
        return False
    if not release.get('checksum_url') and not release.get('digest'):
        return False
    return PREFIX.is_dir() and not PREFIX.is_symlink() and os.access(PREFIX / 'bin/finput-cli', os.X_OK)


def validate(prefix):
    for rel in ('bin/finput-cli', 'bin/finput-settings', 'bin/finput-candidates',
                'bin/finput-engine', 'lib/fcitx5/libfinput.so'):
        if not os.access(prefix / rel, os.X_OK):
            raise RuntimeError(f'Incomplete user installation: {prefix / rel}')
    with tempfile.TemporaryDirectory() as tmp:
        env = dict(os.environ, FINPUT_DATA=str(prefix / 'share/finput'),
                   FINPUT_PROFILE=tmp + '/profile', FINPUT_CONFIG=tmp + '/settings.json')
        run(prefix / 'bin/finput-cli', '--models', env=env, timeout=30)


def normalize_member_path(raw_name):
    if not raw_name or raw_name.startswith('/'):
        raise RuntimeError(f'Unsafe archive path: {raw_name!r}')
    parts = [p for p in Path(raw_name).parts if p not in ('', '.')]
    if not parts:
        return None
    if any(p == '..' for p in parts):
        raise RuntimeError(f'Path traversal in archive: {raw_name!r}')
    if parts[0] in ARCH_META:
        return None
    if parts[0] in ('usr', 'finput'):
        parts = parts[1:]
    if not parts:
        return None
    if parts[0] not in ALLOWED_TOP_DIRS:
        return None
    return Path(*parts)


def extract_release_archive(archive_path, destination, tmp_dir):
    tar_path = archive_path
    if archive_path.name.endswith('.tar.zst'):
        tar_path = tmp_dir / 'release.tar'
        with tar_path.open('wb') as out:
            run('zstd', '-dc', str(archive_path), stdout=out, timeout=180)

    dest_root = destination.resolve()
    with tarfile.open(tar_path, 'r:*') as tf:
        for member in tf.getmembers():
            rel = normalize_member_path(member.name)
            if rel is None:
                continue
            target = (dest_root / rel).resolve(strict=False)
            if dest_root != target and dest_root not in target.parents:
                raise RuntimeError(f'Archive entry escapes destination: {member.name!r}')
            if member.isdir():
                target.mkdir(parents=True, exist_ok=True)
            elif member.isfile():
                target.parent.mkdir(parents=True, exist_ok=True)
                with tf.extractfile(member) as src, target.open('wb') as dst:
                    shutil.copyfileobj(src, dst, 1024 * 1024)
                mode = stat.S_IMODE(member.mode) or 0o644
                os.chmod(target, mode)
            elif member.issym():
                link_target = member.linkname
                if not link_target or link_target.startswith('/'):
                    raise RuntimeError(f'Unsafe symlink in archive: {member.name!r} -> {link_target!r}')
                resolved_link = (target.parent / link_target).resolve(strict=False)
                if dest_root != resolved_link and dest_root not in resolved_link.parents:
                    raise RuntimeError(f'Symlink escapes destination: {member.name!r} -> {link_target!r}')
                target.parent.mkdir(parents=True, exist_ok=True)
                if target.exists() or target.is_symlink():
                    target.unlink()
                os.symlink(link_target, target)
            else:
                raise RuntimeError(f'Unsupported archive entry type: {member.name!r}')

    cli = dest_root / 'bin/finput-cli'
    engine = dest_root / 'bin/finput-engine'
    if cli.is_file() and not engine.exists() and not engine.is_symlink():
        os.symlink('finput-cli', engine)

    old_data = PREFIX / 'share/finput'
    new_data = dest_root / 'share/finput'
    if old_data.is_dir() and new_data.is_dir():
        for entry in old_data.iterdir():
            dst = new_data / entry.name
            if dst.exists() or dst.is_symlink():
                continue
            if entry.is_dir():
                shutil.copytree(entry, dst, symlinks=True)
            elif entry.is_file():
                shutil.copy2(entry, dst)


def stage_release(release, destination, allow_local=False, progress=False):
    if not release.get('name') or not release.get('url'):
        raise RuntimeError(f"Release {release['tag']} has no Linux x86_64 package")
    with tempfile.TemporaryDirectory(prefix='finput-dl-', dir=destination.parent) as tmp_str:
        tmp = Path(tmp_str)
        expected_sha = release['digest']
        if release['checksum_url']:
            sums = parse_checksums(fetch_bytes(release['checksum_url'], allow_local=allow_local).decode('utf-8'))
            if release['name'] not in sums:
                raise RuntimeError(f"Checksum for {release['name']} missing in release SHA256SUMS")
            expected_sha = sums[release['name']]
        if not expected_sha:
            raise RuntimeError(f"Release {release['tag']} has no SHA-256 digest for {release['name']}")

        archive = tmp / release['name']
        download_file(release['url'], archive, allow_local=allow_local, progress=progress)
        emit_progress(progress, 'verifying')
        actual_sha = sha256_file(archive)
        if actual_sha != expected_sha:
            raise RuntimeError(f"SHA-256 mismatch for {release['name']}: {actual_sha} != {expected_sha}")

        emit_progress(progress, 'extracting')
        extract_release_archive(archive, destination, tmp)
        (destination / '.finput-release').write_text(release['tag'] + '\n')


def require_idle(wait_settings=False):
    run('systemctl', '--user', 'is-active', '--quiet', SERVICE)
    if wait_settings:
        deadline = time.monotonic() + 10.0
        while time.monotonic() < deadline:
            if sp.run(['pgrep', '-u', str(os.getuid()), '-x', 'finput-settings']).returncode == 1:
                break
            time.sleep(0.15)
    if sp.run(['pgrep', '-u', str(os.getuid()), '-x', 'finput-settings|finput-voice|finput-asr']).returncode != 1:
        raise RuntimeError('Close Finput settings, dictation or immersive editor before updating')


def switch(other, wait_settings=False):
    # Atomic exchange on one filesystem. Never delete the old prefix.
    if PREFIX.is_symlink() or other.is_symlink() or PREFIX.parent != other.parent:
        raise RuntimeError('Expected sibling installation directories')
    validate(other)
    require_idle(wait_settings=wait_settings)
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
    print(f'Backup: {other}', flush=True)


def enable():
    validate(PREFIX)
    def quote(path):
        value = str(path)
        if any(ord(c) < 32 for c in value):
            raise ValueError('Invalid path')
        return '"' + value.replace('\\', '\\\\').replace('"', '\\"').replace('%', '%%') + '"'
    UNITS.mkdir(parents=True, exist_ok=True)
    (UNITS / 'finput-update.service').write_text(f"""[Unit]
Description=Install stable Finput GitHub Releases
[Service]
Type=oneshot
ExecStart=:/usr/bin/python3 {quote(Path(__file__).resolve())} run
TimeoutStartSec=10min
Nice=10
NoNewPrivileges=true
""")
    (UNITS / TIMER).write_text("""[Unit]
Description=Check for Finput GitHub Releases every day
[Timer]
OnCalendar=*-*-* 04:00:00
RandomizedDelaySec=20min
Persistent=true
[Install]
WantedBy=timers.target
""")
    run('systemctl', '--user', 'daemon-reload')
    run('systemctl', '--user', 'enable', '--now', TIMER)


def check_info(api_url=None):
    cur = current()
    release, allow_local = fetch_latest_release(api_url)
    has_update = bool(release and version(release['tag']) > version(cur))
    info = {
        'has_update': has_update,
        'current_version': cur.lstrip('v'),
        'latest_version': release['tag'].lstrip('v') if release else cur.lstrip('v'),
        'tag': release['tag'] if release else cur,
        'release_name': release['release_name'] if release else cur,
        'release_notes': release['release_notes'] if release else '',
        'release_url': release['release_url'] if release else f'https://github.com/{REPO}/releases',
        'asset_name': release['name'] if release else '',
        'asset_size': release['size'] if release else 0,
        'can_self_update': bool(has_update and can_self_update(release)),
    }
    return info, release, allow_local


def update(check_only, api_url=None, as_json=False, stage_only=False, progress=False):
    info, release, allow_local = check_info(api_url)
    if check_only:
        if as_json:
            print(json.dumps(info, ensure_ascii=False), flush=True)
        elif info['has_update']:
            print(f"v{info['current_version']} -> {info['tag']} {info['asset_name']}".strip(), flush=True)
        else:
            print('No newer official release', flush=True)
        return info['has_update']

    if not info['has_update']:
        print('No newer official release', flush=True)
        return False

    if not stage_only:
        require_idle()
    validate(PREFIX)
    destination = Path(tempfile.mkdtemp(prefix='.finput-backup-', dir=PREFIX.parent))
    try:
        stage_release(release, destination, allow_local=allow_local, progress=progress)
        validate(destination)
    except BaseException:
        shutil.rmtree(destination, ignore_errors=True)
        raise

    if stage_only:
        emit_progress(progress, 'ready', destination)
        print(destination, flush=True)
        return destination

    # From this point the directory may contain the live installation.
    switch(destination)
    return True


def main():
    signal.signal(signal.SIGTERM, _handle_term)
    signal.signal(signal.SIGINT, _handle_term)
    parser = argparse.ArgumentParser(description=__doc__)
    parser.add_argument('action', choices=['check', 'run', 'stage', 'apply', 'enable', 'disable', 'rollback'])
    parser.add_argument('--api', help='Override GitHub latest release API URL')
    parser.add_argument('--json', action='store_true', help='Output JSON for check')
    parser.add_argument('--progress', action='store_true', help='Emit progress lines')
    parser.add_argument('--staged', type=Path, help='Staged directory for apply')
    parser.add_argument('--relaunch', type=str, help='Executable to relaunch after apply')
    parser.add_argument('--backup', type=Path)
    args = parser.parse_args()
    try:
        if args.action == 'disable':
            run('systemctl', '--user', 'disable', '--now', TIMER)
            return
        if args.action == 'enable':
            enable()
            return
        if args.action == 'check':
            update(True, api_url=args.api, as_json=args.json)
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
            elif args.action == 'stage':
                update(False, api_url=args.api, stage_only=True, progress=args.progress)
            elif args.action == 'apply':
                if not args.staged or not args.staged.name.startswith('.finput-backup-'):
                    parser.error('Pass --staged with a trusted Finput staging directory')
                switch(args.staged.absolute(), wait_settings=True)
                if args.relaunch and os.access(args.relaunch, os.X_OK):
                    sp.Popen([args.relaunch], start_new_session=True,
                             stdin=sp.DEVNULL, stdout=sp.DEVNULL, stderr=sp.DEVNULL)
            else:
                update(False, api_url=args.api, progress=args.progress)
    except CancelledError:
        sys.exit(130)
    except (OSError, RuntimeError, ValueError, tarfile.TarError, urllib.error.URLError, sp.SubprocessError) as err:
        sys.exit(str(err))


if __name__ == '__main__':
    main()

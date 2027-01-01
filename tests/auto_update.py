"""Offline GitHub Release discovery, checksum verification, staging, activation and rollback."""
import hashlib
from http.server import BaseHTTPRequestHandler, HTTPServer
import importlib.util
import io
import json
import os
from pathlib import Path
import subprocess as sp
import tarfile
import tempfile
import threading
from unittest.mock import patch

spec = importlib.util.spec_from_file_location(
    'updates', Path(__file__).resolve().parents[1] / 'scripts/auto-update.py'
)
updates = importlib.util.module_from_spec(spec)
spec.loader.exec_module(updates)

# 1. Release asset filtering (ignore draft/prerelease/invalid tag, pick Linux x86_64 asset)
assert updates.select_linux_asset({'draft': True, 'tag_name': 'v2.0.0', 'assets': []}, 'x86_64') is None
assert updates.select_linux_asset({'prerelease': True, 'tag_name': 'v2.0.0', 'assets': []}, 'x86_64') is None
assert updates.select_linux_asset({'tag_name': 'v2.0.0-rc1', 'assets': []}, 'x86_64') is None
picked = updates.select_linux_asset({
    'tag_name': 'v2.10.1',
    'draft': False,
    'prerelease': False,
    'assets': [
        {'name': 'FinputSetup.exe', 'browser_download_url': 'https://github.com/panjie/finput-universal/releases/download/v2.10.1/FinputSetup.exe'},
        {'name': 'finput-linux-x86_64.tar.gz', 'browser_download_url': 'https://github.com/panjie/finput-universal/releases/download/v2.10.1/finput-linux-x86_64.tar.gz'},
        {'name': 'SHA256SUMS', 'browser_download_url': 'https://github.com/panjie/finput-universal/releases/download/v2.10.1/SHA256SUMS'},
    ],
}, 'x86_64')
assert picked and picked['tag'] == 'v2.10.1' and picked['name'] == 'finput-linux-x86_64.tar.gz'

# Also accepts Arch .pkg.tar.zst when no tarball is present
picked_pkg = updates.select_linux_asset({
    'tag_name': 'v2.10.2',
    'assets': [
        {'name': 'fcitx5-finput-2.10.2-1-x86_64.pkg.tar.zst',
         'browser_download_url': 'https://github.com/panjie/finput-universal/releases/download/v2.10.2/fcitx5-finput-2.10.2-1-x86_64.pkg.tar.zst',
         'digest': 'sha256:' + 'a' * 64},
    ],
}, 'x86_64')
assert picked_pkg and picked_pkg['name'].endswith('.pkg.tar.zst') and picked_pkg['digest'] == 'a' * 64


def make_release_tarball(path: Path, version_str: str, evil: bool = False):
    ok_script = b'#!/bin/sh\nexit 0\n'
    with tarfile.open(path, 'w:gz') as tf:
        if evil:
            info = tarfile.TarInfo('../escape')
            info.size = 2
            tf.addfile(info, io.BytesIO(b'hi'))
            return
        for rel in ('usr/bin/finput-cli', 'usr/bin/finput-settings',
                    'usr/bin/finput-candidates', 'usr/lib/fcitx5/libfinput.so'):
            info = tarfile.TarInfo(rel)
            info.size = len(ok_script)
            info.mode = 0o755
            tf.addfile(info, io.BytesIO(ok_script))
        link = tarfile.TarInfo('usr/bin/finput-engine')
        link.type = tarfile.SYMTYPE
        link.linkname = 'finput-cli'
        tf.addfile(link)
        ver_bytes = (version_str + '\n').encode()
        ver = tarfile.TarInfo('usr/share/finput/finput-version')
        ver.size = len(ver_bytes)
        ver.mode = 0o644
        tf.addfile(ver, io.BytesIO(ver_bytes))


with tempfile.TemporaryDirectory() as tmp:
    base = Path(tmp)
    updates.PREFIX = base / 'installed'
    updates.UNITS = base / 'units'
    tools = base / 'tools'
    tools.mkdir()
    os.environ.update(HOME=tmp, XDG_CACHE_HOME=tmp, PATH=str(tools) + ':' + os.environ['PATH'])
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

    # Seed initial v0.1.0 user installation with a preserved model file.
    for rel in ('bin/finput-cli', 'bin/finput-settings', 'bin/finput-candidates', 'lib/fcitx5/libfinput.so'):
        p = updates.PREFIX / rel
        p.parent.mkdir(parents=True, exist_ok=True)
        p.write_text('#!/bin/sh\nexit 0\n')
        p.chmod(0o755)
    os.symlink('finput-cli', updates.PREFIX / 'bin/finput-engine')
    (updates.PREFIX / 'share/finput').mkdir(parents=True, exist_ok=True)
    (updates.PREFIX / 'share/finput/finput-version').write_text('v0.1.0\n')
    (updates.PREFIX / 'share/finput/preserved.bin').write_bytes(b'MODEL')
    (updates.PREFIX / '.finput-release').write_text('v0.1.0\n')

    # Build good and evil release archives served over local HTTP.
    assets_dir = base / 'assets'
    assets_dir.mkdir()
    good_tar = assets_dir / 'finput-linux-x86_64.tar.gz'
    make_release_tarball(good_tar, 'v1.0.0')
    good_sha = hashlib.sha256(good_tar.read_bytes()).hexdigest()

    evil_tar = assets_dir / 'evil-linux-x86_64.tar.gz'
    make_release_tarball(evil_tar, 'v1.0.0', evil=True)
    evil_sha = hashlib.sha256(evil_tar.read_bytes()).hexdigest()

    state = {
        'sha': good_sha,
        'archive': good_tar,
        'tag': 'v1.0.0',
    }

    class Handler(BaseHTTPRequestHandler):
        def log_message(self, *_args):
            pass

        def do_GET(self):
            host = f'http://127.0.0.1:{self.server.server_port}'
            if self.path == '/releases/latest':
                body = json.dumps({
                    'tag_name': state['tag'],
                    'draft': False,
                    'prerelease': False,
                    'assets': [
                        {'name': 'finput-linux-x86_64.tar.gz',
                         'browser_download_url': f'{host}/download/finput-linux-x86_64.tar.gz'},
                        {'name': 'SHA256SUMS',
                         'browser_download_url': f'{host}/download/SHA256SUMS'},
                    ],
                }).encode()
                self.send_response(200)
                self.send_header('Content-Type', 'application/json')
                self.end_headers()
                self.wfile.write(body)
            elif self.path == '/download/SHA256SUMS':
                body = f"{state['sha']}  finput-linux-x86_64.tar.gz\n".encode()
                self.send_response(200)
                self.end_headers()
                self.wfile.write(body)
            elif self.path == '/download/finput-linux-x86_64.tar.gz':
                body = state['archive'].read_bytes()
                self.send_response(200)
                self.end_headers()
                self.wfile.write(body)
            else:
                self.send_response(404)
                self.end_headers()

    server = HTTPServer(('127.0.0.1', 0), Handler)
    thread = threading.Thread(target=server.serve_forever, daemon=True)
    thread.start()
    api_url = f'http://127.0.0.1:{server.server_port}/releases/latest'

    try:
        # 2. Enable systemd user timer without needing --data full-input
        updates.enable()
        assert 'Persistent=true' in (updates.UNITS / updates.TIMER).read_text()
        assert '--data' not in (updates.UNITS / 'finput-update.service').read_text()

        # 3. Check-only detects newer release without modifying installation (including JSON info)
        info, _rel, _local = updates.check_info(api_url=api_url)
        assert info['has_update'] is True and info['can_self_update'] is True
        assert info['current_version'] == '0.1.0' and info['latest_version'] == '1.0.0'
        assert updates.update(True, api_url=api_url, as_json=True) is True
        assert updates.current() == 'v0.1.0'

        # 4. Rejects checksum mismatch
        state['sha'] = '0' * 64
        try:
            updates.update(False, api_url=api_url)
        except RuntimeError as err:
            assert 'SHA-256 mismatch' in str(err)
        else:
            raise AssertionError('Checksum mismatch must fail')
        assert not list(base.glob('.finput-backup-*'))

        # 5. Rejects path traversal in archive
        state['archive'] = evil_tar
        state['sha'] = evil_sha
        try:
            updates.update(False, api_url=api_url)
        except RuntimeError as err:
            assert 'Path traversal' in str(err)
        else:
            raise AssertionError('Path traversal must fail')
        assert not list(base.glob('.finput-backup-*'))

        state['archive'] = good_tar
        state['sha'] = good_sha

        # 6. Defers update when Finput settings/voice is active
        (base / 'busy').touch()
        try:
            updates.update(False, api_url=api_url)
        except RuntimeError as err:
            assert 'Close Finput' in str(err)
        else:
            raise AssertionError('Busy session should defer update')
        assert not list(base.glob('.finput-backup-*'))
        (base / 'busy').unlink()

        # 7. Auto-rollbacks if Fcitx5 service fails to start
        (base / 'fail').touch()
        try:
            updates.update(False, api_url=api_url)
        except sp.CalledProcessError:
            assert not (base / 'fail').exists()
        else:
            raise AssertionError('Service start failure was ignored')
        assert updates.current() == 'v0.1.0'

        # 8. Stage + apply succeeds cleanly (mirrors SettingsWindow manual update flow)
        staged = updates.update(False, api_url=api_url, stage_only=True, progress=True)
        assert isinstance(staged, Path) and staged.is_dir()
        updates.switch(staged, wait_settings=True)
        assert updates.current() == 'v1.0.0'
        assert (updates.PREFIX / 'share/finput/preserved.bin').read_bytes() == b'MODEL'

        # 9. Up-to-date release does not re-download
        with patch.object(updates, 'stage_release', side_effect=AssertionError('unexpected download')):
            assert updates.update(False, api_url=api_url) is False

        # 10. Manual rollback restores v0.1.0
        old = next(p for p in base.glob('.finput-backup-*')
                   if (p / '.finput-release').read_text().strip() == 'v0.1.0')
        updates.switch(old)
        assert updates.current() == 'v0.1.0'
    finally:
        server.shutdown()

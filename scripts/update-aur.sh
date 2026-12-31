#!/usr/bin/env bash
# Regenerate .SRCINFO and check that packaging/arch/aur/PKGBUILD matches tools/sources.json.
set -euo pipefail
cd "$(dirname "$0")/.."
(
  cd packaging/arch/aur
  makepkg --printsrcinfo > .SRCINFO
)
python - <<'PY'
import json, pathlib, re

sources = json.loads(pathlib.Path("tools/sources.json").read_text())
srcinfo = pathlib.Path("packaging/arch/aur/.SRCINFO").read_text()

src_entries = re.findall(r"^\tsource = (.+)$", srcinfo, re.M)
sha_entries = re.findall(r"^\tsha256sums = (.+)$", srcinfo, re.M)
assert len(src_entries) == len(sha_entries), (len(src_entries), len(sha_entries))

by_url = {}
for s, h in zip(src_entries, sha_entries):
    url = s.split("::", 1)[1] if "::" in s else s
    by_url[url] = h

for name, spec in sources.items():
    url = spec["url"]
    if url not in by_url:
        raise SystemExit(f"Missing source URL in AUR PKGBUILD for {name}: {url}")
    if by_url[url] != spec["sha256"]:
        raise SystemExit(f"SHA-256 mismatch for {name}: {by_url[url]} != {spec['sha256']}")

print(f"OK: verified {len(sources)} pinned sources and generated packaging/arch/aur/.SRCINFO")
PY

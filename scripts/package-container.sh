#!/usr/bin/env bash
# Build in the target distro, then test dependency resolution in a fresh image.
set -euo pipefail
cd "$(dirname "$0")/.."
format=${1:?usage: package-container.sh deb|rpm}
case "$format" in
  deb) image=docker.io/library/ubuntu:26.04 ;;
  rpm) image=registry.fedoraproject.org/fedora:44 ;;
  *) echo "Expected deb or rpm" >&2; exit 2 ;;
esac
runtime=${CONTAINER_RUNTIME:-docker}
mkdir -p build
out=$(mktemp -d "$PWD/build/$format.XXXXXXXX")
"$runtime" run --rm -v "$PWD:/src:ro" -v "$out:/out" -w /src -e JOBS="${JOBS:-3}" \
  "$image" bash -ec 'bash packaging/linux/dependencies.sh "$1"
                     bash scripts/package-linux.sh "$1" /out' -- "$format"
"$runtime" run --rm -v "$PWD/packaging/linux:/checks:ro" -v "$out:/out:ro" \
  "$image" bash /checks/verify.sh "$format"
echo "Verified packages in $out"

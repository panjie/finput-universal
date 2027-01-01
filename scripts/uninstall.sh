#!/usr/bin/env bash
set -euo pipefail
cd "$(dirname "$0")/.."
build=${1:-build}
manifest="$build/install_manifest.txt"
prefix=$(sed -n 's/^CMAKE_INSTALL_PREFIX:PATH=//p' "$build/CMakeCache.txt")
[[ "$prefix" == /* && "$prefix" != / && -s "$manifest" ]]
if [[ -n ${DESTDIR:-} ]]; then
  [[ "$DESTDIR" == /* && -d "$DESTDIR" ]]
fi
# Validate every entry before removing any files, including symlinked parents.
root=$(realpath -m -- "${DESTDIR:-}$prefix")
[[ "$root" != / ]]
if [[ -n ${DESTDIR:-} ]]; then
  [[ "$root" == "$(realpath -- "$DESTDIR")/"* ]]
fi
files=()
while IFS= read -r file || [[ -n "$file" ]]; do
  case "${file#"$prefix"/}" in
    lib/finput/libfinput-model.so|lib64/finput/libfinput-model.so|bin/finput-cli|bin/finput-engine|bin/finput-asr|bin/finput-voice|bin/finput-update|bin/finput-settings|bin/finput-candidates|lib/fcitx5/libfinput.so|lib64/fcitx5/libfinput.so|share/fcitx5/addon/finput.conf|share/fcitx5/inputmethod/finput.conf|share/fcitx5/inputmethod/finput-ja.conf|share/fcitx5/inputmethod/finput-en.conf|share/applications/finput-settings.desktop|share/mime/packages/finput-theme.xml|share/finput/*|share/licenses/finput/*) ;;
    *) echo "Unexpected install path: $file" >&2; exit 1 ;;
  esac
  [[ "$file" == "$prefix/"* && "$file" != */../* ]]
  path="${DESTDIR:-}$file"
  parent=$(realpath -m -- "${path%/*}")
  [[ "$parent" == "$root/"* ]] || { echo "Outside install prefix: $path" >&2; exit 1; }
  files+=("$path")
done < "$manifest"
rm -f -- "${files[@]}"

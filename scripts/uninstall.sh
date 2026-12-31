#!/usr/bin/env bash
set -euo pipefail
cd "$(dirname "$0")/.."
prefix=$(sed -n 's/^CMAKE_INSTALL_PREFIX:PATH=//p' build/CMakeCache.txt)
[[ -n "$prefix" && "$prefix" != / && -f build/install_manifest.txt ]]
while IFS= read -r file || [[ -n "$file" ]]; do
  case "${file#"$prefix"/}" in
    lib/finput/libfinput-model.so|lib64/finput/libfinput-model.so|bin/finput-cli|bin/finput-engine|bin/finput-settings|bin/finput-candidates|lib/fcitx5/libfinput.so|lib64/fcitx5/libfinput.so|share/fcitx5/addon/finput.conf|share/fcitx5/inputmethod/finput.conf|share/fcitx5/inputmethod/finput-ja.conf|share/fcitx5/inputmethod/finput-en.conf|share/applications/finput-settings.desktop|share/mime/packages/finput-theme.xml|share/finput/*|share/licenses/finput/*) ;;
    *) echo "Unexpected install path: $file" >&2; exit 1 ;;
  esac
  [[ "$file" == "$prefix/"* && "$file" != */../* ]]
  rm -f -- "${DESTDIR:-}$file"
done < build/install_manifest.txt

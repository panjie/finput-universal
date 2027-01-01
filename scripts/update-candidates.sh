#!/usr/bin/env bash
# Update an existing user installation without touching profiles or dictionaries.
set -euo pipefail
cd "$(dirname "$0")/.."
prefix="$HOME/.local/opt/finput"
build="$PWD/build/desktop"
service=omarchy-fcitx5.service
files=(bin/finput-cli bin/finput-voice bin/finput-asr bin/finput-update bin/finput-settings bin/finput-candidates lib/fcitx5/libfinput.so)
data_files=(
  share/finput/finput-version share/finput/finput_zh_it.dict.yaml share/finput/themes/star-tide.finput-theme
  share/finput/lua/finput_{context,memory,user,words,zh_mixed,ja_mixed,zh_lm,zh_correction,ja_lm,japanese,raw,segments,studio_decode,punctuation}.lua
  share/applications/finput-settings.desktop share/mime/packages/finput-theme.xml
)
mode=${1:---install}
case "$mode" in
  --stage|--install) ;;
  --rollback) test -d "${2:?Specify the backup directory}" ;;
  *) echo "Usage: $0 [--stage | --rollback BACKUP]" >&2; exit 2 ;;
esac
if [[ $mode != --rollback ]]; then
  grep -Fxq "CMAKE_INSTALL_PREFIX:PATH=$prefix" "$build/CMakeCache.txt"
  cmake --build "$build" --parallel 4
  ctest --test-dir "$build" -R '^(auto-update|voice|voice-core|rollback|worker|fcitx|settings|management|immersive-addon|mode-icons|popup|popup-addon|sentences|ranking|learning)$' --output-on-failure
  source_dir=$(mktemp -d "$build/candidate-update.XXXXXXXX")
  cmake --install "$build" --prefix "$source_dir" --component candidate-update
  for file in "${files[@]}"; do test -x "$source_dir/$file"; done
  for file in "${data_files[@]}"; do test -f "$source_dir/$file"; done
  readelf -d "$source_dir/bin/finput-candidates" | grep 'libLayerShellQtInterface'
  echo "Staged in $source_dir"
  if [[ $mode == --stage ]]; then exit 0; fi
else
  source_dir=$(realpath "$2")
  test -f "$source_dir/.finput-candidate-backup"
  if [[ -s $source_dir/.finput-candidate-backup || -f $source_dir/.sha256 ]]; then
    (cd "$source_dir" && sha256sum --quiet -c .sha256)
  fi
fi
test -L "$prefix/bin/finput-engine"
systemctl --user is-active --quiet "$service"
backups="${XDG_STATE_HOME:-$HOME/.local/state}/finput/backups"
mkdir -p "$backups"
exec 9>"$backups/.update.lock"
flock -n 9 || { echo "Another Finput update is running" >&2; exit 1; }
backup=$(mktemp -d "$backups/candidates-XXXXXXXX")
for file in "${files[@]}"; do
  if [[ $file != bin/finput-candidates && $file != bin/finput-asr && $file != bin/finput-voice && $file != bin/finput-update ]]; then
    test -x "$prefix/$file"
    test -x "$source_dir/$file"
  fi
  if [[ -e $prefix/$file ]]; then
    mkdir -p "$backup/$(dirname "$file")"
    cp -p "$prefix/$file" "$backup/$file"
  fi
done
: > "$backup/.absent"
for file in "${data_files[@]}"; do
  if [[ -e $prefix/$file ]]; then
    mkdir -p "$backup/$(dirname "$file")"
    cp -p "$prefix/$file" "$backup/$file"
  else
    echo "$file" >> "$backup/.absent"
  fi
done
(cd "$backup" && find . -type f ! -name .sha256 -print0 | sort -z | xargs -0 sha256sum > .sha256)
echo v2 > "$backup/.finput-candidate-backup"
echo "Backup: $backup"
replace_files() {
  local source=$1 file
  for file in "${files[@]}"; do
    if [[ -f $source/$file ]]; then
      install -m755 "$source/$file" "$prefix/$file.new.$$" || return 1
      mv -f "$prefix/$file.new.$$" "$prefix/$file" || return 1
    elif [[ $file == bin/finput-candidates || $file == bin/finput-asr || $file == bin/finput-voice || $file == bin/finput-update ]]; then
      rm -f "$prefix/$file" || return 1
    else
      return 1
    fi
  done
  for file in "${data_files[@]}"; do
    if [[ -f $source/$file ]]; then
      mkdir -p "$prefix/$(dirname "$file")" || return 1
      install -m644 "$source/$file" "$prefix/$file.new.$$" || return 1
      mv -f "$prefix/$file.new.$$" "$prefix/$file" || return 1
    elif [[ -f $source/.absent ]] && grep -Fxq "$file" "$source/.absent"; then
      # Old backups lack a manifest. Only delete explicitly absent files.
      rm -f -- "$prefix/$file" || return 1
    fi
  done
}
refresh_desktop_mime() {
  local xdg_data="${XDG_DATA_HOME:-$HOME/.local/share}"
  mkdir -p "$xdg_data/applications" "$xdg_data/mime/packages"
  ln -sfn "$prefix/share/applications/finput-settings.desktop" \
          "$xdg_data/applications/finput-settings.desktop"
  ln -sfn "$prefix/share/mime/packages/finput-theme.xml" \
          "$xdg_data/mime/packages/finput-theme.xml"
  command -v update-mime-database >/dev/null 2>&1 &&
    update-mime-database "$xdg_data/mime" >/dev/null 2>&1 || true
  command -v update-desktop-database >/dev/null 2>&1 &&
    update-desktop-database "$xdg_data/applications" >/dev/null 2>&1 || true
  command -v xdg-mime >/dev/null 2>&1 &&
    xdg-mime default finput-settings.desktop application/x-finput-theme >/dev/null 2>&1 || true
}
restore() {
  trap - EXIT
  systemctl --user stop "$service" || true
  replace_files "$backup" || echo "Restore failed. Backup: $backup" >&2
  systemctl --user start "$service"
}
trap restore EXIT
systemctl --user stop "$service"
replace_files "$source_dir"
refresh_desktop_mime
systemctl --user start "$service"
systemctl --user is-active "$service"
trap - EXIT
echo "Rollback: $PWD/scripts/update-candidates.sh --rollback $backup"

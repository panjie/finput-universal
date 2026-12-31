#!/usr/bin/env bash
# Accept only a locally built package. Exercise pacman in a disposable root.
set -euo pipefail
archive=$(realpath "${1:?pass the local fcitx5-finput package}")
previous=$(realpath "${2:-$archive}")
pkgname=$(pacman -Qp "$archive" | cut -d' ' -f1)
for file in "$archive" "$previous"; do
  name=$(pacman -Qp "$file" | cut -d' ' -f1)
  [[ -f "$file" && ( "$name" == fcitx5-finput || "$name" == fcitx5-finput-git ) ]]
done
root=$(mktemp -d)
trap 'rm -rf -- "$root"' EXIT
mkdir -p "$root"/{db,cache,hooks,user}
cat >"$root/pacman.conf" <<CONF
[options]
Architecture = auto
SigLevel = Never
CONF
transaction() {
  fakeroot pacman --config "$root/pacman.conf" --root "$root" --dbpath "$root/db" \
    --cachedir "$root/cache" --logfile "$root/pacman.log" --hookdir "$root/hooks" \
    --noconfirm --noscriptlet --nodeps --nodeps "$@"
}
export FINPUT_DATA="$root/usr/share/finput" FINPUT_PROFILE="$root/user/profile" FINPUT_CONFIG="$root/user/settings.json"
echo '{"PersonalLearning":true,"CandidateRerank":false}' >"$FINPUT_CONFIG"
cp "$FINPUT_CONFIG" "$root/saved.json"
transaction -U "$previous"
"$root/usr/bin/finput-engine" --models
"$root/usr/bin/finput-cli" >"$root/first" <<'KEYS'
hecha
:2
:ja
kikai
:2
KEYS
grep -Fx 'commit 核查' "$root/first"
grep -Fx 'commit 機械' "$root/first"
transaction -U "$archive"
"$root/usr/bin/finput-engine" --models
for file in bin/finput-{engine,settings,candidates} lib/fcitx5/libfinput.so; do
  [[ -x "$root/usr/$file" ]]
done
"$root/usr/bin/finput-cli" >"$root/second" <<'KEYS'
hecha
:ja
kikai
KEYS
grep -Fx '1. 核查' "$root/second"
grep -Fx '1. 機械' "$root/second"
cp -a "$FINPUT_PROFILE" "$root/saved-profile"
transaction -R "$pkgname"
cmp "$FINPUT_CONFIG" "$root/saved.json"
diff -qr "$FINPUT_PROFILE" "$root/saved-profile"
[[ ! -e "$root/usr/bin/finput-cli" && ! -e "$FINPUT_DATA" ]]

#!/usr/bin/env bash
# Installs and removes the package. Only run in an empty test container.
set -euo pipefail
[[ -f /.dockerenv || -f /run/.containerenv ]] || { echo "Container required" >&2; exit 1; }
cd /out
sha256sum -c SHA256SUMS
case "$1" in
  deb)
    export DEBIAN_FRONTEND=noninteractive
    apt-get update
    apt-get install -y --no-install-recommends ./fcitx5-finput*.deb
    libdir=lib/x86_64-linux-gnu
    ;;
  rpm)
    dnf -y --disable-repo=fedora-cisco-openh264 --setopt=install_weak_deps=False install ./fcitx5-finput*.rpm
    libdir=lib64
    ;;
  *) exit 2 ;;
esac
for file in /usr/bin/finput-{engine,cli,candidates,settings,asr,voice,update} \
            /usr/"$libdir"/fcitx5/libfinput.so /usr/"$libdir"/finput/libfinput-model.so; do
  test -s "$file"
done
test -f /usr/share/fcitx5/addon/finput.conf
export HOME=/tmp/finput-test
mkdir -p "$HOME"
finput-engine --models
finput-cli > "$HOME/result" <<'KEYS'
hecha
:2
:ja
kikai
:2
kaerinihonwokatta
KEYS
grep -Fx 'commit 核查' "$HOME/result"
grep -Fx 'commit 機械' "$HOME/result"
grep -Fx '1. 帰りに本を買った' "$HOME/result"
if [[ $1 == deb ]]; then
  apt-get remove -y fcitx5-finput
else
  rpm -e fcitx5-finput
fi
test ! -e /usr/bin/finput-cli
test ! -e /usr/"$libdir"/fcitx5/libfinput.so
test ! -e /usr/share/finput
test -d "$HOME/.local/share/finput/cli-profile"

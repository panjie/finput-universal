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
    rpm -q --recommends fcitx5-finput > /tmp/recommends
    for package in fcitx5-{autostart,configtool,gtk3,gtk4,qt6}; do
      grep -Fx "$package" /tmp/recommends
    done
    dnf -y --disable-repo=fedora-cisco-openh264 --setopt=install_weak_deps=False install /usr/bin/dbus-run-session /usr/bin/dbus-daemon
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
  # Run against the installed plugin in a private bus, without a compositor.
  XDG_RUNTIME_DIR=$(mktemp -d) XDG_CURRENT_DESKTOP=GNOME XDG_SESSION_TYPE=wayland dbus-run-session -- bash -ec '
    fcitx5 --disable=all --enable=dbus,keyboard,finput &
    pid=$!
    trap "kill $pid" EXIT
    for i in {1..50}; do
      if fcitx5-remote --check >/dev/null; then break; fi
      sleep 0.1
    done
    if finput-gnome; then exit 1; fi
    finput-gnome --add
    finput-gnome --add
    finput-gnome
  '
  rpm -e fcitx5-finput
  test ! -e /usr/bin/finput-gnome
fi
test ! -e /usr/bin/finput-cli
test ! -e /usr/"$libdir"/fcitx5/libfinput.so
test ! -e /usr/share/finput
test -d "$HOME/.local/share/finput/cli-profile"

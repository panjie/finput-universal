#!/usr/bin/env bash
# Exercise real input modules on a private GNOME desktop, never the login bus.
set -euo pipefail
cd "$(dirname "$0")/.."
build=$(realpath "${FINPUT_BUILD:-build/rpm}")
test -x "$build/finput-cli"
home=$(mktemp -d /tmp/finput-gnome.XXXXXXXX)
trap 'sleep 1; rm -rf "$home"' EXIT
unset DISPLAY WAYLAND_DISPLAY WAYLAND_SOCKET DBUS_SESSION_BUS_ADDRESS SESSION_MANAGER
unset FINPUT_GNOME_PANEL QT_QPA_PLATFORM QT_IM_MODULES
export HOME=$home XDG_CONFIG_HOME=$home/config XDG_DATA_HOME=$home/data XDG_CACHE_HOME=$home/cache
export XDG_RUNTIME_DIR=$home XDG_STATE_HOME=$home/state GSETTINGS_BACKEND=keyfile
export XDG_CURRENT_DESKTOP=GNOME XDG_SESSION_TYPE=wayland GTK_A11Y=none QT_IM_MODULE=fcitx GTK_IM_MODULE=fcitx
libdir=$(pkg-config --variable=libdir Fcitx5Core)
export FCITX_ADDON_DIRS="$build:$libdir/fcitx5" XDG_DATA_DIRS="$build/share:/usr/share"
export FINPUT_ENGINE="$build/finput-cli" FINPUT_DATA="$build/data" FINPUT_PROFILE="$home/profile"
export FINPUT_CONFIG="$home/settings.json" FINPUT_POPUP="$home/unexpected-popup"
printf '#!/bin/sh\ntouch "$HOME/started-popup"\n' >"$FINPUT_POPUP"
chmod +x "$FINPUT_POPUP"
mkdir -p "$XDG_CONFIG_HOME/fcitx5"
mkdir -p "$XDG_CONFIG_HOME/fcitx5/conf" "$XDG_DATA_HOME/fcitx5"
ln -s "$PWD/platforms/linux/fcitx5/themes" "$XDG_DATA_HOME/fcitx5/themes"
echo 'Font=Sans 11' >"$XDG_CONFIG_HOME/fcitx5/conf/classicui.conf"
cat >"$XDG_CONFIG_HOME/fcitx5/profile" <<'PROFILE'
[Groups/0]
Name=Default
Default Layout=us
DefaultIM=finput
[Groups/0/Items/0]
Name=keyboard-us
[Groups/0/Items/1]
Name=finput
[Groups/0/Items/2]
Name=finput-ja
[Groups/0/Items/3]
Name=finput-en
[GroupOrder]
0=Default
PROFILE
g++ -x c++ - -o "$home/qt-entry" $(pkg-config --cflags --libs Qt6Widgets) <<'CPP'
#include <QApplication>
#include <QLineEdit>
#include <QInputMethodEvent>
#include <iostream>
// Move the focused field during composition, like a scrolling form.
class Entry : public QLineEdit {
public:
    using QLineEdit::QLineEdit;
    void inputMethodEvent(QInputMethodEvent *event) override {
        if (event->preeditString().size() >= 3)
            move(qEnvironmentVariableIsSet("FINPUT_MONITOR_SCALE") ? 380 : 10, 80);
        QLineEdit::inputMethodEvent(event);
    }
};
int main(int argc, char **argv) {
    QApplication app(argc, argv);
    QWidget form;
    form.resize(520, 150);
    Entry entry(&form);
    entry.setGeometry(10, 10, qEnvironmentVariableIsSet("FINPUT_MONITOR_SCALE") ? 130 : 500, 50);
    form.show();
    entry.setFocus();
    QObject::connect(&entry, &QLineEdit::returnPressed, [&] {
        std::cout << entry.text().toStdString() << std::endl;
        app.quit();
    });
    return app.exec();
}
CPP
if [[ ${1:-} == monitors ]]; then
    export FINPUT_MONITOR_SCALE=${2:-1.5}
    set -- shell
else
    unset FINPUT_MONITOR_SCALE
fi
if [[ ${1:-} == shell ]]; then
    export FINPUT_GNOME_PANEL=shell FINPUT_POPUP="$build/finput-candidates"
    extensions="$XDG_DATA_HOME/gnome-shell/extensions"
    mkdir -p "$extensions"
    cp -r platforms/linux/gnome/finput-position@finput "$extensions/"
    if [[ -n ${FINPUT_MONITOR_SCALE:-} ]]; then
        cat tests/gnome-monitors.js >>"$extensions/finput-position@finput/extension.js"
    fi
    test_extension="$extensions/finput-position@finput/extension.js"
    sed -i '/<method name="Probe"/i\    <method name="TestControls"><arg type="s"/><arg type="s" direction="out"/></method>' "$test_extension"
    cat tests/gnome-controls.js >>"$test_extension"
    # Only the isolated copy logs actor geometry. No screenshot service needed.
    sed -i '/this._actor.show();/a\            console.log("FinputFrame", ...this._actor.get_position(), ...this._actor.get_size(), ...global.get_pointer().slice(0,2), GLib.compute_checksum_for_data(GLib.ChecksumType.SHA256, pixels));' "$extensions/finput-position@finput/extension.js"
    printf '{"Theme":"Light","CandidateLines":2,"PageSize":3,"Horizontal":true}\n' >"$FINPUT_CONFIG"
fi
timeout -k 3 60 dbus-run-session -- bash -eu <<'SESSION' >"$home/log" 2>&1 || { tail -50 "$home/log"; tail -65 "$home/shell"; exit 1; }
gsettings set org.gnome.shell welcome-dialog-last-shown-version "50.0"
if [[ ${FINPUT_GNOME_PANEL:-} == shell ]]; then
    gsettings set org.gnome.shell enabled-extensions "['finput-position@finput']"
else
    gsettings set org.gnome.shell disable-user-extensions true
fi
monitors=(--virtual-monitor 1280x800)
if [[ -n ${FINPUT_MONITOR_SCALE:-} ]]; then
    gsettings set org.gnome.mutter experimental-features "['scale-monitor-framebuffer']"
    monitors=(--virtual-monitor 2880x1800 --virtual-monitor 1920x1080)
fi
gnome-shell --headless --wayland "${monitors[@]}" --wayland-display wayland-test >"$HOME/shell" 2>&1 &
shell=$!
trap 'kill "$shell" || true' EXIT
sleep 4
export WAYLAND_DISPLAY=wayland-test
# Only the client-panel test simulates XWayland availability.
if [[ ${FINPUT_GNOME_PANEL:-} != shell ]]; then export DISPLAY=:99; fi
fcitx5 --disable=all --enable=dbus,dbusfrontend,keyboard,finput,classicui >"$HOME/fcitx" 2>&1 &
sleep 1
python3 packaging/linux/finput-gnome --theme
rg -qx 'Theme=finput' "$XDG_CONFIG_HOME/fcitx5/conf/classicui.conf"
rg -qx 'Font="Sans 11"' "$XDG_CONFIG_HOME/fcitx5/conf/classicui.conf"
python3 tests/gnome-client.py || { tail -12 "$HOME/fcitx"; exit 1; }
test ! -e "$HOME/started-popup"
SESSION
grep '^PASS ' "$home/log"

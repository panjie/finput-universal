#!/usr/bin/env bash
# Private D-Bus, Wayland, XWayland and IME profile. Never use the host display.
set -euo pipefail
# Separate sessions keep input devices, compositor state and D-Bus names
# from a previous application from changing the next test.
if (( $# == 0 )); then
  set -- outputs xwayland_input desktop_integration browser_input editor_input vscode_input immersive_input immersive_dual
fi
if (( $# > 1 )); then
  status=0
  for test_name; do
    bash "$0" "$test_name" || status=1
  done
  exit "$status"
fi
cd "$(dirname "$0")/.."
export build="$(realpath "${FINPUT_BUILD:-build/desktop}")"
test -x "$build/finput-settings"
home=$(mktemp -d /tmp/finput-test.XXXXXXXX)
trap 'rm -rf "$home"' EXIT
if [[ $1 == voice_input ]]; then
  models="${XDG_DATA_HOME:-$HOME/.local/share}/finput/voice"
  test -f "$models/active"
  mkdir -p "$home/share/finput" "$home/tools"
  ln -s "$models" "$home/share/finput/voice"
  # An absolute fixture replaces pw-record. Never open a microphone.
  cat > "$home/tools/pw-record" <<'EOF'
#!/bin/sh
ffmpeg -loglevel error -i /usr/share/sounds/alsa/Front_Center.wav -ar 16000 -ac 1 -af apad=pad_dur=0.5 -f s16le -
exec sleep 10
EOF
  chmod +x "$home/tools/pw-record"
  export PATH="$home/tools:$PATH"
  export FINPUT_VOICE="$build/finput-voice"
fi
export HOME="$home" XDG_RUNTIME_DIR="$home" XDG_CONFIG_HOME="$home/config" XDG_CACHE_HOME="$home/cache"
export XDG_STATE_HOME="$home/state" XDG_DATA_HOME="$home/share" XDG_DATA_DIRS="$build/share:/usr/share"
libdir=$(pkg-config --variable=libdir Fcitx5Core)
export FCITX_ADDON_DIRS="$build:$libdir/fcitx5" FINPUT_CONFIG="$home/settings.json"
export FINPUT_DATA="$build/data" FINPUT_PROFILE="$home/profile" FINPUT_ENGINE="$build/finput-cli"
export FINPUT_SETTINGS="$build/finput-settings" FINPUT_POPUP="$build/finput-candidates"
export WLR_BACKENDS=headless WLR_HEADLESS_OUTPUTS=2 WLR_RENDERER=pixman FINPUT_TEST_SWAY=1
export QT_QPA_PLATFORM=wayland QT_IM_MODULE=fcitx XMODIFIERS=@im=fcitx
export QT_QPA_PLATFORMTHEME=generic NO_AT_BRIDGE=1
unset DISPLAY WAYLAND_DISPLAY WAYLAND_SOCKET SWAYSOCK HYPRLAND_INSTANCE_SIGNATURE DBUS_SESSION_BUS_ADDRESS
mkdir -p "$XDG_CONFIG_HOME/fcitx5"
cat > "$XDG_CONFIG_HOME/fcitx5/profile" <<EOF
[Groups/0]
Name=Default
Default Layout=us
DefaultIM=finput-en
[Groups/0/Items/0]
Name=finput
[Groups/0/Items/1]
Name=finput-ja
[Groups/0/Items/2]
Name=finput-en
[GroupOrder]
0=Default
EOF
cat > "$FINPUT_CONFIG" <<EOF
{"ImmersiveEnabled":true,"SwitchShortcut":"Ctrl+;","EnglishShortcut":"Ctrl+'"}
EOF
cat > "$home/sway.conf" <<EOF
output HEADLESS-1 mode 1920x1080 pos 0 0 scale 1
output HEADLESS-2 mode 1920x1080 pos -1280 0 scale 1.5
focus_follows_mouse no
xwayland force
exec bash "$PWD/tests/headless-run.sh"
EOF
export FINPUT_CASE="$1"
timeout -k 5 240 dbus-run-session -- sway -c "$home/sway.conf" >"$home/log" 2>&1 || { tail -50 "$home/log"; exit 1; }
cat "$home/results" || tail -40 "$home/log"
test -f "$home/pass" || { grep -vE "Unloading|Loaded addon" "$home/fcitx.log" | tail -12; exit 1; }

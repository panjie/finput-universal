#!/usr/bin/env bash
set -euo pipefail
[[ ${FINPUT_TEST_SWAY:-} == 1 && $SWAYSOCK == "$HOME/"* && $HOME == /tmp/finput-test.* ]]
exec >"$HOME/results" 2>&1
trap 'swaymsg -q exit 2>/dev/null || true' EXIT
if [[ $FINPUT_CASE == voice_input ]]; then
  [[ $(command -v pw-record) == "$HOME/tools/pw-record" ]]
  echo '{"VoiceEnabled":true,"VoiceLanguage":"en"}' > "$FINPUT_CONFIG"
fi
wtype -s 235000 &
fcitx5 >"$HOME/fcitx.log" 2>&1 &
pid=$!
sleep 1
fcitx5-remote -n
case "$FINPUT_CASE" in
  outputs) "$build/popup-test" --outputs ;;
  immersive_dual) python -u tests/immersive_input.py ;;
  immersive_input)
    swaymsg -q output HEADLESS-2 disable
    python -u tests/immersive_input.py ;;
  voice_input|xwayland_input|desktop_integration|browser_input|editor_input|vscode_input)
    python -u "tests/$FINPUT_CASE.py" ;;
  *) echo "Unknown test: $FINPUT_CASE"; exit 2 ;;
esac
fcitx5-remote -e
wait "$pid"
touch "$HOME/pass"

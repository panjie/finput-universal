#!/usr/bin/env bash
# Run the real rollback with a temporary prefix and a fake service manager.
set -euo pipefail
cd "$(dirname "$0")/.."
home=$(mktemp -d)
trap 'rm -rf "$home"' EXIT
export HOME=$home XDG_DATA_HOME=$home/share XDG_STATE_HOME=$home/state XDG_CONFIG_HOME=$home/config
export PATH="$home/tools:$PATH"
prefix=$home/.local/opt/finput
mkdir -p "$home/tools" "$prefix/bin" "$prefix/lib/fcitx5" "$home/old/share/finput/lua"
for tool in xdg-mime update-mime-database update-desktop-database; do
  ln -s /usr/bin/true "$home/tools/$tool"
done
cat > "$home/tools/systemctl" <<'EOF'
#!/usr/bin/env bash
echo "$*" >> "$HOME/service.log"
if [[ $2 == start && -f $HOME/fail ]]; then
  rm "$HOME/fail"
  exit 1
fi
EOF
chmod +x "$home/tools/systemctl"
ln -s finput-cli "$prefix/bin/finput-engine"
for path in bin/finput-{cli,settings,candidates} lib/fcitx5/libfinput.so; do
  echo current > "$prefix/$path"
  chmod +x "$prefix/$path"
  install -Dm755 /usr/bin/true "$home/old/$path"
done
touch "$home/old/.finput-candidate-backup"
echo old > "$home/old/share/finput/lua/finput_memory.lua"
rollback() { bash scripts/update-candidates.sh --rollback "$1"; }
touch "$home/fail"
if rollback "$home/old"; then exit 1; fi
grep -Fx current "$prefix/bin/finput-cli"
test ! -e "$prefix/share/finput/lua/finput_memory.lua"
backup=$(rollback "$home/old" | sed -n 's/^Backup: //p')
grep -Fx old "$prefix/share/finput/lua/finput_memory.lua"
rollback "$backup"
test ! -e "$prefix/share/finput/lua/finput_memory.lua"
grep -Fx current "$prefix/bin/finput-cli"
echo damaged >> "$backup/bin/finput-cli"
cp "$home/service.log" "$home/before"
if rollback "$backup"; then exit 1; fi
cmp "$home/before" "$home/service.log"
echo "PASS failed start, rollback, absent files and damaged backup"

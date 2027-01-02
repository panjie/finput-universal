#!/usr/bin/env bash
set -euo pipefail

cd -- "$(dirname -- "${BASH_SOURCE[0]}")/.."
release_script=scripts/windows-release.sh
installer=FinputSetup-windows-x64.exe
checksum=SHA256SUMS-windows-x64.txt
tag="v$(tr -d '\r\n' < VERSION)"

base=$(cd -- "${TMPDIR:-/tmp}" && pwd -P)
work=$(mktemp -d "$base/finput-release-test.XXXXXXXX")
trap 'case "$(cd -- "$work" && pwd -P)" in "$base"/finput-release-test.*) rm -rf -- "$work" ;; esac' EXIT
mkdir -p -- "$work/bin" "$work/remote"
export MOCK_RELEASE="$work/remote"
export MOCK_CALLS="$work/calls"
export GITHUB_REPOSITORY=fixture/finput
export PATH="$work/bin:$PATH"

cat > "$work/bin/gh" <<'MOCK'
#!/usr/bin/env bash
set -euo pipefail
[[ $1 == release ]]
action=$2
shift 3
printf '%s\n' "$action" >> "$MOCK_CALLS"
case "$action" in
    view)
        [[ -e $MOCK_RELEASE/.release ]] || exit 1
        for asset in "$MOCK_RELEASE"/*; do
            if [[ -f $asset ]]; then basename -- "$asset"; fi
        done
        ;;
    create|upload)
        if [[ $action == create ]]; then
            [[ " $* " == *" --verify-tag "* && " $* " == *" --generate-notes "* ]]
            [[ ! -e $MOCK_RELEASE/.release ]]
            : > "$MOCK_RELEASE/.release"
        else
            [[ -e $MOCK_RELEASE/.release ]]
        fi
        while [[ $# -gt 0 && $1 != --repo ]]; do
            test -f "$1"
            test ! -e "$MOCK_RELEASE/$(basename -- "$1")"
            cp -- "$1" "$MOCK_RELEASE/"
            shift
        done
        ;;
    download)
        [[ $1 == --repo && $3 == --pattern && $5 == --dir ]]
        cp -- "$MOCK_RELEASE/$4" "$6/"
        ;;
    *) exit 1 ;;
esac
MOCK
chmod +x -- "$work/bin/gh"
[[ $(type -P gh) == "$work/bin/gh" ]]

bash "$release_script" check-tag "$tag"
if bash "$release_script" check-tag "$tag-rc.1"; then exit 1; fi
printf 'Test installer bytes\n' > "$work/setup.exe"
bash "$release_script" prepare "$work/setup.exe" "$work/assets"
[[ $(sha256sum < "$work/setup.exe") == "$(sha256sum < "$work/assets/$installer")" ]]
(cd -- "$work/assets" && sha256sum --check "$checksum")

# With no Release, create it from the existing tag with both assets.
bash "$release_script" publish "$tag" "$work/assets"
[[ $(sha256sum < "$work/assets/$installer") == "$(sha256sum < "$MOCK_RELEASE/$installer")" ]]
[[ $(sha256sum < "$work/assets/$checksum") == "$(sha256sum < "$MOCK_RELEASE/$checksum")" ]]
[[ $(cat "$MOCK_CALLS") == $'view\ncreate' ]]

# Add Windows files to a Linux Release without overwriting its archive or checksum.
rm -- "$MOCK_RELEASE/$installer" "$MOCK_RELEASE/$checksum"
printf 'Linux package\n' > "$MOCK_RELEASE/finput-linux-x86_64.tar.gz"
printf 'Linux checksum\n' > "$MOCK_RELEASE/SHA256SUMS"
: > "$MOCK_CALLS"
bash "$release_script" publish "$tag" "$work/assets"
[[ $(cat "$MOCK_CALLS") == $'view\nupload' ]]
[[ $(cat "$MOCK_RELEASE/finput-linux-x86_64.tar.gz") == 'Linux package' ]]
[[ $(cat "$MOCK_RELEASE/SHA256SUMS") == 'Linux checksum' ]]

# Exact retries are harmless. A conflicting published asset or bad checksum blocks upload.
: > "$MOCK_CALLS"
bash "$release_script" publish "$tag" "$work/assets"
[[ $(cat "$MOCK_CALLS") == $'view\ndownload\ndownload' ]]
printf 'Existing published bytes\n' > "$MOCK_RELEASE/$installer"
: > "$MOCK_CALLS"
if bash "$release_script" publish "$tag" "$work/assets"; then exit 1; fi
[[ $(cat "$MOCK_CALLS") == $'view\ndownload' ]]
[[ $(cat "$MOCK_RELEASE/$installer") == 'Existing published bytes' ]]
: > "$MOCK_CALLS"
printf 'Changed local bytes\n' > "$work/assets/$installer"
if bash "$release_script" publish "$tag" "$work/assets"; then exit 1; fi
[[ ! -s $MOCK_CALLS ]]
printf 'Windows publication tests passed using a local GitHub CLI mock.\n'

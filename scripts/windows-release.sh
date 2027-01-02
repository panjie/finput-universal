#!/usr/bin/env bash
set -euo pipefail

installer=FinputSetup-windows-x64.exe
checksum=SHA256SUMS-windows-x64.txt
repo_root="$(cd -- "$(dirname -- "${BASH_SOURCE[0]}")/.." && pwd)"

check_tag() {
    local version
    version=$(tr -d '\r\n' < "$repo_root/VERSION")
    if [[ ! $version =~ ^(0|[1-9][0-9]*)\.(0|[1-9][0-9]*)\.(0|[1-9][0-9]*)$ || $1 != "v$version" ]]; then
        printf 'Windows release tag %s must match VERSION (%s).\n' "$1" "$version" >&2
        return 1
    fi
}

prepare_assets() {
    local executable=$1 directory=$2
    test -s "$executable"
    mkdir -p -- "$directory"
    cp -- "$executable" "$directory/$installer"
    (cd -- "$directory" && sha256sum -- "$installer" > "$checksum")
}

same_asset() {
    local local_hash remote_hash
    local_hash=$(sha256sum < "$1") || return 1
    remote_hash=$(sha256sum < "$2") || return 1
    [[ $local_hash == "$remote_hash" ]]
}

publish_assets() {
    local tag=$1 directory=$2 existing name scratch checksums
    local -a missing=()
    : "${GITHUB_REPOSITORY:?Set the GitHub repository to publish to}"
    check_tag "$tag"
    test -s "$directory/$installer"
    test -s "$directory/$checksum"
    checksums=$(cd -- "$directory" && sha256sum -- "$installer")
    if [[ $checksums != "$(cat -- "$directory/$checksum")" ]]; then
        printf 'Windows installer checksum does not match.\n' >&2
        return 1
    fi

    if ! existing=$(gh release view "$tag" --repo "$GITHUB_REPOSITORY" --json assets --jq '.assets[].name'); then
        if gh release create "$tag" "$directory/$installer" "$directory/$checksum" \
            --repo "$GITHUB_REPOSITORY" --verify-tag --generate-notes; then
            return
        fi
        # Another job or maintainer may have created the release in the meantime.
        existing=$(gh release view "$tag" --repo "$GITHUB_REPOSITORY" --json assets --jq '.assets[].name')
    fi

    scratch=$(mktemp -d)
    trap 'rm -f -- "$scratch/$installer" "$scratch/$checksum"; rmdir -- "$scratch"' EXIT
    for name in "$installer" "$checksum"; do
        if grep -Fxq -- "$name" <<< "$existing"; then
            gh release download "$tag" --repo "$GITHUB_REPOSITORY" --pattern "$name" --dir "$scratch"
            if ! same_asset "$directory/$name" "$scratch/$name"; then
                printf 'Release %s already contains a different %s. Existing assets were preserved.\n' "$tag" "$name" >&2
                exit 1
            fi
        else
            missing+=("$directory/$name")
        fi
    done
    if (( ${#missing[@]} )); then
        gh release upload "$tag" "${missing[@]}" --repo "$GITHUB_REPOSITORY"
    else
        printf 'Windows release assets for %s are already published.\n' "$tag"
    fi
    rm -f -- "$scratch/$installer" "$scratch/$checksum"
    rmdir -- "$scratch"
    trap - EXIT
}

case "${1:-}" in
    check-tag) [[ $# == 2 ]] && check_tag "$2" ;;
    prepare) [[ $# == 3 ]] && prepare_assets "$2" "$3" ;;
    publish) [[ $# == 3 ]] && publish_assets "$2" "$3" ;;
    *)
        printf 'Usage: %s {check-tag TAG|prepare INSTALLER DIRECTORY|publish TAG DIRECTORY}\n' "$0" >&2
        exit 2
        ;;
esac

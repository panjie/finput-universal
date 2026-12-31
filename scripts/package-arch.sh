#!/usr/bin/env bash
# Build a local package from a committed revision and prepared offline data.
set -euo pipefail
cd "$(dirname "$0")/.."
data=$(realpath "${1:-build/full-input}")
files=(finput_zh_{zi,wanxiang,it}.dict.yaml finput_japanese.dict.yaml
       finput_zh_prediction.tsv finput_japanese_symbols.txt finput_completion_categories.tsv
       finput-zh-{v1,rerank-v1}.safetensors finput-ja-{v1,s9}.bin)
for name in "${files[@]}"; do
  [[ -f "$data/$name" ]] || { echo "Missing $data/$name" >&2; exit 1; }
done
mkdir -p build
work=$(mktemp -d "$PWD/build/arch.XXXXXXXX")
revision=$(git rev-parse HEAD)
git archive --prefix=finput/ -o "$work/finput.tar" "$revision"
tar --append --file="$work/finput.tar" --dereference --transform='s,^,full-input/,' -C "$data" "${files[@]}"
digest=$(sha256sum "$work/finput.tar" | cut -d' ' -f1)
version=$(git rev-list --count "$revision")
sed -e "s/'SKIP'/'$digest'/" -e "s/^pkgrel=1$/pkgrel=$version/" packaging/arch/PKGBUILD >"$work/PKGBUILD"
cd "$work"
echo "Building $revision in $work"
makepkg --clean
makepkg --packagelist

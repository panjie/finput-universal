#!/usr/bin/env bash
# Run inside the target distribution, with prepared model and dictionary data.
set -euo pipefail
cd "$(dirname "$0")/.."
format=${1:?usage: package-linux.sh deb|rpm [output-directory]}
out=$(realpath -m "${2:-build/$format}")
case "$format" in
  deb) libdir=lib/$(dpkg-architecture -qDEB_HOST_MULTIARCH); lua=lua5.4 ;;
  rpm) libdir=$(rpm --eval '%{_lib}'); lua=lua ;;
  *) echo "Expected deb or rpm" >&2; exit 2 ;;
esac
data=$PWD/build/full-input
for name in finput_zh_{zi,wanxiang,it}.dict.yaml finput_japanese.dict.yaml \
    finput_zh_prediction.tsv finput_japanese_symbols.txt finput_completion_categories.tsv \
    finput-zh-{v1,rerank-v1}.safetensors finput-ja-{v1,s9}.bin; do
  [[ -s "$data/$name" ]] || { echo "Missing $data/$name" >&2; exit 1; }
done
# Use the Rime revisions listed in resources/THIRD-PARTY-NOTICES.
manifest=$PWD/packaging/linux/rime.sha256
mkdir -p "$out/share/rime-data"
(
  cd "$out/share/rime-data"
  if ! sha256sum -c --status "$manifest"; then
    for file in default key_bindings punctuation pinyin; do
      repo=rime-prelude/3c602fdb0dcca7825103e281efc50ef7580f99ec
      if [[ $file == pinyin ]]; then
        repo=rime-luna-pinyin/9593090080294a7dfc3c864c087e4070459c0168
      fi
      curl -fsSL --retry 3 "https://raw.githubusercontent.com/rime/$repo/$file.yaml" -o "$file.yaml"
    done
    sha256sum -c "$manifest"
  fi
)
ln -sfn /usr/share/opencc "$out/share/opencc"
cmake -S . -B "$out/build" -DCMAKE_BUILD_TYPE=Release -DCMAKE_INSTALL_PREFIX=/usr \
  -DCMAKE_INSTALL_LIBDIR="$libdir" -DFINPUT_FULL_DATA="$data" -DFINPUT_LUA="$lua" \
  -DFINPUT_RIME_DIR="$out/share/rime-data" -DFINPUT_PACKAGE_FORMAT="${format^^}" -DBUILD_TESTING=ON
cmake --build "$out/build" --parallel "${JOBS:-3}"
FINPUT_TEST_TIMEOUT=60 ctest --test-dir "$out/build" --parallel 2 --output-on-failure
cd "$out"
cpack --config build/CPackConfig.cmake
sha256sum fcitx5-finput*."$format" > SHA256SUMS

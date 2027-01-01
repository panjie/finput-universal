#!/usr/bin/env bash
# Build dependencies in disposable CI containers.
set -euo pipefail
case "$1" in
  deb)
    export DEBIAN_FRONTEND=noninteractive
    apt-get update
    apt-get install -y --no-install-recommends build-essential cmake pkg-config python3 file \
      curl ca-certificates fcitx5 libfcitx5core-dev librime-dev librime-bin librime-plugin-lua \
      liblua5.4-dev libopencc-dev qt6-base-dev liblayershellqtinterface-dev libzip-dev
    ;;
  rpm)
    dnf -y --disable-repo=fedora-cisco-openh264 --setopt=install_weak_deps=False install \
      gcc-c++ cmake make rpm-build pkgconf-pkg-config python3 file /usr/bin/curl ca-certificates \
      fcitx5 fcitx5-devel librime-devel librime-lua librime-tools lua-devel opencc-devel \
      qt6-qtbase-devel layer-shell-qt-devel libzip-devel
    ;;
  *) exit 2 ;;
esac

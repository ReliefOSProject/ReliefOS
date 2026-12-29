#!/usr/bin/env bash
set -euo pipefail

case "${1:-}" in
  checks)
    packages=(shellcheck cpio gawk util-linux kmod python3 python3-pil python3-yaml gzip zstd)
    ;;
  build)
    packages=(build-essential clang libclang-rt-dev lld llvm bison flex gettext gnupg
      git make file pkg-config python3 cpio curl libncurses-dev)
    ;;
  desktop)
    packages=(build-essential clang libclang-rt-dev bison flex gettext desktop-file-utils
      gnupg pkg-config libx11-dev libfltk1.3-dev libpng-dev libglib2.0-dev libsqlite3-dev libmbedtls-dev libjson-c-dev
      libasound2-dev libcairo2-dev libfreetype6-dev libpango1.0-dev libcups2-dev
      libarchive-dev libxml2-dev libmicrohttpd-dev libqrencode-dev poppler-utils ffmpeg libavcodec-dev libavformat-dev
      libavutil-dev libswresample-dev libswscale-dev libssl-dev openssl e2fsprogs dosfstools exfatprogs
      libext2fs-dev util-linux python3 python3-pil xvfb xauth fonts-noto-cjk)
    ;;
  kernel)
    packages=(build-essential clang libclang-rt-dev llvm lld bison flex git make
      python3 pkg-config libelf-dev libmbedtls-dev e2fsprogs dosfstools exfatprogs
      xorriso squashfs-tools kmod cpio strace util-linux)
    ;;
  smoke)
    packages=(qemu-system-x86 qemu-utils ovmf python3-pil tesseract-ocr dosfstools mtools gnupg gcc libc6-dev)
    ;;
  *) echo 'Usage: install.sh checks|build|desktop|kernel|smoke' >&2; exit 2 ;;
esac

if [[ ${RUNNER_ENVIRONMENT:-} == github-hosted && -f /etc/apt/apt-mirrors.txt ]]; then
    # The hosted runner's regional HTTP mirror can stall even during apt update.
    printf '%s\n' https://archive.ubuntu.com/ubuntu/ | sudo tee /etc/apt/apt-mirrors.txt >/dev/null
fi
apt_options=(-o Acquire::Retries=2 -o Acquire::http::Timeout=25 -o Acquire::https::Timeout=25)
sudo apt-get update "${apt_options[@]}"
sudo apt-get install "${apt_options[@]}" --yes --no-install-recommends "${packages[@]}"

# Let the job use nested KVM when the hosted runner exposes the device.
if [[ $1 == smoke && ${RUNNER_ENVIRONMENT:-} == github-hosted && -c /dev/kvm ]]; then
    if [[ ! -r /dev/kvm || ! -w /dev/kvm ]]; then
        sudo chown -- "$(id -u)" /dev/kvm
        sudo chmod u+rw -- /dev/kvm
    fi
fi

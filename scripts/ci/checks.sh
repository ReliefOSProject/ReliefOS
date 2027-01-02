#!/usr/bin/env bash
set -euo pipefail

shellcheck scripts/ci/{install,checks,smoke,arch-host,arch-packages}.sh tools/build/arch-{root,libreliefos,paru,desktop,filesystem,kernel,boot}.sh \
  tools/build/arch-image{,-build}.sh tools/build/arch-installer-build.sh tools/build/arch-live-{initramfs,startup}.sh \
  packages/arch/reliefos-desktop/{desktop-session,icewm-startup,xorg-login-server} \
  system/xorg/{xorg-prepare,xorg-tty-wrapper} \
  packages/arch/reliefos-filesystem/reliefos-update \
  packages/arch/reliefos-boot/reliefos-{mkinitramfs,mkbundle,boot-preflight,boot-update} \
  packages/arch/reliefos-boot/reliefos-modules-load-prepare \
  packages/arch/reliefos-boot/reliefos-kernel-prune \
  tools/build/arch-rootfs{,-install}.sh tools/build/arch-guest-packages.sh \
  tools/build/glibc-runtime-headers.sh userland/apps/installer/arch-offline-install.sh \
  system/installer/installer-session system/installer/live-init \
  tools/build/arch-rpr-{sign,trust,kernel-check,package-check}.sh \
  tests/integration/arch-{runtime,kernel,boot}-package.sh tests/integration/arch-boot-hook.sh \
  tests/integration/arch-rpr-{testing,pacman}.sh \
  tests/integration/arch-{kernel-prune,kernel-prune-container,systemd-boot,systemd-entry}.sh \
  tests/integration/arch-kernel-upgrade{,-build}.sh
shellcheck scripts/ci/{pages-inputs,restore-rpr,publish-pages}.sh
shellcheck -s sh packages/arch/reliefos-desktop/reliefos-desktop.install
/usr/bin/python3 tools/check_github_forms.py
/usr/bin/python3 -m unittest discover -s tools/tests -p 'test_ci*.py' -v

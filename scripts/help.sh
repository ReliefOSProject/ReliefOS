#!/bin/sh
set -eu
cat <<HELP
ReliefOS — glibc, pacman and systemd

  make doctor        check the Linux host and local Docker engine
  make fetch         provision the isolated Arch root and fetch pinned inputs
  make fetch-check   check the cached GRUB archive and ReliefNT source URLs
  make build         build the kernel and pacman packages without signing
  make arch-kernel   build only the versioned kernel and its update package
  make userland      build libreliefos and the graphical application packages
  make sdk           build the installable libreliefos development package
  make rpr-testing   sign a repository snapshot with an explicitly selected key
  make rootfs        assemble a system rootfs from a signed RPR snapshot
  make image-vmdk    compose a BIOS/UEFI disk from the assembled rootfs
  make installer     compose the signed-repository GUI/TUI installation ISO
  make all           build, sign and compose the disk and installation ISO
  make release       as all; guard the kernel pin and assemble a local Pages tree
  make pages         assemble Pages from existing signed products
  make run-only      boot an existing disk image
  make run-installer boot the existing installation ISO
  make test          run the host regression suites
  make htmldocs      build the documentation

Product output: $O (ARCH=$ARCH PROFILE=$PROFILE)
See Documentation/kbuild/building.rst for signing and non-Arch hosts.
HELP

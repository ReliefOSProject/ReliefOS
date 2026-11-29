#!/bin/sh
# List the public build surface. Must run with no compiler installed and must
# not configure, download or build anything.
set -u

cat <<'HELP'
ReliefOS build system (Linux Kbuild / Kconfig)

  make                 same as `make help`; never downloads or builds
  make help            this message
  make doctor          check host tools, target toolchain and third-party bits
  make fetch           explicit native download stage: fetch and verify locked sources,
                       parent and kernel checkout alike
  make fetch-check     probe every locked URL without downloading anything;
                       name the packages whose address answers 404 or nothing

  make arch-doctor     check the generic Linux host for the isolated Arch build root
  make arch-fetch      prepare the signed Arch toolchain and locked kernel/paru sources
  make arch-build      build the kernel, install bundle and Arch packages offline
  make arch-rpr-testing  sign a local testing pacman repository from the Arch build output
  make arch-rootfs     assemble a staging systemd rootfs from Arch and a signed testing snapshot

  make defconfig       reset OS and ReliefNT configurations to their defaults
  make olddefconfig    resolve new symbols non-interactively, keep user choices
  make kernel-menuconfig     configure native kernel y/m/n selections
  make kernel-olddefconfig   resolve new kernel options, preserving choices
  make kernel-allmodconfig   build eligible kernel components as modules
  make menuconfig      edit the configuration of the selected output directory
  make migrate-config  explicitly rename old component symbols in O/.config
  make regen-component-kconfig  regenerate Kconfig.components from components.toml

  make tools           build this project's C host tools (HOSTCC only)
  make kernel          freestanding kernel image and debug symbols
  make userland        ring-3 programs and libraries
  make runtime         normal/installer shared and static runtime libraries
  make reliefos-pam    Linux-PAM and ReliefOS password-policy module
  make musl-sdk        relocatable musl SDK subset and tar.gz archive
  make sdk             alias of musl-sdk (built from build output)
  make rootfs          staged root filesystem
  make apk-repo        signed local package repository
  make htmldocs        strict Sphinx manual in O/Documentation/html
  make image-vmdk      BIOS + UEFI GPT disk image
  make iso             BIOS + UEFI live ISO
  make installer       BIOS + UEFI installer ISO
  make rpr-pages       local signed APK/kernel subtree (does not publish)
  make pages           full GitHub Pages tree: home, download/, rpr/, docs/ (does not publish)
  make site            alias of pages
  make download-page   alias of pages (single atomic output)
  make docs-page       alias of pages (separate Documentation/ manuals from both repositories)
  make release         all plus pages
  make all             kernel userland runtime sdk apk-repo image-vmdk iso installer

  make run             boot the VMDK in QEMU          (no root required)
  make run-iso         boot the live ISO in QEMU
  make run-installer   boot the installer ISO in QEMU
  make run-only        boot the existing VMDK without rebuilding
  make run-iso-only    boot the existing live ISO without rebuilding
  make run-installer-only  boot the existing installer ISO without rebuilding

  make test-tools      C host tool tests, plain and under ASan/UBSan
  make test-build      shell contract tests for the build surface
  make test-vdso       delegate vDSO ELF, timekeeper and mapping/auxv checks
  make test-kernel-host run standalone ReliefNT host regression suites
  make test-kernel-ownership check standalone ReliefNT test ownership
  make test-system-update signed package and offline repair regressions
  make test-kernel-update signed kernel update, package repair and A/B preflight regressions
  make test-boot-health real GRUB BIOS/UEFI trial, confirmation and fallback checks
  make test            core build, system-update, kernel-update and boot-health gates
  make test-long       repeated -j1/-j8 comparisons and interrupt recovery
  make test-smoke      BIOS + UEFI QEMU checks for all three media (sequential)
  make test-legacy     kernel legacy group plus OS userspace regressions

  make clean           remove built products in $(O), keep configuration
  make distclean       also remove configuration in $(O); keeps the download cache
  leonos-pam remains an accepted alias for reliefos-pam

Variables
  ARCH=x86_64          only x86_64 is supported today; anything else is an error
  PROFILE=debug|release  compile policy; anything else is an error
  O=PATH               default out/<arch>/<profile>; arch-* uses out/arch-root/<arch>/<profile>
  ARCH_JOBS=n          parallel Kbuild jobs in the Arch root (default: nproc)
  V=1                  echo the real command, its working directory and overrides
  QEMU_BOOT=uefi|bios   run firmware, default uefi
  QEMU_FIRMWARE=FILE   OVMF firmware for uefi; unused for bios
  QEMU_INSTALLER_DISK=FILE  attach an optional target disk to installer QEMU (qcow2 by default)
  QEMU_INSTALLER_DISK_FORMAT=FORMAT  qcow2, raw or vmdk disk image format
  QEMU_RUN_DISK=FILE   select a disk image for run-only (qcow2 by default; relative to repo root)
  QEMU_RUN_DISK_FORMAT=FORMAT  qcow2, raw or vmdk disk image format
  CPUS=n               override Kconfig guest CPU count
  MEMORY=4G            guest memory for the run targets
  TOOLCHAIN=FILE       toolchain description, default configs/toolchains/llvm-x86_64.mk
  CC/CXX/AR/LD/OBJCOPY/STRIP=  explicit target tool override (command line only)
  HOSTCC=              host compiler for the C helpers; independent of CC
  SOURCE_DATE_EPOCH=N  pin generated timestamps for reproducible output
  RELIEFOS_CACHE=      shared download cache override
  RELIEFOS_LOCK=       dependency lock override
  RELIEFOS_*_TOOL=     host helper executable overrides
  old LEONOS_* inputs remain accepted; a supplied RELIEFOS_* value takes priority
  RELIEFOS_BUILD_OWNER   internal lock token; nested makes inherit it, and setting
                       it by hand is the only way to skip the lock deliberately

Environment values of ARCH, PROFILE, O and the target tools are ignored so an
unrelated shell setting cannot silently change what gets built.

Examples
  make doctor
  make fetch
  make defconfig PROFILE=debug
  make kernel PROFILE=debug -j8
  make installer PROFILE=release -j8
  make run CPUS=2 MEMORY=4G
  make kernel V=1
  make test-build
  make kernel O=out/x86_64/debug -j8   # alongside a release build: different O,
                                       # so both are allowed to run

Concurrency
  Two builds that share one output directory do not interleave: the second make
  exits non-zero and names the owner pid. Build the other configuration into a
  different O= instead. make -n, make -q, help and doctor never take that lock,
  so inspecting a tree that is being built still works.

Diagnosing
  make --trace, make -n and make -p are the supported inspection tools.
  Note that `make -n` is not a side-effect-free sandbox: Make may rebuild
  generated files it includes and may run recursive rules. Plain help, doctor
  and clean never regenerate configuration or start a production build.

Third-party sources
  Git submodules under third_party/ must be initialised before any image build:
      git submodule update --init --recursive
HELP

# ReliefOS automation

`ci.yml` runs on pushes and pull requests targeting `main` or
`rewrite/new-os` and supports manual dispatch. `tools/ci.py` selects
checks from the actual merge diff. Documentation-only changes can use
the reusable Sphinx workflow. SourceHut mirroring is independent.

## Build and regressions

The checks job lints GitHub workflows and shell scripts and runs CI
orchestration unit tests. The native regression matrix runs build,
desktop and ReliefNT host suites. `scripts/ci/install.sh` and the local
setup action provide their dependencies.

The Arch build-root matrix runs the public entry on Ubuntu 24.04 and
Debian 13 userspace. The Debian container uses the runner's kernel and
Docker engine. Both jobs produce the kernel, its install manifest and
glibc-based pacman packages from the same isolated toolchain.

The Ubuntu job uses a disposable OpenPGP identity to publish a local
testing RPR and checks pacman install, update and signature rejection.
It assembles the system root, disk and online installer, then runs a
two-generation signed kernel upgrade and verifies boot confirmation,
module reload and fallback. The job uploads the exact media for smoke
tests and retains failing upgrade logs.

## Boot and status

BIOS and UEFI jobs download the same media, start the online installer
and boot the assembled system as systemd PID 1. The smoke checks cover
merged-usr, packages, ext4 and the ESP, core services and boot confirmation.
QEMU jobs retain serial logs and result records.

Select **CI result** as the required branch check. It reports every
required job and treats a missing or failed result as a failure.
Production publishing is performed separately following the release
guide, using a complete signed RPR snapshot and the matching media.

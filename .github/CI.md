# ReliefOS automation

`ci.yml` runs on pushes to `main` and `rewrite/new-os`, pull requests against
any target branch, merge queue checks, and manual dispatch. Pushes, merge queue
checks, and manual runs execute all validation stages. For pull requests,
`tools/ci.py` selects stages from the diff between the base and proposed merge
commits. Documentation-only changes also run `check-docs.yml`. Changes confined
to Issue Forms and the pull request template run the repository checks.
SourceHut mirroring is independent.

## Build and regressions

The repository checks lint GitHub workflows and shell scripts, validate Issue
Forms, and test CI orchestration. The native matrix runs the build, desktop,
and ReliefNT host suites. `scripts/ci/install.sh` and the local setup action
provide their dependencies.

The reusable `check-arch.yml` workflow runs the public Arch build entry on
Ubuntu 24.04 and Debian 13 userspace. The Debian container uses the runner's
kernel and Docker engine. Both jobs produce the kernel, its install manifest and
glibc-based pacman packages from the same isolated toolchain.

The Ubuntu job uses a disposable OpenPGP identity to publish a local
testing RPR and checks pacman install, update and signature rejection.
It assembles the system root, disk and offline installer, then runs a
two-generation signed kernel upgrade and verifies boot confirmation,
module reload and fallback. It applies the update once, then runs the
BIOS and UEFI checks concurrently on private disk overlays. Each firmware
boots the new kernel before the previous one, and attempts the unconfirmed
slot before checking automatic fallback on a separate overlay.

## Boot and status

The Ubuntu job also boots the generated ISO and disk locally on BIOS and
UEFI in parallel. The smoke checks cover the installer boot without a NIC, systemd PID 1,
merged-usr, packages, ext4 and the ESP, core services and boot confirmation.
The job records a manifest before QEMU starts and verifies its checksums after
the boot tests. If a boot test fails, the remaining boot tests still run and
collect evidence. The verified ISO, VMDK, and manifest are uploaded as
`reliefos-images-<sha>`. Boot and upgrade evidence are uploaded separately as
`reliefos-boot-<sha>` and `reliefos-arch-upgrade-<sha>`. Failing build logs are
available in `arch-build-<host>-diagnostics` and `native-<group>-diagnostics`.

Select **CI result** as the required branch check. It reports every
required job and treats a missing or failed result as a failure.

## Reproduce checks locally

Run these commands from the repository root with recursive submodules present.
The dependency helper uses APT. Install the packages in
`Documentation/requirements.txt` for the Sphinx checks. The Arch checks also
need Docker, and the boot tests use QEMU and OVMF.

```sh
actionlint
bash scripts/ci/install.sh checks
bash scripts/ci/checks.sh
python3 tools/test_documentation.py
make -j2 HOSTCC=clang O=out/ci-native test-ci-build test-ci-desktop test-ci-kernel
bash scripts/ci/arch-host.sh ubuntu-24.04 out/ci-arch-root
bash scripts/ci/arch-packages.sh out/ci-arch-root
bash scripts/ci/install.sh smoke
bash tests/integration/arch-rpr-testing.sh out/ci-arch-root --with-rootfs
make O=out/ci-arch-root image-vmdk
bash scripts/ci/smoke.sh out/ci-arch-root
```

Use the matching dependency profile in `scripts/ci/install.sh` for each native
matrix group. To test one firmware locally, set `SMOKE_FIRMWARE=bios` or
`SMOKE_FIRMWARE=uefi`. The UEFI path also tries the Installer ISO as USB media.

## Production Pages and RPR

A successful CI result for a push to `main` triggers the production publisher.
To retry from Actions, run **ReliefOS CI** on `main` with **publish_pages**
enabled. The publisher takes the tested unsigned packages and installer
tools from the same CI run and checks their commit and SHA-256 before use.
The publisher signs a production repository and assembles an ISO against
it. The workflow serializes deployments and skips commits already deployed
or superseded on `main`.

Configure the `github-pages` environment for `main` deployments. Set the
`RPR_SIGNING_FINGERPRINT` Actions variable to the primary fingerprint from
`packages/arch/reliefos-keyring/production-fingerprint`. Set the
`RPR_SIGNING_KEY_B64` Actions secret to a base64-encoded OpenPGP secret-subkey
export that can sign in batch mode. The caller passes this secret by name so
the reusable publish job can resolve it from its `github-pages` environment.
Retain the primary secret key and its revocation certificate in
project-controlled backup storage.

The default repository is `https://reliefosproject.github.io/ReliefOS/rpr`.
The build and offline installer verify packages using the selected snapshot key.
Installed systems configured for the default URL trust the packaged production
public key for updates. Override `RPR_SERVER_URL` to use a self-hosted snapshot
and its own key for updates.

Pages serves the signed pacman repository, manuals, and a checksummed ISO
download page. The ISO is an asset of a snapshot-specific GitHub Release
because it exceeds the Pages site limit. After successful deployment, the
publisher keeps the live rolling ISO and one previous installer and prunes
older generated rolling Releases and tags.

The RPR page lists packages from the signed sync database, with installation
commands, dependencies, and recent source commits up to each package's build
date. The publisher verifies the previous signed snapshot, preserves its package
URLs during the handover, and reuses already published package bytes for unchanged
fixed package versions. Bump the PKGBUILD version or release when changing one
of those packages. For a versioned kernel package with the same filename, the
publisher keeps the already signed archive when package metadata and installed
contents match. Changes to Arch build provenance alone can change the archive
checksum between builds.

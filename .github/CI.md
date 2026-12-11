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
The job verifies the checksums around the smoke tests and uploads the tested
media once for download. QEMU serial logs and result records are available
as separate artifacts.

Select **CI result** as the required branch check. It reports every
required job and treats a missing or failed result as a failure.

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

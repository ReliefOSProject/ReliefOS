# SPDX-License-Identifier: Apache-2.0
"""Build disposable guest probes with the product's offline Arch toolchain."""

import hashlib
import os
from pathlib import Path
import subprocess

ROOT = Path(__file__).resolve().parents[1]
ARCH_RECIPE = ROOT / "tools/build/arch-root.Dockerfile"
GLIBC_INTERPRETER = "/lib64/ld-linux-x86-64.so.2"


def build_image() -> str:
    digest = hashlib.sha256(ARCH_RECIPE.read_bytes()).hexdigest()
    return f"reliefos-arch-build:{digest}"


def compile_guest(output: Path, arguments, *, compiler="gcc", read_only=()):
    """Compile into a scratch directory without copying a libc into the guest."""
    output = output.resolve()
    references = [ROOT, *(Path(path).resolve(strict=True) for path in read_only)]
    mounts = []
    for path in dict.fromkeys(references):
        if path == output.parent:
            continue
        mounts.extend(("--mount", f"type=bind,src={path},dst={path},readonly,bind-recursive=disabled"))
    mounts.extend(("--mount",
                   f"type=bind,src={output.parent},dst={output.parent},bind-recursive=disabled"))
    if any("," in str(path) for path in [*references, output.parent]):
        raise ValueError("probe build paths cannot contain commas")
    subprocess.run([
        "docker", "run", "--rm", "--pull=never", "--platform=linux/amd64",
        "--network=none", "--read-only", "--cap-drop=ALL", "--security-opt=no-new-privileges",
        "--tmpfs", "/tmp:rw,nosuid,nodev,mode=1777", "--env", "HOME=/tmp",
        "--user", f"{os.getuid()}:{os.getgid()}", "--workdir", str(ROOT),
        *mounts, build_image(), compiler, *map(str, arguments), "-o", str(output),
    ], check=True, cwd=ROOT)


def systemd_oneshot(command: str, description: str, *, after="local-fs.target") -> str:
    """Make a fixture service whose lifetime covers the actual probe command."""
    return (f"[Unit]\nDescription={description}\nAfter={after}\n\n"
            f"[Service]\nType=oneshot\nExecStart={command}\n\n"
            "[Install]\nWantedBy=multi-user.target\n")


def systemd_paths(unit_name: str) -> tuple[str, str]:
    """Return a unit file and its local systemd enablement link."""
    directory = "/etc/systemd/system"
    return f"{directory}/{unit_name}.service", \
        f"{directory}/multi-user.target.wants/{unit_name}.service"



def run_guest(disk: Path, output: Path, check: Path, *files: Path,
              firmwares="bios", timeout=180, cpus=2, memory=4096, nics=(), cycle_link=None, data_disks=(), root_bus='ahci'):
    """Run a check in a fresh overlay of the packaged system."""
    command = ["python3", ROOT / "tools/test_arch_systemd_qemu.py",
               "--disk", Path(disk).resolve(strict=True), "--output", output,
               "--firmwares", firmwares, "--timeout", timeout,
               "--cpus", cpus, "--memory", memory, "--root-bus", root_bus, "--guest-check", check]
    for file in files:
        command.extend(("--guest-file", file))
    for model in nics:
        command.extend(("--network-device", model))
    for bus, image in data_disks:
        command.extend(("--data-disk", bus, image))
    if cycle_link is not None:
        command.extend(("--cycle-link", cycle_link))
    subprocess.run(list(map(str, command)), cwd=ROOT, check=True)

#!/usr/bin/env python3
"""Run static and dynamic glibc vDSO probes on a private copy of a ReliefOS disk image."""
from __future__ import annotations

import argparse
import hashlib
import json
import os
from pathlib import Path
import re
import shutil
import struct
import subprocess
import sys
import tempfile
import time

from arch_guest import GLIBC_INTERPRETER, build_image, compile_guest, systemd_oneshot, systemd_paths
from qemu_control import qmp_quit

ROOT = Path(__file__).resolve().parents[1]
DEFAULT_IMAGE = ROOT / "out/arch-root/x86_64/release/images/reliefos.vmdk"
OVMF = Path("/usr/share/edk2/x64/OVMF.4m.fd")
PROBE_SOURCE = ROOT / "kernel/reliefnt/tools/tests/vdso_guest_test.c"
SERVICE_PATH, SERVICE_LINK = systemd_paths("reliefos-vdso-guest")
GUEST_TEST_DIR = "/usr/lib/reliefos/tests"
PAGE_SIZE = 512


SERVICE = """#!/bin/sh
exec >/dev/ttyS0 2>&1
/usr/lib/reliefos/tests/vdso-static "$@"
static_status=$?
/usr/lib/reliefos/tests/vdso-dynamic "$@"
dynamic_status=$?
echo "[vdso-runner] DONE static=$static_status dynamic=$dynamic_status"
exit "$((static_status || dynamic_status))"
"""


def run(command: list[object], **kwargs) -> subprocess.CompletedProcess:
    return subprocess.run([str(value) for value in command], cwd=ROOT,
                          check=True, **kwargs)


def file_sha256(path: Path) -> str:
    digest = hashlib.sha256()
    with path.open("rb") as stream:
        for block in iter(lambda: stream.read(8 * 1024 * 1024), b""):
            digest.update(block)
    return digest.hexdigest()


def compile_probes(output: Path) -> tuple[Path, Path]:
    """Compile both glibc linkage modes against the guest toolchain."""
    static_probe = output / "vdso-static"
    dynamic_probe = output / "vdso-dynamic"
    flags = ("-D_GNU_SOURCE", "-O2", "-Wall", "-Wextra", "-Werror", PROBE_SOURCE)
    compile_guest(static_probe, [*flags, "-static", "-no-pie"])
    compile_guest(dynamic_probe, [*flags, "-fPIE", "-pie"])
    static_headers = subprocess.check_output(["readelf", "-l", static_probe], text=True)
    dynamic_headers = subprocess.check_output(["readelf", "-l", dynamic_probe], text=True)
    dynamic_entries = subprocess.check_output(["readelf", "-d", dynamic_probe], text=True)
    if "INTERP" in static_headers:
        raise RuntimeError("the static glibc probe unexpectedly has PT_INTERP")
    if GLIBC_INTERPRETER not in dynamic_headers or "[libc.so.6]" not in dynamic_entries:
        raise RuntimeError("the dynamic probe does not use the guest glibc ABI")
    return static_probe, dynamic_probe


def gpt_partitions(raw: Path) -> list[dict[str, int | str]]:
    result: list[dict[str, int | str]] = []
    with raw.open("rb") as disk:
        disk.seek(PAGE_SIZE)
        header = disk.read(92)
        if len(header) != 92 or header[:8] != b"EFI PART":
            raise ValueError("input disk has no primary GPT header")
        entries_lba = struct.unpack_from("<Q", header, 72)[0]
        entry_count, entry_size = struct.unpack_from("<II", header, 80)
        if entry_count > 4096 or entry_size < 128 or entry_size > 4096:
            raise ValueError("input disk has invalid GPT entry dimensions")
        if entries_lba * PAGE_SIZE + entry_count * entry_size > raw.stat().st_size:
            raise ValueError("input disk has truncated GPT entries")
        for index in range(entry_count):
            disk.seek(entries_lba * PAGE_SIZE + index * entry_size)
            entry = disk.read(entry_size)
            if len(entry) != entry_size:
                raise ValueError("input disk has truncated GPT entry")
            if not any(entry):
                continue
            first, last = struct.unpack_from("<QQ", entry, 32)
            name = entry[56:128].decode("utf-16le", errors="replace").rstrip("\0")
            result.append({"index": index, "first": first, "last": last, "name": name})
    return result


def private_raw_image(image: Path, output: Path) -> tuple[Path, dict[str, int | str]]:
    raw = output / "guest.raw"
    with (output / "convert.log").open("w") as log:
        run(["qemu-img", "convert", "-f", "vmdk", "-O", "raw", image, raw],
            stdout=log, stderr=log)
    partitions = gpt_partitions(raw)
    esp = next((partition for partition in partitions
                if partition["name"] == "RELIEFOS_ESP"), None)
    root = next((partition for partition in partitions
                 if partition["name"] == "RELIEFOS_ROOT"), None)
    if esp is None or root is None:
        raise ValueError("input image needs RELIEFOS_ESP and RELIEFOS_ROOT GPT partitions")
    return raw, {"esp_first": int(esp["first"]), "root_first": int(root["first"]),
                 "root_last": int(root["last"])}


def extract_root(raw: Path, layout: dict[str, int | str], output: Path) -> Path:
    root_image = output / "guest-root.ext4"
    first, last = int(layout["root_first"]), int(layout["root_last"])
    if first < 0 or last < first or (last + 1) * PAGE_SIZE > raw.stat().st_size:
        raise ValueError("invalid root partition extent")
    remaining = (last - first + 1) * PAGE_SIZE
    with raw.open("rb") as disk, root_image.open("wb") as root:
        disk.seek(first * PAGE_SIZE)
        while remaining:
            block = disk.read(min(8 * 1024 * 1024, remaining))
            if not block:
                raise ValueError("input disk ended inside its root partition")
            root.write(block)
            remaining -= len(block)
    return root_image


def debugfs_exists(root_image: Path, guest_path: str) -> bool:
    status = subprocess.run(
        ["debugfs", "-R", f"stat {guest_path}", str(root_image)],
        cwd=ROOT, text=True, stdout=subprocess.PIPE, stderr=subprocess.STDOUT,
        check=False,
    )
    if "File not found" in status.stdout:
        return False
    if status.returncode != 0:
        raise RuntimeError(f"cannot inspect {guest_path} in private root: {status.stdout}")
    return "Inode:" in status.stdout


def add_missing_root_directory(root_image: Path, guest_path: str,
                               commands: list[str]) -> None:
    if debugfs_exists(root_image, guest_path):
        return
    parent = str(Path(guest_path).parent)
    if parent != guest_path:
        add_missing_root_directory(root_image, parent, commands)
    commands.append(f"mkdir {guest_path}")


def test_account_commands(root: Path, output: Path) -> list[str]:
    """Prepare the ordinary user for disposable desktop regression disks."""
    result = []
    add_missing_root_directory(root, "/home/test", result)
    result += ["set_inode_field /home/test uid 1000", "set_inode_field /home/test gid 1000",
               "set_inode_field /home/test mode 040700"]
    password = subprocess.check_output(["openssl", "passwd", "-6", "-stdin"], input="test\n", text=True).strip()
    for name, entry in (
        ("passwd", "test:x:1000:1000:ReliefOS QA user:/home/test:/bin/bash"),
        ("shadow", f"test:{password}:20000:0:99999:7:::"),
        ("group", "test:x:1000:"),
        ("gshadow", "test:!::"),
    ):
        target = f"/etc/{name}"
        scratch = output / f"qa-{name}"
        run(["debugfs", "-R", f'dump {target} "{scratch}"', root],
            stdout=subprocess.DEVNULL, stderr=subprocess.DEVNULL)
        records = scratch.read_text().splitlines()
        if name in ("passwd", "group"):
            for record in records:
                fields = record.split(":")
                if fields[2] == "1000" and fields[0] != "test":
                    raise ValueError("the source desktop image already uses test UID or GID 1000")
        records = [record for record in records if not record.startswith("test:")]
        if name in ("group", "gshadow"):
            for index, record in enumerate(records):
                fields = record.split(":")
                if fields[0] == "tty" and "test" not in fields[-1].split(","):
                    fields[-1] = ",".join(filter(None, (fields[-1], "test")))
                    records[index] = ":".join(fields)
        scratch.write_text("\n".join((*records, entry)) + "\n")
        protected = name.endswith("shadow")
        scratch.chmod(0o600)
        result += [f"rm {target}", f'write "{scratch}" {target}',
                   f"set_inode_field {target} mode {'0100600' if protected else '0100644'}"]
    return result


def inject_root(root_image: Path, output: Path, static_probe: Path,
                dynamic_probe: Path, require_hres: bool = False,
                require_pvclock: bool = False) -> None:
    """Install only probe files and the systemd unit into a disposable root."""
    commands_path = output / "debugfs.commands"
    commands: list[str] = []
    add_missing_root_directory(root_image, GUEST_TEST_DIR, commands)
    add_missing_root_directory(root_image, str(Path(SERVICE_LINK).parent), commands)
    script = output / "vdso-run"
    script.write_text(SERVICE, encoding="ascii")
    service = output / "reliefos-vdso-guest.service"
    invocation = GUEST_TEST_DIR + "/vdso-run"
    if require_pvclock:
        invocation += " --require-pvclock"
    elif require_hres:
        invocation += " --require-hres"
    service.write_text(systemd_oneshot(invocation, "ReliefOS vDSO guest probe"), encoding="ascii")
    for source, target, mode in (
        (static_probe, GUEST_TEST_DIR + "/vdso-static", "0100755"),
        (dynamic_probe, GUEST_TEST_DIR + "/vdso-dynamic", "0100755"),
        (script, GUEST_TEST_DIR + "/vdso-run", "0100755"),
        (service, SERVICE_PATH, "0100644"),
    ):
        if debugfs_exists(root_image, target):
            raise RuntimeError(f"guest image already contains fixture path {target}")
        commands.extend([f'write "{source}" {target}', f"set_inode_field {target} mode {mode}"])
    commands.append(f"symlink {SERVICE_LINK} ../{Path(SERVICE_PATH).name}")
    commands_path.write_text("\n".join(dict.fromkeys(commands)) + "\n", encoding="utf-8")
    with (output / "debugfs.log").open("w") as log:
        run(["debugfs", "-w", "-f", commands_path, root_image],
            stdout=log, stderr=subprocess.STDOUT)
    if any(not debugfs_exists(root_image, name) for name in (SERVICE_PATH, SERVICE_LINK, invocation.split()[0])):
        raise RuntimeError("guest vDSO fixture was not fully installed")


def require_disk_kernel(raw: Path, esp_first: int, kernel: Path,
                        output: Path) -> dict[str, object]:
    """Match a clean build image to its kernel without modifying GRUB's signed cohort."""
    image_arg = f"{raw}@@{esp_first * PAGE_SIZE}"
    listing = subprocess.check_output(
        ["mdir", "-b", "-s", "-i", image_arg, "::/reliefos/versions"], cwd=ROOT, text=True)
    paths = [line.strip() for line in listing.splitlines()
             if re.fullmatch(r"::/reliefos/versions/[A-Za-z0-9._+-]+/[a-f0-9]{64}/kernel[.]sys",
                             line.strip(), re.IGNORECASE)]
    if len(paths) != 1:
        raise RuntimeError("use a freshly assembled disk with one versioned boot kernel")
    readback = output / "readback-kernel.sys"
    run(["mcopy", "-i", image_arg, paths[0], readback])
    source_hash = file_sha256(kernel)
    read_hash = file_sha256(readback)
    if source_hash != read_hash:
        raise RuntimeError("build kernel differs from the kernel on the input disk")
    return {"source_sha256": source_hash, "readback_sha256": {paths[0]: read_hash}}


def put_root_back(raw: Path, root_image: Path,
                  layout: dict[str, int | str]) -> None:
    with raw.open("r+b") as disk, root_image.open("rb") as root:
        disk.seek(int(layout["root_first"]) * PAGE_SIZE)
        shutil.copyfileobj(root, disk, 8 * 1024 * 1024)


def choose_accelerator(requested: str) -> str:
    if requested != "auto":
        if requested == "kvm" and not Path("/dev/kvm").exists():
            raise SystemExit("KVM requested but /dev/kvm is unavailable")
        return requested
    return "kvm" if Path("/dev/kvm").exists() else "tcg"


def qemu_command(raw: Path, serial: Path, qmp: Path, smp: int,
                 accelerator: str, cpu: str | None, invtsc: bool) -> list[str]:
    selected_cpu = cpu or ("host" if accelerator == "kvm" else "max")
    if invtsc and "invtsc" not in selected_cpu:
        selected_cpu += ",+invtsc"
    return [
        "qemu-system-x86_64", "-machine", "q35", "-accel", accelerator,
        "-cpu", selected_cpu, "-m", "4096", "-smp", str(smp),
        "-bios", str(OVMF), "-display", "none", "-serial", f"file:{serial}",
        "-nic", "none", "-drive", f"file={raw},format=raw,if=ide",
        "-qmp", f"unix:{qmp},server=on,wait=off",
        "-no-reboot", "-no-shutdown",
    ]


def boot(raw: Path, output: Path, command: list[str], timeout: float) -> str:
    serial = output / "serial.log"
    qmp = output / "qmp.sock"
    errors = (output / "qemu.log").open("w")
    process = subprocess.Popen(command, cwd=ROOT, stdout=errors, stderr=errors,
                               env={**os.environ, "TMPDIR": str(ROOT / "out/tmp")})
    text = ""
    deadline = time.monotonic() + timeout
    try:
        while time.monotonic() < deadline:
            text = serial.read_text(errors="replace") if serial.exists() else ""
            if "[vdso-runner] DONE" in text or "KERNEL PANIC" in text:
                break
            if process.poll() is not None:
                break
            time.sleep(0.2)
    finally:
        if process.poll() is None:
            try:
                qmp_quit(qmp, process)
            except Exception:
                process.terminate()
                try:
                    process.wait(timeout=5)
                except subprocess.TimeoutExpired:
                    process.kill()
        errors.close()
    return serial.read_text(errors="replace") if serial.exists() else text


def expected_missing_vdso(text: str) -> bool:
    missing = text.count("[vdso] FAIL missing AT_SYSINFO_EHDR")
    completed = re.findall(r"\[vdso\] DONE failures=(\d+)", text)
    runner = re.search(r"\[vdso-runner\] DONE static=(\d+) dynamic=(\d+)", text)
    return (missing == 2 and len(completed) == 2 and completed == ["1", "1"] and
            runner is not None and runner.groups() == ("1", "1") and
            "KERNEL PANIC" not in text)


def expected_success(text: str) -> bool:
    done = re.findall(r"\[vdso\] DONE failures=(\d+)", text)
    runner = re.search(r"\[vdso-runner\] DONE static=(\d+) dynamic=(\d+)", text)
    return (len(done) == 2 and done == ["0", "0"] and runner is not None and
            runner.groups() == ("0", "0") and
            "[vdso] FAIL" not in text and "KERNEL PANIC" not in text)


def main() -> int:
    parser = argparse.ArgumentParser(description=__doc__)
    parser.add_argument("--image", type=Path, default=DEFAULT_IMAGE,
                        help="input VMDK; it is converted before any guest files are injected")
    parser.add_argument("--kernel", type=Path,
                        help="optional build kernel.sys to match against the versioned kernel on disk")
    parser.add_argument("--output", type=Path,
                        help="new evidence directory below out/")
    parser.add_argument("--smp", type=int, choices=(1, 2, 4), default=1,
                        help="QEMU vCPU count")
    parser.add_argument("--accel", choices=("auto", "kvm", "tcg"), default="auto")
    parser.add_argument("--cpu", help="QEMU CPU model; defaults to host for KVM or max for TCG")
    parser.add_argument("--invtsc", action="store_true",
                        help="append the optional invtsc CPU flag")
    clock_mode = parser.add_mutually_exclusive_group()
    clock_mode.add_argument("--require-hres", action="store_true",
                            help="require clock fast-path coverage in both probes")
    clock_mode.add_argument("--require-pvclock", action="store_true",
                            help="require the KVM SMP clock fast path in both probes")
    parser.add_argument("--timeout", type=float, default=180.0)
    parser.add_argument("--expect-missing-vdso", action="store_true",
                        help="accept only the intentional pre-implementation RED: both probes report missing AT_SYSINFO_EHDR")
    args = parser.parse_args()
    accelerator = choose_accelerator(args.accel)
    if args.require_pvclock and (args.smp < 2 or accelerator != "kvm"):
        parser.error("--require-pvclock needs KVM and at least two vCPUs")

    image = args.image.resolve()
    kernel = args.kernel.resolve() if args.kernel else None
    if not image.is_file():
        parser.error(f"missing image: {image}")
    if kernel and not kernel.is_file():
        parser.error(f"missing standalone kernel: {kernel}")
    if args.output:
        output = args.output.resolve()
        build_root = (ROOT / "out").resolve()
        if not output.is_relative_to(build_root) or output.exists():
            parser.error("--output must be a new directory below out/")
        output.mkdir(parents=True)
    else:
        output = Path(tempfile.mkdtemp(prefix="vdso-guest-", dir=ROOT / "out"))
    temporary_root = ROOT / "out/tmp"
    temporary_root.mkdir(parents=True, exist_ok=True)
    os.environ["TMPDIR"] = str(temporary_root)
    source_hash_before = file_sha256(image)
    static_probe, dynamic_probe = compile_probes(output)
    raw, layout = private_raw_image(image, output)
    root_image = extract_root(raw, layout, output)
    inject_root(root_image, output, static_probe, dynamic_probe,
                require_hres=args.require_hres, require_pvclock=args.require_pvclock)
    put_root_back(raw, root_image, layout)
    kernel_hashes = None
    if kernel:
        kernel_hashes = require_disk_kernel(
            raw, int(layout["esp_first"]), kernel, output)

    command = qemu_command(raw, output / "serial.log", output / "qmp.sock",
                           args.smp, accelerator, args.cpu, args.invtsc)
    run_metadata = {
        "input_image": str(image),
        "input_image_sha256_before": source_hash_before,
        "input_image_sha256_after": None,
        "kernel": str(kernel) if kernel else None,
        "kernel_hashes": kernel_hashes,
        "build_image": build_image(),
        "static_probe": str(static_probe),
        "dynamic_probe": str(dynamic_probe),
        "requested_smp": args.smp,
        "accelerator": accelerator,
        "cpu": command[command.index("-cpu") + 1],
        "invtsc": args.invtsc,
        "require_hres": args.require_hres,
        "require_pvclock": args.require_pvclock,
        "command": command,
    }
    text = boot(raw, output, command, args.timeout)
    image_hash_after = file_sha256(image)
    run_metadata["input_image_sha256_after"] = image_hash_after
    run_metadata["input_image_unchanged"] = source_hash_before == image_hash_after
    (output / "run.json").write_text(json.dumps(run_metadata, indent=2) + "\n")

    for line in text.splitlines():
        if "[vdso]" in line or "[vdso-runner]" in line:
            print(line)
    if source_hash_before != image_hash_after:
        raise SystemExit(f"input image changed while testing: {image}")
    if args.expect_missing_vdso:
        if expected_missing_vdso(text):
            print(f"EXPECTED RED: both glibc probes fail on missing AT_SYSINFO_EHDR ({output / 'serial.log'})")
            return 0
        raise SystemExit(f"expected both probes to fail only on missing AT_SYSINFO_EHDR: {output / 'serial.log'}")
    if not expected_success(text):
        raise SystemExit(f"vDSO guest probes failed or timed out: {output / 'serial.log'}")
    print(f"PASS vDSO guest probes: {output / 'serial.log'}")
    return 0


if __name__ == "__main__":
    sys.exit(main())

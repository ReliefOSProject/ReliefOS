#!/usr/bin/env python3
# SPDX-License-Identifier: Apache-2.0
"""Boot ReliefOS and verify NTFS behavior and recovery on disposable media."""
import argparse
from dataclasses import dataclass
import hashlib
import json
import os
from pathlib import Path
import re
import shutil
import struct
import subprocess
import time
import uuid

from qemu_control import qmp_quit
from test_installer_window_qemu import wait_log
from test_virtgpu_qemu import connect, copy_runtime

ROOT = Path(__file__).resolve().parents[1]
VOLUME_MIB = 128
SEED = b"ReliefOS NTFS read fixture\n"
PARTITION_TYPE = "EBD0A0A2-B9E5-4433-87C0-68B6B72699C7"
MFT_NUMBER_MASK = (1 << 48) - 1
RECOVERY_SUITES = ("orphan-power-loss", "orphan-remount", "rename-crash", "rename-recover",
                   "mutation-crash", "mutation-recover")
CRASH_MUTATIONS = ("unlink", "mkdir", "rmdir", "symlink", "link", "truncate")
TRUNCATE_BYTES = 12345


def command(arguments, **kwargs):
    return subprocess.run(arguments, check=True, **kwargs)


def build_iso(args, output, suite):
    """Build a bootable image from the kernel and the selected guest runtime."""
    root = output / "root"
    for name in ("usr/bin", "usr/lib", "dev", "proc", "sys", "etc", "mnt", "run", "tmp"):
        (root / name).mkdir(parents=True, exist_ok=True)
    for name, target in (("bin", "usr/bin"), ("sbin", "usr/bin"), ("lib", "usr/lib"),
                         ("lib64", "usr/lib"), ("usr/sbin", "bin"), ("usr/bin/sh", "bash")):
        (root / name).symlink_to(target)
    (root / "etc/passwd").write_text("root:x:0:0:root:/:/bin/sh\n")
    (root / "etc/group").write_text("root:x:0:\n")
    if suite is not None:
        (root / "etc" / f"ntfs-test-{suite}").touch()
    seeds = [
        "ntfs-3g", "ntfs-3g.probe", "lowntfs-3g", "mount.lowntfs-3g", "fusermount", "bash", "cat", "ls",
        "cp", "mkdir", "mount", "umount", "stat", "sleep", "dd", "cmp", "df",
        "blkid", "touch", "truncate", "chmod", "mv", "ln", "sync", "ld-linux-x86-64.so.2",
    ]
    runtimes = [args.runtime_root]
    if args.driver == "reliefos":
        (root / "etc/ntfs-test-reliefos").touch()
        seeds.extend(("reliefos-ntfs", "fusermount3"))
        if args.driver_root:
            runtimes.insert(0, args.driver_root)
        if suite in RECOVERY_SUITES:
            (root / "etc/ntfs-test-recovery-disk").touch()
    copy_runtime(root, runtimes, seeds)
    probe = ROOT / "kernel/reliefnt/tools/tests/ntfs_fuse_guest_probe.c"
    command([args.compiler, "-Wall", "-Wextra", "-Werror", "-O2", "-static", probe, "-o", root / "probe"])
    blockdev = output / "blockdev.o"
    command([args.compiler, "-Wall", "-Wextra", "-Werror", "-O2", "-ffunction-sections", "-fdata-sections",
             "-Iuserland/runtime/include", "-Iinclude", "-c", "userland/runtime/src/blockdev.c",
             "-o", blockdev], cwd=ROOT)
    command([args.compiler, "-Wall", "-Wextra", "-Werror", "-O2", "-static", "-Wl,--gc-sections",
             "-Iuserland/runtime/include", "-Iinclude", "tests/host/ntfs_mount_helper_probe.c",
             blockdev, "-o", root / "mount-probe"], cwd=ROOT)
    command([args.cxx, "-std=c++17", "-Wall", "-Wextra", "-Werror", "-O2", "-static",
             "-fno-exceptions", "-fno-rtti", "-Wl,--gc-sections", "-idirafter", "userland/runtime/include",
             "userland/apps/fileman-volume-helper/main.cpp", "userland/apps/fileman/volumes.cpp",
             blockdev, "-o", root / "fileman-volume-helper"], cwd=ROOT)
    command([args.compiler, "-O2", "-static", "-x", "c", "-", "-o", root / "poweroff"], input=b"""
        #include <sys/reboot.h>
        #include <unistd.h>
        int main(void) { sync(); return reboot(RB_POWER_OFF) ? 1 : 0; }
    """)
    shutil.copy2(ROOT / "tests/fixtures/ntfs-qemu-init.sh", root / "init")
    (root / "init").chmod(0o755)
    boot = output / "iso/boot"
    (boot / "grub").mkdir(parents=True)
    (boot / "grub/grub.cfg").write_text(
        "set timeout=0\nserial --unit=0 --speed=115200\nterminal_output serial\n"
        "menuentry 'ReliefOS NTFS' {\n"
        "    multiboot2 /boot/kernel.sys root=/ log=serial rdinit=/init\n"
        "    module2 /boot/initramfs.cpio initramfs\n}\n")
    names = [".", *sorted(str(path.relative_to(root)) for path in root.rglob("*"))]
    shutil.copy2(args.kernel, boot / "kernel.sys")
    with (boot / "initramfs.cpio").open("wb") as archive:
        command(["cpio", "--null", "-o", "--format=newc", "--owner=0:0"],
                input=("\0".join(names) + "\0").encode(), stdout=archive, cwd=root)
    image = output / "test.iso"
    command(["grub-mkrescue", "-o", image, boot.parent])
    return image


def make_volume(volume, sectors, seed, partition_start=0):
    """Format only a newly created regular file."""
    with volume.open("xb") as stream:
        stream.truncate(VOLUME_MIB * 1024 * 1024)
    command(["mkntfs", "-F", "-Q", "-s", str(sectors), "-p", str(partition_start), volume])
    command(["ntfscp", "-f", volume, seed, "/seed.txt"])


def make_safety_volumes(output, seed):
    """Create a dirty fixture and a minimal Windows hibernation header."""
    hibernated, dirty = (output / name for name in ("hibernated.raw", "dirty.raw"))
    for volume in (hibernated, dirty):
        make_volume(volume, 512, seed)
    header = output / "hiberfil.sys"
    header.write_bytes(b"hibr" + bytes(4092))
    command(["ntfscp", "-f", hibernated, header, "/hiberfil.sys"])
    command(["ntfsfix", dirty])
    return hibernated, dirty


def make_recovery_disk(path):
    """Format a new disk that retains the external recovery log across boots."""
    with path.open("xb") as stream:
        stream.truncate(VOLUME_MIB * 1024**2)
    command(["mkfs.ext4", "-q", "-F", "-O", "^orphan_file", path])
    return path


def recovery_drive(path):
    """Attach the separate persistence disk as /dev/vdb, after the target."""
    return ["-drive", f"file={path},format=raw,if=none,id=recovery,cache=none",
            "-device", "virtio-blk-pci,drive=recovery,addr=6"]


def target_drive(path):
    """Attach an NTFS test disk ahead of the optional recovery device."""
    return ["-drive", f"file={path},format=raw,if=none,id=ntfs,cache=none",
            "-device", "virtio-blk-pci,drive=ntfs,addr=5"]


def digest(path):
    with path.open("rb") as stream:
        return hashlib.file_digest(stream, "sha256").hexdigest()


def verify_orphan_recovery(volume, serial):
    """Require the orphan and all of its allocated data clusters to be reclaimed."""
    def marker(name):
        values = [int(line.removeprefix(name)) for line in serial.splitlines() if line.startswith(name)]
        if len(values) != 1:
            raise RuntimeError(f"invalid or missing marker {name!r}")
        return values[0]

    inode = marker(b"NTFS_ORPHAN_INODE=") & MFT_NUMBER_MASK
    before = marker(b"NTFS_FREE_BEFORE=")
    after = marker(b"NTFS_FREE_AFTER=")
    bitmap = command(["ntfscat", "-i", "0", "-a", "0xb0", volume], stdout=subprocess.PIPE).stdout
    if inode < 16 or inode // 8 >= len(bitmap):
        raise RuntimeError(f"orphan MFT record {inode} is out of bounds")
    allocated = bool(bitmap[inode // 8] & (1 << (inode % 8)))
    if allocated or before != after:
        raise RuntimeError(f"unreclaimed NTFS orphan: MFT {inode} allocated={allocated}, "
                           f"free clusters before={before}, after={after}")


def verify_volume(volume, driver):
    """Check the saved NTFS metadata and exact file bytes from the Linux host."""
    command(["ntfsfix", "-n", volume])
    expected = bytearray(2 * 4096 + 2)
    expected[:3] = b"mxc"
    expected[8192] = ord("z")
    actual = command(["ntfscat", volume, "/shared"], stdout=subprocess.PIPE).stdout
    if actual != expected:
        raise RuntimeError("shared mapping data mismatch on the saved volume")
    actual = command(["ntfscat", volume, "/close-copy"], stdout=subprocess.PIPE).stdout
    if actual != SEED:
        raise RuntimeError("sendfile data mismatch on the saved volume")
    actual = command(["ntfscat", volume, "/daemon-recovery"], stdout=subprocess.PIPE).stdout
    if actual != b"synced before daemon exit\nwritten after daemon exit\n":
        raise RuntimeError("daemon recovery data mismatch on the saved volume")
    if driver == "ntfs-3g":
        actual = command(["ntfscat", "-n", "relief_saved", volume, "/sparse"], stdout=subprocess.PIPE).stdout
        if actual != b"persistent NTFS stream":
            raise RuntimeError("named NTFS stream mismatch on the saved volume")
    expected = b"".join(bytes([ord("A") + block % 26]) + b"R" * 4095 for block in range(64))
    actual = command(["ntfscat", volume, "/compressed/data"], stdout=subprocess.PIPE).stdout
    if actual != expected:
        raise RuntimeError("compressed NTFS data mismatch on the saved volume")


def verify_full_volume(volume, serial):
    """Read back every accepted fill byte and the recovery write from the host."""
    marker = b"NTFS_FULL_BYTES="
    sizes = [int(line.removeprefix(marker)) for line in serial.splitlines() if line.startswith(marker)]
    if len(sizes) != 1 or not 64 * 1024**2 < sizes[0] < VOLUME_MIB * 1024**2:
        raise RuntimeError("invalid or missing NTFS ENOSPC byte count")
    remaining = sizes[0]
    expected = b"F" * (1024 * 1024)
    with subprocess.Popen(["ntfscat", volume, "/space-test"], stdout=subprocess.PIPE) as read:
        while remaining:
            size = min(remaining, len(expected))
            if read.stdout.read(size) != expected[:size]:
                read.stdout.close()
                raise RuntimeError("accepted NTFS fill data mismatch after ENOSPC")
            remaining -= size
        if read.stdout.read(len(b"written after ENOSPC\n") + 1) != b"written after ENOSPC\n":
            read.stdout.close()
            raise RuntimeError("NTFS recovery append data or file size mismatch")
        if read.wait():
            raise RuntimeError("host failed to read back the NTFS ENOSPC fixture")
    mapped = command(["ntfscat", volume, "/space-mapped"], stdout=subprocess.PIPE).stdout
    if mapped != b"M" + bytes(4095):
        raise RuntimeError("NTFS mapped data mismatch after ENOSPC")
    print(f"PASS ENOSPC: verified {sizes[0]} fill bytes, the recovery append and mapped data",
          flush=True)


def run_usb(qemu, log, volume):
    """Remove the device while an OFD is held, then attach the same volume again."""
    socket = ROOT.parent / f".reliefos-ntfs-{uuid.uuid4().hex[:12]}.sock"
    block = {"driver": "raw", "node-name": "ntfs",
             "file": {"driver": "file", "filename": str(volume)}}
    qemu += ["-qmp", f"unix:{socket},server=on,wait=off", "-device", "qemu-xhci,id=xhci",
             "-blockdev", json.dumps(block), "-device", "usb-storage,id=stick,drive=ntfs,bus=xhci.0,port=1"]
    with log.open("wb") as serial:
        process = subprocess.Popen(qemu, stdout=serial, stderr=subprocess.STDOUT)
        try:
            with connect(socket, process, time.monotonic() + 10) as connection:
                connection.settimeout(10)
                with connection.makefile("rwb", buffering=0) as stream:
                    def qmp(name, **arguments):
                        stream.write(json.dumps({"execute": name, "arguments": arguments}).encode() + b"\n")
                        while reply := json.loads(stream.readline()):
                            if "error" in reply:
                                raise RuntimeError(reply["error"])
                            if "return" in reply:
                                return

                    json.loads(stream.readline())
                    qmp("qmp_capabilities")
                    wait_log(log, "\nNTFS_USB_REMOVE\n", process, timeout=45)
                    qmp("device_del", id="stick")
                    wait_log(log, "\nNTFS_USB_REATTACH\n", process, timeout=15)
                    qmp("device_add", driver="usb-storage", id="stick-replug", drive="ntfs",
                        bus="xhci.0", port="1")
            if process.wait(timeout=20):
                raise RuntimeError(f"QEMU USB test failed, see {log}")
        finally:
            if process.poll() is None:
                qmp_quit(socket, process)
            socket.unlink(missing_ok=True)


def qemu_command(args, image, name):
    """Start a disposable VM without network access or host device passthrough."""
    qemu = ["qemu-system-x86_64", "-name", f"ReliefOS-NTFS-{name}",
            "-machine", f"q35,accel={args.accel}", "-cpu", "host" if args.accel == "kvm" else "max",
            "-smp", "2", "-m", "1024", "-display", "none", "-monitor", "none", "-serial", "stdio",
            "-nic", "none", "-no-reboot", "-boot", "d", "-cdrom", image]
    if args.firmware:
        qemu += ["-bios", args.firmware, "-fw_cfg", "name=opt/ovmf/X-PciMmio64Mb,string=0"]
    return qemu


def run_dirty_refusal(args, image, seed):
    """Require safe handling of a volume with a dirty flag and a clean NTFS log."""
    volume = args.output / "dirty-only.ntfs"
    make_volume(volume, 512, seed)
    command(["ntfsfix", volume])
    information = command(["ntfsinfo", "-f", "-m", volume], capture_output=True,
                          env=dict(os.environ, LC_ALL="C")).stdout
    if not any(line.lstrip().startswith(b"Volume Flags:") and b" DIRTY" in line
               for line in information.splitlines()):
        raise RuntimeError("the test volume does not have the NTFS dirty flag")
    logfile = command(["ntfscat", "-f", "-i", "2", volume], capture_output=True).stdout
    if not logfile or logfile.count(0xff) != len(logfile):
        raise RuntimeError("the dirty-only fixture requires an empty NTFS log")
    before = digest(volume)
    log = args.output / "dirty-only.serial.log"
    drive = target_drive(volume)
    with log.open("wb") as stream:
        command(qemu_command(args, image, "dirty-only") + drive, stdout=stream,
                stderr=subprocess.STDOUT, timeout=120)
    if b"NTFS_TEST_RESULT=0" not in log.read_bytes().splitlines():
        raise RuntimeError(f"NTFS dirty-only guest test failed, see {log}")
    if digest(volume) != before:
        raise RuntimeError("NTFS dirty-only volume was modified")
    print("PASS dirty-refusal: only read-only access and no changed bytes", flush=True)


def run_lifetime_suite(args, image, seed, suite):
    """Verify held-inode operations or persistent orphan recovery on a fresh volume."""
    volume = args.output / f"{suite}.ntfs"
    make_volume(volume, 512, seed)
    log = args.output / f"{suite}.serial.log"
    qemu = qemu_command(args, image, suite)
    drive = target_drive(volume)
    if args.driver == "reliefos" and suite == "orphan-power-loss":
        drive += recovery_drive(make_recovery_disk(args.output / "orphan-recovery.ext4"))
    first_boot = b""
    if suite == "orphan-power-loss":
        with log.open("wb") as serial:
            with subprocess.Popen(qemu + drive, stdout=serial, stderr=subprocess.STDOUT) as process:
                try:
                    wait_log(log, "\nNTFS_ORPHAN_CUT_POWER\n", process, timeout=60)
                finally:
                    if process.poll() is None:
                        process.kill()
        first_boot = log.read_bytes()
        remount = args.output / "remount"
        image = build_iso(args, remount, "orphan-remount")
        qemu = qemu_command(args, image, "orphan-remount")
        log = remount / "serial.log"
    with log.open("wb") as stream:
        command(qemu + drive, stdout=stream, stderr=subprocess.STDOUT, timeout=120)
    serial = log.read_bytes()
    if b"NTFS_TEST_RESULT=0" not in serial.splitlines():
        raise RuntimeError(f"NTFS {suite} guest tests failed, see {log}")
    if suite != "lifecycle":
        verify_orphan_recovery(volume, first_boot + serial)
    if command(["ntfscat", volume, "/seed.txt"], stdout=subprocess.PIPE).stdout != SEED:
        raise RuntimeError("unrelated NTFS data changed during lifecycle testing")
    command(["ntfsfix", "-n", volume])
    print(f"PASS {suite}: guest operations and host volume verification", flush=True)


@dataclass(frozen=True)
class BlockRequest:
    """A write, write with FUA, or flush recorded by QEMU."""

    index: int
    offset: int
    data: bytes
    flags: int


def logged_writes(log, volume_bytes):
    """Decode version 1 blklogwrites records, retaining durability boundaries."""
    with log.open("rb") as stream:
        length = log.stat().st_size
        header = stream.read(512)
        if len(header) != 512:
            raise RuntimeError("incomplete QEMU block write log header")
        magic, version, count, sector_size = struct.unpack_from("<QQQI", header)
        if (magic != 0x6A736677736872 or version != 1 or sector_size != 512 or
                not 0 < count <= (length - sector_size) // sector_size):
            raise RuntimeError("invalid QEMU block write log header")
        for index in range(1, count + 1):
            header = stream.read(sector_size)
            if len(header) != sector_size:
                raise RuntimeError(f"truncated block write log at entry {index}")
            sector, sectors, flags, data_len = struct.unpack_from("<QQQQ", header)
            if flags == 1 and not (sector or sectors or data_len):
                yield BlockRequest(index, 0, b"", flags)
                continue
            offset, size = sector * sector_size, sectors * sector_size
            if (flags not in (0, 2) or data_len or not size or offset + size > volume_bytes or
                    stream.tell() + size > length):
                raise RuntimeError(f"invalid or unsupported block write log entry {index}")
            data = stream.read(size)
            if len(data) != size:
                raise RuntimeError(f"truncated block write payload at entry {index}")
            yield BlockRequest(index, offset, data, flags)


def replay_writes(volume, requests):
    """Apply the specified write payloads to a disposable image."""
    with volume.open("r+b") as stream:
        for request in requests:
            if request.data:
                stream.seek(request.offset)
                stream.write(request.data)


def copy_test_disk(source, destination):
    """Copy a dedicated image without materializing its unallocated ranges."""
    command(["cp", "--reflink=auto", "--sparse=always", "--", source, destination])


def run_recovery_guest(args, boot, name, drive, serial, status=0):
    """Boot a trace or recovery guest and check its explicit result marker."""
    with serial.open("wb") as stream:
        command(qemu_command(args, boot, name) + drive, stdout=stream,
                stderr=subprocess.STDOUT, timeout=120)
    output = serial.read_bytes().splitlines()
    if f"NTFS_TEST_RESULT={status}".encode() not in output:
        raise RuntimeError(f"NTFS {name} guest result differs from {status}, see {serial}")
    return output


def trace_drive(target, log):
    """Record every write and flush to an isolated target disk."""
    log.touch(exist_ok=False)
    drive = {"driver": "blklogwrites", "node-name": "ntfs", "discard": "ignore",
             "log-sector-size": 512, "log-super-update-interval": 1,
             "file": {"driver": "raw", "file": {"driver": "file", "filename": str(target)}},
             "log": {"driver": "raw", "file": {"driver": "file", "filename": str(log)}}}
    return ["-blockdev", json.dumps(drive), "-device", "virtio-blk-pci,drive=ntfs,addr=5"]


def write_epochs(requests):
    """Group volatile writes by completed flush; preserve the final unflushed group."""
    pending = []
    for request in requests:
        if request.flags == 1:
            if pending:
                yield pending, request.index
                pending = []
        elif request.flags == 2:
            raise RuntimeError("the volatile-write matrix requires a trace with no per-request FUA")
        else:
            pending.append(request)
    if pending:
        yield pending, None


def volatile_cuts(writes, subsector=False):
    """Persist selected out-of-order writes and parts of multi-sector requests."""
    if len(writes) > 1:
        yield "later-writes", writes[1:]
        if any(a.offset < b.offset + len(b.data) and b.offset < a.offset + len(a.data)
               for index, a in enumerate(writes) for b in writes[index + 1:]):
            yield "reverse-order", reversed(writes)
    for index, request in enumerate(writes):
        if len(request.data) <= 512:
            continue
        split = len(request.data) // 1024 * 512
        head = BlockRequest(request.index, request.offset, request.data[:split], request.flags)
        tail = BlockRequest(request.index, request.offset + split, request.data[split:], request.flags)
        yield f"partial-head-{request.index}", [*writes[:index], head]
        yield f"partial-tail-{request.index}", [tail]
        if subsector:
            # Persist the record header through its LSN while leaving the USA
            # and the following bytes old, or persist only the complementary suffix.
            split = 16
            head = BlockRequest(request.index, request.offset, request.data[:split], request.flags)
            tail = BlockRequest(request.index, request.offset + split, request.data[split:], request.flags)
            yield f"subsector-head-{request.index}", [*writes[:index], head]
            yield f"subsector-tail-{request.index}", [tail]


def torn_rename_index(requests):
    """Build a durable commit followed by a torn first index home write."""
    prior = []
    for writes, _ in write_epochs(requests):
        for request in writes:
            if request.data.startswith(b"INDX") and len(request.data) > 512:
                partial = BlockRequest(request.index, request.offset, request.data[:512], request.flags)
                return [*prior, partial], request.offset // 512
            prior.append(request)
    raise RuntimeError("rename trace did not publish an allocated INDX page")


def root_inodes(volume):
    """Read the root directory and reject duplicate on-disk names."""
    directory = command(["ntfsls", "-a", "-i", volume], stdout=subprocess.PIPE,
                        stderr=subprocess.PIPE).stdout
    names = {}
    for line in directory.splitlines():
        number, name = line.split(maxsplit=1)
        if name in names:
            raise RuntimeError(f"duplicate root directory name: {name!r}")
        names[name] = int(number)
    return names


def rename_namespace(volume):
    """Read the exact names, inode numbers and file bytes using host NTFS tools."""
    names = root_inodes(volume)
    unexpected = names.keys() - {b"seed.txt", b"rename-source", b"rename-target"}
    if unexpected:
        raise RuntimeError(f"unexpected root directory names: {sorted(unexpected)!r}")
    contents = {name: command(["ntfscat", volume, "/" + name.decode("ascii")],
                              stdout=subprocess.PIPE, stderr=subprocess.PIPE).stdout
                for name in names}
    return names, contents


def allocation_maps(volume):
    """Read both allocation maps after unmount; directory checks alone miss leaks."""
    return tuple(command(["ntfscat", "-i", inode, "-a", attribute, volume],
                         stdout=subprocess.PIPE, stderr=subprocess.PIPE).stdout
                 for inode, attribute in (("0", "0xb0"), ("6", "0x80")))


def run_rename_crash(args, image, seed):
    """Recover interrupted replacement and verify namespace, bytes and allocation."""
    output = args.output
    initial = output / "rename-before.ntfs"
    complete = output / "rename-complete.ntfs"
    make_volume(initial, 512, seed)
    for name, data in (("rename-source", b"new\n"), ("rename-target", b"T" * 1024**2)):
        fixture = output / name
        fixture.write_bytes(data)
        command(["ntfscp", "-f", initial, fixture, "/" + name])
    before = rename_namespace(initial)
    source, target = b"rename-source", b"rename-target"
    if before[0][source] == before[0][target]:
        raise RuntimeError("invalid rename fixture: source and replacement share an inode")
    expected = ({b"seed.txt": before[0][b"seed.txt"], target: before[0][source]},
                {b"seed.txt": SEED, target: before[1][source]})

    copy_test_disk(initial, complete)
    log = output / "rename-writes.log"
    trace_drives = trace_drive(complete, log)
    persistent_recovery = args.driver == "reliefos"
    if persistent_recovery:
        recovery_template = make_recovery_disk(output / "recovery-template.ext4")
        trace_recovery = output / "rename-trace.ext4"
        copy_test_disk(recovery_template, trace_recovery)
        trace_drives += recovery_drive(trace_recovery)
    run_recovery_guest(args, image, "rename-trace", trace_drives, output / "rename-trace.log")
    if rename_namespace(complete) != expected:
        raise RuntimeError("uninterrupted rename did not commit the intended inode and contents")
    before_maps, after_maps = allocation_maps(initial), allocation_maps(complete)
    if before_maps[0] == after_maps[0] or before_maps[1] == after_maps[1]:
        raise RuntimeError("rename fixture did not exercise both MFT and cluster reclamation")

    # Prove the log captures the exact final bytes before drawing any conclusions
    # from replay. A silent dropped record would otherwise yield false failures.
    prefix = output / "rename-prefix.ntfs"
    copy_test_disk(initial, prefix)
    requests = list(logged_writes(log, initial.stat().st_size))
    replay_writes(prefix, requests)
    if digest(prefix) != digest(complete):
        raise RuntimeError("full write-log replay did not reproduce the uninterrupted disk")
    copy_test_disk(initial, prefix)
    recovery_image = build_iso(args, output / "recovery", "rename-recover")
    def verify_cut(candidate, committed):
        actual = rename_namespace(candidate)
        if actual != expected and (committed or actual != before):
            raise RuntimeError("recovered namespace disagrees with the atomic rename outcome")
        if allocation_maps(candidate) != (before_maps if actual == before else after_maps):
            raise RuntimeError("recovered namespace does not match MFT and cluster allocations")
        command(["ntfsfix", "-n", candidate], capture_output=True)

    if args.recovery_faults:
        changes, sector = torn_rename_index(requests)
        faults = [("sync-" + str(point), point) for point in (1, 2, 3, 5, 8, 12)]
        faults.extend((("write-error", None), ("flush-error", None)))
        for tag, stop in faults:
            candidate = output / f"rename-{tag}.ntfs"
            recovery = candidate.with_suffix(".ext4")
            copy_test_disk(initial, candidate)
            copy_test_disk(recovery_template, recovery)
            replay_writes(candidate, changes)
            drive = target_drive(candidate)
            if stop is not None:
                stop_file = output / "stop-after-sync"
                stop_file.write_text(f"{stop}\n")
                command(["debugfs", "-w", "-R", f"write {stop_file} /stop-after-sync", recovery], capture_output=True)
            else:
                config = output / f"{tag}.conf"
                event, iotype = ("write_aio", "write") if tag == "write-error" else ("flush_to_disk", "flush")
                match_sector = f'sector = "{sector}"\n' if iotype == "write" else ""
                config.write_text(
                    f'[inject-error]\nevent = "{event}"\niotype = "{iotype}"\n'
                    f'errno = "5"\nonce = "on"\n{match_sector}'
                )
                drive[1] = f"file=blkdebug:{config}:{candidate},format=raw,if=none,id=ntfs,cache=none,werror=report"
            interrupted = run_recovery_guest(args, recovery_image, f"rename-{tag}", drive + recovery_drive(recovery),
                              output / f"rename-{tag}.log", status=5)
            expected_error = b"injected in-place repair interruption" if stop is not None else b"Input/output error"
            if not any(b"mount recovery failed" in line and expected_error in line for line in interrupted):
                raise RuntimeError(f"{tag} missed the recovery I/O path")
            if stop is not None:
                command(["debugfs", "-w", "-R", "rm /stop-after-sync", recovery], capture_output=True)
            drive = target_drive(candidate) + recovery_drive(recovery)
            resumed = run_recovery_guest(args, recovery_image, f"rename-{tag}-resume", drive,
                                         output / f"rename-{tag}-resume.log")
            if stop is not None or tag == "write-error":
                if not any(b"mount recovery complete resumed=1" in line for line in resumed):
                    raise RuntimeError(f"{tag} did not resume the published external journal")
            verify_cut(candidate, committed=True)
            run_recovery_guest(args, recovery_image, f"rename-{tag}-repeat", drive,
                               output / f"rename-{tag}-repeat.log")
            verify_cut(candidate, committed=True)
            print(f"PASS recovery fault {tag}: committed rename, allocation maps and repeated remount", flush=True)
        return

    checked = {}
    failures = {}

    def check_cut(group, tag, changes=(), committed=False):
        """Boot one cut and preserve the first failed disk in each fault group."""
        checked[group] = checked.get(group, 0) + 1
        candidate = output / f"rename-cut-{tag}.ntfs"
        serial = candidate.with_suffix(".log")
        copy_test_disk(prefix, candidate)
        replay_writes(candidate, changes)
        drives = target_drive(candidate)
        if persistent_recovery:
            recovery = candidate.with_suffix(".ext4")
            copy_test_disk(recovery_template, recovery)
            drives += recovery_drive(recovery)
        try:
            run_recovery_guest(args, recovery_image, f"rename-cut-{tag}", drives, serial)
            verify_cut(candidate, committed)
        except (RuntimeError, ValueError, subprocess.CalledProcessError, subprocess.TimeoutExpired) as error:
            detail = getattr(error, "stderr", None)
            if isinstance(detail, bytes):
                detail = detail.decode(errors="replace").strip()
            print(f"FAIL rename {group} {tag}: {error}{': ' + detail if detail else ''}", flush=True)
            failures.setdefault(group, []).append(candidate)
            if len(failures[group]) == 1:
                return
        candidate.unlink()
        if persistent_recovery:
            recovery.unlink()

    if args.volatile_writes:
        epochs = list(write_epochs(requests))
        if not any(flush is not None for _, flush in epochs):
            raise RuntimeError("the rename did not issue any block-device flushes")
        for writes, flush in epochs:
            for tag, changes in volatile_cuts(writes, args.subsector_writes):
                group = {"partial": "partial-write", "subsector": "subsector-write"}.get(
                    tag.split("-", 1)[0], "reordered-write")
                check_cut(group, f"{writes[0].index}-{tag}", changes)
            replay_writes(prefix, writes)
            if flush is not None:
                check_cut("flush", flush, committed=writes is epochs[-1][0])
    else:
        writes = [request for request in requests if request.data]
        for request in writes:
            replay_writes(prefix, (request,))
            check_cut("whole-write", request.index, committed=request is writes[-1])
    if not checked:
        raise RuntimeError("rename trace did not contain any block writes")
    for group, count in checked.items():
        if group not in failures:
            print(f"PASS rename-crash: recovered {count} {group} cut points", flush=True)
    if failures:
        summary = "; ".join(f"{len(cuts)}/{checked[group]} {group}, first {cuts[0]}"
                            for group, cuts in failures.items())
        raise RuntimeError(f"rename cut points failed: {summary}")


def mutation_snapshot(volume):
    """Capture names, file identities, data and both allocation maps."""
    names = root_inodes(volume)
    content = {}
    for name in names.keys() - {b"empty-dir"}:
        data = command(["ntfscat", volume, "/" + name.decode("ascii")], capture_output=True).stdout
        content[name] = len(data), hashlib.sha256(data).digest()
    return names, content, allocation_maps(volume)


def truncate_runs(volume):
    """Read the unnamed DATA cluster runs of the dedicated large-file fixture."""
    listing = command(["ntfscluster", "-F", "/victim", volume], capture_output=True).stdout
    _, marker, runs = listing.partition(b"0x80 - non-resident")
    if not marker:
        raise RuntimeError("truncate fixture must have nonresident data")
    return [tuple(map(int, m)) for m in re.findall(rb"^\s*(\d+)\s+(\d+)\s+(\d+)\s*$", runs, re.M)]


def verify_truncate_allocation(candidate, original, final, current, original_runs, cluster):
    """Account for any tail still owned by the shortened $DATA after a cut."""
    old_mft, old_clusters = original
    new_mft, new_clusters = current
    runs = truncate_runs(candidate)
    if not original_runs or not runs:
        raise RuntimeError("missing truncate data runs")
    vcn, lcn, length = original_runs[0]
    keep = (TRUNCATE_BYTES + cluster - 1) // cluster
    if vcn != 0 or len(original_runs) != 1 or len(runs) != 1:
        raise RuntimeError("truncate fixture must own one contiguous run")
    new_vcn, new_lcn, retained = runs[0]
    if (new_vcn, new_lcn) != (vcn, lcn) or not keep <= retained <= length:
        raise RuntimeError("truncate changed the identity or ownership of surviving clusters")
    remaining = bytearray(old_clusters)
    for released in range(lcn + retained, lcn + length):
        remaining[released // 8] &= ~(1 << (released % 8))
    if old_mft != new_mft or remaining != new_clusters or (retained == keep and current != final):
        raise RuntimeError("truncate data runs do not match the allocation bitmaps")


def run_mutation_crash(args, image, seed):
    """Recover a namespace mutation or a multi-transaction truncate."""
    operation = args.mutation
    output = args.output
    initial, completed = output / "before.ntfs", output / "complete.ntfs"
    if operation == "truncate":
        with initial.open("xb") as stream:
            stream.truncate(256 * 1024**2)
        command(["mkntfs", "-F", "-Q", "-s", "512", initial])
        command(["ntfscp", "-f", initial, seed, "/seed.txt"])
    else:
        make_volume(initial, 512, seed)
    if operation in ("truncate", "unlink"):
        content = output / "victim"
        pattern = bytes(range(256)) * 4096
        with content.open("xb") as stream:
            for _ in range(72 if operation == "truncate" else 1):
                stream.write(pattern)
        command(["ntfscp", "-f", initial, content, "/victim"])
    name = output / "operation"
    recovery_template = make_recovery_disk(output / "recovery-template.ext4")
    scan_image = build_iso(args, output / "recovery", "mutation-recover")
    if operation == "rmdir":
        name.write_text("setup\n")
        command(["ntfscp", "-f", initial, name, "/operation"])
        setup = output / "setup.ext4"
        copy_test_disk(recovery_template, setup)
        run_recovery_guest(args, image, "setup", target_drive(initial) + recovery_drive(setup),
                           output / "setup.log")
    name.write_text(operation + "\n")
    command(["ntfscp", "-f", initial, name, "/operation"])
    before = mutation_snapshot(initial)
    copy_test_disk(initial, completed)
    log = output / "writes.log"
    recovery = output / "trace.ext4"
    copy_test_disk(recovery_template, recovery)
    run_recovery_guest(args, image, operation, trace_drive(completed, log) + recovery_drive(recovery),
                       output / "trace.log")
    after = mutation_snapshot(completed)
    if after == before:
        raise RuntimeError(f"{operation} did not change the on-disk fixture")
    expected_names = before[0].keys()
    if operation in ("mkdir", "symlink", "link"):
        expected_names = expected_names | {b"empty-dir" if operation == "mkdir" else b"test-link"}
    elif operation in ("rmdir", "unlink"):
        expected_names = expected_names - {b"empty-dir" if operation == "rmdir" else b"victim"}
    if after[0].keys() != expected_names:
        raise RuntimeError(f"{operation} published unexpected names")
    for entry in before[0].keys() & after[0].keys():
        if before[0][entry] != after[0][entry]:
            raise RuntimeError(f"{operation} replaced a surviving inode")
    if operation == "truncate":
        with initial.open("rb") as stream:
            boot = stream.read(512)
        cluster = int.from_bytes(boot[11:13], "little") * boot[13]
        original_runs = truncate_runs(initial)
        verify_truncate_allocation(completed, before[2], after[2], after[2], original_runs, cluster)
        with content.open("rb") as stream:
            expected = TRUNCATE_BYTES, hashlib.sha256(stream.read(TRUNCATE_BYTES)).digest()
        if after[1][b"victim"] != expected:
            raise RuntimeError("truncate changed the retained file prefix")
    if operation == "link" and (after[0][b"test-link"] != after[0][b"seed.txt"] or
                                after[1][b"test-link"] != after[1][b"seed.txt"]):
        raise RuntimeError("hard link does not name the original inode and data")

    requests = list(logged_writes(log, initial.stat().st_size))
    prefix = output / "prefix.ntfs"
    copy_test_disk(initial, prefix)
    replay_writes(prefix, requests)
    if digest(prefix) != digest(completed):
        raise RuntimeError("exact write-log replay differs from the uninterrupted disk")
    copy_test_disk(initial, prefix)
    counts = {}
    failures = []

    def check(tag, changes=(), committed=False, repeat=False):
        """Verify recovery with host reads and retain any failed test pair."""
        serial = output / f"{tag}.log"
        candidate, recovery = serial.with_suffix(".ntfs"), serial.with_suffix(".ext4")
        copy_test_disk(prefix, candidate)
        copy_test_disk(recovery_template, recovery)
        replay_writes(candidate, changes)
        try:
            for suffix in ("", "-repeat") if repeat else ("",):
                run_recovery_guest(args, scan_image, tag + suffix,
                                   target_drive(candidate) + recovery_drive(recovery),
                                   output / f"{tag}{suffix}.log")
                actual = mutation_snapshot(candidate)
                if actual == before and not committed:
                    pass
                elif operation == "truncate" and actual[:2] == after[:2]:
                    verify_truncate_allocation(candidate, before[2], after[2], actual[2],
                                               original_runs, cluster)
                elif actual != after:
                    raise RuntimeError(f"{operation}: contents, namespace or allocation differs from either endpoint")
                command(["ntfsfix", "-n", candidate], capture_output=True)
        except (RuntimeError, ValueError, subprocess.SubprocessError) as error:
            print(f"FAIL {operation} {tag}: {error}", flush=True)
            failures.append(tag)
            return
        category = tag.split("-", 1)[0]
        counts[category] = counts.get(category, 0) + 1
        candidate.unlink()
        recovery.unlink()

    epochs = list(write_epochs(requests))
    for writes, flush in epochs:
        # Faults in the FILE and INDX home writes can escape USA validation.
        home = [request for request in writes if request.data.startswith((b"FILE", b"INDX"))]
        for tag, changes in volatile_cuts(writes, subsector=True):
            if tag == "later-writes" or tag == "reverse-order" or any(
                tag.endswith(f"-{request.index}") for request in home
            ):
                check(f"cut-{writes[0].index}-{tag}", changes)
        replay_writes(prefix, writes)
        if flush is not None:
            check(f"flush-{flush}", committed=writes is epochs[-1][0], repeat=writes is epochs[-1][0])
    if not counts.get("flush") or failures:
        raise RuntimeError(f"{operation}: {counts}, failed cut points {failures}")
    print(f"PASS {operation}: {counts['flush']} flush boundaries, {counts.get('cut', 0)} torn/reordered cuts, "
          "inode, data, allocation and repeat mount", flush=True)


def run_variant(args, image, safety, seed, layout):
    """Run one isolated disk topology and verify that the protected images stayed intact."""
    output = args.output
    sectors = 4096 if layout.endswith("-4096") else 512
    start = 1024 * 1024 // sectors
    volume, disk = (output / f"{layout}.{ext}" for ext in ("ntfs", "raw"))
    nvme = layout.startswith("nvme-")
    partition = nvme or layout.startswith("gpt-")
    usb = layout == "usb"
    make_volume(volume, sectors, seed, start if partition else 0)
    if partition:
        with disk.open("xb") as stream:
            stream.truncate((VOLUME_MIB + 16) * 1024 * 1024)
        count = VOLUME_MIB * 1024 * 1024 // sectors
        record = f"label: gpt\nstart={start},size={count},type={PARTITION_TYPE}\n"
        command(["sfdisk", "--sector-size", str(sectors), disk], input=record.encode())
        command(["dd", f"if={volume}", f"of={disk}", "bs=1M", "seek=1", "conv=notrunc,sparse", "status=none"])
    else:
        disk = volume
    protected = {} if usb else {path: digest(path) for path in safety}
    log = output / f"{layout}.serial.log"
    qemu = qemu_command(args, image, layout)
    if usb:
        run_usb(qemu, log, volume)
    else:
        device = "nvme,serial=reliefos-ntfs" if nvme else "virtio-blk-pci"
        qemu += ["-drive", f"file={disk},format=raw,if=none,id=ntfs",
                 "-device", f"{device},drive=ntfs,logical_block_size={sectors},physical_block_size={sectors}"]
        for index, path in enumerate(safety):
            qemu += ["-drive", f"file={path},format=raw,if=none,id=safety{index}",
                     "-device", f"virtio-blk-pci,drive=safety{index}"]
        with log.open("wb") as serial:
            command(qemu, stdout=serial, stderr=subprocess.STDOUT, timeout=120)
    serial = log.read_bytes()
    if b"NTFS_TEST_RESULT=0" not in serial.splitlines():
        raise RuntimeError(f"NTFS guest tests failed, see {log}")
    if partition:
        command(["dd", f"if={disk}", f"of={volume}", "bs=1M", "skip=1",
                 f"count={VOLUME_MIB}", "conv=sparse", "status=none"])
    if usb:
        command(["ntfsfix", "-n", volume])
        # A live unplug leaves the volume dirty. The private image is read
        # without replay here to check the bytes synchronized before removal.
        actual = command(["ntfscat", "-f", volume, "/hotplug"], stdout=subprocess.PIPE).stdout
        if actual != b"before removal\n":
            raise RuntimeError("synchronized USB data did not survive removal")
    else:
        verify_volume(volume, args.driver)
        if layout == "whole":
            verify_full_volume(volume, serial)
    for path, before in protected.items():
        if digest(path) != before:
            raise RuntimeError(f"safety fixture changed: {path}")
    print(f"PASS {layout}: guest operations and host volume verification", flush=True)


def main():
    parser = argparse.ArgumentParser(description=__doc__)
    parser.add_argument("--kernel", type=Path, required=True)
    parser.add_argument("--runtime-root", type=Path, required=True,
                        help="extracted Arch/ReliefOS root with command and library dependencies")
    parser.add_argument("--driver", choices=("reliefos", "ntfs-3g"), default="reliefos",
                        help="use the product driver or run the reference NTFS-3G tests")
    parser.add_argument("--driver-root", type=Path,
                        help="optional extracted reliefos-ntfs package to overlay on the runtime")
    parser.add_argument("--output", type=Path, required=True, help="new output directory")
    parser.add_argument("--compiler", default="cc")
    parser.add_argument("--cxx", default="c++", help="C++ compiler for the Fileman volume helper")
    parser.add_argument("--accel", choices=("kvm", "tcg"), default="kvm")
    parser.add_argument("--volatile-writes", action="store_true",
                        help="exercise flush boundaries, reordered writes and partial multi-sector writes")
    parser.add_argument("--subsector-writes", action="store_true",
                        help="also tear the first sector at a metadata header boundary")
    parser.add_argument("--recovery-faults", action="store_true",
                        help="interrupt external replay or inject block I/O errors and resume on the same disks")
    parser.add_argument("--firmware", type=Path, help="optional OVMF firmware file")
    parser.add_argument("--suite", choices=("lifecycle", "orphan-clean", "orphan", "orphan-power-loss",
                                            "rename-crash", "mutation-crash", "dirty-refusal"),
                        help="check inode lifetime, orphan reclamation, rename recovery or dirty volume safety")
    parser.add_argument("--mutation", choices=CRASH_MUTATIONS, help="single operation for the mutation-crash suite")
    layouts = ("whole", "gpt-512", "gpt-4096", "nvme-512", "nvme-4096", "usb")
    parser.add_argument("--layout", choices=layouts, action="append")
    args = parser.parse_args()
    if args.suite and args.layout:
        parser.error("--suite and --layout cannot be used together")
    if ((args.suite == "mutation-crash") != bool(args.mutation) or
            (args.mutation and args.driver != "reliefos")):
        parser.error("--mutation requires the product mutation-crash suite and vice versa")
    if args.volatile_writes and args.suite != "rename-crash":
        parser.error("--volatile-writes requires --suite rename-crash")
    if args.subsector_writes and not args.volatile_writes:
        parser.error("--subsector-writes requires --volatile-writes")
    if args.recovery_faults and (args.suite != "rename-crash" or args.driver != "reliefos" or args.volatile_writes):
        parser.error("--recovery-faults requires the product rename-crash suite without --volatile-writes")
    args.kernel = args.kernel.resolve()
    args.runtime_root = args.runtime_root.resolve()
    if args.driver_root:
        args.driver_root = args.driver_root.resolve()
    args.output = args.output.resolve()
    args.output.mkdir(parents=True, exist_ok=False)
    image = build_iso(args, args.output, args.suite)
    seed = args.output / "seed.txt"
    seed.write_bytes(SEED)
    if args.suite == "rename-crash":
        run_rename_crash(args, image, seed)
        return
    if args.suite == "mutation-crash":
        run_mutation_crash(args, image, seed)
        return
    if args.suite == "dirty-refusal":
        run_dirty_refusal(args, image, seed)
        return
    if args.suite:
        run_lifetime_suite(args, image, seed, args.suite)
        return
    safety = make_safety_volumes(args.output, seed)
    for layout in args.layout or layouts:
        run_variant(args, image, safety, seed, layout)


if __name__ == "__main__":
    main()

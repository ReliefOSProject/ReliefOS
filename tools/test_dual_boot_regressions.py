#!/usr/bin/env python3
"""Real private-disk regressions shared by the sequential dual-boot runner."""
import json
from pathlib import Path
import re
import subprocess
import time

from kernel_log import PID_ONE, component
from test_dual_boot_qemu import boot, boot_evidence, wait_for, source_disk, wait_xdm, copy_disk
from test_installer_accounts_qemu import login_tty
from test_vt_qemu import wait_text


def table_for(disk):
    """Read GPT through an independent standard host tool."""
    return json.loads(subprocess.check_output(["sfdisk", "--json", disk]))["partitiontable"]


def root_identity(disk):
    """Resolve the sole test root partition without assuming its GPT slot."""
    return next(part["uuid"].lower() for part in table_for(disk)["partitions"]
                if part["type"].lower() == "0fc63daf-8483-4772-8e79-3d69d8477de4")


def platform_evidence(text):
    """Check actual SMP, usable RAM, ACPI, framebuffer and physical-root handoff."""
    assert "online_cpus=2/2" in text
    free = re.search(r"free_kib=(\d+)", text)
    assert free and int(free[1]) > 0
    assert re.search(r"acpi_rsdp=0x[1-9a-f][0-9a-f]*", text)
    assert "ACPI S5 shutdown ready" in text
    assert re.search(r"framebuffer \d+x\d+ pitch=\d+ bpp=(24|32)", text)
    assert "root_ready=1 filesystem=ext4" in text


def two_disk_boots(args, output, console, desktop):
    """Boot the second physical SATA disk despite matching paths on the first."""
    for firmware in ("bios", "uefi"):
        for name, first, second, graphical in (
                ("console", desktop, console, False),
                ("desktop", console, desktop, True)):
            case = output / f"order-{firmware}-{name}"
            first_copy = copy_disk(first, output / f"order-{firmware}-{name}-first.raw")
            second_copy = copy_disk(second, output / f"order-{firmware}-{name}-second.raw")
            with boot(case, firmware, disk=first_copy, extra_disk=second_copy,
                      boot_extra=True) as (probe, serial, process):
                text = wait_for(serial, process, lambda value: boot_evidence(value, firmware),
                                "second-disk kernel/PID1", args.timeout)
                assert f"cmdline=root=PARTUUID={root_identity(second)} " in text
                platform_evidence(text)
                if graphical:
                    wait_for(serial, process, lambda value: "VT graphics vt=1 enabled=1" in value,
                             "selected desktop root", args.timeout)
                    wait_xdm(probe, process, "selected-root", args.timeout)
                else:
                    wait_text(probe, process, "selected-root", "login:", timeout=args.timeout)
                    assert "path=/usr/bin/xdm" not in serial.read_text(errors="replace")


def duplicate_identity(args, output, console):
    """A cloned PARTUUID is ambiguous and must fail before PID1, never fall back."""
    clone = copy_disk(console, output / "duplicate.raw")
    with boot(output / "duplicate-identity", "bios", disk=console,
              extra_disk=clone) as (probe, serial, process):
        text = wait_for(serial, process, lambda value: "explicit root selection failed" in value,
                        "duplicate root refusal", args.timeout)
        assert "status=-76; refusing automatic fallback" in text, text[-5000:]
        assert not PID_ONE.search(text)
        probe.frame("duplicate-refused")


def console_and_reboot(args, output, console):
    """Exercise root/user DAC and real shell I/O, then request an actual reset."""
    with boot(output / "console-io-reboot", "bios", disk=console) as (probe, serial, process):
        text = wait_for(serial, process, lambda value: boot_evidence(value, "bios"),
                        "console root", args.timeout)
        platform_evidence(text)
        login_tty(probe, serial, process, True, skip_xorg=True)
        root_log = probe.output / "session-evidence.txt"
        root_log.rename(probe.output / "root-session-evidence.txt")
        probe.text("exit")
        probe.key("ret")
        login_tty(probe, serial, process, False, skip_xorg=True)
        (probe.output / "session-evidence.txt").rename(probe.output / "user-session-evidence.txt")
        probe.text("exit")
        probe.key("ret")
        wait_text(probe, process, "root-reset-login", "login:")
        probe.text("root")
        probe.key("ret")
        wait_text(probe, process, "root-reset-password", "Password:")
        probe.text("r")
        probe.key("ret")
        time.sleep(1)
        probe.text("sync; reboot")
        probe.key("ret")
        wait_for(serial, process, re.compile(component("reliefnt") + "reboot requested").search,
                 "guest reset request", 30)
        deadline = time.monotonic() + 15
        while time.monotonic() < deadline:
            if process.poll() is not None:
                break
            state = probe.command("query-status")
            if state.get("status") == "shutdown":
                break
            time.sleep(.2)
        else:
            raise AssertionError("Guest requested reset but QEMU never observed it")


def regression_matrix(args, output):
    """Retain one JSON result for each actual runtime regression."""
    results = []
    console = args.console_disk or output / "bios-both.raw"
    desktop = args.desktop_disk or output / "uefi-both.raw"
    for name, action in (
            ("two-disk-order", lambda: two_disk_boots(args, output,
                copy_disk(console, output / "order-console.raw"),
                copy_disk(desktop, output / "order-desktop.raw"))),
            ("duplicate-partuuid", lambda: duplicate_identity(args, output,
                copy_disk(console, output / "identity-console.raw"))),
            ("tty-permissions-io-reboot", lambda: console_and_reboot(args, output,
                copy_disk(console, output / "io-console.raw"))),
            ("uefi-nvme-low-mmio", lambda: nvme_boot(args, output))):
        record = {"case": name, "passed": False}
        try:
            action()
            record["passed"] = True
        except Exception as error:
            record["error"] = str(error)
        results.append(record)
        print(json.dumps(record), flush=True)
        (output / "regression-results.json").write_text(json.dumps(results, indent=2) + "\n")
    return results


def nvme_boot(args, output):
    """Validate the shipped kernel/root through OVMF's standard NVMe path."""
    shipped = output / "shipped.raw"
    disk = (copy_disk(shipped, output / "nvme.raw") if shipped.exists()
            else source_disk(args.images, output))
    with boot(output / "uefi-nvme-low-mmio", "uefi", disk=disk, nvme=True,
              low_nvme_mmio=True) as (probe, serial, process):
        text = wait_for(serial, process, lambda value: boot_evidence(value, "uefi"),
                        "UEFI NVMe kernel/PID1", args.timeout)
        platform_evidence(text)
        assert "transport=nvme" in text
        wait_for(serial, process, lambda value: "VT graphics vt=1 enabled=1" in value,
                 "NVMe graphical VT", args.timeout)
        wait_xdm(probe, process, "nvme-xdm", args.timeout)

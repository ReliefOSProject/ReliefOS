#!/usr/bin/env python3
"""Upgrade a real Arch disk from signed RPR and boot new, previous and fallback kernels."""
import argparse
from concurrent.futures import ThreadPoolExecutor
from contextlib import contextmanager
from functools import partial
from http.server import SimpleHTTPRequestHandler, ThreadingHTTPServer
import json
from pathlib import Path
import re
import shlex
from shutil import copyfile
import subprocess
from tempfile import TemporaryDirectory
import threading
import time

from test_arch_systemd_qemu import ROOT, boot, create_overlay, launch_system, serial_text, stage_grub_boot, wait_for


@contextmanager
def serve_snapshot(snapshot, log):
    """Expose only the signed public snapshot to QEMU user networking."""
    class Handler(SimpleHTTPRequestHandler):
        def log_message(self, format, *arguments):
            print(format % arguments, file=log, flush=True)

    with ThreadingHTTPServer(("127.0.0.1", 0), partial(Handler, directory=str(snapshot))) as server:
        thread = threading.Thread(target=server.serve_forever, daemon=True)
        thread.start()
        try:
            yield f"http://10.0.2.2:{server.server_port}"
        finally:
            server.shutdown()
            thread.join()


def run_phase(args, firmware, output, fixture, overlay, action):
    """Check a boot, then freeze its synced state before QEMU closes the overlay."""
    started = time.monotonic()
    extra = "systemd.mask=reliefos-boot-confirm.service" if action == "unconfirmed" else ""
    direct_root = action == "upgrade"
    stage_grub_boot(fixture, previous=action == "previous", extra_arguments=extra,
                    action=action, direct_root=direct_root)
    with boot(args, firmware, output, fixture, overlay=overlay) as (probe, serial, process):
        launch_system(args, firmware, probe, serial, process, direct_root=direct_root)
        marker = f"[arch-upgrade] action={action} complete failures=0"
        # The signed transaction also generates, verifies and persists a boot bundle.
        deadline = args.timeout * 2 if action == "upgrade" else args.timeout
        wait_for(process, lambda: marker in serial_text(serial)
                 or "[arch-upgrade] failed" in serial_text(serial)
                 or "[arch-systemd] failed" in serial_text(serial)
                 or "[arch-test] failed" in serial_text(serial),
                 f"signed kernel upgrade phase {action}", deadline)
        text = serial_text(serial)
        assert marker in text, f"Guest {action} failed; see {serial}"
        assert "Kernel Panic" not in text and "KERNEL PANIC" not in text, "Kernel panic"
        probe.key("ctrl-alt-f1")
        probe.command("stop")
    print(json.dumps({"firmware": firmware, "phase": action, "passed": True,
                      "seconds": round(time.monotonic() - started, 1)}), flush=True)


def verify_boots(args, firmware, output, fixture, upgraded, scratch):
    """Start both boot branches from the same untried, committed transaction."""
    with TemporaryDirectory(prefix=f"{firmware}-", dir=scratch) as directory:
        work = Path(directory)
        # stage_grub_boot rewrites the guest command file on every boot.
        checks = work / "checks.fat"
        copyfile(fixture, checks)
        successful = work / "successful.qcow2"
        failed = work / "unconfirmed.qcow2"
        create_overlay(upgraded, successful, backing_format="qcow2")
        create_overlay(upgraded, failed, backing_format="qcow2")
        run_phase(args, firmware, output / "new", checks, successful, "new")
        run_phase(args, firmware, output / "previous", checks, successful, "previous")
        run_phase(args, firmware, output / "unconfirmed", checks, failed, "unconfirmed")
        run_phase(args, firmware, output / "fallback", checks, failed, "fallback")


def verify(args, firmwares, output, fixture):
    """Apply the signed update once and check independent BIOS and UEFI boots."""
    def record(result):
        print(json.dumps(result), flush=True)
        results.append(result)
        (output / "results.json").write_text(json.dumps(results, indent=2) + "\n")

    results = []
    for firmware in firmwares:
        (output / firmware).mkdir()
    with TemporaryDirectory(prefix="reliefos-arch-upgrade-") as directory:
        scratch = Path(directory)
        upgraded = scratch / "upgraded.qcow2"
        first = firmwares[0]
        try:
            create_overlay(args.disk, upgraded)
            run_phase(args, first, output / first / "upgrade", fixture, upgraded, "upgrade")
        except Exception as error:
            record({"firmware": first, "phase": "upgrade", "passed": False, "error": str(error)})
            return results

        def check(firmware):
            result = {"firmware": firmware, "passed": False}
            try:
                verify_boots(args, firmware, output / firmware, fixture, upgraded, scratch)
                result["passed"] = True
            except Exception as error:
                result["error"] = str(error)
            return result

        if args.parallel_firmwares:
            with ThreadPoolExecutor(max_workers=2) as workers:
                for result in workers.map(check, firmwares):
                    record(result)
        else:
            for firmware in firmwares:
                record(check(firmware))
    return results


def main():
    parser = argparse.ArgumentParser(description=__doc__)
    parser.add_argument("--disk", type=Path, required=True)
    parser.add_argument("--snapshot", type=Path, required=True)
    parser.add_argument("--fingerprint", required=True)
    parser.add_argument("--old-release", required=True)
    parser.add_argument("--new-release", required=True)
    parser.add_argument("--output", type=Path, required=True)
    parser.add_argument("--screenshot", type=Path)
    parser.add_argument("--firmwares", default="bios,uefi")
    parser.add_argument("--parallel-firmwares", action="store_true",
                        help="run the independent post-upgrade firmware checks concurrently")
    parser.add_argument("--firmware-image", type=Path)
    parser.add_argument("--accel", choices=("auto", "kvm", "tcg"), default="auto")
    parser.add_argument("--timeout", type=int, default=300,
                        help="boot and verification timeout in seconds; doubled for the package transaction")
    args = parser.parse_args()
    args.disk = args.disk.resolve(strict=True)
    args.snapshot = args.snapshot.resolve(strict=True)
    args.fingerprint = args.fingerprint.upper()
    if not re.fullmatch(r"[0-9A-F]{40}", args.fingerprint):
        parser.error("--fingerprint requires the pinned full primary fingerprint")
    for release in (args.old_release, args.new_release):
        if not re.fullmatch(r"[A-Za-z0-9][A-Za-z0-9._+-]{0,30}", release):
            parser.error("invalid kernel release")
    if args.old_release == args.new_release:
        parser.error("use two distinct kernel releases")
    firmwares = args.firmwares.split(",")
    if (len(set(firmwares)) != len(firmwares) or
            any(firmware not in ("bios", "uefi") for firmware in firmwares)):
        parser.error("--firmwares must contain bios and/or uefi once")
    if args.parallel_firmwares and args.screenshot:
        parser.error("--screenshot requires sequential firmware checks")
    args.output = args.output.resolve()
    args.output.mkdir(parents=True, exist_ok=False)
    if args.screenshot:
        args.screenshot = args.screenshot.resolve()
        args.screenshot.parent.mkdir(parents=True, exist_ok=True)
    subprocess.run(["sha256sum", "--strict", "--quiet", "-c", "SHA256SUMS"],
                   cwd=args.snapshot, check=True)
    fixture = args.output / "checks.fat"
    config = args.output / "config.sh"
    results = []
    try:
        with fixture.open("xb") as stream:
            stream.truncate(64 * 1024**2)
        subprocess.run(["mkfs.fat", "-F", "32", str(fixture)], cwd=ROOT, check=True)
        with (args.output / "http.log").open("w") as log, serve_snapshot(args.snapshot, log) as url:
            fields = {"repo_url": url, "fingerprint": args.fingerprint,
                      "old_release": args.old_release, "new_release": args.new_release}
            config.write_text("".join(f"{name}={shlex.quote(value)}\n" for name, value in fields.items()))
            for source, name in (
                (ROOT / "tests/integration/arch-systemd-boot.sh", "check.sh"),
                (ROOT / "tests/integration/arch-systemd-entry.sh", "entry.sh"),
                (ROOT / "tests/integration/arch-kernel-upgrade.sh", "upgrade.sh"),
                (ROOT / "tools/build/arch-rpr-trust.sh", "trust.sh"),
                (args.snapshot / "rpr.gpg", "public.gpg"),
                (config, "config.sh"),
            ):
                subprocess.run(["mcopy", "-i", str(fixture), str(source), "::/" + name],
                               cwd=ROOT, check=True)
            results = verify(args, firmwares, args.output, fixture)
    finally:
        fixture.unlink(missing_ok=True)
        config.unlink(missing_ok=True)
    return 0 if results and all(record["passed"] for record in results) else 1


if __name__ == "__main__":
    raise SystemExit(main())

#!/usr/bin/env python3
"""Collect Ly service state and Xorg diagnostics through the independent tty2."""
from pathlib import Path
import sys
import time

sys.path.insert(0, str(Path(__file__).resolve().parent))
from test_xorg_vm_qemu import boot, login, collect, LY_EVENTS, XORG_LOG, IMAGE, OUTPUT
from test_installer_accounts_qemu import Probe
from test_installer_window_qemu import wait_log
from qemu_control import qmp_quit  # noqa: E402


def main() -> int:
    process, serial, qmp = boot([], IMAGE, OUTPUT)
    probe = None
    try:
        deadline = time.monotonic() + 15
        while not qmp.exists() and time.monotonic() < deadline:
            time.sleep(.1)
        probe = Probe(qmp, OUTPUT)
        wait_log(serial, "boot complete:", process, timeout=120)
        probe.key("ctrl-alt-f2")
        login(probe, process, "tty2-root", "root", "root", "login:")
        for tag, command in (("LY-STATE", "systemctl show ly@tty1.service -p ActiveState -p Result"),
                             ("LY-EVENTS", LY_EVENTS), ("XORG-LOG", XORG_LOG),
                             ("PROCESSES", "ps -eo uid,pid,tty,comm")):
            print(collect(probe, serial, process, tag, command=command), flush=True)
        return 0
    finally:
        if probe is not None:
            try:
                probe.frame("last-frame")
            finally:
                probe.close()
        if process.poll() is None:
            qmp_quit(qmp, process)
        qmp.unlink(missing_ok=True)


if __name__ == "__main__":
    raise SystemExit(main())

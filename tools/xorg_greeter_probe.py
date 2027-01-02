#!/usr/bin/env python3
"""Probe Ly sign-in, the IceWM desktop and the tty2 handoff."""
from pathlib import Path
import sys
import time

sys.path.insert(0, str(Path(__file__).resolve().parent))
from test_xorg_vm_qemu import (boot, login, collect, greeter_login, wait_session,
                               LY_EVENTS, XORG_LOG, IMAGE, OUTPUT)
from test_installer_accounts_qemu import Probe
from qemu_control import qmp_quit  # noqa: E402


def main() -> int:
    process, serial, qmp = boot([], IMAGE, OUTPUT)
    probe = None
    try:
        deadline = time.monotonic() + 15
        while not qmp.exists() and time.monotonic() < deadline:
            time.sleep(.1)
        probe = Probe(qmp, OUTPUT)
        greeter_login(probe, process, timeout=120)
        wait_session(probe, process, "icewm", timeout=90)
        probe.key("ctrl-alt-f2")
        login(probe, process, "probe-tty2", "root", "root", "login:")
        for tag, command in (("LY-EVENTS", LY_EVENTS), ("XORG-LOG", XORG_LOG)):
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

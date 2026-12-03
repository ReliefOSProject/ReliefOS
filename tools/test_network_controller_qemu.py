#!/usr/bin/env python3
"""Exercise the installed Network Controller worker and real systemd networking."""

import argparse
from pathlib import Path
import socket
from arch_guest import ROOT, compile_guest, run_guest

SOURCES = ROOT / "userland/apps/network-controller"


def main():
    parser = argparse.ArgumentParser(description=__doc__)
    parser.add_argument("--disk", type=Path, required=True)
    parser.add_argument("--output", type=Path, required=True)
    parser.add_argument("--firmwares", default="bios")
    args = parser.parse_args()
    output = args.output.resolve()
    output.mkdir(parents=True, exist_ok=False)

    probe = output / "network-controller-probe"
    compile_guest(probe, ["-std=c++17", "-O2", "-Wall", "-Wextra", "-I", SOURCES,
                          ROOT / "tools/tests/network_controller_guest.cpp",
                          SOURCES / "model.cpp"], compiler="g++")
    check = output / "network-check.sh"
    with socket.socket() as peer:
        peer.bind(("127.0.0.1", 0))
        peer.listen(4)
        port = peer.getsockname()[1]
        check.write_text(f"""set -euo pipefail
chmod 0755 ./network-controller-probe
./network-controller-probe {port}
""")
        run_guest(args.disk, output / "guest", check, probe,
                  firmwares=args.firmwares, timeout=300)
        peer.settimeout(5)
        connection, _ = peer.accept()
        connection.close()


if __name__ == "__main__":
    main()

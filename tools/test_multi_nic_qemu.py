#!/usr/bin/env python3
# SPDX-License-Identifier: Apache-2.0
"""Exercise multiple ReliefOS Ethernet devices on QEMU with systemd-networkd."""

import argparse
import json
from pathlib import Path

from arch_guest import ROOT, compile_guest, run_guest
from arch_guest_network import echo_peers

PROFILES = {
    "mixed": (("e1000", "e1000", "e1000e"), "e1000", (0, 1)),
    "e1000e": (("e1000e", "e1000e", "e1000"), "e1000e", (0, 1)),
    "rtl8139": (("e1000e", "rtl8139", "rtl8139"), "rtl8139", (1, 2)),
    "vmxnet3": (("e1000e", "vmxnet3", "vmxnet3"), "vmxnet3", (1, 2)),
}


def workload(port, profile, modular):
    models, module, indexes = PROFILES[profile]
    body = f"""set -euo pipefail
ip -br address
networkctl --no-pager status
chmod 0755 ./ethernet-probe
interface() {{
    local mac path
    printf -v mac '52:54:00:a1:00:%02x' "$1"
    for path in /sys/class/net/*; do
        [[ $(cat "$path/address") != "$mac" ]] || {{ basename "$path"; return; }}
    done
    return 1
}}
configure() {{
    local index=$1 name subnet
    subnet=$((index + 2))
    for attempt in $(seq 1 60); do
        if name=$(interface "$index") &&
           ip -4 -o addr show dev "$name" | grep -Fq "10.0.$subnet.15/24"; then
            ip -6 addr replace "fec$index::15/64" dev "$name"
            ping -c 1 -W 3 -I "$name" "10.0.$subnet.2"
            ping -6 -c 2 -W 3 -I "$name" "fec$index::2"
            return
        fi
        sleep 1
    done
    return 1
}}
pids=()
for index in $(seq 0 {len(models) - 1}); do
    configure "$index"
    name=$(interface "$index")
    ./ethernet-probe "$name" "10.0.$((index + 2)).2" "fec$index::2" {port} &
    pids+=("$!")
done
for pid in "${{pids[@]}}"; do wait "$pid"; done
printf '[ethernet-qa] concurrent traffic complete\\n'
"""
    if profile == "rtl8139":
        body += """name=$(interface 1)
printf '[ethernet-qa] ready for link down\\n'
for attempt in $(seq 1 100); do
    [[ $(cat "/sys/class/net/$name/carrier") == 0 ]] && break
    sleep 0.2
done
[[ $(cat "/sys/class/net/$name/carrier") == 0 ]]
ping -c 1 -W 3 -I "$(interface 2)" 10.0.4.2
printf '[ethernet-qa] link down\\n'
for attempt in $(seq 1 100); do
    [[ $(cat "/sys/class/net/$name/carrier") == 1 ]] && break
    sleep 0.2
done
[[ $(cat "/sys/class/net/$name/carrier") == 1 ]]
configure 1
"""
    if modular:
        surviving = next(index for index in range(len(models)) if index not in indexes)
        body += f"""modinfo {module}
grep -q '^{module} ' /proc/modules
held=$(interface {surviving})
rm -f /run/multinic-hold-ready
./ethernet-probe "$held" 10.0.{surviving + 2}.2 fec{surviving}::2 {port} hold &
holder=$!
for attempt in $(seq 1 100); do
    [[ -f /run/multinic-hold-ready ]] && break
    sleep 0.1
done
test -f /run/multinic-hold-ready
modprobe -r {module}
! grep -q '^{module} ' /proc/modules
"""
        for index in indexes:
            body += f"! interface {index}\n"
        body += f"""wait "$holder"
modprobe {module}
grep -q '^{module} ' /proc/modules
"""
        for index in indexes:
            body += f"""configure {index}
./ethernet-probe "$(interface {index})" 10.0.{index + 2}.2 fec{index}::2 {port}
"""
        body += "printf '[ethernet-qa] module reloaded and traffic restored\\n'\n"
    return body


def main(default_profile="mixed"):
    parser = argparse.ArgumentParser(description=__doc__)
    parser.add_argument("--disk", type=Path, required=True)
    parser.add_argument("--output", type=Path, required=True)
    parser.add_argument("--profile", choices=PROFILES, default=default_profile)
    parser.add_argument("--modular", action="store_true")
    parser.add_argument("--firmwares", default="bios")
    args = parser.parse_args()
    output = args.output.resolve()
    output.mkdir(parents=True, exist_ok=False)
    probe = output / "ethernet-probe"
    compile_guest(probe, ["-static", "-no-pie", "-O2", "-Wall", "-Wextra",
                          ROOT / "kernel/reliefnt/tools/tests/multinic_guest.c"])
    check = output / "ethernet-check.sh"
    with echo_peers() as (port, counts):
        check.write_text(workload(port, args.profile, args.modular))
        run_guest(args.disk, output / "guest", check, probe, firmwares=args.firmwares,
                  nics=PROFILES[args.profile][0], timeout=360,
                  cycle_link=1 if args.profile == "rtl8139" else None)
        report = counts.copy()
    if any(report[name] <= 0 for name in ("tcp4", "udp4", "tcp6", "udp6")) or \
            "server_errors" in report or "client_errors" in report:
        raise RuntimeError(f"incomplete Ethernet echo fixture: {report}")
    (output / "echo.json").write_text(json.dumps(report, indent=2) + "\n")


if __name__ == "__main__":
    main()

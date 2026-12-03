#!/usr/bin/env python3
# SPDX-License-Identifier: Apache-2.0
"""Measure the VMXNET3 echo workload in a disposable ReliefOS guest."""

import argparse
import json
from pathlib import Path
import re

from arch_guest import ROOT, compile_guest, run_guest
from arch_guest_network import echo_peers


def main():
    parser = argparse.ArgumentParser(description=__doc__)
    parser.add_argument("--disk", type=Path, required=True)
    parser.add_argument("--output", type=Path, required=True)
    parser.add_argument("--expect-msix", action="store_true")
    parser.add_argument("--bytes", type=int, default=8 * 1024**2)
    parser.add_argument("--rounds", type=int, default=2)
    args = parser.parse_args()
    if not 1 <= args.rounds <= 5 or not 1 <= args.bytes <= 1024**3:
        parser.error("invalid number of bytes or rounds")
    output = args.output.resolve()
    output.mkdir(parents=True, exist_ok=False)
    probe = output / "vmxnet3-probe"
    compile_guest(probe, ["-static", "-no-pie", "-O2",
                          ROOT / "kernel/reliefnt/tools/tests/vmxnet3_perf_guest.c"])
    check = output / "vmxnet3-check.sh"
    with echo_peers() as (port, count):
        check.write_text(f"""set -euo pipefail
chmod 0755 ./vmxnet3-probe
name=$(ip -4 -o addr show | awk '$4 == "10.0.2.15/24" {{ print $2 }}')
[[ -n $name ]]
for round in $(seq 1 {args.rounds}); do
    ./vmxnet3-probe "$name" 10.0.2.2 {port} {args.bytes}
done
cat /proc/interrupts
""")
        run_guest(args.disk, output / "guest", check, probe, nics=("vmxnet3",), timeout=300)
        counters = count.copy()
    serial = (output / "guest/bios/serial.log").read_text(errors="replace")
    samples = [json.loads(row) for row in re.findall(r"VMXNET3_PERF (\{[^\r\n]+\})", serial)]
    if len(samples) != args.rounds or counters["tcp4"] != args.bytes * args.rounds:
        raise RuntimeError("incomplete VMXNET3 benchmark")
    if counters["udp4"] != 128 * args.rounds or (args.expect_msix and "irq=msix" not in serial):
        raise RuntimeError("unexpected VMXNET3 packet count or IRQ mode")
    (output / "result.json").write_text(json.dumps({"samples": samples, "echoes": counters}, indent=2) + "\n")


if __name__ == "__main__":
    main()

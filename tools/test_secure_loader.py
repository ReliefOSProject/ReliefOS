#!/usr/bin/env python3
"""Check glibc secure-exec with the native set-ID probe in an owned ReliefOS guest."""

import argparse
from pathlib import Path

from arch_guest import ROOT, compile_guest, run_guest


def main():
    parser = argparse.ArgumentParser(description=__doc__)
    parser.add_argument("--disk", type=Path, required=True)
    parser.add_argument("--output", type=Path, required=True)
    args = parser.parse_args()
    output = args.output.resolve()
    output.mkdir(parents=True, exist_ok=False)
    module = ROOT / "tools/tests/secure_loader_module.c"
    libraries = []
    for name, define in (("trusted.so", "-DDEPENDENCY_VALUE=1"),
                         ("untrusted.so", "-DDEPENDENCY_VALUE=2"),
                         ("preload.so", "-DHOSTILE_PRELOAD")):
        library = output / name
        compile_guest(library, ["-shared", "-fPIC", "-O2", define, module,
                               "-Wl,-soname,libreliefos-security-probe.so"])
        libraries.append(library)
    probe = output / "setid-probe"
    compile_guest(probe, ["-O2", "-DSECURE_LOADER_TEST",
                          ROOT / "kernel/reliefnt/tools/tests/setid_runtime_probe.c", libraries[0]])
    check = output / "loader-check.sh"
    check.write_text("""set -euo pipefail
install -m644 trusted.so /usr/lib/libreliefos-security-probe.so
install -m644 untrusted.so /tmp/libreliefos-security-probe.so
install -m644 preload.so /tmp/hostile-preload.so
chmod 0755 ./setid-probe
./setid-probe --case secure_loader
""")
    run_guest(args.disk, output / "guest", check, probe, *libraries)


if __name__ == "__main__":
    main()

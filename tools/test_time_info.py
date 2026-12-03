#!/usr/bin/env python3
"""Run the actual SDK calendar conversion with controlled clock input."""
from pathlib import Path
import subprocess
import tempfile

ROOT = Path(__file__).resolve().parents[1]
compiler = "cc"
with tempfile.TemporaryDirectory(prefix="reliefos-time-info-") as temporary:
    binary = Path(temporary) / "time-info"
    subprocess.run([str(compiler), "-static", "-O1", "-g", "-Wall", "-Wextra",
                    "-D_GNU_SOURCE", "-ffunction-sections", "-fdata-sections",
                    "-Wl,--gc-sections", "-Ikernel/reliefnt/include", "-Iinclude", "-Ikernel/reliefnt/include/uapi",
                    "-idirafter", "userland/runtime/include", "tools/tests/time_info_test.c", "-o", str(binary)],
                   cwd=ROOT, check=True)
    subprocess.run([str(binary)], check=True, timeout=10)

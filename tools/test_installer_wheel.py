#!/usr/bin/env python3
"""Verify real installer account creation in a disposable root namespace."""
from pathlib import Path
import os
import subprocess

ROOT = Path(__file__).resolve().parents[1]


def main():
    work = Path(os.environ.get("RELIEFOS_TEST_OUT", ROOT / "out/installer-account-check")).resolve()
    work.mkdir(parents=True, exist_ok=True)
    binary = work / "installer-wheel-test"
    subprocess.run([
        "clang", "-std=c11", "-g", "-O1", "-Wall", "-Wextra", "-Werror",
        "-fsanitize=address,undefined", "-fno-sanitize-recover=all",
        "-Ikernel/reliefnt/include", "-Iinclude", "-Ikernel/reliefnt/include/uapi", "tools/tests/installer_wheel_test.c",
        "userland/auth/standard_accounts.c", "userland/auth/account_store.c",
        "userland/runtime/src/auth_password.c", "-pthread", "-lcrypt", "-o", str(binary),
    ], cwd=ROOT, check=True)
    subprocess.run([
        "bwrap", "--unshare-user", "--uid", "0", "--gid", "0",
        "--unshare-pid", "--unshare-net", "--die-with-parent", "--ro-bind", "/", "/",
        "--proc", "/proc", "--dev", "/dev", "--tmpfs", "/tmp", str(binary),
    ], check=True, timeout=60)
    policy = ROOT / "packages/arch/reliefos-filesystem/reliefos-pacman.sudoers"
    if policy.read_text().strip() != "%wheel ALL=(ALL:ALL) ALL":
        raise RuntimeError("the installed wheel policy must allow all commands with authentication")
    subprocess.run(["visudo", "-c", "-f", str(policy)], check=True, timeout=30)
    print("installer wheel: PASS sudo authorization policy")



if __name__ == "__main__":
    main()

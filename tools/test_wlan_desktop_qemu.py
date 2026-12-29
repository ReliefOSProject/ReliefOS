#!/usr/bin/env python3
# SPDX-License-Identifier: Apache-2.0
"""Exercise the real IceWM/FLTK Wi-Fi selector in a diskless ReliefNT guest."""

import argparse
import json
import os
from pathlib import Path
import re
import shlex
import shutil
import socket
import subprocess
import sys
import time
import uuid

from test_virtgpu_qemu import copy_runtime

ROOT = Path(__file__).resolve().parents[1]
KERNEL = ROOT / "kernel/reliefnt"

INIT = """#!/bin/bash
export PATH=/usr/bin HOME=/root USER=root LOGNAME=root DISPLAY=:0
export LANG=C.UTF-8 XDG_RUNTIME_DIR=/run/user/0
export SYSTEMD_LOG_TARGET=console SYSTEMD_LOG_LEVEL=debug
exec </dev/ttyS0 >/dev/ttyS0 2>&1
busybox --install -s /usr/bin
mkdir -p /run/udev /run/systemd/netif/{links,leases,lldp} /var/lib/systemd/network
chown -R 976:976 /run/systemd/netif /var/lib/systemd/network
/usr/lib/systemd/systemd-udevd --daemon
udevadm trigger --action=add
udevadm settle --timeout=5
/usr/lib/systemd/systemd-networkd >/var/log/networkd.log 2>&1 &
/xorg-wrapper :0 vt1 -keeptty -ac -nolisten tcp -logfile /var/log/Xorg.0.log </dev/tty1 >/run/xorg.log 2>&1 &
xorg=$!
for attempt in $(seq 1 100); do
 [ -S /tmp/.X11-unix/X0 ] && break
 kill -0 $xorg || break
 sleep .1
done
cat /run/xorg.log /var/log/Xorg.0.log
icewm >/run/icewm.log 2>&1 &
wm=$!
icewmbg >/run/icewmbg.log 2>&1 &
network-controller --tray >/run/tray.log 2>&1 &
for attempt in $(seq 1 100); do
 xwininfo -root -tree 2>/dev/null | grep -Eq '"(Wi-Fi |No Wi-Fi adapter)' && break
 sleep .1
done
network-controller --tray >>/run/tray.log 2>&1
cat /run/tray.log /run/icewm.log /run/icewmbg.log /var/log/networkd.log
ps
echo '[wlan-desktop] READY'
tested=0
disconnected=0
while :; do
 link=$(iw dev wlan0 link)
 address=$(ip -4 addr show dev wlan0)
 printf '\\n[wlan-sample]\\n'
 tree=$(xwininfo -root -tree)
 printf '%s\\n' "$tree"
 xprop -root _NET_SUPPORTING_WM_CHECK
 for icon in $(echo "$tree" | sed -nE '/"(Wi-Fi [^"]*|No Wi-Fi adapter)":.*24x24/s/^ *(0x[0-9a-f]*).*/\\1/p'); do
  echo "[wlan-icon $icon]"
  xwininfo -id "$icon" -all
  echo '[wlan-icon-end]'
 done
 for menu in $(echo "$tree" | sed -n '/(has no name):.*388x398/s/^ *\\(0x[0-9a-f]*\\).*/\\1/p'); do
  echo "[wlan-menu $menu]"
  xwininfo -id "$menu" -all
  echo '[wlan-menu-end]'
 done
 printf '%s\\n%s\\n' "$link" "$address"
 iw dev wlan0 scan dump
 cat /sys/class/net/wlan0/uevent
 echo '[wlan-sample-end]'
 if [ "$tested" = 1 ] && echo "$link" | grep -q 'Not connected'; then disconnected=1; fi
 if echo "$link" | grep -q 'Connected to 02:51:41:00:00:01' && echo "$address" | grep -q '10.0.2.15/24'; then
  if [ "$tested" = 0 ] || { [ "$tested" = 1 ] && [ "$disconnected" = 1 ]; }; then
   /wlan-probe wlan0 --tcp-only
   result=$?
   tested=$((tested+1))
   echo "[wlan-desktop] TCP$tested status=$result"
   cat /var/log/networkd.log /run/tray.log /run/icewm.log
   if [ "$tested" = 2 ]; then
     if kill -TERM "$wm"; then
      wait "$wm"
      echo "[wlan-desktop] MANAGER_STOPPED status=$?"
      icewm >/run/icewm-restarted.log 2>&1 &
      wm=$!
      echo "[wlan-desktop] RESTARTED pid=$wm"
     else
      echo '[wlan-desktop] RESTART_FAILED'
     fi
   fi
  fi
 fi
 sleep .3
done
"""

SECURE_INIT = """#!/bin/bash
export PATH=/usr/bin HOME=/root USER=root LOGNAME=root DISPLAY=:0 LANG=C.UTF-8
export XDG_RUNTIME_DIR=/run/user/0
exec </dev/ttyS0 >/dev/ttyS0 2>&1
busybox --install -s /usr/bin
mkdir -p /run/udev
/usr/lib/systemd/systemd-udevd --daemon
udevadm trigger --action=add
udevadm settle --timeout=5
/xorg-wrapper :0 vt1 -keeptty -ac -nolisten tcp -logfile /var/log/Xorg.0.log </dev/tty1 >/run/xorg.log 2>&1 &
xorg=$!
for attempt in $(seq 1 100); do
 [ -S /tmp/.X11-unix/X0 ] && break
 kill -0 $xorg || break
 sleep .1
done
icewm >/run/icewm.log 2>&1 &
icewmbg >/run/icewmbg.log 2>&1 &
/wifi-ui-fixture >/run/wifi-fixture.log 2>&1 &
fixture=$!
echo '[wifi-ui-fixture] READY'
while kill -0 "$fixture"; do
 echo '[wifi-ui-sample]'
 xwininfo -root -tree
 cat /run/wifi-ui-state /run/wifi-fixture.events 2>/dev/null
 echo '[wifi-ui-sample-end]'
 sleep .2
done
wait "$fixture"
echo "[wifi-ui-fixture] EXIT status=$?"
cat /run/wifi-fixture.log /run/xorg.log /run/icewm.log
while :; do sleep 1; done
"""


def run(command, **kwargs):
    """Run a checked command in its explicit source or output directory."""
    return subprocess.run(command, check=True, cwd=kwargs.pop("cwd", ROOT), **kwargs)


def stage(root, secure_ui=False):
    """Copy the container's real desktop and networkd ELF closure into a small root."""
    root.mkdir(parents=True, exist_ok=False)
    for directory in ("usr/bin", "usr/lib", "dev", "proc", "sys", "tmp", "run/user/0",
                      "root", "var/log", "etc/X11", "etc/systemd/network", "etc/xdg/autostart"):
        (root / directory).mkdir(parents=True, exist_ok=True)
    for name, target in (("bin", "usr/bin"), ("sbin", "usr/bin"), ("lib", "usr/lib"),
                         ("lib64", "usr/lib"), ("usr/sbin", "bin")):
        (root / name).symlink_to(target)
    shutil.copy2("/build-wifi/glibc/bin/network-controller", "/usr/bin/network-controller")
    shutil.copy2("/build-wifi/glibc/lib/libreliefos.so.2", "/usr/lib/libreliefos.so.2")
    dependencies = []
    for directory in ("usr/lib/xorg/modules", "usr/lib/imlib2/loaders",
                      "usr/share/X11", "usr/share/xkeyboard-config-2", "usr/share/icewm",
                      "usr/share/fonts", "usr/share/fontconfig", "etc/fonts", "usr/lib/udev/rules.d"):
        source = Path("/") / directory
        if not source.exists():
            continue
        shutil.copytree(source, root / directory, symlinks=True, dirs_exist_ok=True)
        for member in source.rglob("*"):
            if not member.is_file() or member.is_symlink():
                continue
            with member.open("rb") as stream:
                elf = stream.read(4) == b"\x7fELF"
            if elf:
                dynamic = subprocess.check_output(["readelf", "-d", str(member)], text=True)
                dependencies.extend(re.findall(r"\(NEEDED\).*?\[(.*?)\]", dynamic))
    copy_runtime(root, [Path("/")], ["bash", "Xorg", "icewm", "icewmbg", "xkbcomp", "xwininfo", "xprop", "iw",
                 "network-controller", "udevadm", "systemd/systemd-udevd", "systemd/systemd-networkd", "systemd/systemd-sysctl",
                 "libnss_files.so.2", "ld-linux-x86-64.so.2", *dependencies])
    (root / "usr/bin/Xorg").symlink_to("../lib/Xorg")
    for source, target in (("system/xorg/xorg.conf", "etc/X11/xorg.conf"),
                           ("system/xorg/xorg-tty-wrapper", "xorg-wrapper"),
                           ("packages/arch/reliefos-filesystem/89-reliefos-wireless.network",
                            "etc/systemd/network/89-reliefos-wireless.network"),
                           ("userland/apps/network-controller/reliefos-wifi-autostart.desktop",
                            "etc/xdg/autostart/reliefos-wifi.desktop")):
        shutil.copy2(ROOT / source, root / target)
    (root / "etc/systemd/network/89-reliefos-wireless.network").chmod(0o644)
    (root / "xorg-wrapper").chmod(0o755)
    shutil.copytree(ROOT / "system/xorg/icewm", root / "etc/icewm", dirs_exist_ok=True)
    shutil.copytree(ROOT / "system/xorg/icewm/themes/light", root / "usr/share/icewm/themes/light",
                    dirs_exist_ok=True)
    (root / "usr/etc").mkdir(parents=True)
    (root / "usr/etc/icewm").symlink_to("/etc/icewm")
    (root / "usr/share/reliefos").mkdir(parents=True)
    shutil.copy2(ROOT / "system/xorg/wallpaper.png", root / "usr/share/reliefos/wallpaper.png")
    (root / "etc/passwd").write_text("root:x:0:0:root:/root:/bin/sh\nsystemd-network:x:976:976:Network:/:/bin/false\n")
    (root / "etc/group").write_text("root:x:0:\nsystemd-network:x:976:\n")
    (root / "etc/nsswitch.conf").write_text("passwd: files\ngroup: files\nhosts: files\n")
    (root / "etc/machine-id").write_text(uuid.uuid4().hex + "\n")
    (root / "etc/os-release").write_text('ID=reliefos\nNAME="ReliefOS"\nPRETTY_NAME="ReliefOS WLAN QA"\n')
    if secure_ui:
        flags = shlex.split(subprocess.check_output(
            ["fltk-config", "--cxxflags", "--ldflags"], text=True))
        app = ROOT / "userland/apps/network-controller"
        run(["c++", "-std=c++17", "-Wall", "-Wextra", "-Werror", "-O2",
             f"-I{ROOT / 'include'}", f"-I{app}",
             ROOT / "tools/tests/network_controller_wifi_fixture.cpp",
             app / "wifi.cpp", app / "session.cpp", app / "model.cpp",
             *flags, "-o", root / "wifi-ui-fixture"])
        dynamic = subprocess.check_output(["readelf", "-d", root / "wifi-ui-fixture"], text=True)
        copy_runtime(root, [Path("/")], re.findall(r"\(NEEDED\).*?\[(.*?)\]", dynamic))


def image(kernel, output, container, secure_ui=False):
    """Stage a signed-package runtime and assemble a disposable Multiboot2 ISO."""
    temporary = f"/wifi-stage-{uuid.uuid4().hex}"
    root = output / "root"
    root.mkdir()
    try:
        command = ["docker", "exec", "-w", "/src", container, "python3",
                   "/src/tools/test_wlan_desktop_qemu.py", "--stage-root", temporary]
        if secure_ui:
            command.append("--secure-ui")
        run(command)
        run(["docker", "cp", f"{container}:{temporary}/.", str(root)])
    finally:
        run(["docker", "exec", "-w", "/src", container, "rm", "-rf", temporary])
    # A caller's restrictive umask must not prevent networkd's service user
    # from traversing the root of the generated initramfs.
    root.chmod(0o755)
    shutil.copy2(shutil.which("busybox"), root / "usr/bin/busybox")
    (root / "usr/bin/sh").symlink_to("bash")
    (root / "init").write_text(SECURE_INIT if secure_ui else INIT)
    (root / "init").chmod(0o755)
    run(["cc", "-std=c11", "-Wall", "-Wextra", "-Werror", "-O2", "-static", "-no-pie",
         KERNEL / "tools/tests/wlan_guest.c", "-o", root / "wlan-probe"])
    boot = output / "iso/boot"
    (boot / "grub").mkdir(parents=True)
    shutil.copy2(kernel, boot / "rntImage")
    (boot / "grub/grub.cfg").write_text(
        "set timeout=0\nset gfxmode=1280x720x32\nset gfxpayload=keep\n"
        "insmod all_video\ninsmod gfxterm\nterminal_output gfxterm\n"
        "menuentry 'ReliefOS Wi-Fi desktop QA' {\n"
        " multiboot2 /boot/rntImage root=/ rdinit=/init log=serial\n"
        " module2 /boot/root.cpio initramfs\n}\n")
    names = [".", *sorted(str(path.relative_to(root)) for path in root.rglob("*"))]
    with (boot / "root.cpio").open("wb") as archive:
        run(["cpio", "--quiet", "--null", "-o", "--format=newc", "--owner=0:0"], cwd=root,
            input=("\0".join(names) + "\0").encode(), stdout=archive)
    iso = output / "desktop.iso"
    with (output / "image.log").open("w") as log:
        run(["grub-mkrescue", "-o", iso, boot.parent], stdout=log, stderr=log)
    return iso


class Desktop:
    """Inspect real X11 geometry and drive the displayed widgets through QMP."""

    selector_width = 388

    def __init__(self, qemu, qmp, output):
        """Connect only to this test VM's private control endpoints."""
        from test_installer_window_qemu import Probe
        self.qemu, self.output = qemu, output
        self.serial = output / "serial.log"
        self.probe = Probe(qmp, output)

    def close(self):
        """Close control connections before terminating the private VM."""
        self.probe.stream.close()
        self.probe.socket.close()

    def mark(self):
        """Record the serial text position before a displayed action."""
        return len(self.serial.read_text(errors="replace"))

    def snapshot(self, after=None):
        """Require a complete observation whose start follows the requested action."""
        if after is None:
            after = self.mark()
        deadline = time.monotonic() + 10
        while time.monotonic() < deadline:
            samples = list(re.finditer(r"(?ms)^\[wlan-sample\]\r?\n(.*?)^\[wlan-sample-end\]",
                                      self.serial.read_text(errors="replace")))
            if samples and samples[-1].start() >= after:
                return samples[-1].group(1)
            if self.qemu.poll() is not None:
                break
            time.sleep(.1)
        raise AssertionError("Guest did not publish a complete X11 and network observation")

    def windows(self):
        """Read the actual X server tree, including root-relative window coordinates."""
        return self.snapshot()

    def window(self, minimum, timeout=10):
        """Locate the docked icon or selector by its real title and dimensions."""
        deadline = time.monotonic() + timeout
        while time.monotonic() < deadline:
            tree = self.windows()
            candidates = []
            for match in re.finditer(r'0x[0-9a-f]+ ("Wi-Fi [^"]+"|"No Wi-Fi adapter"|\(has no name\))[^\n]*? (\d+)x(\d+)\+-?\d+\+-?\d+ +\+(-?\d+)\+(-?\d+)', tree):
                title, *geometry = match.groups()
                width, height, x, y = map(int, geometry)
                panel = ((width, height) == (388, 398) and title == "(has no name)" or
                         width == self.selector_width == 720 and title == '"Wi-Fi networks"')
                if (minimum and panel) or (not minimum and width == height == 24
                                           and title != "(has no name)"):
                    candidates.append((x, y, width, height))
            assert len(candidates) <= 1, f"Duplicate Wi-Fi windows\n{tree}"
            if candidates:
                if minimum:
                    return candidates[0]
                icons = re.findall(r'(?ms)^\[wlan-icon .*?\]\r?\n(.*?)^\[wlan-icon-end\]', tree)
                root = re.search(r'Root window id: (0x[0-9a-f]+)', tree)
                if len(icons) == 1 and root:
                    parent = re.search(r'Parent window id: (0x[0-9a-f]+) "YXTrayEmbedder"', icons[0])
                    if (parent and parent.group(1) != root.group(1) and
                            'Map State: IsViewable' in icons[0] and
                            'Override Redirect State: yes' in icons[0]):
                        return candidates[0]
            time.sleep(.2)
        raise AssertionError(f"Wi-Fi window missing\n{tree}")

    def click(self, x, y):
        """Click a real desktop pixel and allow the event to reach the worker."""
        self.probe.click(x, y)
        time.sleep(.3)

    def select(self, row):
        """Click a real row and require a new AP request for that exact BSSID."""
        x, y, _, _ = self.window(True)
        self.click(x + 95, y + 141 + row * 27)
        ap = self.output / "ap.log"
        request_start = len(ap.read_text())
        mark = self.mark()
        self.click(x + 320, y + 367)
        request = f"connect bssid=02:51:41:00:00:{row + 1:02x} "
        deadline = time.monotonic() + 8
        while time.monotonic() < deadline:
            if request in ap.read_text()[request_start:]:
                return mark
            time.sleep(.1)
        raise AssertionError(f"Displayed Connect did not reach the AP: {request}")

    def association(self, connected, timeout=12, after=None):
        """Wait for the kernel association to match the requested displayed action."""
        deadline = time.monotonic() + timeout
        while time.monotonic() < deadline:
            result = self.snapshot(after)
            if ("Connected to 02:51:41:00:00:01" in result) == connected:
                return result
            time.sleep(.2)
        raise AssertionError(f"Unexpected association state\n{result}")

    def exercise(self):
        """Verify docking, scan rows, failures, DHCP, data, disconnect and restart."""
        time.sleep(1)
        (self.output / "desktop-tree.txt").write_text(self.windows())
        x, y, width, height = self.window(False)
        self.click(x + width // 2, y + height // 2)
        _, panel_y, _, panel_height = self.window(True)
        assert panel_y + panel_height <= y, "Menu must open next to the bottom tray"
        time.sleep(1)
        self.probe.frame("icewm-wifi-networks")
        scan = self.snapshot()
        menu = re.search(r'(?ms)^\[wlan-menu .*?\]\r?\n(.*?)^\[wlan-menu-end\]', scan)
        assert menu and "Override Redirect State: yes" in menu.group(1), scan
        assert all(name in scan for name in ("ReliefQA", "ReliefDeny", "ReliefWait")), scan
        self.select(1)
        time.sleep(1)
        self.association(False)
        self.probe.frame("icewm-wifi-rejected")
        self.select(2)
        time.sleep(6)
        self.association(False)
        self.probe.frame("icewm-wifi-timeout")
        mark = self.select(0)
        self.association(True, after=mark)
        from test_installer_window_qemu import wait_log
        wait_log(self.serial, "[wlan-desktop] TCP1 status=0", self.qemu, timeout=20)
        sample = self.snapshot()
        assert "inet 10.0.2.15/24" in sample, sample
        network = self.serial.read_text(errors="replace")
        (self.output / "network.txt").write_text(network)
        assert "DEVTYPE=wlan" in network, "Wireless interface type was not published"
        assert "wlan0: DHCPv4 address 10.0.2.15/24 acquired" in network, "networkd did not acquire the DHCP address"
        assert "wlan0: DHCPv4 address and routes set." in network, "networkd did not finish IPv4 configuration"
        time.sleep(4)
        assert re.search(r'"Wi-Fi connected \(-\d+ dBm\)".*24x24', self.snapshot()), \
            "The tray did not display the measured association RSSI"
        self.probe.frame("icewm-wifi-connected")
        x, y, _, _ = self.window(True)
        mark = self.mark()
        self.click(x + 206, y + 367)
        self.association(False, after=mark)
        time.sleep(1)
        self.probe.frame("icewm-wifi-disconnected")
        manager = re.search(r'_NET_SUPPORTING_WM_CHECK.*window id # (0x[0-9a-f]+)', self.snapshot())
        assert manager, "IceWM did not publish its manager identity"
        mark = self.select(0)
        self.association(True, after=mark)
        wait_log(self.serial, "[wlan-desktop] TCP2 status=0", self.qemu, timeout=20)
        wait_log(self.serial, "[wlan-desktop] MANAGER_STOPPED status=", self.qemu, timeout=10)
        wait_log(self.serial, "[wlan-desktop] RESTARTED", self.qemu, timeout=10)
        x, y, width, height = self.window(False)
        sample = self.snapshot()
        manager = re.search(r'_NET_SUPPORTING_WM_CHECK.*window id # (0x[0-9a-f]+)', sample)
        assert manager, "Restarted IceWM did not publish its manager identity"
        self.window(True)
        self.probe.key("esc")
        deadline = time.monotonic() + 10
        while time.monotonic() < deadline:
            if not re.search(r'\(has no name\):.*388x398', self.snapshot()):
                break
        else:
            raise AssertionError("Selector did not close")
        self.click(x + width // 2, y + height // 2)
        self.window(True)
        self.window(False)
        time.sleep(4)
        self.probe.frame("icewm-wifi-desktop")
        (self.output / "desktop-final-tree.txt").write_text(self.windows())
        logs = self.serial.read_text(errors="replace")
        (self.output / "desktop-logs.txt").write_text(logs)


class SecureDesktop(Desktop):
    """Drive production credential widgets using a deterministic UI-only worker."""

    selector_width = 720

    def snapshot(self, after=None):
        """Wait for a complete widget and fixture observation after an action."""
        if after is None:
            after = self.mark()
        deadline = time.monotonic() + 10
        while time.monotonic() < deadline:
            log = self.serial.read_text(errors="replace")
            assert "[wifi-ui-fixture] EXIT" not in log, log[-4000:]
            samples = list(re.finditer(
                r"(?ms)^\[wifi-ui-sample\]\r?\n(.*?)^\[wifi-ui-sample-end\]", log))
            if samples and samples[-1].start() >= after:
                sample = samples[-1].group(1)
                if "[wifi-ui]" in sample and "[wifi-fixture]" in sample:
                    return sample
            if self.qemu.poll() is not None:
                break
            time.sleep(.1)
        raise AssertionError("Missing secure Wi-Fi widget observation")

    def expect(self, *needles):
        """Require actual widget properties and the worker's credential-free state."""
        deadline = time.monotonic() + 10
        while time.monotonic() < deadline:
            sample = self.snapshot()
            if all(needle in sample for needle in needles):
                return sample
        raise AssertionError(f"Missing expected UI state {needles}\n{sample}")

    def prompt(self, row):
        """Select a visible secure row and open its actual modal credential dialog."""
        x, y, _, _ = self.window(True)
        self.click(x + 120, y + 139 + row * 30)
        self.click(x + 635, y + 419)
        sample = self.expect("modal=1 secret=1 length=0")
        match = re.search(
            r'"Wi-Fi password"[^\n]*? 540x236\+-?\d+\+-?\d+ +\+(-?\d+)\+(-?\d+)', sample)
        assert match, sample
        return tuple(map(int, match.groups()))

    def disconnect(self):
        """Disconnect the fixture through the real production action callback."""
        x, y, _, _ = self.window(True)
        self.click(x + 490, y + 419)
        self.expect("connected=0")

    def exercise(self):
        """Verify masking, validation, cancellation, refresh identity and RSN policies."""
        self.window(True)
        self.probe.frame("icewm-wifi-secure-networks")
        x, y, _, _ = self.window(True)
        for row in (3, 4):
            self.click(x + 120, y + 139 + row * 30)
            self.expect("connect=0", "attempts=0")
        self.prompt(0)
        self.probe.text("short")
        self.probe.key("ret")
        self.expect("modal=1 secret=1 length=5 validation=1", "attempts=0")
        self.probe.frame("icewm-wifi-password-invalid")
        self.probe.key("ctrl-a")
        self.probe.text("reject-pass")
        self.expect("secret=1 length=11")
        self.probe.frame("icewm-wifi-password-masked")
        self.probe.key("ret")
        self.expect("modal=0", "rejected=1", "attempts=1", "connected=0")
        self.probe.frame("icewm-wifi-secure-rejected")
        px, py = self.prompt(0)
        self.probe.text("cancel-pass")
        self.click(px + 320, py + 205)
        self.expect("modal=0", "attempts=1")
        self.prompt(0)
        self.probe.text("accept-pass")
        self.expect("secret=1 length=11")
        time.sleep(3.5)
        self.expect("modal=1 secret=1", "reordered=1")
        self.probe.key("ret")
        self.expect("modal=0", "attempts=2", "connected=1 security=1")
        self.probe.frame("icewm-wifi-wpa2-fixture-connected")
        self.disconnect()
        self.prompt(0)
        self.probe.key("ret")
        self.expect("modal=1 secret=1 length=0 validation=1", "attempts=2")
        self.probe.text("x")
        self.probe.key("ret")
        self.expect("modal=0", "attempts=3", "connected=2 security=2")
        self.probe.frame("icewm-wifi-wpa3-fixture-connected")
        self.disconnect()
        self.prompt(2)
        self.probe.text("x")
        self.probe.key("ret")
        self.expect("modal=0", "attempts=4", "connected=3 security=2")
        self.probe.frame("icewm-wifi-transition-fixture-connected")
        log = self.serial.read_text(errors="replace")
        assert all(value not in log for value in ("reject-pass", "cancel-pass", "accept-pass"))
        (self.output / "results.json").write_text(json.dumps({
            "scope": "production FLTK widgets and Session with a UI-only worker fixture",
            "masked_input": True, "wpa2_validation": True, "wpa3_validation": True,
            "cancel_no_request": True, "rejection_feedback": True,
            "bssid_identity_across_modal_refresh": True, "transition_uses_sae": True,
            "credentials_absent_from_serial": True,
        }, indent=2) + "\n")


def exercise_secure(iso, output, accel):
    """Boot an isolated graphical guest for credential UI verification."""
    from qemu_control import qmp_quit
    from test_installer_window_qemu import wait_log
    qmp = ROOT.parent / f".reliefos-qmp-wifi-ui-{uuid.uuid4().hex[:10]}.sock"
    command = ["qemu-system-x86_64", "-machine", f"pc,accel={accel}",
               "-cpu", "host" if accel == "kvm" else "max", "-m", "1024", "-smp", "2",
               "-display", "none", "-monitor", "none", "-nic", "none", "-no-reboot",
               "-vga", "none", "-device", "VGA,xres=1280,yres=720", "-device", "qemu-xhci",
               "-device", "usb-tablet", "-serial", f"file:{output / 'serial.log'}",
               "-qmp", f"unix:{qmp},server=on,wait=off", "-cdrom", iso, "-boot", "d"]
    with (output / "qemu.log").open("w") as log:
        with subprocess.Popen(command, cwd=ROOT, stdout=log, stderr=log) as qemu:
            desktop = None
            try:
                wait_log(output / "serial.log", "[wifi-ui-fixture] READY", qemu, timeout=90)
                desktop = SecureDesktop(qemu, qmp, output)
                desktop.exercise()
            except Exception:
                if desktop:
                    desktop.probe.frame("failure")
                raise
            finally:
                if qemu.poll() is None:
                    qmp_quit(qmp, qemu)
                if desktop:
                    desktop.close()
                qmp.unlink(missing_ok=True)


def exercise(iso, output, accel):
    """Run an isolated AP, Slirp Ethernet peer and the real graphical guest."""
    from arch_guest_network import echo_peers
    from qemu_control import qmp_quit
    from test_installer_window_qemu import wait_log
    backend = output / "wlan-ap"
    run(["cc", "-std=c11", "-Wall", "-Wextra", "-Werror", "-O2", f"-I{KERNEL / 'include'}",
         KERNEL / "tools/tests/qemu_wlan_ap.c", "-o", backend])
    identifier = uuid.uuid4().hex[:10]
    qmp = ROOT.parent / f".reliefos-qmp-wifi-{identifier}.sock"
    memory = output / "wlan.bar"
    host, guest = socket.socketpair(socket.AF_UNIX, socket.SOCK_DGRAM)
    with echo_peers() as (port, counts), host, guest, (output / "ap.log").open("w") as ap_log:
        with subprocess.Popen([backend, memory, str(host.fileno())], cwd=ROOT,
                              stdin=subprocess.PIPE, stdout=ap_log, stderr=ap_log,
                              pass_fds=(host.fileno(),)) as ap:
            try:
                wait_log(output / "ap.log", "[wlan-ap] ready", ap, timeout=10)
                command = ["qemu-system-x86_64", "-machine", f"pc,accel={accel}",
                    "-cpu", "host" if accel == "kvm" else "max", "-m", "1024", "-smp", "2",
                    "-display", "none", "-monitor", "none", "-nic", "none", "-no-reboot",
                    "-vga", "none", "-device", "VGA,xres=1280,yres=720", "-device", "qemu-xhci", "-device", "usb-tablet",
                    "-serial", f"file:{output / 'serial.log'}", "-qmp", f"unix:{qmp},server=on,wait=off",
                    "-object", f"memory-backend-file,id=radio,size=64K,share=on,mem-path={memory}",
                    "-device", "ivshmem-plain,memdev=radio", "-cdrom", iso, "-boot", "d",
                    "-netdev", f"dgram,id=air,local.type=fd,local.str={guest.fileno()}",
                    "-netdev", f"user,id=lan,restrict=on,ipv6=off,guestfwd=tcp:10.0.2.100:44100-tcp:127.0.0.1:{port}",
                    "-netdev", "hubport,id=ap,hubid=0,netdev=air",
                    "-netdev", "hubport,id=uplink,hubid=0,netdev=lan"]
                with (output / "qemu.log").open("w") as log:
                    with subprocess.Popen(command, cwd=ROOT, stdout=log, stderr=log,
                                          pass_fds=(guest.fileno(),)) as qemu:
                        desktop = None
                        try:
                            wait_log(output / "serial.log", "[wlan-desktop] READY", qemu, timeout=90)
                            desktop = Desktop(qemu, qmp, output)
                            desktop.exercise()
                        except Exception:
                            if desktop:
                                try:
                                    logs = (output / "serial.log").read_text(errors="replace")
                                    (output / "failure-logs.txt").write_text(logs)
                                    desktop.probe.frame("failure")
                                except Exception as diagnostic:
                                    print(f"Could not collect guest diagnostics: {diagnostic}", file=sys.stderr)
                            raise
                        finally:
                            if qemu.poll() is None:
                                qmp_quit(qmp, qemu)
                            if desktop:
                                desktop.close()
            finally:
                ap.stdin.close()
                try:
                    ap.wait(timeout=5)
                except subprocess.TimeoutExpired:
                    ap.terminate()
                    ap.wait(timeout=5)
                qmp.unlink(missing_ok=True)
        (output / "echo.json").write_text(json.dumps(counts.copy(), indent=2) + "\n")
        assert counts.get("tcp4", 0) >= 70 and not any(key.endswith("_errors") for key in counts), counts


def main():
    """Prepare the dedicated runtime and retain test evidence and screenshots."""
    parser = argparse.ArgumentParser(description=__doc__)
    parser.add_argument("--stage-root", type=Path, help=argparse.SUPPRESS)
    parser.add_argument("--kernel", type=Path)
    parser.add_argument("--output", type=Path)
    parser.add_argument("--container", default="reliefos-wlan-desktop-qa")
    parser.add_argument("--secure-ui", action="store_true",
                        help="verify production credential widgets with a UI-only worker fixture")
    parser.add_argument("--accel", choices=("kvm", "tcg"),
                        default="kvm" if os.access("/dev/kvm", os.R_OK | os.W_OK) else "tcg")
    args = parser.parse_args()
    if args.stage_root:
        stage(args.stage_root, args.secure_ui)
        return
    if not args.kernel or not args.output:
        parser.error("--kernel and --output are required")
    output = args.output.resolve()
    if not output.is_relative_to(ROOT / "out"):
        parser.error("output must be a new directory inside out")
    output.mkdir(parents=True, exist_ok=False)
    iso = image(args.kernel.resolve(), output, args.container, args.secure_ui)
    if args.secure_ui:
        exercise_secure(iso, output, args.accel)
        print(f"PASS production Wi-Fi credential UI fixture, screenshots in {output}")
    else:
        exercise(iso, output, args.accel)
        print(f"PASS IceWM Wi-Fi tray and FLTK selector, screenshots in {output}")


if __name__ == "__main__":
    main()

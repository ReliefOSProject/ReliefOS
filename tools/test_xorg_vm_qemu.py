#!/usr/bin/env python3
"""Boot the Xorg image on QEMU standard VGA and verify the tty1 session.

The scenario is the acceptance walk-through from the desktop task: tty1 runs the
Ly login and Xorg/IceWM session, tty2-tty6 stay text logins that accept typed
input, Ctrl+Alt+Fn switches the display both ways, and the guest's login lifecycle
record is captured as the evidence log that tools/test_xorg_qemu.py validates.
"""
from pathlib import Path
import os
import re
import shutil
import subprocess
import time

from PIL import Image, ImageChops, ImageDraw, ImageOps

from kernel_log import component
from test_installer_accounts_qemu import Probe
from test_vt_qemu import ocr, wait_text
from qemu_control import qmp_quit

ROOT = Path(__file__).resolve().parents[1]
IMAGE = Path(os.environ.get("XORG_IMAGE",
                            ROOT / "out/xorg-debug/images/reliefos.raw"))
OUTPUT = Path(os.environ.get("XORG_OUTPUT", ROOT / "build/xorg-vm"))


def boot(process_args, disk, output):
    """Like test_installer_accounts_qemu.boot, but on QEMU standard VGA."""
    output.mkdir(parents=True, exist_ok=True)
    serial, qmp = output / "serial.log", output / "qmp.sock"
    command = ["qemu-system-x86_64", "-enable-kvm", "-cpu", "host", "-machine", "q35",
               "-m", "4096", "-smp", "2", "-bios", "/usr/share/edk2/x64/OVMF.4m.fd",
               "-display", "none", "-serial", f"file:{serial}",
               "-vga", "std",
               "-device", "qemu-xhci", "-device", "usb-tablet",
               "-netdev", "user,id=net0", "-device", "e1000,netdev=net0",
               "-drive", f"file={disk},format=raw,if=ide,snapshot=on",
               "-qmp", f"unix:{qmp},server=on,wait=off", "-no-reboot", "-no-shutdown",
               *process_args]
    (output / "qemu.log").write_text("")
    return subprocess.Popen(command, stdout=(output / "qemu.log").open("w"),
                            stderr=subprocess.STDOUT, cwd=ROOT), serial, qmp


def serial_run(probe, serial, process, command, needle, timeout=30):
    """Type a command on tty2's shell and wait for its serial marker."""
    offset = len(serial.read_text(errors="replace")) if serial.exists() else 0
    probe.text(command)
    probe.key("ret")
    wait_serial_after(serial, needle, process, offset, timeout=timeout)


def login(probe, process, name, user, password, prompt_needle):
    wait_text(probe, process, f"{name}-prompt", prompt_needle)
    probe.text(user)
    probe.key("ret")
    wait_text(probe, process, f"{name}-password", "Password:")
    probe.text(password)
    probe.key("ret")
    # Login now selects Bash where available. Check the account prompt and
    # execute a fresh command rather than require a specific shell startup banner.
    wait_text(probe, process, f"{name}-shell", f"{user}@")
    marker = f"XORG-LOGIN-{time.monotonic_ns():x}"
    serial_run(probe, probe.output / "serial.log", process,
               f"echo {marker} >/dev/ttyS0", marker)


def greeter_username(text):
    """Match the user selector on Ly's X11 login panel, never a getty prompt."""
    if not re.search(r"(?im)^\s*x11\s+<\s*ReliefOS\b", text):
        return None
    if not re.search(r"(?im)^\s*password\b", text):
        return None
    user = re.search(r"(?im)^\s*login\s+<\s*([a-z0-9._-]+?)_?\s*>", text)
    return user.group(1) if user else None


def greeter_ocr(frame):
    """Locate the text box at native resolution, excluding the border and title."""
    x, y = frame.width // 2, frame.height // 2
    center = frame.convert("L").crop((x - 300, y - 150, x + 300, y + 150))
    bounds = center.getbbox()
    if not bounds:
        return ""
    left, top, right, bottom = bounds
    if not (300 <= right - left <= 550 and 120 <= bottom - top <= 220):
        return ""
    panel = center.crop((left + 4, top + 17, right - 4, bottom - 6))
    return ocr(ImageOps.invert(panel), psm=6)


def wait_ly(probe, process, name, timeout=45):
    """Require the same selected account on two consecutive frames."""
    deadline = time.monotonic() + timeout
    previous = None
    while time.monotonic() < deadline:
        assert process.poll() is None, "QEMU exited during login"
        current = greeter_username(greeter_ocr(probe.frame(name)))
        if current and current == previous:
            return current
        previous = current
        time.sleep(.5)
    raise AssertionError(f"Ly login panel did not become ready on {name}")


def greeter_login(probe, process, *, username="test", password="test", timeout=45):
    """Select a fixture account with Ly's arrow keys before typing its password."""
    selected = wait_ly(probe, process, "tty1-greeter", timeout)
    if selected != username:
        probe.key("up")
        seen = set()
        while selected != username:
            if selected in seen:
                raise AssertionError(f"Ly did not offer the test account {username}")
            seen.add(selected)
            probe.key("right")
            selected = wait_ly(probe, process, "tty1-user", timeout)
        probe.key("down")
    probe.text(password)
    probe.key("ret")


# Ly records the Xauthority command in its private log. Only these literal
# events may cross the guest boundary, including on the failure path.
LY_EVENTS = ("grep -oF -e 'validating account' -e 'setting vt to vt1' "
             "-e 'logged out' /var/log/reliefos-ly/ly.log")
XORG_LOG = "cat /var/log/Xorg.0.log /home/test/.local/state/xorg/Xorg.0.log"


def session_uid(processes):
    """Verify IceWM and st run under the same ordinary user."""
    def find(name):
        match = re.search(rf"(?m)^\s*(\d+)\s+(\d+)\s+\S+\s+{name}\s*$", processes)
        if not match or match[1] == "0":
            raise AssertionError(f"no ordinary user running {name}")
        return match[1]

    uid = find("icewm")
    if find("st") != uid:
        raise AssertionError("IceWM and st belong to different users")
    return uid


def require_vt_handshake(serial_text):
    """Require the kernel VT_PROCESS release/acquire trace for a real switch."""
    required = (
        "VT mode vt=1 mode=1",
        "VT graphics vt=1 enabled=1",
        "VT switch request 1 -> 2",
        "VT release signal sent for vt=1",
        "VT active 2 graphics=0",
        "VT switch request 2 -> 1",
        "VT active 1 graphics=1",
        "VT acquire signal sent for vt=1",
    )
    cursor = 0
    for needle in required:
        position = serial_text.find(needle, cursor)
        if position < 0:
            raise AssertionError(f"missing or out-of-order VT trace: {needle}")
        cursor = position + len(needle)


def wait_serial_after(serial, needle, process, offset, timeout=30):
    """Wait for a marker emitted after ``offset``; stale logs cannot satisfy it."""
    deadline = time.monotonic() + timeout
    while time.monotonic() < deadline:
        text = serial.read_text(errors="replace") if serial.exists() else ""
        if needle in text[offset:]:
            return
        if process.poll() is not None:
            raise RuntimeError("QEMU exited unexpectedly")
        time.sleep(.2)
    raise AssertionError(f"Missing serial output after current action: {needle}")


def session_st_bounds(frame):
    """Find st's default black client surface enclosed by the WM frame.

    Ignore the edge-connected desktop/console background and small glyphs,
    icons or shadows. This also finds a moved, resized or maximized terminal
    without counting the black root window when st is minimized.
    """
    channels = [channel.point(lambda value: 255 if value == 0 else 0)
                for channel in frame.convert("RGB").split()]
    mask = ImageChops.multiply(ImageChops.multiply(*channels[:2]), channels[2])
    width, height = frame.size
    for y in range(16, height, 32):
        for x in range(16, width, 32):
            if not mask.getpixel((x, y)):
                continue
            before = mask.copy()
            ImageDraw.floodfill(mask, (x, y), 0)
            component = ImageChops.subtract(before, mask)
            bounds = component.getbbox()
            if (bounds and 0 < bounds[1] < bounds[3] < height and
                    bounds[2] - bounds[0] >= 200 and
                    bounds[3] - bounds[1] >= 100 and
                    component.histogram()[255] >= 20000):
                # A thin black frame edge can join the surface beside the
                # title. Keep rows/columns dominated by the client itself.
                surface = component.crop(bounds)
                box = getattr(Image, "Resampling", Image).BOX
                columns = surface.resize((surface.width, 1), box)
                rows = surface.resize((1, surface.height), box)
                xs = columns.point(lambda value: 255 if value >= 128 else 0).getbbox()
                ys = rows.point(lambda value: 255 if value >= 128 else 0).getbbox()
                if xs and ys:
                    return (bounds[0] + xs[0], bounds[1] + ys[1],
                            bounds[0] + xs[2], bounds[1] + ys[3])
    return None


def _session_st_visible(frame):
    """Require a bounded terminal surface rather than a bare black desktop."""
    return session_st_bounds(frame) is not None


def wait_session(probe, process, name, timeout=45):
    """Require a mapped session window before sending an st probe."""
    deadline = time.monotonic() + timeout
    while time.monotonic() < deadline:
        assert process.poll() is None, "QEMU exited while waiting for the session"
        frame = probe.frame(name)
        # A centered light panel can be Fileman's list. The bounded black st
        # client is the session evidence; a greeter/logo alone cannot supply it.
        if _session_st_visible(frame):
            return
        time.sleep(.5)
    raise AssertionError(f"IceWM/st session never became visible on {name}")


def graphical_marker_visible(text, marker):
    """Accept a fresh shell output line, never the command echo containing it."""
    return any(line.strip() == marker for line in text.splitlines())


def graphical_terminal_text(frame):
    """Read the terminal client alone so adjacent windows cannot merge lines."""
    bounds = session_st_bounds(frame)
    return ocr(frame.crop(bounds)) if bounds else ""


def wait_graphical_marker(probe, process, marker, timeout=30):
    """Wait for actual terminal output after typing in the restored X session."""
    deadline = time.monotonic() + timeout
    last = ""
    while time.monotonic() < deadline:
        if process.poll() is not None:
            raise RuntimeError("QEMU exited during graphical input confirmation")
        last = graphical_terminal_text(probe.frame("graphical-command-output"))
        if graphical_marker_visible(last, marker):
            return
        time.sleep(.5)
    raise AssertionError("no fresh graphical shell output: " + repr(last))


def st_marker(probe, serial, process, marker, command=None):
    """Check ordinary shell output on-screen and explicit QA helpers over serial."""
    probe.click(300, 200)
    if command is None:
        probe.text(f"echo {marker}")
        probe.key("ret")
        wait_graphical_marker(probe, process, marker)
        return
    serial_run(probe, serial, process, command, marker, timeout=20)


def switch_vt(probe, serial, process, number, *, graphical=True):
    """Switch and wait for the kernel's active-VT trace, not a fixed sleep."""
    offset = len(serial.read_text(errors="replace")) if serial.exists() else 0
    probe.key(f"ctrl-alt-f{number}")
    acquire = number == 1 and graphical
    wait_serial_after(serial, f"VT active {number} graphics={int(acquire)}",
                      process, offset, timeout=20)
    if acquire:
        # The active trace precedes the VT_PROCESS acquire signal.  Xorg can
        # redraw the saved framebuffer before its input fds are resumed, so
        # wait for that handoff and let the signal handler settle before typing.
        wait_serial_after(serial, "VT acquire signal sent for vt=1",
                          process, offset, timeout=20)
    # Let the console's input path settle on every switch: typing straight
    # after the active trace can drop individual keys.
    time.sleep(1.0)


def frame_distance(first, second):
    """Return normalized grayscale distance for repaint/input-isolation evidence."""
    a = first.convert("L").resize((160, 90))
    b = second.convert("L").resize((160, 90))
    return sum(abs(a.getpixel((x, y)) - b.getpixel((x, y)))
               for y in range(90) for x in range(160)) / (160 * 90 * 255)


def collect(probe, serial, process, tag, path=None, command=None, timeout=20):
    """Run a guest command and read its output between serial markers."""
    if (path is None) == (command is None):
        raise ValueError("exactly one of path or command is required")
    # QEMU's serial file is buffered independently of the QMP command.  A
    # length snapshot can advance past a marker that was already emitted but
    # not flushed, making a valid response look stale.  A unique marker lets
    # us search the full stream and remains unambiguous when the host flushes
    # serial output out of order.
    nonce = f"{time.monotonic_ns():x}"
    begin, end = f"=== {tag}-{nonce} BEGIN ===", f"=== {tag}-{nonce} END ==="
    body = command or f"cat {path}"
    # Keep the injected shell syntax within the Probe key map: braces and
    # printf's percent sign are layout-sensitive, while echo and semicolons
    # are stable on the guest's shell.
    probe.text(f"echo '{begin}' >/dev/ttyS0; {body} >/dev/ttyS0; echo '{end}' >/dev/ttyS0")
    probe.key("ret")
    wait_serial_after(serial, end, process, 0, timeout=timeout)
    text = serial.read_text(errors="replace")
    start = text.rfind(begin)
    finish = text.find(end, start + len(begin))
    if start < 0 or finish < 0:
        raise AssertionError(f"serial markers incomplete for {tag}")
    return text[start + len(begin):finish].strip("\r\n")


def fresh_log_suffix(before, after, label):
    """Ensure the final root log extends the pre-session snapshot."""
    if not after.startswith(before):
        raise AssertionError(f"{label} changed prefix during the run")
    return after[len(before):]


def main() -> int:
    if not IMAGE.is_file():
        print(f"xorg-vm: image not built: {IMAGE}")
        return 1
    shutil.rmtree(OUTPUT, ignore_errors=True)
    OUTPUT.mkdir(parents=True)
    failures = []

    def fail(message):
        print(f"xorg-vm: FAIL {message}", flush=True)
        failures.append(message)

    process, serial, qmp = boot([], IMAGE, OUTPUT)
    probe = None
    session_ready = False
    evidence = OUTPUT / "ly-evidence.log"
    try:
        deadline = time.monotonic() + 15
        while not qmp.exists() and time.monotonic() < deadline:
            if process.poll() is not None:
                raise RuntimeError("QEMU exited before QMP became ready")
            time.sleep(.1)
        probe = Probe(qmp, OUTPUT)
        wait_ly(probe, process, "tty1-login", timeout=120)
        switch_vt(probe, serial, process, 2)
        login(probe, process, "tty2-baseline", "root", "root", "login:")
        before = collect(probe, serial, process, "LY-BASELINE", command=LY_EVENTS)
        switch_vt(probe, serial, process, 1, graphical=False)
        try:
            greeter_login(probe, process)
            wait_session(probe, process, "tty1-session-live")
            st_marker(probe, serial, process, "XORG-ST-READY")
            session_ready = True
        except AssertionError as error:
            fail(f"tty1 session did not replace the greeter: {error}")
            try:
                switch_vt(probe, serial, process, 2)
                for tag, command in (("PROCS", "ps -eo uid,pid,tty,comm"),
                                     ("XORG", XORG_LOG), ("LY", LY_EVENTS)):
                    result = collect(probe, serial, process, tag, command=command)
                    (OUTPUT / f"greeter-failure-{tag}.log").write_text(result + "\n")
            except (AssertionError, RuntimeError) as diagnostic_error:
                fail(f"greeter failure diagnostics unavailable: {diagnostic_error}")

        if session_ready:
            # tty3-tty6 remain independent text terminals.  tty2 was already
            # authenticated above and its shell must survive every switch.
            for number in range(3, 7):
                switch_vt(probe, serial, process, number)
                try:
                    wait_text(probe, process, f"tty{number}-prompt", "login:", timeout=25)
                except AssertionError as error:
                    fail(f"tty{number} lost its login prompt: {error}")
            switch_vt(probe, serial, process, 2)
            serial_run(probe, serial, process,
                       "echo TTY2-INPUT-OK >/dev/ttyS0", "TTY2-INPUT-OK")
            serial_run(probe, serial, process,
                       "echo TTY2-TTY=$(tty) >/dev/ttyS0", "TTY2-TTY=/dev/tty2")

            # Type a sentinel on the active text VT without submitting it.
            # After the return, neither OCR nor the measurable framebuffer
            # distance may show that text in the st surface.
            switch_vt(probe, serial, process, 1)
            wait_session(probe, process, "tty1-before-isolation")
            st_marker(probe, serial, process, "XORG-RESTORED")
            baseline = probe.frame("tty1-isolation-baseline")
            switch_vt(probe, serial, process, 2)
            sentinel = "TTY2-ONLY-INPUT-9F3A"
            probe.text(sentinel)
            probe.frame("tty2-unsubmitted-sentinel")
            switch_vt(probe, serial, process, 1)
            restored = probe.frame("tty1-after-isolation")
            visible = (ocr(restored, psm=6) + "\n" + ocr(restored, psm=11)).lower()
            distance = frame_distance(baseline, restored)
            (OUTPUT / "input-isolation.txt").write_text(
                f"sentinel={sentinel}\nocr_contains={sentinel.lower() in visible}\n"
                f"frame_distance={distance:.6f}\n")
            if sentinel.lower() in visible:
                fail("tty2 sentinel leaked into the graphical session")
            switch_vt(probe, serial, process, 2)
            probe.key("ctrl-c")
            serial_run(probe, serial, process,
                       "echo TTY2-AFTER-ISOLATION >/dev/ttyS0", "TTY2-AFTER-ISOLATION")

            processes = collect(probe, serial, process, "SESSION-PROCS",
                                command="ps -eo uid=,pid=,tty=,comm=")
            if re.search(r"(?m)\btty1\s+(?:agetty|login)\s*$", processes):
                fail("text getty/login still owns tty1 during the graphical session")
            uid = session_uid(processes)
            live = collect(probe, serial, process, "LY-AUTH", command=LY_EVENTS)
            auth = fresh_log_suffix(before, live, "Ly authentication")
            switch_vt(probe, serial, process, 1)
            wait_session(probe, process, "tty1-before-exit")
            probe.click(300, 200)
            probe.text("icesh logout")
            probe.key("ret")
            wait_text(probe, process, "logout-confirmation", "Confirm Logout", psm=11)
            # IceWM initially focuses Cancel. Tab selects OK.
            probe.key("tab")
            probe.key("ret")
            wait_ly(probe, process, "tty1-after-logout", timeout=60)
            switch_vt(probe, serial, process, 2)
            after = collect(probe, serial, process, "LY-LOGOUT", command=LY_EVENTS)
            logout = fresh_log_suffix(live, after, "Ly logout")
            evidence.write_text(f"{auth}\nicewm and st uid={uid}\n{logout}\n")
            xorg_log = collect(probe, serial, process, "XORG-LOG", command=XORG_LOG)
            (OUTPUT / "Xorg.0.log").write_text(xorg_log + "\n")
    finally:
        if probe is not None:
            try:
                probe.frame("last-frame")
            finally:
                probe.close()
        if process.poll() is None:
            qmp_quit(qmp, process)
        qmp.unlink(missing_ok=True)

    serial_text = serial.read_text(errors="replace") if serial.exists() else ""
    vt = re.compile(component("reliefnt") + "VT ")
    handoff = [line for line in serial_text.splitlines() if vt.search(line)]
    (OUTPUT / "vt-handoff.log").write_text("\n".join(handoff) + "\n")
    try:
        require_vt_handshake(serial_text)
    except AssertionError as error:
        fail(f"kernel VT_PROCESS handshake evidence incomplete: {error}")
    if session_ready:
        from test_xorg_qemu import log_check
        for error in log_check(evidence):
            fail(error)

    if failures:
        print(f"xorg-vm: FAIL ({len(failures)} problems)")
        return 1
    print("xorg-vm: PASS")
    return 0


if __name__ == "__main__":
    raise SystemExit(main())

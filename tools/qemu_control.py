"""Common QEMU process control for owned test guests."""

import socket
import subprocess
from pathlib import Path


def qmp_quit(sock_path: Path, process: subprocess.Popen) -> None:
    try:
        with socket.socket(socket.AF_UNIX) as connection:
            connection.settimeout(2)
            connection.connect(str(sock_path))
            connection.recv(65536)
            connection.sendall(b'{"execute":"qmp_capabilities"}\n')
            connection.recv(65536)
            connection.sendall(b'{"execute":"quit"}\n')
        process.wait(timeout=5)
    except (OSError, subprocess.TimeoutExpired):
        process.terminate()
        try:
            process.wait(timeout=5)
        except subprocess.TimeoutExpired:
            process.kill()
            process.wait(timeout=5)

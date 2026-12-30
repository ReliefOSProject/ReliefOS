# SPDX-License-Identifier: Apache-2.0
"""A short-lived HTTPS gateway to the current X11 session."""
import base64
import hashlib
import hmac
import json
import secrets
import socket
import ssl
import subprocess
import tempfile
import threading
import time
from pathlib import Path
from urllib.parse import urlsplit

from websockify.websocketproxy import LibProxyServer, ProxyRequestHandler


def interfaces():
    output = subprocess.check_output(
        ["/usr/bin/ip", "-j", "-4", "address", "show", "up", "scope", "global"],
        timeout=2,
    )
    return sorted({
        (entry["ifname"], address["local"])
        for entry in json.loads(output) for address in entry.get("addr_info", ())
    })


class Request(ProxyRequestHandler):
    def parse_request(self):
        if not super().parse_request():
            return False
        self.close_connection = True
        if self.headers.get_all("Host") != [self.server.authority]:
            self.send_error(400, "Unexpected host")
            return False
        origins = self.headers.get_all("Origin")
        path = urlsplit(self.path).path
        upgrading = bool(self.headers.get("Upgrade"))
        if ((upgrading and (path != "/websockify" or origins != [self.server.origin]))
                or (origins is not None and origins != [self.server.origin])):
            self.send_error(403, "Unexpected origin or path")
            return False
        supplied = self.headers.get("Authorization", "").encode("latin1")
        if not hmac.compare_digest(supplied, self.server.authorization):
            self.send_response(401)
            self.send_header("WWW-Authenticate", 'Basic realm="ReliefRemote"')
            self.send_header("Content-Length", "0")
            self.end_headers()
            return False
        return True

    def send_head(self):
        if self.path == "/":
            self.send_response(302)
            self.send_header("Location", "/vnc.html?autoconnect=true&resize=scale&path=websockify")
            self.send_header("Content-Length", "0")
            self.end_headers()
            return None
        return super().send_head()

    def translate_path(self, path):
        # SimpleHTTPRequestHandler normally uses the process working directory.
        self.directory = self.server.web_root
        return super().translate_path(path)

    def end_headers(self):
        self.send_header("Cache-Control", "no-store")
        self.send_header("Referrer-Policy", "no-referrer")
        self.send_header("X-Frame-Options", "DENY")
        self.send_header("X-Content-Type-Options", "nosniff")
        super().end_headers()

    def log_request(self, code="-", size="-"):
        pass

    def log_error(self, format, *args):
        # HTTP errors can carry client-controlled request text.
        pass


class Gateway(LibProxyServer):
    daemon_threads = True
    request_queue_size = 24
    file_only = True
    unix_listen = None

    def __init__(self, address, unix_target, web_root, password, context):
        self.context = context
        self.web_root = str(web_root)
        self.authorization = b"Basic " + base64.b64encode(("relief:" + password).encode("ascii"))
        self.clients = set()
        self.client_lock = threading.Lock()
        self.closing = False
        super().__init__(RequestHandlerClass=Request, listen_host=address, listen_port=0,
                         unix_target=str(unix_target))
        self.only_upgrade = False
        self.authority = f"{address}:{self.server_port}"
        self.origin = f"https://{self.authority}"

    def process_request(self, request, client_address):
        with self.client_lock:
            if self.closing or len(self.clients) >= self.request_queue_size:
                self.shutdown_request(request)
                return
            request.settimeout(10)
            # TLS negotiation runs in the worker so idle peers cannot block accept.
            client = self.context.wrap_socket(request, server_side=True,
                                              do_handshake_on_connect=False)
            self.clients.add(client)
            try:
                super().process_request(client, client_address)
            except Exception:
                self.clients.discard(client)
                self.shutdown_request(client)
                raise

    def process_request_thread(self, request, client_address):
        try:
            request.do_handshake()
            self.finish_request(request, client_address)
        except (OSError, ValueError):
            pass
        finally:
            self.shutdown_request(request)
            with self.client_lock:
                self.clients.discard(request)

    def disconnect(self):
        with self.client_lock:
            self.closing = True
            for client in self.clients:
                try:
                    client.shutdown(socket.SHUT_RDWR)
                except OSError:
                    pass


class Session:
    def __init__(self, address, web_root, x0vncserver="/usr/bin/x0vncserver"):
        self.password = secrets.token_urlsafe(18)
        self.directory = tempfile.TemporaryDirectory(prefix="reliefremote-", dir="/tmp")
        self.vnc = None
        self.gateway = None
        self.thread = None
        try:
            path = Path(self.directory.name)
            cert, key, unix_target = path / "cert.pem", path / "key.pem", path / "desktop.sock"
            subprocess.run(
                ["/usr/bin/openssl", "req", "-x509", "-newkey", "ec", "-pkeyopt",
                 "ec_paramgen_curve:prime256v1", "-noenc", "-days", "1",
                 "-subj", "/CN=ReliefRemote", "-addext", f"subjectAltName=IP:{address}",
                 "-addext", "basicConstraints=critical,CA:FALSE", "-keyout", str(key),
                 "-out", str(cert)],
                check=True, stdout=subprocess.DEVNULL, stderr=subprocess.DEVNULL, timeout=5,
            )
            context = ssl.SSLContext(ssl.PROTOCOL_TLS_SERVER)
            context.minimum_version = ssl.TLSVersion.TLSv1_2
            context.load_cert_chain(cert, key)
            self.fingerprint = hashlib.sha256(
                ssl.PEM_cert_to_DER_cert(cert.read_text(encoding="ascii"))
            ).digest().hex(":").upper()
            key.unlink()

            self.vnc = subprocess.Popen(
                [x0vncserver, "-rfbport", "-1", "-rfbunixpath", str(unix_target),
                 "-rfbunixmode", "0600", "-SecurityTypes", "None",
                 "-AcceptCutText=0", "-SendCutText=0", "-AcceptSetDesktopSize=0"],
                stdin=subprocess.DEVNULL,
            )
            deadline = time.monotonic() + 3
            while not unix_target.is_socket():
                if self.vnc.poll() is not None or time.monotonic() >= deadline:
                    raise RuntimeError("X11 server did not start")
                time.sleep(.05)

            self.gateway = Gateway(address, unix_target, web_root, self.password, context)
            self.url = self.gateway.origin + "/"
            self.thread = threading.Thread(target=self.gateway.serve_forever,
                                           kwargs={"poll_interval": .1}, daemon=True)
            self.thread.start()
        except BaseException:
            self.close()
            raise

    def active(self):
        return self.vnc.poll() is None and self.thread.is_alive()

    def close(self):
        if self.gateway is not None:
            self.gateway.disconnect()
            if self.thread and self.thread.is_alive():
                self.gateway.shutdown()
                self.thread.join()
            self.gateway.server_close()
            self.gateway = None
        if self.vnc is not None and self.vnc.poll() is None:
            self.vnc.terminate()
            try:
                self.vnc.wait(timeout=1)
            except subprocess.TimeoutExpired:
                self.vnc.kill()
                self.vnc.wait()
        self.directory.cleanup()

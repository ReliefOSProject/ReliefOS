#!/usr/bin/env python3
"""Exercise the real HTTP server and file operations, including interrupted I/O."""
import concurrent.futures
import hashlib
import http.client
import json
import os
from pathlib import Path
import secrets
import subprocess
import sys
import tempfile
import time
import unittest
from urllib.parse import urlencode, urlsplit

BINARY = Path(sys.argv.pop(1)).resolve()
WORK = Path(sys.argv.pop(1)).resolve()


class ShareTest(unittest.TestCase):
    def setUp(self):
        self.temporary = tempfile.TemporaryDirectory(prefix="http-", dir=WORK)
        self.root = Path(self.temporary.name)
        self.shared = self.root / "shared"
        self.credentials = self.root / "connection.json"
        self.server = subprocess.Popen(
            [str(BINARY), str(self.shared), str(self.credentials)],
            stdin=subprocess.PIPE, stdout=subprocess.PIPE, stderr=subprocess.PIPE, text=True,
        )
        self.wait(lambda: self.credentials.exists(), "server connection file")
        connection = json.loads(self.credentials.read_text())
        self.url = urlsplit(connection["url"])
        self.key = urlsplit(connection["link"]).fragment
        self.assertEqual(self.credentials.stat().st_mode & 0o777, 0o600)
        self.assertEqual(len(self.key), 64)

    def tearDown(self):
        if self.server.poll() is None:
            self.server.stdin.write("stop\n")
            self.server.stdin.flush()
        try:
            stdout, stderr = self.server.communicate(timeout=10)
        except subprocess.TimeoutExpired:
            self.server.kill()
            stdout, stderr = self.server.communicate()
            self.fail("HTTP server shutdown timed out")
        self.assertEqual(self.server.returncode, 0, stdout + stderr)
        self.assertNotIn(self.key, stdout + stderr)
        self.temporary.cleanup()

    def wait(self, predicate, description):
        deadline = time.monotonic() + 10
        while time.monotonic() < deadline:
            if predicate():
                return
            if self.server.poll() is not None:
                self.fail("server exited while waiting for " + description)
            time.sleep(.02)
        self.fail("timed out waiting for " + description)

    def request(self, method, path, body=None, authenticated=True, extra=None):
        connection = http.client.HTTPConnection(self.url.hostname, self.url.port, timeout=10)
        headers = {"Authorization": "Bearer " + self.key} if authenticated else {}
        if extra:
            headers.update(extra)
        connection.request(method, path, body=body, headers=headers)
        response = connection.getresponse()
        status, result, metadata = response.status, response.read(), dict(response.getheaders())
        connection.close()
        return status, result, metadata

    def upload(self, name, data, identity=None):
        identity = identity or secrets.token_hex(12)
        return self.request("PUT", "/api/upload?" + urlencode({"name": name, "id": identity}), data)

    def files(self, offset=0):
        status, body, _ = self.request("GET", "/api/files?offset=" + str(offset))
        self.assertEqual(status, 200)
        return json.loads(body)

    def transfers(self):
        status, body, _ = self.request("GET", "/api/transfers")
        self.assertEqual(status, 200)
        return json.loads(body)["transfers"]

    def test_authentication_origin_and_static_assets(self):
        self.assertEqual(self.request("GET", "/api/files", authenticated=False)[0], 401)
        self.assertEqual(self.request("GET", "/api/files", extra={"Authorization": "Bearer bad"})[0], 401)
        self.assertEqual(self.request("GET", "/api/files", extra={"Host": "other.example"})[0], 403)
        self.assertEqual(self.request("PUT", "/api/upload?name=a", b"x",
                                      extra={"Origin": "http://other.example"})[0], 403)
        for path in ("/", "/app.css", "/app.js"):
            status, body, headers = self.request("GET", path, authenticated=False)
            self.assertEqual(status, 200)
            self.assertTrue(body)
            self.assertEqual(headers["Cache-Control"], "no-store")
            self.assertNotIn(self.key.encode(), body)
            self.assertIn("frame-ancestors 'none'", headers["Content-Security-Policy"])
        self.assertEqual(self.request("GET", "/missing", authenticated=False)[0], 404)

    def test_upload_download_collisions_and_empty_file(self):
        data = bytes(range(256)) * 300
        name = '照片 "test".bin'
        status, body, _ = self.upload(name, data)
        self.assertEqual(status, 201)
        self.assertEqual(json.loads(body)["name"], name)
        self.assertEqual(self.upload(name, b"second")[0], 201)
        self.assertEqual((self.shared / name).read_bytes(), data)
        self.assertEqual((self.shared / '照片 "test" (1).bin').read_bytes(), b"second")
        self.assertEqual(self.upload("empty.txt", b"")[0], 201)
        for expected_name, expected in ((name, data), ("empty.txt", b"")):
            status, body, headers = self.request(
                "GET", "/api/download?" + urlencode({"name": expected_name}))
            self.assertEqual(status, 200)
            self.assertEqual(hashlib.sha256(body).digest(), hashlib.sha256(expected).digest())
            self.assertIn("filename*=UTF-8''", headers["Content-Disposition"])
        self.wait(lambda: all(item["status"] == "complete" for item in self.transfers()),
                  "completed download accounting")
        self.assertFalse(list(self.shared.glob(".reliefshare-*.part")))

    def test_cookie_download_and_no_cookie_upload(self):
        self.upload("example.txt", b"example")
        status, _, headers = self.request("POST", "/api/session")
        self.assertEqual(status, 200)
        self.assertIn("HttpOnly", headers["Set-Cookie"])
        self.assertIn("SameSite=Strict", headers["Set-Cookie"])
        cookie = headers["Set-Cookie"].split(";", 1)[0]
        self.assertEqual(self.request("GET", "/api/download?name=example.txt",
                                      authenticated=False, extra={"Cookie": cookie})[:2], (200, b"example"))
        self.assertEqual(self.request("PUT", "/api/upload?name=bad", b"bad",
                                      authenticated=False, extra={"Cookie": cookie})[0], 401)

    def test_reject_unsafe_names_symlinks_fifos_and_directories(self):
        for name in ("../outside", "a/b", "a\\b", ".hidden", "bad\nname",
                     "bad\x00name", "x" * 256):
            self.assertEqual(self.upload(name, b"x")[0], 400, repr(name))
        outside = self.root / "outside"
        outside.write_bytes(b"keep")
        (self.shared / "link").symlink_to(outside)
        os.mkfifo(self.shared / "pipe")
        (self.shared / "folder").mkdir()
        (self.shared / ".hidden").write_bytes(b"private")
        for name in ("link", "pipe", "folder"):
            self.assertEqual(self.request("GET", "/api/download?" + urlencode({"name": name}))[0], 404)
        self.assertEqual(self.files()["files"], [])
        self.assertEqual(self.upload("link", b"new")[0], 201)
        self.assertEqual(outside.read_bytes(), b"keep")
        self.assertEqual((self.shared / "link (1)").read_bytes(), b"new")

    def test_concurrent_same_name_never_overwrites(self):
        payloads = [bytes([n]) * 10000 for n in range(8)]
        with concurrent.futures.ThreadPoolExecutor(max_workers=8) as pool:
            results = list(pool.map(lambda data: self.upload("same.bin", data)[0], payloads))
        self.assertEqual(results, [201] * 8)
        actual = sorted(path.read_bytes() for path in self.shared.iterdir() if not path.name.startswith("."))
        self.assertEqual(actual, sorted(payloads))

    def start_partial_upload(self, identity):
        connection = http.client.HTTPConnection(self.url.hostname, self.url.port, timeout=10)
        connection.putrequest("PUT", "/api/upload?name=partial.bin&id=" + identity)
        connection.putheader("Authorization", "Bearer " + self.key)
        connection.putheader("Content-Length", "1048576")
        connection.endheaders()
        connection.send(b"x" * 65536)
        self.wait(lambda: bool(self.transfers()), "active upload")
        return connection

    def test_disconnect_removes_partial_files(self):
        connection = self.start_partial_upload(secrets.token_hex(12))
        connection.close()
        self.wait(lambda: not list(self.shared.glob(".reliefshare-*.part")), "partial cleanup")
        self.assertFalse((self.shared / "partial.bin").exists())
        self.assertEqual(self.transfers()[0]["status"], "cancelled")

    def test_cancel_from_desktop_control(self):
        identity = secrets.token_hex(12)
        connection = self.start_partial_upload(identity)
        self.server.stdin.write("cancel " + identity + "\n")
        self.server.stdin.flush()
        time.sleep(.05)
        try:
            connection.send(b"x" * 32768)
            response = connection.getresponse()
            self.assertEqual(response.status, 409)
            response.read()
        except (http.client.RemoteDisconnected, BrokenPipeError, ConnectionResetError):
            pass  # Cancellation closes a connection with an incomplete request body.
        finally:
            connection.close()
        self.wait(lambda: not list(self.shared.glob(".reliefshare-*.part")), "cancel cleanup")
        self.assertEqual(self.transfers()[0]["status"], "cancelled")
        self.assertFalse((self.shared / "partial.bin").exists())

    def test_cancel_from_browser_control(self):
        identity = secrets.token_hex(12)
        connection = self.start_partial_upload(identity)
        self.assertEqual(self.request("POST", "/api/cancel?id=" + identity)[0], 200)
        try:
            connection.send(b"x" * 32768)
            response = connection.getresponse()
            self.assertEqual(response.status, 409)
            response.read()
        except (http.client.RemoteDisconnected, BrokenPipeError, ConnectionResetError):
            pass  # Cancellation closes a connection with an incomplete request body.
        finally:
            connection.close()
        self.wait(lambda: not list(self.shared.glob(".reliefshare-*.part")), "browser cancel cleanup")
        self.assertEqual(self.transfers()[0]["status"], "cancelled")

    def test_pagination_utf8_and_long_collision(self):
        for index in range(102):
            (self.shared / f"file-{index:03d}").write_bytes(b"content")
        first, second = self.files(), self.files(100)
        self.assertEqual(len(first["files"]), 100)
        self.assertTrue(first["more"])
        self.assertEqual(len(second["files"]), 2)
        self.assertFalse(second["more"])
        self.assertEqual(self.request("GET", "/api/files?offset=-1")[0], 400)
        name = "文" * 83 + ".txt"
        self.assertEqual(self.upload(name, b"one")[0], 201)
        self.assertEqual(self.upload(name, b"two")[0], 201)
        bad_name = os.fsencode(self.shared) + b"/invalid-\xff"
        descriptor = os.open(bad_name, os.O_CREAT | os.O_WRONLY, 0o600)
        os.close(descriptor)
        self.assertEqual(self.request("GET", "/api/files")[0], 200)

    def test_shutdown_cleans_active_upload(self):
        connection = self.start_partial_upload(secrets.token_hex(12))
        self.server.stdin.write("stop\n")
        self.server.stdin.flush()
        self.server.wait(timeout=10)
        connection.close()
        self.assertFalse(list(self.shared.glob(".reliefshare-*.part")))
        self.assertFalse((self.shared / "partial.bin").exists())


if __name__ == "__main__":
    unittest.main(verbosity=2)

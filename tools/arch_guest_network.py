# SPDX-License-Identifier: Apache-2.0
"""Local dual-stack echo fixture for the ReliefOS Ethernet guest probes."""

from contextlib import contextmanager
import socket
import threading


@contextmanager
def echo_peers():
    stop = threading.Event()
    counter_lock = threading.Lock()
    servers, threads, clients = [], [], []
    counts = {"tcp4": 0, "tcp6": 0, "udp4": 0, "udp6": 0}
    port = None

    def tcp_client(client, key):
        try:
            client.settimeout(.25)
            while not stop.is_set():
                try:
                    data = client.recv(65536)
                except socket.timeout:
                    continue
                if not data:
                    break
                # A saturated guest may temporarily close its TCP window.
                # Preserve the exact unsent suffix across timeout/short writes;
                # the short socket timeout exists to observe shutdown, not to
                # abort an otherwise healthy stream under backpressure.
                pending = memoryview(data)
                while pending and not stop.is_set():
                    try:
                        sent = client.send(pending)
                    except socket.timeout:
                        continue
                    if not sent:
                        raise ConnectionError("TCP echo peer stopped accepting data")
                    pending = pending[sent:]
                    with counter_lock:
                        counts[key] += sent
        except OSError as error:
            if not stop.is_set():
                with counter_lock:
                    counts.setdefault("client_errors", 0)
                    counts["client_errors"] += 1
                    counts["client_last_error"] = repr(error)
        finally:
            client.close()

    def worker(server, kind, key):
        while not stop.is_set():
            try:
                if kind == socket.SOCK_DGRAM:
                    data, peer = server.recvfrom(65536)
                    server.sendto(data, peer)
                    with counter_lock:
                        counts[key] += 1
                else:
                    client, _ = server.accept()
                    clients.append(client)
                    thread = threading.Thread(target=tcp_client, args=(client, key))
                    threads.append(thread)
                    thread.start()
            except socket.timeout:
                pass
            except OSError:
                if not stop.is_set():
                    with counter_lock:
                        counts.setdefault("server_errors", 0)
                        counts["server_errors"] += 1
                break

    try:
        for family, host, suffix in ((socket.AF_INET, "127.0.0.1", "4"),
                                     (socket.AF_INET6, "::1", "6")):
            for kind, prefix in ((socket.SOCK_STREAM, "tcp"), (socket.SOCK_DGRAM, "udp")):
                server = socket.socket(family, kind)
                servers.append(server)
                if family == socket.AF_INET6:
                    server.setsockopt(socket.IPPROTO_IPV6, socket.IPV6_V6ONLY, 1)
                server.bind((host, port or 0))
                port = server.getsockname()[1]
                if kind == socket.SOCK_STREAM:
                    server.listen(8)
                server.settimeout(.25)
                thread = threading.Thread(target=worker, args=(server, kind, prefix + suffix))
                threads.append(thread)
                thread.start()
        yield port, counts
    finally:
        stop.set()
        for server in servers:
            server.close()
        for client in clients:
            try:
                client.shutdown(socket.SHUT_RDWR)
            except OSError:
                pass
        # Listener shutdown precedes this snapshot, so no new clients are added.
        for thread in list(threads):
            thread.join(timeout=2)

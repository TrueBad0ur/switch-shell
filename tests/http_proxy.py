"""Local integration fixture. Never exposed outside the isolated container."""
import base64
import select
import socket
import threading
import time


def handle(client, auth, stall):
    with client:
        if stall:
            time.sleep(3)
            return
        header = b""
        while not header.endswith(b"\r\n\r\n") and len(header) < 16384:
            data = client.recv(1)
            if not data:
                return
            header += data
        token = base64.b64encode(b"proxy-user:proxy-password")
        if auth and b"Proxy-Authorization: Basic " + token + b"\r\n" not in header:
            client.sendall(b"HTTP/1.1 407 Proxy Authentication Required\r\n\r\n")
            return
        if not header.startswith(b"CONNECT only-via-proxy.invalid:2222 HTTP/1.1\r\n"):
            client.sendall(b"HTTP/1.1 400 Bad Request\r\n\r\n")
            return
        with socket.create_connection(("127.0.0.1", 2222)) as upstream:
            # Fragment the header deliberately; the SSH banner may immediately follow it.
            for byte in b"HTTP/1.1 200 Connection established\r\n\r\n":
                client.sendall(bytes([byte]))
            while True:
                readable, _, _ = select.select([client, upstream], [], [], 5)
                for source in readable:
                    data = source.recv(4096)
                    if not data:
                        return
                    (upstream if source is client else client).sendall(data)


def listen(port, auth=False, stall=False):
    with socket.socket() as server:
        server.setsockopt(socket.SOL_SOCKET, socket.SO_REUSEADDR, 1)
        server.bind(("127.0.0.1", port))
        server.listen()
        while True:
            client, _ = server.accept()
            threading.Thread(target=handle, args=(client, auth, stall), daemon=True).start()


for args in [(2223, False, False), (2224, True, False), (2225, False, True)]:
    threading.Thread(target=listen, args=args, daemon=True).start()
threading.Event().wait()

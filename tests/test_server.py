#!/usr/bin/env python3
# Test-only helper (NOT part of the submission; it uses the kernel's TCP).
# Serves the unusual responses python3 -m http.server can't produce, so we
# can test how our HTTP client frames bodies.
#
#   python3 test_server.py PORT EXPECTED_DIR
# writes the bodies it will send into EXPECTED_DIR so the test can compare.
import os
import socket
import sys
import threading

PORT = int(sys.argv[1])
OUT = sys.argv[2]

# Deterministic test data (300 KB).
DATA = bytes((i * 7 + i // 251) % 256 for i in range(300_000))
with open(os.path.join(OUT, "expected.bin"), "wb") as f:
    f.write(DATA)


def chunked(data, sizes):
    out, pos, n = b"", 0, 0
    while pos < len(data):
        size = sizes[n % len(sizes)]
        part = data[pos:pos + size]
        ext = b";name=value" if n % 3 == 0 else b""  # chunk extensions must be ignored
        out += b"%x%s\r\n%s\r\n" % (len(part), ext, part)
        pos += size
        n += 1
    return out + b"0\r\nX-Trailer: ignored\r\n\r\n"  # trailers must be ignored


def handle(conn):
    try:
        head = b""
        while b"\r\n\r\n" not in head:
            chunk = conn.recv(4096)
            if not chunk:
                return
            head += chunk
        target = head.split(b" ")[1].decode()
        path = target.split("?")[0]
        if path == "/chunked":
            conn.sendall(b"HTTP/1.1 200 OK\r\ntransfer-ENCODING: chunked\r\n\r\n" +
                         chunked(DATA, [1, 1000, 4096, 70000, 15]))
        elif path == "/close":
            conn.sendall(b"HTTP/1.1 200 OK\r\nContent-Type: application/octet-stream\r\n\r\n" + DATA)
        elif path == "/mixedcase":
            conn.sendall(b"HTTP/1.1 200 OK\r\ncOnTeNt-LeNgTh: %d\r\n\r\n%s" % (len(DATA), DATA))
        elif path == "/short":
            conn.sendall(b"HTTP/1.1 200 OK\r\nContent-Length: 1000\r\n\r\n0123456789")
        elif path == "/badchunk":
            conn.sendall(b"HTTP/1.1 200 OK\r\nTransfer-Encoding: chunked\r\n\r\n10\r\nonly-ten-b")
        elif path == "/redirect":
            conn.sendall(b"HTTP/1.1 301 Moved Permanently\r\nLocation: /elsewhere\r\n"
                         b"Content-Length: 5\r\n\r\nmoved")
        elif path == "/continue":
            conn.sendall(b"HTTP/1.1 100 Continue\r\n\r\nHTTP/1.1 200 OK\r\nContent-Length: 2\r\n\r\nok")
        elif path == "/echo":
            conn.sendall(b"HTTP/1.1 200 OK\r\nContent-Length: %d\r\n\r\n%s" % (len(head), head))
        elif path == "/silent":
            threading.Event().wait(30)
        else:
            conn.sendall(b"HTTP/1.1 404 Not Found\r\nContent-Length: 9\r\n\r\nnot found")
        conn.shutdown(socket.SHUT_WR)
        while conn.recv(4096):
            pass
    except OSError:
        pass
    finally:
        conn.close()


srv = socket.socket()
srv.setsockopt(socket.SOL_SOCKET, socket.SO_REUSEADDR, 1)
srv.bind(("0.0.0.0", PORT))
srv.listen(16)
while True:
    c, _ = srv.accept()
    threading.Thread(target=handle, args=(c,), daemon=True).start()

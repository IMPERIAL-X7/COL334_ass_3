#!/usr/bin/env python3
# Test-only helper (NOT part of the submission): sends an exact request
# string (with \r \n escapes) and prints the status line of the reply,
# or "NO-RESPONSE" and how long it took if the server just closes.
#   python3 raw_http.py HOST PORT 'GET / HTTP/1.1\r\n\r\n'
import socket
import sys
import time

host, port, req = sys.argv[1], int(sys.argv[2]), sys.argv[3]
req = req.encode().decode("unicode_escape").encode("latin-1")
s = socket.create_connection((host, port), timeout=20)
start = time.time()
if req:
    s.sendall(req)
data = b""
try:
    while True:
        chunk = s.recv(65536)
        if not chunk:
            break
        data += chunk
except OSError:
    pass
if data:
    print(data.split(b"\r\n")[0].decode())
else:
    print("NO-RESPONSE after %.1fs" % (time.time() - start))

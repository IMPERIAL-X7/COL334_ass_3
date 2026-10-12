# COL334 Assignment 3: Routing, TCP over Raw Sockets, HTTP

## Team
| Name | Entry number |
|---|---|
| Tejasvi Shrivastava | 2024CS10582 |
| Yashvardhan Singh Chaudhary | 2024CS10300 |

## Language and toolchain
- **C++17**, standard library and POSIX system calls only (no external libraries).
- Compiler: **g++ 11** (Ubuntu 22.04, x86-64). Part A scripts: **bash**, using only `ip` and `sysctl`.

## Build
```
make            # builds bin/http_client and bin/http_server
make clean      # removes bin/
```
The launchers `client/run-client` and `server/run-server` `exec` these binaries and work
from any working directory. Both need root (raw sockets): run them with `sudo`.

## Usage
```
sudo ./netcfg/client.sh IF_A IF_D      sudo ./netcfg/r1.sh IF_A IF_B
sudo ./netcfg/r2.sh IF_B IF_C IF_D     sudo ./netcfg/server.sh IF_C
sudo ./client/run-client URL [-o OUTFILE] [--log LOGFILE]
sudo ./server/run-server [-p PORT] [-d DOCROOT] [--log LOGFILE]
```

## Note on the launchers (kernel RSTs)
Our TCP runs in user space over a raw socket, so the kernel's own TCP stack has no socket
for our connections. It would answer the peer's SYN-ACK (client side) or SYN (server side)
with a RST. Before `exec`-ing the program, each launcher therefore adds an `iptables` rule
(once; it checks with `-C` first) that drops RST segments sent **from our ports only**:
client source ports 61000-65535, server source port = `-p` (default 8080). Running
other programs is allowed only in the launchers (§6.3), so this is the only place we do it.

## Source layout
| File | Contents |
|---|---|
| `src/checksum.*` | Internet checksum, TCP pseudo-header |
| `src/packet.*` | building/parsing IPv4 + TCP headers, MSS option, packet log (§2.6) |
| `src/raw_socket.*` | raw socket with `IP_HDRINCL`; source-address lookup |
| `src/tcp.*` | our TCP: handshake, teardown, reliable transfer, RTO (RFC 6298), Reno/NewReno congestion control |
| `src/http_client.cpp` | HTTP/1.1 client (Part C) |
| `src/http_server.cpp` | HTTP/1.1 file server (Part D) |
| `src/http_util.hpp` | small string helpers |

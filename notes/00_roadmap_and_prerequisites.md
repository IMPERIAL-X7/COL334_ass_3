# COL334 Assignment 3 — Roadmap & Prerequisites

## What you are building (one paragraph)

Four VMs (`client`, `r1`, `r2`, `server`) wired by hand with **asymmetric routing**
(client→server goes through r1, server→client comes back directly over Link D).
On top of that you write **your own TCP** using raw sockets (you build every IPv4 and TCP
header byte by byte). You then use it in an **HTTP client** that talks to real servers and
an **HTTP server** that curl/wget can talk to. Finally your client talks to your server.

```
 Part A  netcfg/*.sh          ← ip + sysctl only
 Part B  src/tcp (raw sockets) ← the core; everything below depends on it
 Part C  src/http_client      ← uses Part B, tested against python3 -m http.server
 Part D  src/http_server      ← uses Part B, tested with curl/wget
 Part E  your client ↔ your server
 Report  screenshots R1–R6 (later)
```

Weights: A 10, B 15, C 15, D 15, E 15, Report 10, **Viva 20**. Note that C, D and E all
depend on B working, so B is really worth around 60%.

---

## Milestones (suggested order)

| # | Milestone | Done when |
|---|-----------|-----------|
| 0 | Prerequisites read, language chosen, repo skeleton | `client/run-client` and `server/run-server` exist and are executable |
| 1 | Dev environment: **network namespaces on your laptop** that mimic the topology | `ping` works across namespaces |
| 2 | Part A scripts | full ping matrix + both traceroutes match the expected output (see `02_partA_network.md`) |
| 3 | B1: packet build/parse + checksums | your SYN shows up in tcpdump as valid; you parse a real SYN-ACK |
| 4 | B2: handshake + RST handling + logging | handshake with `python3 -m http.server` completes; log lines match the format |
| 5 | B3: reliable receive (reassembly, cumulative ACK) | Part C download of a 10 MB file is correct under `netem loss 5% reorder 25%` |
| 6 | Part C HTTP client | Content-Length, chunked and close-delimited bodies all work; exit codes are right |
| 7 | B4: reliable send (window, RTO, retransmit) + teardown | Part D server serves curl correctly under loss |
| 8 | Part D HTTP server | every row of Table 4 tested with curl |
| 9 | B5: congestion control (Reno) | fair-share test against curl over a `tc`-limited bottleneck |
| 10 | Part E + move everything to the 4 VMs | md5sums match |
| 11 | Report + README + zip | — |

Doing the **receive side before the send side** is deliberate. Part C only needs your
TCP to *receive* data reliably, because the standard server does the sending. So you get
an end-to-end result early.

---

## Prerequisites

Tick these off. For each topic, the "you should be able to…" line is roughly what the
viva will check.

### P1. Linux and the tooling
- Running as root, `sudo`, shell scripting basics (`$1`, `set -e`, `#!/bin/bash`).
- `ip link`, `ip addr`, `ip route`, `ip route get <addr>`, `ip neigh`.
- `sysctl -w key=value` and `sysctl key`.
- `tcpdump -nn -i <if> tcp port 8080 -w file.pcap`, and opening the pcap in Wireshark.
- `tc qdisc add dev <if> root netem loss 5% delay 10ms reorder 25% 50%` (for testing loss and reordering).
- `tc qdisc ... tbf rate 10mbit ...` (to create a bottleneck for the fairness test).
- `curl -v`, `wget`, `md5sum`, `python3 -m http.server 8000`.
- **You should be able to:** explain what every command in your netcfg scripts does.

### P2. IP addressing and routing (Part A)
- CIDR: what `/24` and `/30` mean, network and broadcast addresses, and why a `/30` has exactly 2 usable hosts.
- **Connected routes**: adding an address to an interface that is up creates a route to that subnet automatically.
- **Longest-prefix match**: a `/32` beats a `/24`, which beats `0.0.0.0/0` (the default).
- Next hop / gateway: the gateway must be on a directly connected subnet.
- Forwarding (`net.ipv4.ip_forward`), and the difference between a host and a router.
- **Asymmetric routing** and **reverse-path filtering** (`rp_filter`: 0 off, 1 strict, 2 loose).
- How `traceroute` works (increasing TTL, ICMP Time Exceeded, final port-unreachable) and **which source address a router puts on its ICMP error**.
- **You should be able to:** predict the output of `ip route get X` on any machine for any X.

### P3. Packet formats and byte-level programming (Part B1)
- IPv4 header (RFC 791): version/IHL, TOS, total length, identification, flags/fragment offset, TTL, protocol (6 = TCP), header checksum, src, dst.
- TCP header (RFC 9293): ports, seq, ack, data offset, flags (CWR ECE URG ACK PSH RST SYN FIN = byte 13), window, checksum, urgent pointer, options (MSS = kind 2, len 4, value 2 bytes; also NOP = 1 and EOL = 0).
- **Network byte order** (big-endian): multi-byte numbers go on the wire most-significant byte first. In C++ you convert with `htons`/`htonl` (host-to-network) and `ntohs`/`ntohl` (network-to-host).
- **Internet checksum**: 16-bit one's-complement sum of 16-bit words, with carries folded back in, then inverted. It is computed over the IP header only (for IP), or over **pseudo-header + TCP header + payload** (for TCP). Pad odd lengths with a zero byte.
- A useful fact: if you recompute the checksum over data *including* its checksum field, the result is 0 when the data is valid. That is the easy way to verify received packets.
- **You should be able to:** decode a hex dump of a SYN by hand.

### P4. Raw sockets (Part B)
- `socket(AF_INET, SOCK_RAW, IPPROTO_RAW)`: this implies `IP_HDRINCL`, so **you** supply the IP header. Use it for sending. (You can also set `IP_HDRINCL` explicitly with `setsockopt`.)
- `socket(AF_INET, SOCK_RAW, IPPROTO_TCP)`: this receives a **copy of every incoming TCP packet** on the machine, IP header included. You filter it yourself (T5).
- From `man 7 raw`: with `IP_HDRINCL` the kernel fills in the IP ID if you leave it 0 (this is why T1 says it must be non-zero) and recomputes the IP checksum anyway. You must still compute it yourself.
- **The kernel RST problem** (important). The kernel's own TCP stack also sees your packets. A SYN-ACK arriving at your client's port, or a SYN arriving at your server's port, has no kernel socket behind it, so **the kernel replies with a RST** and kills your connection. You need to suppress those RSTs, for example with an `iptables` rule that drops outgoing RSTs on your ports. Section 6.3 forbids running programs *except in the launchers*, so the launcher is the place for this. **Confirm this approach on Piazza or with a TA** before relying on it.
- Checksum offload: in tcpdump on the *sending* machine, outgoing packets from normal programs (curl) often show "incorrect checksum". That is normal, because the NIC fills them in later.
- **You should be able to:** explain why `IP_HDRINCL` matters and why the kernel sends RSTs.

### P5. TCP theory (Part B2–B5). This is the biggest chunk.
- State machine: CLOSED → SYN_SENT → ESTABLISHED → FIN_WAIT_1 → FIN_WAIT_2 → … and LISTEN → SYN_RCVD → ESTABLISHED → CLOSE_WAIT → LAST_ACK.
- Sequence number arithmetic **mod 2³²**. SYN and FIN each consume one sequence number. Comparisons must handle wrap-around (`(a - b) mod 2³² < 2³¹`).
- Random ISN, the MSS option, and the effective segment size `min(1460, peer MSS)`.
- Sliding window: `snd_una`, `snd_nxt`, `rcv_nxt`. In flight = `snd_nxt − snd_una` ≤ `min(cwnd, rwnd)`.
- Cumulative ACKs, duplicate ACKs, and an out-of-order reassembly buffer.
- RTO estimation (RFC 6298): SRTT, RTTVAR, `RTO = SRTT + 4·RTTVAR`, exponential backoff, Karn's rule. The assignment caps RTO at **1 s**.
- Congestion control (RFC 5681, Reno): slow start, congestion avoidance (AIMD), `ssthresh`, fast retransmit on 3 dup ACKs, fast recovery, and the timeout reaction (`cwnd = 1 MSS`).
- **Why AIMD converges to fairness** (the Chiu–Jain phase-plot argument), and why Linux's default CUBIC is a bit more aggressive than Reno.
- **You should be able to:** draw a cwnd-vs-time graph and explain every bend.

### P6. Event-driven program structure
- A single loop: `poll()` on the receive socket with a timeout equal to the nearest timer deadline, then handle the packet or the timer, then repeat.
- Monotonic clocks (`std::chrono::steady_clock`).
- Keep the TCP state machine separate from the socket I/O so you can unit-test it.

### P7. HTTP/1.1 (Parts C, D) — RFC 9112
- Request line, status line, headers, CRLF, and the blank line that ends the head.
- Body framing: `Content-Length`, `Transfer-Encoding: chunked` (hex size line, data, CRLF, …, `0` size, trailers), and read-until-close.
- Header names are case-insensitive. `Host` is required in HTTP/1.1.
- Parsing URLs by hand, and DNS via `getaddrinfo()` (allowed: it is not a packet or HTTP library, but confirm with a TA).

### Recommended reading, in order
1. Kurose & Ross, *Computer Networking*, Ch. 3.4–3.7 (reliable transfer, TCP, congestion control) and Ch. 4.3 (IPv4).
2. RFC 9293 §3.1 (header), §3.3.2 (state machine), §3.4 (sequence numbers). Skim the rest.
3. RFC 6298 (RTO). It is 6 pages, so read all of it.
4. RFC 5681 §3 (Reno).
5. `man 7 raw`, `man 7 ip`, `man 8 ip-route`, and the `rp_filter` entry in the kernel docs (`Documentation/networking/ip-sysctl.rst`).
6. RFC 9112 §2–3, §6–7 (HTTP message syntax and framing).

---

## Decisions made

### Language: C++ (C++17, g++ 11)
Parts B–E are written in **C++17**, built with `g++` (version 11 on Ubuntu 22.04) through
a top-level `Makefile`. The graders run `make` before testing.
Part A **stays in bash**, because the assignment requires bash scripts that use only `ip` and `sysctl`.
Rules that follow from §6.1/§6.3:
- Standard library + POSIX system calls only (`<sys/socket.h>`, `<netinet/ip.h>`,
  `<netinet/tcp.h>`, `<arpa/inet.h>`, `<poll.h>`, `<netdb.h>`). No libpcap, libcurl, Boost…
- Don't use C++20 features (gcc 11 only partly supports them). Compile with `-std=c++17`.
- Don't commit binaries. `make` builds them, and the launchers `exec` them.

### Source layout (as built)
```
src/
  checksum.{hpp,cpp}   # Internet checksum, pseudo-header
  packet.{hpp,cpp}     # build/parse IPv4 + TCP headers, MSS option, GRO check, packet log
  raw_socket.{hpp,cpp} # raw socket with IP_HDRINCL; source-address lookup
  tcp.{hpp,cpp}        # TcpConnection: connect/accept/send/recv/close, timers, congestion control
  http_util.hpp        # to_lower, trim, is_digit
  http_client.cpp      # Part C
  http_server.cpp      # Part D
Makefile               # builds bin/http_client and bin/http_server
client/run-client      # launcher: iptables RST rule, then exec bin/http_client
server/run-server      # launcher: iptables RST rule, then exec bin/http_server
netcfg/{client,r1,r2,server}.sh
tests/                 # laptop test harness (not submitted)
```

### Status (2026-10-12)
| Milestone | Status |
|---|---|
| Part A scripts | done, tested in namespaces (`tests/partA_netns.sh`) |
| Part B TCP | done, 86-check suite + fairness test pass (`tests/partBE_netns.sh`, `tests/fairness_netns.sh`) |
| Part C client, Part D server, Part E | done, tested |
| Run on the 4 VMs + screenshots | **to do** (see `07_partE_and_vm_runbook.md`) |
| README team details, report.pdf, zip | **to do** |

### Development environment tip
VMs are slow to iterate on, and the internal networks have no Internet. **Develop on your
own Linux laptop using network namespaces** (`ip netns add client`, veth pairs, and so on)
to build the same 4-node topology. You can even run your real `netcfg/*.sh` inside each
namespace with `ip netns exec`. Only move to the VMs for final testing and the report
screenshots. To get code into the VMs, temporarily re-enable the NAT adapter and
`git pull`, or use a VirtualBox shared folder.

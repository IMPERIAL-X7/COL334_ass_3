# Part B — Our Own TCP over Raw Sockets

Read `01_networking_basics_from_zero.md` first. This file explains, from zero,
**what TCP is, what we built, how it was tested, what we observed, and why**.

Code: `src/checksum.*`, `src/packet.*`, `src/raw_socket.*`, `src/tcp.*`
Tests: `tests/partBE_netns.sh`, `tests/fairness_netns.sh`

---

## 1. Context: what are we doing, and why?

### 1.1 The problem TCP solves
IP (Part A) delivers **packets**, one at a time, and promises nothing. A packet can be
**lost** (a full queue drops it), **reordered** (two paths, or a queue that shuffles),
**duplicated**, or **corrupted**. A program like a web browser wants something
completely different: a **byte stream**, so that what the server writes comes out at the
other end **complete, in order, exactly once**.

**TCP** (Transmission Control Protocol) turns the first into the second. It also makes
sure many connections can **share** a network link without overloading it.

### 1.2 Normally vs. in this assignment
Normally the Linux kernel runs TCP for you. A program calls `connect()`/`send()`/`recv()`,
and the kernel does everything. In this assignment **that is forbidden** (§6.3). We
write TCP ourselves in user space, and use the kernel only as a "raw" pipe for IP packets.

### 1.3 Learning outcomes
After this part you should be able to:
1. Draw the IPv4 and TCP headers and explain every field we fill in.
2. Compute the Internet checksum, and explain the pseudo-header.
3. Explain sequence and acknowledgement numbers, the 3-way handshake and teardown.
4. Explain how reliability is built: cumulative ACKs, retransmission timeout, fast
   retransmit, out-of-order buffering.
5. Explain flow control (receiver window) vs. congestion control (cwnd), and why AIMD is fair.
6. Read a packet log and say what happened.

---

## 2. Theory from zero

### 2.1 Layers and headers: a packet is an envelope in an envelope
```
| IPv4 header (20 B) | TCP header (20 B, +4 for MSS) | payload (0..1460 B) |
  "to which machine"   "to which program, which bytes"   the actual data
```
- The **IPv4 header** carries the source/destination **addresses** (machines).
- The **TCP header** carries source/destination **ports** (which program on the
  machine; e.g. web servers use port 80 or 8080) and the reliability information.
- A **connection** is identified by four numbers: (source IP, source port, destination IP,
  destination port). Our code only processes packets whose four numbers match (T5).

### 2.2 The IPv4 header, field by field (`build_packet` in `packet.cpp`)
| Bytes | Field | What we put | Why |
|---|---|---|---|
| 0 | version + header length | `0x45` | version 4, 5×4 = 20 bytes, no options |
| 1 | type of service | 0 | not used |
| 2–3 | total length | 20 + TCP length | so the receiver knows where the packet ends |
| 4–5 | identification | counter starting at a random **non-zero** value | T1. Used to put fragments back together; if it's 0 the kernel would overwrite it |
| 6–7 | flags + fragment offset | `0x4000` = "Don't Fragment" | we never fragment (§2.7) |
| 8 | TTL | 64 | each router subtracts 1 (Part A, traceroute) |
| 9 | protocol | 6 | 6 means "the payload is TCP" |
| 10–11 | header checksum | computed | detects corrupted headers |
| 12–15, 16–19 | source, destination | our IP, peer IP | |

### 2.3 The TCP header, field by field
| Bytes | Field | Meaning |
|---|---|---|
| 0–1, 2–3 | source port, destination port | which programs |
| 4–7 | **sequence number** | the number of the *first byte* of data in this segment |
| 8–11 | **acknowledgement number** | "I have received everything **before** this byte number; send me this one next" |
| 12 (high 4 bits) | data offset | header length in 4-byte words (5 normally, 6 with the MSS option) |
| 13 | **flags** | FIN 0x01, SYN 0x02, RST 0x04, PSH 0x08, ACK 0x10 |
| 14–15 | **window** | how many more bytes the sender of this packet can receive (flow control) |
| 16–17 | checksum | over pseudo-header + TCP header + payload |
| 18–19 | urgent pointer | 0 (not used) |
| 20–23 | option: MSS | kind 2, length 4, value 1460: only in SYN and SYN-ACK (T3) |

**Network byte order.** Multi-byte numbers go on the wire most-significant byte first
("big-endian"). Our `put16`/`put32` helpers write them byte by byte, so you can see it
happening and it works on any machine.

**MSS (Maximum Segment Size).** "Don't send me segments with more than N bytes of data."
The standard Ethernet frame holds 1500 bytes of IP packet: 1500 − 20 (IP) − 20 (TCP) =
**1460**. Each side announces its MSS in the handshake, and each sends at most
`min(1460, peer's MSS)` (T3). If the peer announces none, the TCP standard default is 536.

### 2.4 The Internet checksum (`checksum.cpp`)
It's a simple error-detection code:
1. Treat the data as a list of 16-bit numbers (pad an odd byte with zero).
2. Add them all up. Whenever the sum goes past 16 bits, add the carry back in at the
   bottom ("one's-complement addition").
3. Flip all bits. That is the checksum.

Checking a received packet: add up everything **including** the checksum field. If
nothing was corrupted the total is `0xFFFF`, so the flipped result is **0**. That's why
`parse_packet` simply tests `checksum(...) != 0`.

**Pseudo-header.** The TCP checksum also covers source IP, destination IP, protocol (6)
and TCP length, even though those live in the IP header. This catches a packet delivered
to the wrong machine. Those 12 bytes are never sent as part of TCP; they are only added
into the sum (`pseudo_header_sum`).

### 2.5 Raw sockets (`raw_socket.cpp`)
- `socket(AF_INET, SOCK_RAW, IPPROTO_TCP)` gives a socket that receives a **copy of every
  TCP packet** arriving at the machine, IP header included. Sorting out which ones are ours
  is our job (T5).
- `setsockopt(IP_HDRINCL, 1)` means "the data I send already **includes the IP header**".
  Without it the kernel would build the IP header, which §6.2 says gives zero marks for Part B.
- Needs root. That's why the programs run with `sudo`.

**The RST problem, and why the launchers run `iptables`.** The kernel's own TCP also
sees the packets that arrive for us. When the server's SYN-ACK reaches the client
machine, the kernel looks for a socket on that port, finds none (ours is invisible to
it), and replies with **RST** ("no such connection"). The server then kills the
connection. The same happens on the server machine for every incoming SYN. Fix: before
starting, the launcher adds a firewall rule that drops RST packets leaving from our
ports:
```
iptables -I OUTPUT -p tcp --sport 61000:65535 --tcp-flags RST RST -j DROP   # client
iptables -I OUTPUT -p tcp --sport 8080 --tcp-flags RST RST -j DROP          # server (-p port)
```
(`-I OUTPUT` = insert into the list of rules for outgoing packets, `-p tcp --sport` =
TCP with this source port, `--tcp-flags RST RST` = only packets with the RST flag set,
`-j DROP` = throw them away.) §6.3 allows running other programs **only in the
launchers**, which is exactly where this is. *Confirm with the TAs that this is the
intended approach.*

**Choosing our source IP.** The client needs to know which of its addresses to put in
the IP header. We ask the kernel's routing table by `connect()`ing a **UDP** socket to
the server (this sends nothing) and reading back its local address. Only *TCP*
`connect()` is banned. Here it returns 10.10.1.10, because the route to the server
goes through LAN A (Part A).

### 2.6 Sequence numbers and ACKs
Every byte of the stream has a number. If our **initial sequence number (ISN)** is X:
- the SYN uses number X (a SYN counts as one byte);
- the first data byte is X+1, the second X+2, …;
- the FIN uses the number after the last data byte.

The receiver answers with **ACK = the next byte it expects**. "ack=1001" means "I have
everything up to and including 1000". This is a **cumulative** ACK: one number confirms
everything before it.

**Why a random ISN (T6)?** So that packets left over from an old connection on the same
ports aren't mistaken for the new one, and so attackers can't guess the numbers.

**Wrap-around.** Sequence numbers are 32-bit and wrap from 4294967295 back to 0. Our trick:
inside the program we count bytes with **64-bit offsets from 0** (`snd_una_`, `rcv_off_`
and so on), which never wrap. We only convert at the edge:
`wire seq = iss + 1 + offset (mod 2³²)`. To convert back we take the **signed 32-bit
difference** to a known point, e.g. `int32_t(seg.ack - snd_seq(snd_una_))`, which is
correct across the wrap as long as the two are within 2 GB of each other.

### 2.7 Connection setup: the 3-way handshake (T6, T7)
```
client                                   server
  | --- SYN seq=X, mss=1460 ----------->  |   "I want to talk; my numbers start at X"
  | <-- SYN-ACK seq=Y ack=X+1, mss=1460 - |   "OK; mine start at Y; I got your SYN"
  | --- ACK seq=X+1 ack=Y+1 ----------->  |   "I got yours"
```
If a SYN or SYN-ACK gets no answer, it is resent **every 1 s**, and we keep trying for
**8 s** before giving up (T7: at most 1 s, for at least 6 s).

### 2.8 Teardown (T9)
Each side says "I'm done sending" with a **FIN**, and the other side ACKs it. After our
FIN we wait for its ACK and for the peer's FIN, retransmitting our FIN if needed, but **at
most 2 s**. TIME_WAIT (a 1–4 minute wait after closing) isn't required.
**RST** = "abort right now". When one arrives for our connection we stop immediately (T8).

### 2.9 Reliable delivery
**Receiver side (T11, T12).** Keep `rcv_nxt`, the next byte expected.
- Segment starts exactly at `rcv_nxt`: deliver it, move `rcv_nxt` forward.
- Segment starts **after** `rcv_nxt` (a gap: something before it was lost or delayed):
  **keep it** in an out-of-order buffer (T12), and ACK `rcv_nxt` again.
- When the gap is filled, deliver the buffered segments too.
- Old/duplicate data: ACK `rcv_nxt` again.
- Every data segment is ACKed (T11). A repeated ACK number is a **duplicate ACK**, and it
  tells the sender "I got *something*, but there's still a gap at `rcv_nxt`".

**Sender side (T10).**
- `snd_una` = oldest unacknowledged byte; `snd_nxt` = next new byte to send.
  Bytes in flight = `snd_nxt − snd_una`.
- In flight must stay ≤ **min(cwnd, rwnd)**:
  - `rwnd` = the window the peer advertises (**flow control**: don't overflow the receiver);
  - `cwnd` = congestion window (**congestion control**: don't overflow the network, §2.10).
- **Retransmission timeout (RTO, RFC 6298).** Measure the round-trip time (RTT) of one
  segment at a time:
  `SRTT = 7/8·SRTT + 1/8·R`, `RTTVAR = 3/4·RTTVAR + 1/4·|SRTT − R|`,
  `RTO = SRTT + 4·RTTVAR`, limited to **[200 ms, 1 s]** (T10: at most 1 s).
  If the oldest unacked segment isn't acked within RTO, resend it and double RTO.
  **Karn's rule:** never take an RTT sample from a retransmitted segment, because you
  can't tell which copy the ACK is for.
- **Fast retransmit:** 3 duplicate ACKs mean a segment was almost surely lost (not just
  delayed), so resend it **immediately** without waiting for the timer.
- **Limited Transmit (RFC 3042; RFC 5681 §3.2 says senders SHOULD use it):** fast retransmit
  needs 3 duplicate ACKs, and each duplicate ACK needs a segment *after* the lost one to arrive.
  With a small window (e.g. 3 segments in flight) there aren't enough, so the loss would wait
  for the timeout. Each of the first two duplicate ACKs means one segment has *left* the
  network, so the sender may send one **new** segment for each, without growing cwnd. Those
  produce the missing duplicate ACKs.
- **Give up** if nothing new is acknowledged for 10 s (T10).

### 2.10 Congestion control (T14): Reno
The network is shared. If everyone sends as fast as they can, router queues overflow,
packets are dropped, everyone retransmits, and the network collapses ("congestion
collapse"). TCP's answer: **probe** for capacity slowly, and **back off** quickly when
packets are lost (loss = the queue is full).

| Phase | Rule | Effect |
|---|---|---|
| Slow start (`cwnd < ssthresh`) | every ACK: `cwnd += MSS` | doubles every RTT: quickly finds the capacity |
| Congestion avoidance | every ACK: `cwnd += MSS·MSS/cwnd` | +1 MSS per RTT ("additive increase") |
| 3 duplicate ACKs | `ssthresh = flight/2`, resend, `cwnd = ssthresh + 3 MSS` (fast recovery) | halve ("multiplicative decrease") |
| Timeout | `ssthresh = flight/2`, `cwnd = 1 MSS`, start again in slow start | severe congestion: back off hard |

This is **AIMD** (additive increase, multiplicative decrease). **Why it's fair:** take two
flows on one link. Both add the same amount per RTT, so the *difference* between them
stays the same. At each loss both halve, so the difference halves. Repeat, and the
difference shrinks toward 0, giving equal shares. (Chiu & Jain's phase-plot argument;
draw it for the viva.)

**NewReno partial ACKs (RFC 6582).** If several segments from one window are lost, the
ACK for the first retransmission only moves forward to the *next* hole ("partial ACK").
Plain Reno would then wait for a timeout. We resend the next hole immediately and stay in
fast recovery until everything that was outstanding at the time of the loss is acked.
This is still "Reno style" (T14), just a standard refinement of it.

---

## 3. Implementation: how the code is organised

### 3.1 Files
| File | What it does |
|---|---|
| `checksum.cpp` | `checksum_add` (sum of 16-bit words), `checksum_fold`, `checksum_finish`, `pseudo_header_sum`, `tcp_checksum` |
| `packet.cpp` | `Segment` struct (all fields in host order); `build_packet` (Segment → bytes, both checksums); `parse_packet` (bytes → Segment, drops anything malformed or with a bad checksum, T4); MSS option parsing (others skipped); `PacketLog` (the §2.6 log line, `fflush` after each line) |
| `raw_socket.cpp` | opens the raw socket with `IP_HDRINCL`; `send` (sendto); `receive` (`poll` with timeout + `recv`); `local_address_for` (UDP connect trick) |
| `tcp.cpp` | `TcpConnection`: the state machine, sending, receiving, timers, congestion control |

### 3.2 One object, one loop
The program is **single-threaded**. Each public call (`connect`, `accept`, `recv`,
`close`) repeatedly runs `poll_once()`, which:
1. waits for a packet, but no longer than the retransmission timer or the call's deadline;
2. parses every packet waiting in the socket and passes the valid ones to `process_packet`;
3. if the timer has expired, runs `on_timer()`.

No threads means no locks and no races, and every event is handled in a clear order.

### 3.3 State machine (`process_packet`)
```
client: Closed --connect--> SynSent --SYN-ACK--> Established
server: Listen --SYN--> SynRcvd --ACK--> Established
then:   Established --our FIN--> FinWait1 --ack--> FinWait2 --peer FIN--> Done
        Established --peer FIN--> CloseWait --our FIN--> LastAck --ack--> Done
        (both FINs crossing: FinWait1 --peer FIN--> Closing --ack--> Done)
```
- In `Listen` we accept only a plain SYN to our port. We remember the peer and **reply
  from the address the SYN was sent to** (Part D requirement).
- In every other state, packets must match the four-tuple (T5) before they are even logged.
- RST in `SynSent` is believed only if it acknowledges our SYN ("connection refused"). In
  `SynRcvd` it sends the server back to `Listen`. Otherwise the connection is aborted (T8).
- A repeated SYN-ACK after we're established means our ACK was lost, so we resend it.

### 3.4 Sending (`try_send`, `handle_ack`, `on_timer`)
- `snd_buf_` holds every byte queued. Offsets `snd_una_ ≤ snd_nxt_ ≤ snd_max_` index into it.
- `try_send` sends segments of `min(mss, remaining)` while
  `flight + len ≤ min(cwnd, peer window)` (T10). If the window is smaller than one segment
  and nothing is in flight, it sends what fits (avoids a deadlock).
- The FIN is sent **only after all data is acknowledged**. That costs one RTT but means the
  2-second FIN wait (T9) never cuts off data still being retransmitted.
- `handle_ack`: a new cumulative ACK moves `snd_una_`, takes an RTT sample if the timed
  segment is covered (Karn), restarts or stops the timer, and grows `cwnd`. A duplicate ACK
  (same number, no data, same window, data outstanding, per RFC 5681) is counted.
- Byte counting (RFC 3465), added after the Piazza fairness tests: slow start grows by
  `min(bytes acked, 2 MSS)` per ACK; congestion avoidance adds acked bytes to `bytes_acked_`
  and adds 1 MSS each time it reaches cwnd. So the growth no longer depends on how many ACKs
  arrive (a Linux receiver ACKs only every second segment). See `09_report_evidence.md` §5.
- Limited Transmit: in `try_send`, after the 1st/2nd duplicate ACK the window is
  `cwnd + dupacks × MSS` (new data only, never in recovery). `cwnd` itself doesn't change.
- `on_timer` (RTO): ssthresh = flight/2, cwnd = 1 MSS, RTO doubled (max 1 s), and
  `snd_nxt_ = snd_una_`: resend from the first unacknowledged byte ("go back"). Segments the
  receiver already buffered just produce a big cumulative ACK, and `snd_nxt_` jumps ahead.
- Nothing acked for 10 s → `fail("no acknowledgement for 10 s")` (T10).

### 3.5 Receiving (`handle_data`)
- Works out where the segment starts relative to `rcv_nxt` (signed difference, so
  wrap-around is safe), keeps only the new part inside our 65535-byte window, and either
  delivers it (in order) or stores it in `out_of_order_`: a `std::map<offset, bytes>`,
  sorted by offset (T12).
- Then it moves every buffered piece that is now in order to the application buffer.
- A FIN is accepted once all data before it has arrived.
- Sends an ACK for every segment (T11). We always advertise a window of 65535 (T11).

### 3.6 Two real-world complications we hit, and how they're handled
**(a) Checksum offload.** In the laptop test, packets crossing virtual cables (veth)
carried an unfinished TCP checksum, because Linux expects the network card to fill it in.
Observation O2 below shows tcpdump reporting it. Real NICs (and VirtualBox's) do fill it
in, so the test harness turns that offload off (`ethtool -K … tx off`) to behave like real
hardware. **The code stays strict.**

**(b) GRO, generic receive offload.** Linux, by default, may **merge** several
consecutive segments of a flow into one big packet before our raw socket sees it. That's a
real effect on the VMs too. The kernel verifies each original segment's checksum and then
leaves only the pseudo-header sum in the merged packet's checksum field. Strict checking
dropped all such packets and downloads stalled (O3). We accept a packet with a "wrong"
checksum **only** if:
- its payload is **larger than 1460**, our MSS, so it can't have come over the wire as one
  segment, **and**
- its checksum field is **exactly** the pseudo-header sum (what the kernel leaves after GRO).

Every normal-sized packet must still have a fully correct checksum, so a corrupted packet
from the wire is still dropped (T4). (`is_gro_merged` in `packet.cpp`.) The same merge also
means one received packet may stand for several segments. So for a packet that doesn't
advance `rcv_nxt` (a duplicate or out-of-order one), we send **one duplicate ACK per
original segment** (ceil(len/1460)), exactly what the sender would have got without the
merge (O7).

---

## 4. Testing method
All tests run on the laptop in the 4-namespace copy of the topology (see Part A notes),
with veth offloads set to behave like real NICs (checksums on the wire, GRO on).
- `tests/partBE_netns.sh`: 86 automatic checks (Parts B–E + loss/reordering).
- `tests/fairness_netns.sh`: the T14 fairness experiment.
- Each was run several times. All 86 checks passed in every run after the final changes,
  and also with the code built with AddressSanitizer/UndefinedBehaviorSanitizer (which
  catch memory errors and undefined behaviour at run time).

`tc netem`, used for the loss tests, is a Linux queueing discipline that simulates a bad
network on an interface: `tc qdisc add dev r2-d root netem delay 5ms loss 5% reorder 25% 50%`
adds 5 ms delay, drops 5% of packets, and sends 25% of packets immediately (ahead of
delayed ones), which reorders them.

---

## 5. Observations and reasoning

### O1. A complete connection in our log (client downloading index.html from python3 -m http.server)
```
SEND 10.10.1.10:62878 > 10.10.3.10:8000 ttl=64 id=38345 seq=1896368421 ack=0 flags=0x02 win=65535 len=0 mss=1460
RECV 10.10.3.10:8000 > 10.10.1.10:62878 ttl=63 id=0 seq=358096243 ack=1896368422 flags=0x12 win=64240 len=0 mss=1460
SEND 10.10.1.10:62878 > 10.10.3.10:8000 ttl=64 id=38346 seq=1896368422 ack=358096244 flags=0x10 win=65535 len=0 mss=-
SEND ... seq=1896368422 ack=358096244 flags=0x18 win=65535 len=110 mss=-        ← HTTP request
RECV ... seq=358096244 ack=1896368532 flags=0x10 win=64130 len=0 mss=-          ← server ACKs it
RECV ... seq=358096244 ack=1896368532 flags=0x18 win=64130 len=185 mss=-        ← response head
SEND ... seq=1896368532 ack=358096429 flags=0x10 ...
RECV ... seq=358096429 ack=1896368532 flags=0x19 win=64130 len=52 mss=-         ← body + FIN
SEND ... seq=1896368532 ack=358096482 flags=0x10 ...                            ← ACK of FIN
SEND ... seq=1896368532 ack=358096482 flags=0x11 ...                            ← our FIN
RECV ... seq=358096482 ack=1896368533 flags=0x10 ...                            ← ACK of our FIN
```
Reasoning, line by line:
- **SYN** (0x02) with a random ISN, `ack=0`, `mss=1460`, window 65535. The SYN-ACK
  (0x12) acks **ISN+1**, because the SYN used one sequence number.
- The third packet (0x10 = ACK) has seq = ISN+1 and ack = server ISN+1, and **no** MSS
  option (T3).
- Request: `len=110`, flags 0x18 = PSH+ACK. The server's ACK is 1896368422 + 110 = 1896368532 ✓.
- Response head of 185 bytes, then 52 body bytes **with FIN** (0x19 = FIN+PSH+ACK).
  We ACK 358096429 + 52 + **1** = 358096482: the extra 1 is the FIN.
- Then we send our own FIN (0x11). The server acks 1896368533 (+1 for our FIN). Done: T9.
- **TTL = 63** on received packets: the server's packets went server → r2 → client, one
  router. That's direct evidence of the asymmetric return path from Part A (client →
  server takes two routers).
- **id=0** on the server's SYN-ACK and last ACK: Linux sets IP id 0 on packets with
  "Don't Fragment" where no ID is needed. Our own SEND lines never use 0 (T1).
- **win=64240** from Linux = 44 × 1460: the kernel rounds its window to whole segments.

### O2. Checksum offload on virtual cables (found in the first test)
tcpdump on the server side:
```
10.10.3.10.8000 > 10.10.1.10.62599: Flags [S.], cksum 0x1846 (incorrect -> 0x3093)
```
and our client kept retransmitting its SYN: 8 SYNs, 1 s apart, then gave up with
`connection timed out` after 8 s. **Reasoning:** 0x1846 is exactly the pseudo-header sum
(0x0a0a+0x030a+0x0a0a+0x010a+6+24 = 0x1846). Linux left the rest to the "network card",
and a veth never does it. Our parser correctly dropped the packet (T4), and the handshake
retry logic (T7) behaved exactly as required. After making the test network behave like
real NICs, the handshake worked.

### O3. GRO merging, and the fix
With GRO on at the client, an observer on a raw socket counted, during one download:
```
{(payload>1460: False, 'valid'): 6, (payload>1460: True, 'pseudo-only'): 7}
```
Every merged packet had only the pseudo-header checksum, and the download stalled
(exit 124 = killed by `timeout`). After adding the narrow exception (§3.6b), a 2 MB
download received packets with `len=64240` and other large sizes, and the file matched.
**Reasoning:** see §3.6b. GRO packets can only be recognised by these two signs, and
every normal-sized packet is still fully checked.

### O4. Handshake retries and refusal (T7, T8)
- Unreachable address 10.10.3.99: 8 SYNs, 1 s apart, then exit 2 after **8 s** ✓ (≥6 s, ≤1 s apart).
- Port with no server: the server's kernel replies with RST+ACK (`flags=0x14 ... ack=ISN+1`).
  We abort at once: **exit 2 after 0.014 s** ✓ (T8).

### O5. Header rules checked automatically over every log line of the test run
| Check | Result |
|---|---|
| every line matches the §2.6 format (regular expression) | ✓ |
| IP id never 0 in our packets (T1) | ✓ |
| SYN/SYN-ACK carry `mss=1460`, nothing else does (T3) | ✓ |
| no data segment over 1460 bytes (T3) | ✓ |
| window always 65535 (T11) | ✓ |
| client ports all in 61000–65535 (T13) | ✓ |
| a different random ISN for every connection (T6) | ✓ |

### O6. Loss and reordering: a lost segment, seen from **both** ends of one connection
Setup: 5% loss, 5 ms delay, 25% reordering on both routers. Our client downloading 3 MB
from our server. Server log (sender):
```
SEND seq=1886449087 len=1460
SEND seq=1886450547 len=1460      ← this one gets LOST
SEND seq=1886452007 len=1460
RECV ack=1886450547               ← new ACK (everything before the lost one)
SEND seq=1886453467 len=1460
SEND seq=1886454927 len=1460
SEND seq=1886456387 len=1460
RECV ack=1886450547               ← duplicate
RECV ack=1886450547               ← duplicate
SEND seq=1886450547 len=1460      ← RETRANSMISSION of the lost segment
RECV ack=1886457847               ← jumps over everything buffered at the receiver
```
Client log (receiver), the same moment:
```
RECV seq=1886447627 len=2920      → SEND ack=1886450547   (in order)
RECV seq=1886452007 len=1460      → SEND ack=1886450547   (gap! kept in buffer, dup ACK)
RECV seq=1886453467 len=4380      → SEND ack=1886450547   (3 segments merged by GRO, kept)
RECV seq=1886450547 len=1460      → SEND ack=1886457847   (hole filled: all delivered)
```
**Reasoning:**
- The receiver **kept** the segments after the hole (T12). When the retransmission arrived,
  the ACK jumped by 7300 bytes = 5 segments at once (cumulative ACK), so nothing was resent
  needlessly.
- Here the sender saw only **2** duplicate ACKs, because three segments arrived as **one**
  GRO-merged 4380-byte packet. Fast retransmit needs 3, so this retransmission came from the
  **timeout** (RTO), the slower path. This is what led to the GRO dup-ACK fix (§3.6b, O7).
- Totals for that download: 2167 data segments sent, 112 retransmitted (≈5%, the loss
  rate, plus a few go-back resends after timeouts). File md5 matched.

### O7. Effect of one duplicate ACK per merged segment
Retransmissions in the loss test, classified by whether ≥3 duplicate ACKs came just before:

| Version | after ≥3 dup ACKs (fast retransmit) | other (timeout, go-back, partial ACK) |
|---|---|---|
| one ACK per received packet (run 1 / run 2) | 28 / 32 | 84 / 77 |
| one dup ACK per merged segment | **50** | 75 |

**Reasoning:** with the extra duplicate ACKs, the sender sees the same 3-dup-ACK signal it
would see without GRO, so more losses are repaired in about one RTT instead of waiting for
the 200 ms+ timeout. (Loss is random, so the numbers vary from run to run, but the
direction is consistent.) In-order packets still get a single ACK: repeating that ACK would
look like *false* duplicates and cause needless retransmissions.

### O8. Congestion control and fairness (T14)
Bottleneck: 10 Mbit/s, 10 ms delay, 30-packet queue on r2's Link D interface (every
server → client packet crosses it). 20-second runs. "ours" = our client downloading from
our server (so **our** congestion control decides the rate). "curl" = curl downloading
from python3 -m http.server (Linux TCP, CUBIC).
```
== 1. each alone (link = 10 Mbit/s) ==
  ours_alone   9.38 Mbit/s
  curl_alone   9.54 Mbit/s
== 2. one of ours + one curl, together ==
  ours1      4.61 Mbit/s
  curl1      4.95 Mbit/s      Jain index 0.999
== 3. two of ours + two curl, together ==
  ours1      2.41 Mbit/s
  ours2      2.39 Mbit/s
  curl1      2.75 Mbit/s
  curl2      2.01 Mbit/s      Jain index 0.988
```
A second run, after the duplicate-ACK change of O7, gave the same picture:
alone 9.39 / 9.54; together 4.50 vs 5.07 (Jain 0.996); four flows 2.41 / 2.17 / 2.43 / 2.56
(Jain 0.997).

(Jain's fairness index = (Σx)² / (n·Σx²). 1.0 = perfectly equal shares, 1/n = one flow takes everything.)

**Reasoning:**
- **Alone, ours fills the link (9.4 of 10 Mbit/s):** slow start finds the capacity
  quickly, and congestion avoidance keeps probing ("grow while there is spare capacity").
  The small gap to 10 is header overhead and the halving after each queue overflow.
- **Together, ≈ equal shares:** both flows react to the same queue overflows (loss) by
  halving, and grow by about 1 MSS per RTT. That's the AIMD convergence argument from §2.10.
  Linux uses CUBIC, not Reno, but at this small bandwidth×delay product CUBIC runs in its
  "TCP-friendly" mode and behaves like Reno, which is why the shares match so well.
- **Why the queue is 30 packets:** our receiver advertises a fixed 64 KB window (T11, no
  window scaling). If the queue were much bigger than ~64 KB, our flow would hit its
  *receive window* limit before it ever saw a loss, while Linux (window scaling) could keep
  growing. The test would then measure flow control, not congestion control. With 30
  packets (≈ 44 KB) plus the ≈12 KB in flight on the wire, both flows are limited by
  losses, i.e. by congestion control. Mention this limitation in the report.
- Several flows of each kind (test 3) still split the link about equally, as T14 asks.
- After adding Limited Transmit (O9) the laptop numbers stayed fair: 5.15 vs 4.42 (Jain
  0.994); four flows 2.26 / 2.81 / 2.02 / 2.47 (Jain 0.985).
- **On the real VMs** (same 10 Mbit/s, 10 ms, 30-packet bottleneck on r2's Link D, one of
  ours vs one curl, 20 s, three runs): ours 3.77 / 4.23 / 4.10 vs curl 5.70 / 5.26 / 5.39 Mbit/s,
  Jain 0.960 / 0.988 / 0.982. Roughly equal, with ours a little lower. Likely reasons: the VMs
  have a single CPU, and our TCP runs in user space and writes every packet to its log with a
  flush. The competing Linux sender uses CUBIC, which is slightly more aggressive than Reno.

### O9. Too many timeouts under loss, and Limited Transmit (found by testing on the real VMs)
Under 5% loss + 25% reordering, a 5 MB download where **our** TCP sends was much slower than
when Linux sends (VMs: 31.5 s and 43.2 s vs 19.2 s). An instrumented build (counters in
`on_timer` / `on_dup_ack`, not kept in the code), 5% loss only, our client ← our server:
```
before:  102 timeouts, 79 fast retransmits     (40.1 s)
         most timeouts with only 2-6 segments in flight and 0-2 duplicate ACKs
after:    30 timeouts, 137 fast retransmits    (19.2 s)    ← with Limited Transmit
```
**Reasoning:** with 5% loss, Reno's window stays small (≈ √(1.5/p) ≈ 5 segments on
average), so after a loss there are often fewer than 3 later segments to generate the 3
duplicate ACKs, and the 200 ms timer has to fire. On a ~10 ms path that leaves the link idle
for 20 RTTs each time. Limited Transmit sends one new segment per early duplicate ACK, which
brings in the missing duplicates. The remaining timeouts mostly have **zero** duplicate ACKs
(every later segment, or all their ACKs, was lost too), which only the timer can repair.
Linux without SACK (we don't negotiate SACK) is in the same position.

Times for 5 MB where our TCP sends (laptop topology; netem on both routers):
| Condition | our client ← our server | curl ← our server |
|---|---|---|
| clean | 1.0 s | 1.0 s |
| 5% loss | 43.1 → **19.5 s** | 64.8 → **27.0 s** |
| 25% reordering | 3.1 → 3.6 s | 4.3 → 3.9 s |
| loss + reordering | 28.1 → **14.0 s** | 54.8 → **27.5 s** |

and on the **real VMs** (loss + reordering): our client ← our server 31.5 → **17.3 s**,
curl ← our server 43.2 → **29.7 s** (Linux sending to our client: 19.2 / 20.3 s).
All transfers were byte-for-byte correct before and after. This was a speed problem, not
a correctness problem. All 86 laptop checks and the fairness test still pass.

---

## 6. Requirement checklist
| Req | Where | Evidence |
|---|---|---|
| T1 IP header + checksum, id ≠ 0 | `build_packet`, `transmit` | O1, O5 |
| T2 TCP header + checksum | `build_packet` | handshakes with Linux succeed (Linux drops bad checksums) |
| T3 only MSS=1460 in SYN/SYN-ACK; ≤ min(1460, peer MSS) | `transmit(…, with_mss)`, `mss_` | O1, O5 |
| T4 verify checksums, drop bad; peer MSS, ignore other options | `parse_packet`, `parse_tcp_options` | O2, O3 |
| T5 only our connection | `process_packet` four-tuple check | many flows share the raw socket in O8 |
| T6 random ISN | `random_u32()` | O5 |
| T7 SYN/SYN-ACK every 1 s, ≥ 6 s | `on_timer` (`kHandshakeRetry`, `kHandshakeGiveUp`) | O4 |
| T8 abort on RST | `process_packet` | O4 |
| T9 ACK peer FIN; retransmit FIN; ≤ 2 s | `handle_data`, `close` | O1 |
| T10 window = min(cwnd, rwnd); cumulative ACKs; RTO ≤ 1 s; give up after 10 s | `try_send`, `handle_ack`, `on_timer`, `update_rtt` | O6, O9 |
| T11 in-order exactly once; ACK every segment; window 65535 | `handle_data` | O5, O6, md5 checks |
| T12 keep out-of-order segments | `out_of_order_` | O6 |
| T13 client port 61000–65535; server -p | `connect`, `accept` | O5 |
| T14 Reno-style congestion control, fair | `on_new_ack`, `on_dup_ack`, `on_timer` | O8 |

## 7. Likely viva questions (with short answers)
- *Why IP_HDRINCL?* So we build the IP header ourselves (§6.2), otherwise the kernel does it.
- *What happens without the iptables rule?* The kernel's TCP answers our peer with RSTs
  and every connection dies right after the SYN-ACK.
- *Why does a SYN consume a sequence number?* So it can be acknowledged reliably (ACK = ISN+1).
- *How do you detect a lost packet?* Timer (RTO) or 3 duplicate ACKs.
- *Why 3 duplicate ACKs, not 1?* Reordering also causes 1–2 duplicates. 3 is the standard
  threshold that separates "reordered" from "lost".
- *What is Limited Transmit and why did you add it?* O9: in small windows a loss can't
  produce 3 duplicate ACKs, so it waits for the timeout. Sending one new segment per early
  duplicate ACK fixes that. It doesn't increase cwnd, so it isn't more aggressive (fairness
  unchanged). It halved transfer times under 5% loss.
- *Why halve cwnd on loss but add only 1 MSS per RTT?* AIMD: it's what makes flows converge
  to a fair share and keeps the network stable.
- *Flow control vs congestion control?* rwnd protects the receiver, cwnd protects the network.
  The sender uses the minimum of the two.
- *What is Karn's algorithm?* Don't take RTT samples from retransmitted segments (it's
  ambiguous which copy was acked).
- *What is GRO and why did it matter?* See §3.6b and O3.
- *Why 64-bit offsets internally?* No wrap-around anywhere except at the conversion to the
  32-bit wire values, where a signed difference handles it.

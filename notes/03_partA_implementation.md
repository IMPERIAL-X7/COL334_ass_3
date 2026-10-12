# Part A — Implementation, Observations and Reasoning

Theory and derivation: see `02_partA_network.md`. This file covers **what was built, how
it was tested, what was observed, and why**.

Files:
- `netcfg/client.sh`, `netcfg/r1.sh`, `netcfg/r2.sh`, `netcfg/server.sh` (submitted)
- `tests/partA_netns.sh` (not submitted): rebuilds the 4-VM topology on one Linux
  machine using network namespaces, runs the four scripts, and checks every requirement.

---

## 1. Implementation

### 1.1 Common structure of every script
```bash
#!/bin/bash
set -e                       # stop at the first failing command, so errors aren't hidden
[ "$#" -ne N ] && usage      # wrong argument count → exit 1
sysctl -w net.ipv4.ip_forward=0|1
ip addr add <addr>/<len> dev "$IF";  ip link set "$IF" up     # per interface
ip route add <prefix> via <gw> dev "$IF"                      # non-connected routes
sysctl -w net.ipv4.conf."$IF".rp_filter=2                     # only where needed
```
Design choices and why:

| Choice | Reason |
|---|---|
| Only `ip` and `sysctl` | §1.4 rule. |
| Interfaces only via `$1..$3`, always quoted | §1.4 rule. Quoting is defensive (names never contain spaces in practice). |
| Address before `link up`, routes **after** `link up` | A route `via G` is only accepted if G is on a subnet that is connected and up. Otherwise you get `Error: Nexthop has invalid gateway`. |
| `ip_forward` set explicitly even on hosts | A4 must hold no matter what the image's default is. Ubuntu's default is 0, but don't rely on it. |
| `dev "$IF"` on every route | Not strictly needed (the kernel can infer it from the gateway), but it makes the script self-documenting and pins the route to the right interface. |
| `rp_filter` changed **per interface**, never `conf.all` | The effective value is `max(all, iface)`. With `all = 1`, setting one interface to 2 makes only that interface loose. Leaving `all` alone also respects "don't touch other interfaces". |
| No `ip addr flush` or `ip route flush` | The machine starts clean (§1.4), and a flush might affect other interfaces. |

### 1.2 Per-machine configuration

| Machine | ip_forward | Routes added | rp_filter |
|---|---|---|---|
| client | 0 | `10.10.2.0/24` and `10.10.3.0/24` via `10.10.1.1` | IF_D = 2 (loose) |
| r1 | 1 | `default via 10.10.2.2` (the only one, A5) | all strict |
| r2 | 1 | `10.10.1.10/32 via 10.10.4.2`, `10.10.1.0/24 via 10.10.2.1` (no default, A6) | IF_B = 2 (loose) |
| server | 0 | `default via 10.10.3.1` | strict |

**Why explicit routes on the client instead of a default?** A default via r1 would also
satisfy A1/A2. Explicit routes are more precise: the client only claims to reach the
networks that actually exist. Either is defensible in the viva.
**Why a default on the server?** It has a single exit (r2), so a default is the simplest
correct answer. A6 restricts only r2.

---

## 2. How it was tested

The VMs weren't ready yet, so I rebuilt the exact topology on a laptop with **network
namespaces**. Each namespace has its own interfaces, routing table and sysctls, so it
behaves like a separate machine. Four `veth` pairs act as the four internal networks:

```
client[cli-a]──LAN A──[r1-a]r1[r1-b]──LAN B──[r2-b]r2[r2-c]──LAN C──[srv-c]server
client[cli-d]────────────── Link D ──────────[r2-d]r2
```
The starting state copies §1.5: every `rp_filter = 1`, all interfaces down with no
address. Then each script runs inside its namespace with the veth names as arguments.

Run it yourself (no root needed, because it uses a user namespace):
```
unshare -Urnm --propagation private bash tests/partA_netns.sh netcfg
```
On the real VMs you run the same checks by hand (and screenshot them for the report).

---

## 3. Observations and reasoning

### O1. Resulting routing tables (supports A5, A6)
```
client:  10.10.1.0/24 dev cli-a proto kernel scope link src 10.10.1.10
         10.10.2.0/24 via 10.10.1.1 dev cli-a
         10.10.3.0/24 via 10.10.1.1 dev cli-a
         10.10.4.0/30 dev cli-d proto kernel scope link src 10.10.4.2
r1:      default via 10.10.2.2 dev r1-b
         10.10.1.0/24 dev r1-a proto kernel scope link ...
         10.10.2.0/24 dev r1-b proto kernel scope link ...
r2:      10.10.1.0/24 via 10.10.2.1 dev r2-b
         10.10.1.10 via 10.10.4.2 dev r2-d
         10.10.2.0/24, 10.10.3.0/24, 10.10.4.0/30  (proto kernel)
server:  default via 10.10.3.1 dev srv-c
         10.10.3.0/24 dev srv-c proto kernel ...
```
**Reasoning:** the `proto kernel scope link` routes were added automatically when each
address was assigned. I didn't write them. r1 has exactly one extra route (the default),
which satisfies A5. r2 has no `default` line, which satisfies A6. `10.10.1.10` without a
`/len` is how `ip` prints a `/32`.

### O2. Full reachability (A1)
```
client: 10.10.1.10=ok 10.10.1.1=ok 10.10.2.1=ok 10.10.2.2=ok 10.10.3.1=ok 10.10.3.10=ok
r1:     ... all ok
r2:     ... all ok
server: ... all ok
client -> 10.10.4.1 ok,   r2 -> 10.10.4.2 ok
```
**Reasoning:** every machine has a route (connected or static) to every LAN, and every
router on the way has one back. The most interesting case is **server → 10.10.1.1 (r1)**:
r2 matches `10.10.1.0/24 via r1`, not the `/32` (which only matches .10), so the packet
goes to r1 and not to the client.

### O3. Route lookups show longest-prefix match
```
client$ ip route get 10.10.3.10  →  via 10.10.1.1 dev cli-a src 10.10.1.10
r2$     ip route get 10.10.1.10  →  via 10.10.4.2 dev r2-d  src 10.10.4.1
r2$     ip route get 10.10.1.1   →  via 10.10.2.1 dev r2-b  src 10.10.2.2
```
**Reasoning:** both 10.10.1.10 and 10.10.1.1 match r2's `10.10.1.0/24`, but only .10 also
matches the `/32`, and the more specific prefix wins. The `src` field also shows which
source address the machine would use. That becomes important in O5.

### O4. Paths are really asymmetric (A2, A3)
Test: 20 pings client → server, while reading interface packet counters.
```
r1 IF_B tx +21     → the 20 echo requests went client → r1 → r2   (+1 is an ARP)
r2 IF_D tx +20     → the 20 echo replies went r2 → client over Link D
```
A packet capture on r2's Link D interface during 5 pings showed:
```
6a:32:.. (r2) > 8e:fd:.. (client)  10.10.3.10 > 10.10.1.10: ICMP echo reply, seq 1..5
8e:fd:.. (client) > ...            only ARP replies and IPv6 link-local chatter
```
**Reasoning:** the client's route for 10.10.3.0/24 points to r1, so requests never use
Link D. The server's default sends replies to r2, and r2's `/32` sends them over Link D.
No IPv4 packet goes client → r2 on Link D.

The extra received packets on Link D (the counter is sometimes +2) are **IPv6 link-local
traffic** (neighbour solicitation, multicast listener reports, router solicitations)
plus ARP. Linux enables IPv6 on every interface automatically. It doesn't affect any IPv4
requirement, and IPv6 is out of scope (§2.7). You'll see the same packets in Wireshark
on the VMs.

### O5. Traceroutes (needed for report R2)
```
client$ traceroute -n 10.10.3.10          server$ traceroute -n 10.10.1.10
 1  10.10.1.1   (r1)                        1  10.10.3.1   (r2)
 2  10.10.4.1   (r2!)                       2  10.10.1.10  (client)
 3  10.10.3.10  (server)
```
**Reasoning, hop by hop:**
- How traceroute works: it sends probes with TTL = 1, 2, 3, … Each router that decrements
  the TTL to 0 drops the probe and sends back an ICMP *Time Exceeded*. The final
  destination answers with ICMP *Port Unreachable* (traceroute uses unlikely UDP ports).
- **Client hop 1 = 10.10.1.1:** r1's ICMP goes back to 10.10.1.10 through r1-a (LAN A), so
  its source is r1's LAN A address.
- **Client hop 2 = 10.10.4.1, not 10.10.2.2:** the probe *entered* r2 on LAN B (10.10.2.2).
  But by default (`icmp_errors_use_inbound_ifaddr = 0`) Linux sets the ICMP source to the
  address of the **outgoing interface toward the original sender**. r2's route to
  10.10.1.10 is the `/32` over Link D, so the ICMP leaves via r2-d with source 10.10.4.1.
  This is the forward path showing up together with the asymmetric return path.
- **Client hop 3 = server.** Total: 3 hops, because the path is client → r1 → r2 → server.
- **Server hop 1 = 10.10.3.1:** r2's ICMP back to the server leaves via LAN C.
- **Server hop 2 = client:** server → r2 → client over Link D is only 2 hops. The client's
  Port Unreachable goes back via r1, but traceroute only shows the forward path.
- **Why the two directions differ:** each direction is decided by the routing table of the
  machine *sending* that direction (client and r1 forwards; server and r2 backwards).

If hop 2 shows `* * *`, the client's IF_D is still strict and is dropping r2's ICMP
(source 10.10.4.1 is fine there, but see O6 for the server's packets).

### O6. Negative tests: each special setting is really needed
I removed each special setting one at a time and repeated the client → server ping:

| Change | Result | Why |
|---|---|---|
| client IF_D rp_filter 2 → 1 | 100% loss | Reply from 10.10.3.10 arrives on IF_D, but the client's route back to 10.10.3.10 is via IF_A. Strict mode drops it as a possible spoof. |
| r2 IF_B rp_filter 2 → 1 | 100% loss | Request from 10.10.1.10 arrives on IF_B (via r1), but r2's route back to 10.10.1.10 is via IF_D, so it's dropped before forwarding. |
| r2: drop the `/32`, send all of `10.10.1.0/24` via the client | server → 10.10.1.1 gives 100% loss | Packets for r1's LAN A address get delivered to the client, which is a host (`ip_forward = 0`, A4), so it drops them. A1 fails. |

**Reasoning (R3 in the report):** these show the rp_filter choice is **minimal**. Strict
mode stays on every interface except the two where asymmetric routing makes a valid packet
arrive on the "wrong" interface. r1 and the server are fully strict, as A7 requires.
**Loose (2) rather than off (0)** keeps some protection: a packet whose source isn't
reachable at all is still dropped.

### O7. Final sysctl state
```
client: ip_forward=0  all=1 cli-a=1 cli-d=2 default=1
r1:     ip_forward=1  all=1 r1-a=1 r1-b=1
r2:     ip_forward=1  all=1 r2-b=2 r2-c=1 r2-d=1
server: ip_forward=0  all=1 srv-c=1
```
This matches A4 and A7.

---

## 4. Requirement checklist

| Req | Satisfied by | Evidence |
|---|---|---|
| A1 | routes on all 4 machines | O2 |
| A2 | client: B, C via r1 | O4, O5 (client traceroute 3 hops) |
| A3 | server default → r2; r2 `/32` via Link D | O4, O5 (server traceroute 2 hops) |
| A4 | `ip_forward` 0 on hosts, 1 on routers | O6 row 3, O7 |
| A5 | r1: only `default via 10.10.2.2` | O1 |
| A6 | r2: no default | O1 |
| A7 | loose only on client IF_D and r2 IF_B | O6, O7 |
| A8 | only `ip`/`sysctl`, static | the scripts |

## 5. Likely viva questions
- *Why a /32 on r2?* (O2/O6 row 3: longest-prefix match keeps r1's .1 reachable.)
- *What would break if r2 had a default route?* Nothing functionally, but A6 forbids it.
  The point is to force you to think about each route.
- *Why loose instead of 0?* (O6 reasoning.)
- *Why is r2 shown as 10.10.4.1?* (O5, ICMP source-address selection.)
- *What does rp_filter protect against?* IP source-address spoofing. A packet claiming to
  come from a network that sits behind a different interface is suspicious.
- *What does the effective value `max(all, iface)` imply?* You can't make one interface
  *stricter* than `all` by lowering `all`, and setting one interface to 2 overrides `all = 1`.

## 6. Doing it on the VMs (for R1–R3 screenshots)
1. Boot each VM with interfaces down. Check that `sysctl -a | grep rp_filter` shows 1 everywhere.
2. `ip -br link` to find the names (match them to adapters by MAC), then:
   `sudo ./netcfg/client.sh enp0s3 enp0s8`, and so on.
3. Screenshot `ip -br addr`, `ip route`, the rp_filter sysctls, and both traceroutes.

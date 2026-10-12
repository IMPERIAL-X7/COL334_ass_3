# Part A — The Network: Theory and Design

## 1. Picture with interface roles

```
             LAN A 10.10.1.0/24        LAN B 10.10.2.0/24        LAN C 10.10.3.0/24
 client ─────────────────────── r1 ─────────────────────── r2 ─────────────────────── server
 .10 (IF_A)                .1 (IF_A)  .1 (IF_B)        .2 (IF_B)  .1 (IF_C)              .10 (IF_C)
   │                                                        │
   └──────────────── Link D 10.10.4.0/30 ───────────────────┘
 .2 (IF_D)                                               .1 (IF_D)
```

Forward path (A2):  client → r1 → r2 → server
Return path  (A3):  server → r2 → client (over D)

---

## 2. Theory you need

### 2.1 Connected routes come for free
`ip addr add 10.10.1.10/24 dev X` plus `ip link set X up` makes the kernel add
`10.10.1.0/24 dev X proto kernel scope link`. You never write routes for subnets a machine
is attached to. You only add routes to subnets that are **not** attached.

### 2.2 Longest-prefix match
For each packet the kernel picks the route whose prefix matches the most leading bits of
the destination. So `10.10.1.10/32` wins over `10.10.1.0/24`, which wins over
`default` (`0.0.0.0/0`). This is the key to requirement A3. See §3.3.

### 2.3 Hosts vs routers (A4)
`net.ipv4.ip_forward` decides whether a machine forwards packets that are *not addressed
to it*. Routers need 1. Hosts need 0. Ubuntu's default is 0, but set it explicitly so the
script doesn't depend on the default.

### 2.4 Reverse-path filtering (A7). The hard part.
When a packet arrives on interface X with source S, the kernel does a reverse route
lookup: "if I sent a packet *to* S, which interface would I use?"
- `rp_filter = 1` (strict): drop the packet unless that interface is **X**.
- `rp_filter = 2` (loose): drop it only if S is not reachable through **any** interface.
- `rp_filter = 0`: no check.

The effective value for interface X is **`max(conf.all.rp_filter, conf.X.rp_filter)`**.
Because of that, starting from `all = 1`, setting a single interface to 2 makes *that
interface* loose while everything else stays strict. You don't have to touch `all`.

**Why it matters here:** routing is asymmetric. Packets from 10.10.3.10 arrive at the
client on **IF_D**, but the client's own route back to 10.10.3.10 goes out of **IF_A**
(via r1). Strict mode would silently drop every reply from the server. The same issue
appears on r2 (see §3.4).

### 2.5 Which address does a router use for ICMP errors? (needed for R2)
When a router sends ICMP Time Exceeded (this is what traceroute shows), Linux by default
(`icmp_errors_use_inbound_ifaddr = 0`) uses the address of **the interface the ICMP
leaves through**, not the one the probe arrived on. Keep this in mind for §5.

---

## 3. Deriving each machine's configuration

Go through the requirements and ask, for each machine, "how does it reach each subnet?"

### 3.1 client (host)
| Destination | How | Why |
|---|---|---|
| 10.10.1.0/24 (A) | connected | — |
| 10.10.4.0/30 (D) | connected | — |
| 10.10.2.0/24 (B) | via 10.10.1.1 (r1) | A1 |
| 10.10.3.0/24 (C) | via 10.10.1.1 (r1) | **A2**: must go via r1, *not* D |

(A single `default via 10.10.1.1` would also be correct. Pick one and be ready to justify it.)
- `ip_forward = 0` (A4).
- rp_filter: IF_D must be **loose (2)**, because replies from LANs B and C arrive on D but
  the route back to them points to IF_A. IF_A can stay strict.

### 3.2 r1 (router)
- A5 says one route to everything non-attached, and nothing else. So: **`default via 10.10.2.2`**.
- `ip_forward = 1`.
- rp_filter stays strict (A7). Check that it is never violated: everything r1 receives on
  IF_B has a source in B, C or D, and the route back is the default out of IF_B ✓.
  Everything on IF_A comes from LAN A, which is connected ✓.

### 3.3 r2 (router, no default route: A6)
Connected: B, C, D. It needs a route to LAN A. But traffic to the **client** (10.10.1.10)
must go over D (A3), while traffic to **r1's** 10.10.1.1 must *not* go over D. Otherwise
it would reach the client, which doesn't forward (A4), so r1's LAN A address would be
unreachable from r2 and the server, which breaks A1.

Use longest-prefix match:

| Destination | Route |
|---|---|
| 10.10.1.10/32 | via 10.10.4.2 (client, over D) |
| 10.10.1.0/24 | via 10.10.2.1 (r1) |

- `ip_forward = 1`.
- rp_filter: the client's packets (source 10.10.1.10) arrive on **IF_B** (via r1), but
  r2's route back to 10.10.1.10 is out of **IF_D**. Strict mode would drop the client's
  requests. So **IF_B must be loose (2)**. A7 allows this, since only r1 and the server
  must stay strict.

### 3.4 server (host)
- Route to A, B and D through r2: `default via 10.10.3.1` (or three explicit routes).
- `ip_forward = 0`. rp_filter stays strict. It has only one interface, so the check
  always passes.

### 3.5 Summary table
| Machine | forward | routes added | rp_filter changes |
|---|---|---|---|
| client | 0 | B, C via 10.10.1.1 | IF_D → 2 |
| r1 | 1 | default via 10.10.2.2 | none |
| r2 | 1 | 10.10.1.10/32 via 10.10.4.2; 10.10.1.0/24 via 10.10.2.1 | IF_B → 2 |
| server | 0 | default (or A, B, D) via 10.10.3.1 | none |

---

## 4. Script rules (from §1.4) and the commands you need

Rules: run once as root on a fresh boot, interfaces are **down** with no addresses, use
**only `ip` and `sysctl`**, take interface names from the arguments (`$1`, `$2`, …),
and don't touch any other interface.

Every script follows the same shape:
1. Read the interface names from the arguments. Use `set -e` so failures are visible.
2. Set `ip_forward`.
3. For each interface: `ip addr add <addr/prefix> dev <if>`, then `ip link set <if> up`.
4. `ip route add <prefix> via <gateway>` for each non-connected route. **Do this after
   the interfaces are up**, because the gateway must be reachable on a connected subnet
   or the kernel refuses with "Nexthop has invalid gateway".
5. `sysctl -w net.ipv4.conf.<if>.rp_filter=2` where needed.

Commands:
```
sysctl -w net.ipv4.ip_forward=<0|1>
ip addr add 10.10.X.Y/NN dev "$IF"
ip link set "$IF" up
ip route add 10.10.X.0/24 via 10.10.Y.Z
ip route add default via 10.10.Y.Z
sysctl -w net.ipv4.conf."$IF".rp_filter=2
```
Writing the four scripts from the summary table is your first task.

---

## 5. Expected verification results (use these to check yourself)

```
# on every machine: ping every address in Table 1 (except the client's D address from r1 and the server)
ip route get 10.10.3.10      # on client → "via 10.10.1.1 dev IF_A src 10.10.1.10"
ip route get 10.10.1.10      # on r2     → "via 10.10.4.2 dev IF_D"
ip route get 10.10.1.1       # on r2     → "via 10.10.2.1 dev IF_B"
```

**traceroute -n 10.10.3.10 (from the client):**
```
1  10.10.1.1     r1   (its ICMP goes back out IF_A, so source = 10.10.1.1)
2  10.10.4.1     r2!  (the probe arrived on 10.10.2.2, but r2's ICMP to 10.10.1.10
                       goes out IF_D, so source = 10.10.4.1, and it reaches the client
                       on IF_D, where loose rp_filter accepts it)
3  10.10.3.10    server
```
**traceroute -n 10.10.1.10 (from the server):**
```
1  10.10.3.1     r2 (ICMP goes back out IF_C)
2  10.10.1.10    client (reached over D, so only 2 hops)
```
That is exactly what R2 asks you to explain: the paths are asymmetric (3 hops vs 2), and
r2 shows up as **10.10.4.1** going forward because of the ICMP source-address rule
(§2.5). If you see `* * *` at hop 2 from the client, IF_D on the client is still strict.

---

## 6. VM setup checklist (do this before writing scripts)

1. Create one Ubuntu 22.04 server VM with a NAT adapter. Install:
   `tcpdump traceroute curl wget iptables python3 gcc make` (+ `tshark` if you like).
2. Disable automatic network configuration so interfaces boot **down without addresses**.
   Remove or empty the netplan YAML in `/etc/netplan/`, or set it to `dhcp4: false` with
   no addresses, then check after a reboot with `ip -br addr`.
3. Set rp_filter to 1 everywhere at boot. Ubuntu's `/etc/sysctl.d/10-network-security.conf`
   sets it to 2. Override it with a later file, e.g. `/etc/sysctl.d/99-rp.conf`:
   `net.ipv4.conf.all.rp_filter=1` and `net.ipv4.conf.default.rp_filter=1`.
   Check with `sysctl -a | grep rp_filter` after a reboot.
4. Clone it into 4 VMs (regenerate the MAC addresses) and set their hostnames.
5. Adapters (VirtualBox → *Internal Network*, with a distinct name per network):

   | VM | Adapter 1 | Adapter 2 | Adapter 3 |
   |---|---|---|---|
   | client | `lanA` | `linkD` | — |
   | r1 | `lanA` | `lanB` | — |
   | r2 | `lanB` | `lanC` | `linkD` |
   | server | `lanC` | — | — |

   Remove the NAT adapter afterwards. Find the interface names with `ip -br link`
   (e.g. `enp0s3`, `enp0s8`, `enp0s9`). Map them to adapters carefully, using the MAC
   addresses shown in VirtualBox.
6. Screenshot the adapter settings now (needed for report R1).

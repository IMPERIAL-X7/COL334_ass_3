# Networking From Zero (read this first)

This file assumes you know **nothing** about networks. Read it top to bottom once.
Everything in Part A (and the start of Part B) builds on it.

Reading order for all notes:
1. **this file:** the basic ideas and every command explained
2. `02_partA_network.md`: the Part A design (which routes, and why)
3. `03_partA_implementation.md`: what was built, the test results, and why they came out that way
4. `04_partB_tcp.md`: our own TCP (the biggest part)
5. `05_partC_http_client.md`: the HTTP client
6. `06_partD_http_server.md`: the HTTP server
7. `07_partE_and_vm_runbook.md`: client ↔ server, and a summary of the VM runbook
8. `08_vm_setup_step_by_step.md`: **exact steps** to build the 4 VMs and produce every report screenshot
9. `00_roadmap_and_prerequisites.md`: the overall plan and the reading list

---

## Part 1 — The big picture

### 1.1 What is this assignment about, in plain words?

When you open a website, three things happen:

1. **Your computer must find a path** to the website's computer, possibly through many
   machines in between. This is **routing**, and it is Part A.
2. **The data must arrive completely and in order**, even though the network sometimes
   loses or shuffles pieces. A protocol called **TCP** handles this. Normally the
   operating system does it for you. In Part B **you write TCP yourself**.
3. **Your browser and the web server must agree on what to say**: "give me
   /index.html" → "here it is, 5321 bytes". That language is **HTTP**. In Parts C and D
   you write an HTTP client (like a tiny `curl`) and an HTTP server (like a tiny website).

So the assignment rebuilds, by hand, the full stack that runs every time you load a web page:

```
 Part C/D   HTTP    "GET /index.html"              ← what to say
 Part B     TCP     reliable, ordered byte stream  ← make sure it all arrives
 Part B     IP      addressed packets              ← you even build these headers by hand
 Part A     routing which machine forwards where   ← make sure packets can travel
```

### 1.2 Why do it?
Normally all of this is hidden. Building it by hand teaches you:
- how a packet actually finds its way across several networks (**Part A**);
- what is actually inside a packet, byte by byte (**Part B**);
- how reliability is built on top of an unreliable network: retransmissions, ordering and
  acknowledgements (**Part B**);
- how TCP avoids overloading the network: congestion control (**Part B**);
- how HTTP messages are structured (**Parts C, D**).

### 1.3 The analogy we'll use: the postal system
| Network concept | Postal analogy |
|---|---|
| Packet | A letter |
| IP address | The address written on the envelope |
| Host | A house: it sends and receives letters but never passes others' letters on |
| Router | A post office: it receives letters and forwards them toward their destination |
| Routing table | The post office's rule book: "letters for city X → send to post office Y" |
| Network (LAN) | A street: everyone on it can hand letters to each other directly |

---

## Part 2 — The pieces

### 2.1 Machines and "interfaces"
An **interface** (also called a **network card** or **NIC**) is the socket where a
cable plugs into a machine. A machine can have several. Each interface connects
the machine to **one** network.

In our assignment:
- **client** has 2 interfaces: one on LAN A, one on Link D.
- **r1** has 2: LAN A and LAN B.
- **r2** has 3: LAN B, LAN C and Link D.
- **server** has 1: LAN C.

On Linux, interfaces have names like `enp0s3`, `enp0s8`, `eth0` or `wlan0` (Wi-Fi).
There is also a special one called `lo` (**loopback**), a fake interface that only talks
to the machine itself (address 127.0.0.1). We never touch `lo`.

### 2.2 Networks (LANs) and "Link D"
A **LAN** (Local Area Network) is a set of interfaces that can reach each other
**directly**, like all houses on one street. In real life that's a switch or Wi-Fi router.
In this assignment the networks are **virtual cables** created by VirtualBox (called
"internal networks"):

- LAN A: client + r1
- LAN B: r1 + r2
- LAN C: r2 + server
- Link D: client + r2. It's called a "link" rather than a LAN because only two machines
  are on it: a point-to-point connection.

### 2.3 Virtual machines (VMs)
A **VM** is a full computer simulated in software (VirtualBox). You'll run 4 of them on
your laptop, each running Ubuntu, so you get 4 "computers" without buying any hardware.

### 2.4 What is IPv4?
**IP** (Internet Protocol) is the addressing system of the Internet. **IPv4** is version 4,
the one almost everything still uses. An **IPv4 address** is a **32-bit number**. To make it
readable we split the 32 bits into 4 bytes (8 bits each) and write each byte in decimal,
separated by dots:

```
10.10.1.10   =   00001010 . 00001010 . 00000001 . 00001010
                 (10)       (10)       (1)        (10)
```
Each part is 0–255, because 8 bits can hold 256 values.

**Who has an IP address?** **Interfaces**, not machines. A machine with 2 interfaces
usually has 2 addresses. That's why the assignment's Table 1 lists addresses per
*(machine, interface)*:
- client: 10.10.1.10 (on LAN A) **and** 10.10.4.2 (on Link D)
- r1: 10.10.1.1 (LAN A) and 10.10.2.1 (LAN B)
- r2: 10.10.2.2 (LAN B), 10.10.3.1 (LAN C), 10.10.4.1 (Link D)
- server: 10.10.3.10 (LAN C)

An interface **with no address** can't send or receive IP packets. That's the
state the VMs start in, and Part A is about giving them addresses.

**IPv6** is the newer version, with 128-bit addresses like `fe80::d488:31ff:fed1:227d`.
Linux turns it on automatically. You'll see such addresses in outputs, but the assignment
doesn't use IPv6, so ignore them.

**Why 10.x.x.x?** Some ranges (10.0.0.0/8, 192.168.0.0/16, 172.16.0.0/12) are
**private**: reserved for internal networks and never used on the public Internet.
That's why your home Wi-Fi gives you something like 192.168.1.5.

### 2.5 What does "/24" mean? (prefix length, subnet)
An address is split into two parts:
- the **network part** (which street): the first N bits;
- the **host part** (which house on that street): the remaining 32 − N bits.

**`/N`** (called the **prefix length**, or CIDR notation) says how many leading bits are
the network part.

**10.10.1.10/24**: the first 24 bits (`10.10.1`) are the network, and the last 8 bits (`.10`)
are the host. So this interface is house number 10 on street "10.10.1". Every address
from 10.10.1.0 to 10.10.1.255 is on the same network, which is written **10.10.1.0/24**.

| Notation | Network bits | Host bits | Number of addresses | Example range |
|---|---|---|---|---|
| /0 | 0 | 32 | all 4 billion | "everything" (the **default route**) |
| /8 | 8 | 24 | 16,777,216 | 10.0.0.0 – 10.255.255.255 |
| /24 | 24 | 8 | 256 | 10.10.1.0 – 10.10.1.255 |
| /30 | 30 | 2 | 4 | 10.10.4.0 – 10.10.4.3 |
| /32 | 32 | 0 | 1 | exactly one address, e.g. 10.10.1.10 |

In every network, two addresses are reserved:
- the **first** (all host bits 0) is the **network address**, the street's name (10.10.1.0);
- the **last** (all host bits 1) is the **broadcast** address, meaning "everyone on this street" (10.10.1.255).

So a /24 has 254 usable addresses, and a **/30 has exactly 2 usable** (10.10.4.1 and
10.10.4.2). That's why Link D, which connects exactly two machines, is a /30: no waste.

You'll also see the old style **subnet mask**: /24 = `255.255.255.0` (24 one-bits followed
by 8 zero-bits). Same meaning, different notation.

**Worked check:** is 10.10.3.10 on the network 10.10.1.0/24? Compare the first 24 bits:
`10.10.3` ≠ `10.10.1`, so **no**. The client can't hand that packet over directly. It
needs a router.

### 2.6 Direct delivery vs going through a router
When a machine wants to send a packet to address X:
- **X is on one of my networks** (same street) → hand it over **directly** on that interface.
- **X is not** → hand it to a **router** (post office) on one of my networks, and let it
  deal with it. This router is called the **gateway** or **next hop**.

*(How "hand it over directly" works underneath: on a LAN, machines actually talk using
hardware addresses called **MAC addresses**, like `8e:fd:5b:15:e2:5e`. A small
protocol called **ARP** asks "who has 10.10.1.1?" and the owner replies "me, my MAC is …".
You saw ARP packets in the test capture. Linux does all of this automatically.)*

### 2.7 Hosts vs routers (forwarding)
When a packet arrives at a machine that is **not** addressed to it:
- a **host** throws it away;
- a **router** looks up its routing table and **forwards** it onward.

On Linux the only difference is one setting: `net.ipv4.ip_forward` (0 = host, 1 = router).
Requirement A4: client and server are hosts, r1 and r2 are routers.

### 2.8 Routes and the routing table
Every machine (hosts too) has a **routing table**: a list of rules, each saying
"for destinations in network N, send the packet out of interface I, optionally via
gateway G". One rule is called a **route**.

```
10.10.1.0/24 dev enp0s3                  ← "street 10.10.1 is directly on enp0s3"
10.10.3.0/24 via 10.10.1.1 dev enp0s3    ← "for street 10.10.3, give it to 10.10.1.1 (r1)"
default via 10.10.3.1                    ← "for anything else, give it to 10.10.3.1"
```

Three kinds of route:
1. **Connected route.** Created automatically when you give an interface an address.
   Giving the client 10.10.1.10/24 tells Linux "I am on street 10.10.1.0/24", so
   it adds `10.10.1.0/24 dev <that interface>`. In outputs these show `proto kernel`.
2. **Static route.** One you add by hand with `ip route add`. That's most of Part A
   (requirement A8 says only static: no automatic routing programs).
3. **Default route** = `0.0.0.0/0`. It matches **every** address, so it is the
   "everything else" rule. Like a small post office that sends everything it doesn't know
   to the central post office.

**Longest-prefix match (the rule for choosing a route).** If several routes match a
destination, Linux picks the **most specific one**, the one with the biggest /N.
Example: r2's table has
```
10.10.1.0/24 via 10.10.2.1   (r1)
10.10.1.10   via 10.10.4.2   (the client; no /N shown means /32)
```
- Destination 10.10.1.10: both match, /32 > /24, so it goes to the client over Link D.
- Destination 10.10.1.1: only the /24 matches, so it goes to r1.
Specific beats general, like "letters for 12 Baker Street go by courier, the rest of
London goes by normal post."

**Every router decides independently.** No machine knows the full path. Each one only
knows "next hop for destination X". The path is whatever you get by following these
next-hop decisions machine by machine.

### 2.9 A full trip: client pings server
`ping` sends a small "are you there?" packet (ICMP Echo Request) and waits for a reply (Echo Reply).

**Going (client → server), destination 10.10.3.10:**
1. **client** looks up its table: `10.10.3.0/24 via 10.10.1.1`. It sends the packet to r1 on LAN A.
2. **r1**: the packet isn't for me, and I'm a router. Table: `default via 10.10.2.2`, so it goes to r2 on LAN B.
3. **r2**: not for me. Table: 10.10.3.0/24 is connected (LAN C), so it hands it straight to the server.
4. **server**: it's for me. Reply.

**Coming back (server → client), destination 10.10.1.10:**
1. **server** table: `default via 10.10.3.1`, so it goes to r2.
2. **r2**: the `/32` route matches, so it goes **via 10.10.4.2 over Link D** to the client.
3. **client**: it's for me (10.10.1.10 is my address, even though it arrived on the Link D interface. Linux accepts packets for any of its addresses on any interface).

The return path is **different** from the outgoing one. That's called **asymmetric
routing**, and requirements A2 and A3 deliberately force it, to test whether you really
understand routing tables. It also causes the next problem.

### 2.10 Reverse-path filtering (rp_filter): an anti-spoofing check
Attackers can **spoof** packets: write a fake sender address on the envelope.
As a defence, Linux can check each arriving packet:

> "This packet says it's from S and arrived on interface X. If I wanted to send something
> **to** S, would I use interface X? If not, this looks fake, so drop it."

That check is **reverse-path filtering**, controlled by `rp_filter`:
- `0`: no check.
- `1` **strict**: the interface must be exactly the one I'd use to reach S.
- `2` **loose**: S just needs to be reachable through *some* interface.

**The problem:** with asymmetric routing, honest packets fail the strict check. The
server's reply (from 10.10.3.10) arrives at the client on **Link D**, but the client's
own route to 10.10.3.10 goes out of **LAN A**. Strict mode drops the reply, so the ping
fails even though the routes are correct.
**The fix:** set `rp_filter = 2` (loose) on just that interface. r2 has the same issue on
its LAN B interface. Requirement A7 says r1 and the server must stay strict, which is
fine because nothing arrives on an unexpected interface there.

### 2.11 ICMP, ping and traceroute
- **ICMP** is IP's "control message" protocol, used for errors and diagnostics, not for
  data. Examples: "Echo request/reply" (ping), "Time exceeded", "Port unreachable".
- **TTL** (Time To Live): a counter in every IP packet. Each router subtracts 1. When it
  reaches 0, the router throws the packet away and sends back ICMP "Time exceeded". This
  stops packets looping forever.
- **traceroute** uses this on purpose: it sends a packet with TTL = 1 (the first router
  replies), then TTL = 2 (the second router replies), and so on, until the destination
  answers. Each reply's sender address is one "hop" of the path.

---

## Part 3 — Every command and tool used, explained

### 3.1 Shell basics
| Thing | What it is |
|---|---|
| **bash** | The program that reads and runs the commands you type in a terminal. A **bash script** (`.sh`) is just those commands saved in a file. |
| `#!/bin/bash` | First line of a script. It tells Linux "run this file with bash". |
| `$1`, `$2`, `$3` | The **arguments** given to the script. `./client.sh enp0s3 enp0s8` means `$1 = enp0s3`, `$2 = enp0s8`. |
| `$#` | How many arguments were given. |
| `"$IF_A"` | The value of variable IF_A. The quotes protect against odd characters. |
| `set -e` | "Stop the script as soon as any command fails", so an error is never silently ignored. |
| `>&2` | Send this message to the error output instead of normal output. |
| `exit 1` | End the script and report failure (0 = success, anything else = failure). |
| `chmod +x file` | Mark a file as executable, so it can run as `./file`. |
| `sudo cmd` | Run `cmd` as **root** (the administrator). Changing network settings needs root. |

### 3.2 `ip`: the tool for everything network-related on Linux
`ip` has sub-commands: `ip link` (interfaces), `ip addr` (addresses), `ip route` (routes),
and more.

| Command | What it does |
|---|---|
| `ip link` | List all interfaces and whether each is UP or DOWN. |
| `ip link set enp0s3 up` | Turn interface enp0s3 **on**. A down interface sends and receives nothing, like an unplugged cable. |
| `ip addr` (or `ip a`) | Show the addresses of every interface. |
| `ip addr add 10.10.1.10/24 dev enp0s3` | Give interface enp0s3 the address 10.10.1.10 on network /24. `dev` means "device", i.e. the interface. This also creates the connected route 10.10.1.0/24 automatically. |
| `ip -br addr` | `-br` = brief: one line per interface (name, UP/DOWN, addresses). Report item R1 asks for this. |
| `ip route` (or `ip r`) | Print the routing table. |
| `ip route add 10.10.3.0/24 via 10.10.1.1 dev enp0s3` | Add a static route: "for network 10.10.3.0/24, send to gateway 10.10.1.1 through enp0s3". |
| `ip route add default via 10.10.2.2` | Add the default route ("everything else goes to 10.10.2.2"). |
| `ip route del ...` / `ip route replace ...` | Remove a route, or add-or-overwrite it. |
| `ip route get 10.10.3.10` | **Ask** the kernel which route it would use for that destination, without sending anything. Very useful for debugging. Output: `via` (next hop), `dev` (interface), `src` (which of my addresses would be the sender). |

### 3.3 `sysctl`: reading and changing kernel settings
The Linux **kernel** (the core of the operating system, which handles networking) has
thousands of settings, each with a dotted name like `net.ipv4.ip_forward`.
They also appear as files under `/proc/sys/` (dots become slashes), e.g.
`/proc/sys/net/ipv4/ip_forward`.

| Command | What it does |
|---|---|
| `sysctl net.ipv4.ip_forward` | Show the current value. |
| `sysctl -w net.ipv4.ip_forward=1` | `-w` = write: set it to 1 (become a router). |
| `sysctl -w net.ipv4.conf.enp0s8.rp_filter=2` | Set reverse-path filtering for **one interface** to loose. |
| `sysctl -a \| grep rp_filter` | `-a` = all settings; `grep` keeps only the lines containing "rp_filter". |

The `rp_filter` settings come in several forms:
- `net.ipv4.conf.<interface>.rp_filter` sets one interface;
- `net.ipv4.conf.all.rp_filter` applies to all interfaces at once;
- `net.ipv4.conf.default.rp_filter` is the value that interfaces created *later* start with.

The value actually used for an interface is the **larger** of `all` and that interface's own
value. So with `all = 1`, setting one interface to 2 makes just that one loose.

Changes made with `sysctl -w` (and with `ip`) are lost on reboot. That's fine: §1.4 says
"the configuration does not need to survive a reboot".

### 3.4 Diagnostic tools
| Command | What it does |
|---|---|
| `ping 10.10.3.10` | Sends ICMP echo requests and prints replies. `-c 1` = send 1 and stop. `-W 1` = wait at most 1 s. `-q` = quiet, print just a summary. `-i 0.01` = gap between pings. |
| `traceroute -n 10.10.3.10` | Prints each router on the path (§2.11). `-n` = print numbers only (don't try to look up names). `-q 1` = 1 probe per hop. `-w 1` = wait 1 s per probe. |
| `tcpdump -nn -i enp0s8` | **Packet sniffer**: prints every packet passing through an interface. `-nn` = no name lookups, `-i` = which interface, `-e` = also print MAC addresses, `-c 50` = stop after 50 packets, `-w file.pcap` = save to a file for Wireshark. |
| **Wireshark** | A graphical tcpdump: click on a packet to see every header field decoded. Essential for Part B. |
| `cat /sys/class/net/<if>/statistics/tx_packets` | A counter of packets **sent** (tx) through an interface. `rx_packets` counts **received**. Read it before and after a test, and the difference is how many packets went that way. |

### 3.5 Tools used only for the laptop test (`tests/partA_netns.sh`)
I didn't have the 4 VMs, so I faked them on one Linux machine:

| Thing | What it is |
|---|---|
| **network namespace** (`ip netns add client`) | A separate copy of the networking stack inside one Linux machine: its own interfaces, addresses, routing table and sysctl settings. To networking, each namespace looks like a separate computer. Much lighter than a VM. |
| `ip netns exec client <cmd>` | Run `<cmd>` **inside** the "client" namespace, as if typing it on the client machine. |
| **veth pair** (`ip link add A type veth peer name B`) | A virtual cable with two ends A and B. Whatever goes in one end comes out the other. Moving each end into a different namespace (`ip link set A netns client`) connects those "machines". |
| `unshare -Urnm` | Starts a sandbox where you act as root (`-U -r`: a fake root, only inside the sandbox), with a fresh network (`-n`) and filesystem view (`-m`). This lets the test run **without real sudo** and without touching your laptop's real network. |
| `mount -t tmpfs none /run` | Inside the sandbox only: give `ip netns` a scratch folder to work in. |

---

## Part 4 — The four scripts, line by line

### client.sh (`./client.sh IF_A IF_D`)
```bash
sysctl -w net.ipv4.ip_forward=0                 # I'm a host: never forward others' packets (A4)
ip addr add 10.10.1.10/24 dev "$IF_A"           # my address on LAN A → creates route 10.10.1.0/24
ip link set "$IF_A" up                          # switch the LAN A interface on
ip addr add 10.10.4.2/30 dev "$IF_D"            # my address on Link D → creates route 10.10.4.0/30
ip link set "$IF_D" up
ip route add 10.10.2.0/24 via 10.10.1.1 dev "$IF_A"   # LAN B: ask r1
ip route add 10.10.3.0/24 via 10.10.1.1 dev "$IF_A"   # LAN C: ask r1, not r2 over Link D (A2)
sysctl -w net.ipv4.conf."$IF_D".rp_filter=2     # replies arrive on Link D: loose check there
```

### r1.sh (`./r1.sh IF_A IF_B`)
```bash
sysctl -w net.ipv4.ip_forward=1                 # I'm a router (A4)
ip addr add 10.10.1.1/24 dev "$IF_A"; ip link set "$IF_A" up
ip addr add 10.10.2.1/24 dev "$IF_B"; ip link set "$IF_B" up
ip route add default via 10.10.2.2 dev "$IF_B"  # anything that isn't LAN A or B → r2 (A5: a single route)
```

### r2.sh (`./r2.sh IF_B IF_C IF_D`)
```bash
sysctl -w net.ipv4.ip_forward=1                 # router
ip addr add 10.10.2.2/24 dev "$IF_B"; ip link set "$IF_B" up
ip addr add 10.10.3.1/24 dev "$IF_C"; ip link set "$IF_C" up
ip addr add 10.10.4.1/30 dev "$IF_D"; ip link set "$IF_D" up
ip route add 10.10.1.10/32 via 10.10.4.2 dev "$IF_D"   # the client itself: over Link D (A3)
ip route add 10.10.1.0/24 via 10.10.2.1 dev "$IF_B"    # rest of LAN A (r1's 10.10.1.1): via r1
sysctl -w net.ipv4.conf."$IF_B".rp_filter=2     # client's packets arrive on LAN B, but my route
                                                # back to the client is Link D, so loose here
# No default route (A6).
```

### server.sh (`./server.sh IF_C`)
```bash
sysctl -w net.ipv4.ip_forward=0                 # host
ip addr add 10.10.3.10/24 dev "$IF_C"; ip link set "$IF_C" up
ip route add default via 10.10.3.1 dev "$IF_C"  # everything else → r2
```

Why routes are added **after** `link up`: a route "via 10.10.1.1" is only accepted if
10.10.1.1 is on a street I'm already on (a connected route). That connected route only
exists once the interface has its address and is up.

---

## Part 5 — What you should be able to do after Part A (learning outcomes)
1. Read an IPv4 address with a `/N` and say which addresses belong to that network.
2. Explain the difference between a host and a router, and how Linux switches between them.
3. Read a routing table, and predict which route Linux picks for any destination (longest-prefix match).
4. Trace a packet hop by hop through several routers, in both directions.
5. Explain asymmetric routing and why it clashes with reverse-path filtering.
6. Use `ip`, `sysctl`, `ping`, `traceroute` and `tcpdump` to configure and debug a network.

## Part 6 — Mini glossary
- **Packet:** one unit of data sent over the network, with headers (addresses and so on) plus payload.
- **Header:** the "envelope" part at the start of a packet.
- **Interface / NIC:** where a machine connects to a network.
- **LAN:** a network where members reach each other directly.
- **Subnet:** a network defined by an address + prefix length (e.g. 10.10.1.0/24).
- **Gateway / next hop:** the router you hand a packet to.
- **Route:** one rule in the routing table.
- **Default route:** the rule for "everything else" (0.0.0.0/0).
- **Forwarding:** passing on a packet that isn't for you.
- **Kernel:** the core of Linux, which implements networking.
- **sysctl:** a kernel setting.
- **ICMP / TTL / traceroute:** see §2.11.
- **MAC / ARP:** hardware addresses on a LAN, and the protocol that maps IP → MAC.
- **Spoofing:** faking the sender address. rp_filter defends against it.

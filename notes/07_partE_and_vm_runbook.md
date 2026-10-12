# Part E — Client ↔ Server, and Running Everything on the VMs

## 1. Part E: what and why
Part E is the end-to-end test: **our** client on the client VM downloads from **our**
server on the server VM. Both ends now run our TCP, so nothing "standard" is there to
cover for a bug on either side. It also uses the asymmetric path from Part A: requests go
client → r1 → r2 → server, responses come back server → r2 → client over Link D.
(Loopback, i.e. both on one machine, isn't supported, so they must be on different machines.)

### Observations (laptop topology, `tests/partBE_netns.sh`)
| Test | Result | Why |
|---|---|---|
| our client ← our server, 3 MB | exit 0, md5 identical | both TCP halves agree |
| 404 from our server | exit 1 | our client's exit-code rules |
| same 3 MB under 5% loss + 25% reordering on both routers | exit 0, md5 identical | sender retransmits, receiver buffers out-of-order data (see `04_partB_tcp.md` O6) |

**Teardown seen from our client (end of the 3 MB transfer):**
```
RECV ... seq=4040017210 ack=2013255644 flags=0x18 len=1286   ← last data
SEND ... seq=2013255644 ack=4040018496 flags=0x10            ← ACK
SEND ... seq=2013255644 ack=4040018496 flags=0x11            ← our FIN (body complete by Content-Length)
RECV ... seq=4040018496 ack=2013255644 flags=0x11            ← server's FIN (crossed ours)
SEND ... seq=2013255645 ack=4040018497 flags=0x10            ← we ACK its FIN
RECV ... seq=4040018497 ack=2013255645 flags=0x10            ← it ACKs ours
```
**Reasoning:** the client knows the body is complete from Content-Length, so it closes
straight away. The server closes right after its last data is acked. The two FINs cross
in the network: a **simultaneous close** (FIN_WAIT_1 → CLOSING → done on both sides).
Each FIN uses one sequence number, which is why the ACKs are +1 (…644 → …645 and
…496 → …497).

### Observation on the real VMs: virtio checksum offload
The first run on the KVM VMs, with **virtio** network cards, failed with
`error: connection timed out` (exit 2). tcpdump on the client showed:
```
enp1s0 Out  10.10.1.10.63766 > 10.10.3.10.8000: Flags [S],  cksum 0xda4c (correct)   ← our SYN
enp2s0 In   10.10.3.10.8000 > 10.10.1.10.63766: Flags [S.], cksum 0x1846 (incorrect -> 0x4597)
... the same pair every second, 8 times, then our client gives up
```
**Reasoning:** the routing was right: the SYN left on LAN A, the SYN-ACK came back on
Link D with TTL 63 (Part A's asymmetric path). Our SYN's checksum was correct. But with
virtio cards, the server's kernel left the TCP checksum unfinished (0x1846 is just the
pseudo-header sum), expecting "hardware" to complete it, which never happens between VMs.
Our TCP correctly dropped the packets (T4) and retried the SYN every second for 8 s (T7).
After switching the cards to the emulated Intel **e1000** (like VirtualBox's), which
computes real checksums, the same download gave `HTTP/1.0 200 OK`, exit 0.
The same thing happened earlier with veth pairs in the laptop test (`04_partB_tcp.md` O2).

---

## 2. Runbook: doing it all on the four VMs

**For the complete, exact procedure (creating the VMs with KVM, copying the code, every
command and screenshot) see `08_vm_setup_step_by_step.md`.** This section is a short summary.

### 2.1 Getting the code onto the VMs
The internal networks have no Internet. Either temporarily add a NAT adapter and
`git clone`/`git pull`, or use a VirtualBox shared folder. Then on **client** and **server**:
```
sudo apt install g++ make iptables tcpdump curl wget   # once, while NAT is attached
make                                                    # builds bin/http_client, bin/http_server
```
Remove the NAT adapter again before the screenshots (§1.5 of the assignment).

### 2.2 Network (Part A, report R1–R3)
```
ip -br link                                  # find the names; match MACs with VirtualBox
sudo ./netcfg/client.sh  enp0s3 enp0s8       # on client  (IF_A IF_D)
sudo ./netcfg/r1.sh      enp0s3 enp0s8       # on r1      (IF_A IF_B)
sudo ./netcfg/r2.sh      enp0s3 enp0s8 enp0s9   # on r2   (IF_B IF_C IF_D)
sudo ./netcfg/server.sh  enp0s3              # on server  (IF_C)
ip -br addr; ip route                        # R1 screenshots, each VM
sysctl -a 2>/dev/null | grep '\.rp_filter'   # R3
traceroute -n 10.10.3.10   # on client (R2)   expect 10.10.1.1, 10.10.4.1, 10.10.3.10
traceroute -n 10.10.1.10   # on server (R2)   expect 10.10.3.1, 10.10.1.10
```

### 2.3 Part C (R4)
See `05_partC_http_client.md` §7.

### 2.4 Parts D/E (R5)
See `06_partD_http_server.md` §7.

### 2.5 Capture of one connection (R6)
```
# client VM, terminal 1 (tcpdump takes only one -i, so capture on all interfaces)
sudo tcpdump -nn -i any -w conn.pcap 'tcp port 8080'
# client VM, terminal 2
sudo ./client/run-client http://10.10.3.10:8080/index.html -o x.html --log client.log
# stop tcpdump with Ctrl-C, then
tcpdump -nn -r conn.pcap        # or open conn.pcap in Wireshark
```
`-i any` matters on the client: requests leave through LAN A, but replies arrive on Link D
(Part A's asymmetric routing). A capture on only one interface would show half the
connection.

What to point out in the report for R6:
- SYN with MSS 1460 → SYN-ACK → ACK; the GET; data; FIN/ACK exchange.
- In the log, retransmissions show up as SEND lines with a `seq` already seen.
  Out-of-order handling shows up as repeated identical `ack=` values followed by a
  big jump (see `04_partB_tcp.md` O6).
- To show loss handling on the VMs, add loss on r2 for a moment:
  `sudo tc qdisc add dev <r2 IF_D> root netem loss 5% delay 5ms reorder 25% 50%`
  and remove it with `sudo tc qdisc del dev <r2 IF_D> root`.

### 2.6 If something doesn't work on the VMs
| Symptom | Likely cause | Check |
|---|---|---|
| client only ever sends SYNs | no route, or the server's reply is dropped by rp_filter | `ping 10.10.3.10`; `sysctl net.ipv4.conf.<IF_D>.rp_filter` on the client must be 2 |
| SYN-ACK arrives (tcpdump) but connection dies right after | the kernel RST isn't being dropped | `sudo iptables -S OUTPUT` should show the DROP rule; is `iptables` installed? |
| "raw socket: Operation not permitted" | not running as root | use `sudo` |
| very slow transfers | GRO/offload effects or loss | look for long runs of identical ACKs in `--log` |

#!/bin/bash
# Laptop test for Part A (NOT part of the submission).
#
# Pretends to be the 4 VMs using "network namespaces": each namespace is a
# separate copy of Linux networking (own interfaces, addresses, routes, sysctls),
# so it behaves like a separate computer. "veth pairs" are virtual cables.
# Then it runs our netcfg/*.sh scripts in each namespace and checks A1-A7.
#
# Usage (from the repo root, no sudo needed):
#   unshare -Urnm --propagation private bash tests/partA_netns.sh netcfg
# unshare -U -r: become a fake root inside a sandbox (real root is not needed)
#         -n:    give the sandbox its own empty network (your real one is untouched)
#         -m:    give it its own view of mounted filesystems (needed for the next step)

set -e          # stop at the first command that fails
N="$1"          # folder holding client.sh, r1.sh, r2.sh, server.sh

# "ip netns" keeps its namespaces in /run/netns. Inside the sandbox we can't
# write to the real /run, so we mount a private, empty, in-memory folder over it.
mount -t tmpfs none /run
mkdir -p /run/netns

# --- 1. Create the four "machines" -----------------------------------------
for ns in client r1 r2 server; do ip netns add $ns; done

# --- 2. Wire them up --------------------------------------------------------
# pair END1 MACHINE1 END2 MACHINE2: create a virtual cable with ends END1/END2,
# then plug END1 into MACHINE1 and END2 into MACHINE2.
pair() {
  ip link add "$1" type veth peer name "$3"
  ip link set "$1" netns "$2"
  ip link set "$3" netns "$4"
}
pair cli-a client r1-a r1      # LAN A
pair r1-b  r1     r2-b r2      # LAN B
pair r2-c  r2     srv-c server # LAN C
pair cli-d client r2-d r2      # Link D

# --- 3. Same starting state as the VMs (assignment §1.5) --------------------
# Every interface down with no address (a new veth already is), and
# rp_filter = 1 everywhere. /proc/sys/net/ipv4/conf/<if>/rp_filter is the
# file behind the sysctl net.ipv4.conf.<if>.rp_filter.
# "lo" is loopback (the machine talking to itself), which ping needs.
for ns in client r1 r2 server; do
  ip netns exec $ns sh -c 'for f in /proc/sys/net/ipv4/conf/*/rp_filter; do echo 1 > $f; done; ip link set lo up'
done

# --- 4. Run our real scripts, as if on each VM ------------------------------
# "ip netns exec X cmd" runs cmd inside machine X.
ip netns exec client bash "$N/client.sh" cli-a cli-d   >/dev/null
ip netns exec r1     bash "$N/r1.sh"     r1-a r1-b      >/dev/null
ip netns exec r2     bash "$N/r2.sh"     r2-b r2-c r2-d >/dev/null
ip netns exec server bash "$N/server.sh" srv-c          >/dev/null

# --- 5. Show the result: addresses, routes, forwarding, rp_filter ----------
for ns in client r1 r2 server; do
  echo "=== $ns"
  ip netns exec $ns ip -br addr | grep -v '^lo'   # one line per interface, hide loopback
  ip netns exec $ns ip route                      # routing table
  # print ip_forward, then "<interface>=<rp_filter value>" for each interface
  ip netns exec $ns sh -c 'echo "ip_forward=$(cat /proc/sys/net/ipv4/ip_forward)"; for f in /proc/sys/net/ipv4/conf/*/rp_filter; do printf "%s=%s " $(basename $(dirname $f)) $(cat $f); done; echo'
done

# --- 6. A1: can every machine ping every LAN address? -----------------------
# ping -c1 = send one packet, -W1 = wait at most 1 second, -q = quiet
echo "=== ping matrix (A1)"
ADDRS="10.10.1.10 10.10.1.1 10.10.2.1 10.10.2.2 10.10.3.1 10.10.3.10"
for ns in client r1 r2 server; do
  line="$ns:"
  for a in $ADDRS; do
    if ip netns exec $ns ping -c1 -W1 -q $a >/dev/null 2>&1; then line="$line $a=ok"; else line="$line $a=FAIL"; fi
  done
  echo "$line"
done
# ...and client <-> r2 over Link D
ip netns exec client ping -c1 -W1 -q 10.10.4.1 >/dev/null 2>&1 && echo "client -> 10.10.4.1 ok" || echo "client -> 10.10.4.1 FAIL"
ip netns exec r2     ping -c1 -W1 -q 10.10.4.2 >/dev/null 2>&1 && echo "r2 -> 10.10.4.2 ok"     || echo "r2 -> 10.10.4.2 FAIL"

# --- 7. Which route would the kernel pick? (nothing is sent) ----------------
echo "=== route get"
ip netns exec client ip route get 10.10.3.10   # expect: via r1 (A2)
ip netns exec r2     ip route get 10.10.1.10   # expect: via client over Link D (A3)
ip netns exec r2     ip route get 10.10.1.1    # expect: via r1 (the /24, not the /32)

# --- 8. Traceroute both ways (report item R2) -------------------------------
# -n = numbers only, -q1 = one probe per hop, -w1 = wait 1 s per probe
echo "=== traceroute client -> server"
ip netns exec client traceroute -n -q1 -w1 10.10.3.10
echo "=== traceroute server -> client"
ip netns exec server traceroute -n -q1 -w1 10.10.1.10

# --- 9. A2/A3: count packets on interfaces during 20 pings ------------------
# /sys/class/net/<if>/statistics/tx_packets = packets sent so far on <if>
# (rx_packets = received). The difference before/after shows where traffic went.
echo "=== path check with packet counters (A2/A3)"
count() { ip netns exec $1 cat /sys/class/net/$2/statistics/$3; }
b1=$(count r1 r1-b tx_packets); d1=$(count r2 r2-d tx_packets); dr1=$(count r2 r2-d rx_packets)
ip netns exec client ping -c20 -i0.01 -q 10.10.3.10 >/dev/null
b2=$(count r1 r1-b tx_packets); d2=$(count r2 r2-d tx_packets); dr2=$(count r2 r2-d rx_packets)
echo "r1 LAN B sent      +$((b2-b1))  (20 requests went client -> r1 -> r2)"
echo "r2 Link D sent     +$((d2-d1))  (20 replies went r2 -> client over Link D)"
echo "r2 Link D received +$((dr2-dr1))  (should be ~0; small numbers = ARP/IPv6 background chatter)"

# --- 10. Negative tests: undo each special setting and watch it break -------
echo "=== strict rp_filter on client IF_D would break it:"
ip netns exec client sh -c 'echo 1 > /proc/sys/net/ipv4/conf/cli-d/rp_filter'
ip netns exec client ping -c2 -W1 -q 10.10.3.10 | tail -2
ip netns exec client sh -c 'echo 2 > /proc/sys/net/ipv4/conf/cli-d/rp_filter'   # restore

echo "=== strict on r2 IF_B would break it:"
ip netns exec r2 sh -c 'echo 1 > /proc/sys/net/ipv4/conf/r2-b/rp_filter'
ip netns exec client ping -c2 -W1 -q 10.10.3.10 | tail -2
ip netns exec r2 sh -c 'echo 2 > /proc/sys/net/ipv4/conf/r2-b/rp_filter'        # restore

echo "=== without the /32 trick (r2 sends all of LAN A via client): server -> r1 10.10.1.1"
ip netns exec r2 ip route del 10.10.1.10/32
ip netns exec r2 ip route replace 10.10.1.0/24 via 10.10.4.2
ip netns exec server ping -c2 -W1 -q 10.10.1.1 | tail -2

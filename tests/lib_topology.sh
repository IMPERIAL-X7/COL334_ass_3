# Sourced by the test scripts (NOT part of the submission).
# Builds the 4-machine topology from network namespaces and runs our
# netcfg scripts in them. Must run inside: unshare -Urnm --propagation private
# See tests/partA_netns.sh for a commented walk-through of the same steps.

setup_topology() {
    local netcfg="$1"
    mount -t tmpfs none /run
    mkdir -p /run/netns
    for ns in client r1 r2 server; do ip netns add $ns; done
    ip link add cli-a type veth peer name r1-a;  ip link set cli-a netns client; ip link set r1-a netns r1
    ip link add r1-b  type veth peer name r2-b;  ip link set r1-b netns r1;      ip link set r2-b netns r2
    ip link add r2-c  type veth peer name srv-c; ip link set r2-c netns r2;      ip link set srv-c netns server
    ip link add cli-d type veth peer name r2-d;  ip link set cli-d netns client; ip link set r2-d netns r2
    # Like the grader (Piazza): NIC offloads off on every internal interface,
    # so checksums are filled in on the wire. GRO=on keeps receive merging on,
    # which is what the VMs do by default.
    for pair in client:cli-a r1:r1-a r1:r1-b r2:r2-b r2:r2-c server:srv-c client:cli-d r2:r2-d; do
        ip netns exec ${pair%%:*} ethtool -K ${pair#*:} tx off tso off gso off gro ${GRO:-off} >/dev/null 2>&1
    done
    for ns in client r1 r2 server; do
        ip netns exec $ns sh -c 'for f in /proc/sys/net/ipv4/conf/*/rp_filter; do echo 1 > $f; done; ip link set lo up'
    done
    ip netns exec client bash "$netcfg/client.sh" cli-a cli-d   >/dev/null
    ip netns exec r1     bash "$netcfg/r1.sh"     r1-a r1-b      >/dev/null
    ip netns exec r2     bash "$netcfg/r2.sh"     r2-b r2-c r2-d >/dev/null
    ip netns exec server bash "$netcfg/server.sh" srv-c          >/dev/null
    # Like the grader (Piazza): drop the kernel's own RSTs for our ports.
    ip netns exec client iptables -I OUTPUT -p tcp --sport 61000:65535 --tcp-flags RST RST -j DROP
    ip netns exec server iptables -I OUTPUT -p tcp --sport 8080:8083 --tcp-flags RST RST -j DROP
}

# Run a command on one of the machines: on client curl ...
on() { local ns="$1"; shift; ip netns exec "$ns" "$@"; }

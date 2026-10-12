#!/bin/bash
# client.sh IF_A IF_D -- configure the client host.
# Outbound to LANs B/C goes via r1 (A2); replies from the server come back on
# Link D (A3), so IF_D needs loose reverse-path filtering.
set -e

if [ "$#" -ne 2 ]; then
    echo "usage: $0 IF_A IF_D" >&2
    exit 1
fi
IF_A="$1"
IF_D="$2"

# Host: never forward (A4).
sysctl -w net.ipv4.ip_forward=0

ip addr add 10.10.1.10/24 dev "$IF_A"
ip link set "$IF_A" up
ip addr add 10.10.4.2/30 dev "$IF_D"
ip link set "$IF_D" up

# LANs B and C are reached through r1, never over Link D (A2).
ip route add 10.10.2.0/24 via 10.10.1.1 dev "$IF_A"
ip route add 10.10.3.0/24 via 10.10.1.1 dev "$IF_A"

# Packets from LANs B/C arrive on IF_D but our route back to them is via IF_A,
# so strict rp_filter would drop them. Effective value is max(all, iface),
# so setting IF_D to 2 makes only IF_D loose; IF_A stays strict.
sysctl -w net.ipv4.conf."$IF_D".rp_filter=2

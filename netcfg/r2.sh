#!/bin/bash
# r2.sh IF_B IF_C IF_D -- configure router r2.
# No default route (A6). Traffic for the client goes over Link D (A3); the rest
# of LAN A (e.g. r1's 10.10.1.1) goes via r1, selected by longest-prefix match.
set -e

if [ "$#" -ne 3 ]; then
    echo "usage: $0 IF_B IF_C IF_D" >&2
    exit 1
fi
IF_B="$1"
IF_C="$2"
IF_D="$3"

# Router: forward packets (A4).
sysctl -w net.ipv4.ip_forward=1

ip addr add 10.10.2.2/24 dev "$IF_B"
ip link set "$IF_B" up
ip addr add 10.10.3.1/24 dev "$IF_C"
ip link set "$IF_C" up
ip addr add 10.10.4.1/30 dev "$IF_D"
ip link set "$IF_D" up

# /32 beats /24: the client itself over Link D, the rest of LAN A via r1.
ip route add 10.10.1.10/32 via 10.10.4.2 dev "$IF_D"
ip route add 10.10.1.0/24 via 10.10.2.1 dev "$IF_B"

# The client's packets (src 10.10.1.10) arrive on IF_B via r1, but our route
# back to the client is via IF_D, so IF_B must be loose. Allowed by A7.
sysctl -w net.ipv4.conf."$IF_B".rp_filter=2

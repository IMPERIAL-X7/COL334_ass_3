#!/bin/bash
# r1.sh IF_A IF_B -- configure router r1.
# One default route towards r2 covers every non-attached network (A5).
set -e

if [ "$#" -ne 2 ]; then
    echo "usage: $0 IF_A IF_B" >&2
    exit 1
fi
IF_A="$1"
IF_B="$2"

# Router: forward packets (A4).
sysctl -w net.ipv4.ip_forward=1

ip addr add 10.10.1.1/24 dev "$IF_A"
ip link set "$IF_A" up
ip addr add 10.10.2.1/24 dev "$IF_B"
ip link set "$IF_B" up

# Single route for LAN C and Link D (A5). r1 keeps strict rp_filter (A7):
# everything arriving on IF_B is from B/C/D, which the default route points back to.
ip route add default via 10.10.2.2 dev "$IF_B"

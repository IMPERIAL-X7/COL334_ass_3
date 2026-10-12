#!/bin/bash
# server.sh IF_C -- configure the server host.
# Everything not on LAN C is reached through r2 (A3).
set -e

if [ "$#" -ne 1 ]; then
    echo "usage: $0 IF_C" >&2
    exit 1
fi
IF_C="$1"

# Host: never forward (A4).
sysctl -w net.ipv4.ip_forward=0

ip addr add 10.10.3.10/24 dev "$IF_C"
ip link set "$IF_C" up

# Only one interface, so strict rp_filter always passes (A7).
ip route add default via 10.10.3.1 dev "$IF_C"

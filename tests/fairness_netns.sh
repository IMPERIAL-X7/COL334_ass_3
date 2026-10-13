#!/bin/bash
# Congestion-control fairness test for T14 (NOT part of the submission).
#
# A 10 Mbit/s bottleneck (10 ms delay, 30-packet queue) is put on r2's
# Link D interface, which every server->client packet crosses, and 10 ms
# delay on r1 -> r2 (the grader's setup, from Piazza). Then:
#   1. our flow alone, then a curl flow alone (each should fill the link);
#   2. 1 of ours + 1 curl at the same time (should share ~50/50);
#   3. 2 of ours + 2 curl at the same time (should get ~25% each).
# "Ours" = our client downloading from our server (our server sends, so our
# congestion control is what matters). "curl" = curl downloading from
# python3 -m http.server (Linux TCP, CUBIC, on both ends).
#
# Usage: unshare -Urnmpf --mount-proc bash tests/fairness_netns.sh [WORKDIR]

R="$(cd "$(dirname "$0")/.." && pwd)"
W="${1:-/tmp/col334-fair}"
DUR=20
rm -rf "$W"; mkdir -p "$W/www" "$W/logs"
. "$R/tests/lib_topology.sh"
setup_topology "$R/netcfg"
head -c 80000000 /dev/zero > "$W/www/huge.bin"

# The grader's conditions (Piazza): 10 Mbit/s, 10 ms, 30-packet queue on
# Link D (r2 -> client), plus 10 ms delay on r1 -> r2.
on r2 tc qdisc add dev r2-d root netem delay 10ms rate 10mbit limit 30
on r1 tc qdisc add dev r1-b root netem delay 10ms
on server python3 -m http.server 8000 --directory "$W/www" >/dev/null 2>&1 &
# One of our servers per flow: a server handles one connection at a time and
# keeps retrying a killed client for up to 10 s (T10), so never reuse one.
for port in 8080 8081 8082 8083; do
    on server "$R/server/run-server" -p $port -d "$W/www" 2>/dev/null &
done
sleep 1.5

# Bytes received by our client = last ACK number sent - first one (mod 2^32).
ours_bytes() {
    awk '$1=="SEND" { split($8,a,"="); v=a[2]; if (first=="" && v>0) first=v; last=v }
         END { d = last - first; if (d < 0) d += 4294967296; print d }' "$1"
}
mbps() { echo "scale=2; $1 * 8 / $DUR / 1000000" | bc; }

ours() {  # ours NAME PORT
    on client timeout -s INT $DUR "$R/client/run-client" "http://10.10.3.10:$2/huge.bin" \
        -o /dev/null --log "$W/logs/$1.log" 2>/dev/null
    mbps "$(ours_bytes "$W/logs/$1.log")" > "$W/logs/$1.rate"
}
curlflow() {  # curlflow NAME
    local b
    b=$(on client curl -s --max-time $DUR -o /dev/null -w '%{size_download}' \
        http://10.10.3.10:8000/huge.bin)
    mbps "$b" > "$W/logs/$1.rate"
}
jain() {  # Jain's fairness index: (sum x)^2 / (n * sum x^2); 1.0 = perfectly fair
    echo "$@" | awk '{ s=0; q=0; for (i=1;i<=NF;i++) { s+=$i; q+=$i*$i } printf "%.3f", s*s/(NF*q) }'
}
show() {
    local rates="" n
    for n in "$@"; do rates="$rates $(cat "$W/logs/$n.rate")"; printf "  %-8s %6s Mbit/s\n" "$n" "$(cat "$W/logs/$n.rate")"; done
    echo "  total    $(echo "$rates" | awk '{s=0; for(i=1;i<=NF;i++) s+=$i; print s}') Mbit/s, Jain index $(jain $rates)"
}

echo "== 1. each alone (link = 10 Mbit/s) =="
ours ours_alone 8080; curlflow curl_alone
show ours_alone curl_alone

echo "== 2. one of ours + one curl, together =="
ours ours1 8081 & p1=$!; curlflow curl1 & p2=$!; wait $p1 $p2
show ours1 curl1

echo "== 3. two of ours + two curl, together =="
ours ours1 8082 & p1=$!; ours ours2 8083 & p2=$!
curlflow curl1 & p3=$!; curlflow curl2 & p4=$!; wait $p1 $p2 $p3 $p4
show ours1 ours2 curl1 curl2

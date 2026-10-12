#!/bin/bash
# Test suite for Parts B-E (NOT part of the submission).
# Builds the 4-machine topology in network namespaces and checks the
# requirements one by one, printing PASS/FAIL per check.
#
# Usage (from the repo root, after `make`; no sudo needed):
#   unshare -Urnmpf --mount-proc bash tests/partBE_netns.sh [WORKDIR]
# -p -f --mount-proc: own process namespace, so every background server
# started here is killed automatically when the script ends.

R="$(cd "$(dirname "$0")/.." && pwd)"
W="${1:-/tmp/col334-test}"
rm -rf "$W"; mkdir -p "$W/www/sub" "$W/out" "$W/logs" "$W/exp"
. "$R/tests/lib_topology.sh"
setup_topology "$R/netcfg"

PASS=0; FAIL=0
check() {  # check NAME CONDITION...
    local name="$1"; shift
    if "$@"; then echo "PASS  $name"; PASS=$((PASS+1)); else echo "FAIL  $name"; FAIL=$((FAIL+1)); fi
}
same() { cmp -s "$1" "$2"; }
eq() { [ "$1" = "$2" ]; }
# Our client, via a wrapper that adds "--log $W/logs/run-N.log" when a call
# has no --log of its own, so every failing check can be diagnosed later.
# (A script, not a shell function: "ip netns exec" can only run programs.)
cat > "$W/client_run" <<EOS
#!/bin/bash
case " \$* " in
    *" --log "*) exec "$R/client/run-client" "\$@" ;;
    *) exec "$R/client/run-client" "\$@" --log "$W/logs/run-\$(date +%s%N).log" ;;
esac
EOS
chmod +x "$W/client_run"
CLIENT="$W/client_run"
SERVER="$R/server/run-server"

# ---- test files ----
cd "$W/www"
echo '<html><body><h1>COL334 test page</h1></body></html>' > index.html
echo '<html><body>sub index</body></html>' > sub/index.html
head -c 3000000 /dev/urandom > big.bin
echo 'plain text' > small.txt; echo 'body{}' > style.css; echo '{}' > data.json
echo 'var x;' > app.js; head -c 2000 /dev/urandom > img.PNG; head -c 2000 /dev/urandom > photo.jpeg
head -c 2000 /dev/urandom > pic.gif; head -c 2000 /dev/urandom > doc.pdf; echo x > noext
echo 'htm' > page.HTM; : > empty.txt
printf '10.10.3.10 server.test\n127.0.0.1 localhost\n' > "$W/hosts"
mount --bind "$W/hosts" /etc/hosts   # so "server.test" resolves (only inside this sandbox)

# ---- servers on the server machine ----
on server python3 -m http.server 8000 --directory "$W/www" >/dev/null 2>&1 &
on server python3 "$R/tests/test_server.py" 9000 "$W/exp" >/dev/null 2>&1 &
on server "$SERVER" -p 8080 -d "$W/www" --log "$W/logs/server.log" 2>"$W/logs/server.err" &
sleep 1.5

echo "===== Part C: our client vs standard servers ====="
on client "$CLIENT" http://10.10.3.10:8000/index.html -o "$W/out/c_index.html" --log "$W/logs/c_index.log" 2>"$W/out/c_index.err"
check "C  html page from python http.server, exit 0" eq $? 0
check "C  html page content matches" same "$W/out/c_index.html" "$W/www/index.html"
check "C  status line printed to stderr" grep -q "^HTTP/1.0 200 OK" "$W/out/c_index.err"
on client "$CLIENT" http://10.10.3.10:8000/big.bin -o "$W/out/c_big.bin" --log "$W/logs/c_big.log" 2>/dev/null
check "C  3 MB binary from python http.server, exit 0" eq $? 0
check "C  binary matches (md5)" same "$W/out/c_big.bin" "$W/www/big.bin"
on client curl -s -o "$W/out/curl_big.bin" http://10.10.3.10:8000/big.bin
check "C  same file via curl matches ours (R4)" same "$W/out/curl_big.bin" "$W/out/c_big.bin"
on client "$CLIENT" http://10.10.3.10:8000/index.html > "$W/out/c_stdout.html" 2>/dev/null
check "C  body to stdout when no -o" same "$W/out/c_stdout.html" "$W/www/index.html"
on client "$CLIENT" http://server.test:8000/small.txt -o "$W/out/c_name.txt" 2>/dev/null
check "C  host name resolved, exit 0" eq $? 0
on client "$CLIENT" http://10.10.3.10:8000/nope.html -o "$W/out/c_404.html" 2>/dev/null
check "C  404 -> exit 1" eq $? 1
check "C  404 body still saved" test -s "$W/out/c_404.html"
on client "$CLIENT" http://10.10.3.10:9000/chunked -o "$W/out/c_chunked.bin" 2>/dev/null
check "C  chunked body (extensions, trailer), exit 0" eq $? 0
check "C  chunked body content" same "$W/out/c_chunked.bin" "$W/exp/expected.bin"
on client "$CLIENT" http://10.10.3.10:9000/close -o "$W/out/c_close.bin" 2>/dev/null
check "C  body ended by connection close, exit 0" eq $? 0
check "C  close-delimited body content" same "$W/out/c_close.bin" "$W/exp/expected.bin"
on client "$CLIENT" http://10.10.3.10:9000/mixedcase -o "$W/out/c_mixed.bin" 2>/dev/null
check "C  case-insensitive Content-Length" same "$W/out/c_mixed.bin" "$W/exp/expected.bin"
on client "$CLIENT" http://10.10.3.10:9000/continue -o "$W/out/c_cont.txt" 2>/dev/null
check "C  skips 100 Continue, exit 0" eq $? 0
on client "$CLIENT" http://10.10.3.10:9000/redirect -o "$W/out/c_redir.txt" 2>/dev/null
check "C  301 not followed -> exit 1" eq $? 1
check "C  301 body saved" eq "$(cat "$W/out/c_redir.txt")" "moved"
on client "$CLIENT" "http://10.10.3.10:9000/echo?q=tcp&x=1" -o "$W/out/c_echo.txt" 2>/dev/null
check "C  request target keeps query string" grep -q "^GET /echo?q=tcp&x=1 HTTP/1.1" "$W/out/c_echo.txt"
check "C  Host header as written (with port)" grep -q "^Host: 10.10.3.10:9000" "$W/out/c_echo.txt"
check "C  Connection: close sent" grep -q "^Connection: close" "$W/out/c_echo.txt"
check "C  no Accept-Encoding" bash -c "! grep -qi accept-encoding '$W/out/c_echo.txt'"
on client "$CLIENT" http://10.10.3.10:9000/short -o "$W/out/c_short" 2>/dev/null
check "C  truncated Content-Length body -> exit 2" eq $? 2
on client "$CLIENT" http://10.10.3.10:9000/badchunk -o "$W/out/c_badchunk" 2>/dev/null
check "C  truncated chunked body -> exit 2" eq $? 2
on client "$CLIENT" "ftp://10.10.3.10/x" 2>/dev/null
check "C  invalid URL (scheme) -> exit 2" eq $? 2
on client "$CLIENT" "http://10.10.3.10:99999/" 2>/dev/null
check "C  invalid URL (port) -> exit 2" eq $? 2
on client "$CLIENT" "http://no-such-host.invalid/" 2>/dev/null
check "C  DNS failure -> exit 2" eq $? 2
start=$(date +%s.%N)
on client "$CLIENT" http://10.10.3.10:8999/ --log "$W/logs/c_refused.log" 2>/dev/null
rc=$?; t=$(echo "$(date +%s.%N) - $start" | bc)
check "C  connection refused (RST) -> exit 2" eq $rc 2
check "C  refused immediately (T8), took ${t}s" [ "$(echo "$t < 1" | bc)" = 1 ]
start=$(date +%s)
on client "$CLIENT" http://10.10.3.99/ --log "$W/logs/c_nohost.log" 2>/dev/null
rc=$?; t=$(( $(date +%s) - start ))
check "C  unreachable host -> exit 2 after ${t}s (>=6 s of SYNs, T7)" [ $rc = 2 -a $t -ge 6 ]
nsyn=$(grep -c "flags=0x02" "$W/logs/c_nohost.log")
check "C  SYN retransmitted every 1 s ($nsyn SYNs)" [ "$nsyn" -ge 7 ]

echo "===== Part B: packet log and header rules ====="
LOGRE='^(SEND|RECV) [0-9.]+:[0-9]+ > [0-9.]+:[0-9]+ ttl=[0-9]+ id=[0-9]+ seq=[0-9]+ ack=[0-9]+ flags=0x[0-9a-f]{2} win=[0-9]+ len=[0-9]+ mss=([0-9]+|-)$'
check "B  every log line matches the §2.6 format" bash -c "! cat $W/logs/*.log | grep -Evq '$LOGRE'"
check "B  IP id never 0 in SEND lines (T1)" bash -c "! grep -h '^SEND' $W/logs/*.log | grep -q ' id=0 '"
check "B  SYN carries mss=1460 (T3)" bash -c "grep -h 'flags=0x02 ' $W/logs/*.log | grep -vq 'mss=1460' && exit 1 || exit 0"
check "B  only SYN/SYN-ACK carry MSS (T3)" bash -c "! grep -h '^SEND' $W/logs/*.log | grep -Ev 'flags=0x(02|12) ' | grep -vq 'mss=-'"
check "B  data segments <= 1460 bytes (T3)" bash -c "! grep -h '^SEND' $W/logs/*.log | grep -Eq 'len=(1[5-9][0-9][0-9]|[2-9][0-9]{3}|[0-9]{5,})'"
check "B  advertised window 65535 (T11)" bash -c "! grep -h '^SEND' $W/logs/*.log | grep -vq 'win=65535'"
ports_ok() {
    local p
    for p in $(grep -h '^SEND' "$W"/logs/c_*.log | awk '{split($2,a,":"); print a[2]}' | sort -u); do
        [ "$p" -ge 61000 ] && [ "$p" -le 65535 ] || return 1
    done
}
check "B  client ports in 61000-65535 (T13)" ports_ok
nsyn=$(grep -h 'flags=0x02 ' "$W"/logs/c_*.log | awk '{print $2}' | sort -u | wc -l)
nisn=$(grep -h 'flags=0x02 ' "$W"/logs/c_*.log | awk '{print $7}' | sort -u | wc -l)
check "B  random ISN per connection ($nisn ISNs for $nsyn connections)" eq "$nisn" "$nsyn"
check "B  client handshake SYN, SYN-ACK, ACK" bash -c "head -3 $W/logs/c_index.log | awk '{print \$1, \$9}' | tr '\n' ' ' | grep -q 'SEND flags=0x02 RECV flags=0x12 SEND flags=0x10'"
check "B  client sends FIN and it is acked (T9)" bash -c "grep -q '^SEND.*flags=0x11' $W/logs/c_big.log"

echo "===== Part D: our server vs standard clients ====="
on client curl -s -o "$W/out/d_curl.bin" http://10.10.3.10:8080/big.bin
check "D  curl download matches (R5)" same "$W/out/d_curl.bin" "$W/www/big.bin"
on client wget -q -O "$W/out/d_wget.bin" http://10.10.3.10:8080/big.bin
check "D  wget download matches (R5)" same "$W/out/d_wget.bin" "$W/www/big.bin"
on client curl -s -o /dev/null -D "$W/out/d_head.txt" -I http://10.10.3.10:8080/big.bin
check "D  HEAD has Content-Length of the file" grep -q "^Content-Length: 3000000" "$W/out/d_head.txt"
n=$(on client curl -s -I http://10.10.3.10:8080/index.html | wc -c)
on client curl -s -o "$W/out/d_head_body" -X HEAD --max-time 3 http://10.10.3.10:8080/index.html 2>/dev/null
check "D  HEAD sends no body" bash -c "[ ! -s '$W/out/d_head_body' ]"
ct() { on client curl -s -o /dev/null -w '%{content_type}' "http://10.10.3.10:8080/$1"; }
check "D  .html -> text/html" eq "$(ct index.html)" "text/html"
check "D  .HTM (upper case) -> text/html" eq "$(ct page.HTM)" "text/html"
check "D  .txt -> text/plain" eq "$(ct small.txt)" "text/plain"
check "D  .css -> text/css" eq "$(ct style.css)" "text/css"
check "D  .js -> application/javascript" eq "$(ct app.js)" "application/javascript"
check "D  .json -> application/json" eq "$(ct data.json)" "application/json"
check "D  .PNG -> image/png" eq "$(ct img.PNG)" "image/png"
check "D  .jpeg -> image/jpeg" eq "$(ct photo.jpeg)" "image/jpeg"
check "D  .gif -> image/gif" eq "$(ct pic.gif)" "image/gif"
check "D  .pdf -> application/pdf" eq "$(ct doc.pdf)" "application/pdf"
check "D  no extension -> application/octet-stream" eq "$(ct noext)" "application/octet-stream"
code() { on client curl -s -o /dev/null -w '%{http_code}' "$@"; }
check "D  / -> 200 (index.html)" eq "$(code http://10.10.3.10:8080/)" 200
check "D  /sub -> 200 (directory index)" eq "$(code http://10.10.3.10:8080/sub)" 200
check "D  /sub/ -> 200" eq "$(code http://10.10.3.10:8080/sub/)" 200
check "D  query string ignored" eq "$(code 'http://10.10.3.10:8080/index.html?a=b')" 200
check "D  empty file -> 200" eq "$(code http://10.10.3.10:8080/empty.txt)" 200
check "D  missing file -> 404" eq "$(code http://10.10.3.10:8080/missing.html)" 404
check "D  POST -> 501" eq "$(code -X POST http://10.10.3.10:8080/index.html)" 501
check "D  /../ -> 403" eq "$(code --path-as-is http://10.10.3.10:8080/../etc/passwd)" 403
check "D  /sub/../index.html -> 403" eq "$(code --path-as-is http://10.10.3.10:8080/sub/../index.html)" 403
raw() { on client python3 "$R/tests/raw_http.py" 10.10.3.10 8080 "$1"; }
check "D  request line without version -> 400" eq "$(raw 'GET /\r\n\r\n')" "HTTP/1.1 400 Bad Request"
check "D  target not starting with / -> 400" eq "$(raw 'GET index.html HTTP/1.1\r\n\r\n')" "HTTP/1.1 400 Bad Request"
check "D  double space -> 400" eq "$(raw 'GET  / HTTP/1.1\r\n\r\n')" "HTTP/1.1 400 Bad Request"
check "D  bad version -> 400" eq "$(raw 'GET / HTTX/1.1\r\n\r\n')" "HTTP/1.1 400 Bad Request"
check "D  400 checked before 501" eq "$(raw 'BREW coffee HTTP/1.1\r\n\r\n')" "HTTP/1.1 400 Bad Request"
check "D  501 checked before 403" eq "$(raw 'DELETE /../x HTTP/1.1\r\n\r\n')" "HTTP/1.1 501 Not Implemented"
check "D  403 checked before 404" eq "$(raw 'GET /../nothing HTTP/1.1\r\n\r\n')" "HTTP/1.1 403 Forbidden"
check "D  error carries HTML body + headers" bash -c "on() { ip netns exec \"\$1\" \"\${@:2}\"; }; on client curl -s -i http://10.10.3.10:8080/missing.html | grep -q '<h1>404 Not Found</h1>'"
r=$(raw '')
check "D  no request head -> closed after 10 s, no response ($r)" bash -c "echo '$r' | grep -Eq 'NO-RESPONSE after (9\.[5-9]|10\.|11\.)'"
on client curl -s --limit-rate 50k --max-time 1 -o /dev/null http://10.10.3.10:8080/big.bin
check "D  survives a client aborting mid-transfer" eq "$(code http://10.10.3.10:8080/index.html)" 200
check "D  server still running" bash -c "pgrep -f bin/http_server >/dev/null"

echo "===== Part E: our client <-> our server ====="
on client "$CLIENT" http://10.10.3.10:8080/big.bin -o "$W/out/e_big.bin" --log "$W/logs/e_client.log" 2>/dev/null
check "E  our client from our server, exit 0" eq $? 0
check "E  file matches" same "$W/out/e_big.bin" "$W/www/big.bin"
on client "$CLIENT" http://10.10.3.10:8080/missing -o "$W/out/e_404" 2>/dev/null
check "E  404 from our server -> exit 1" eq $? 1

echo "===== Loss and reordering (T10, T12) ====="
# netem on the routers' outgoing interfaces, both directions:
# 5% loss, 5 ms delay, 25% of packets sent early (reordered)
on r1 tc qdisc add dev r1-b root netem delay 5ms loss 5% reorder 25% 50%
on r2 tc qdisc add dev r2-d root netem delay 5ms loss 5% reorder 25% 50%
on client "$CLIENT" http://10.10.3.10:8000/big.bin -o "$W/out/l_c.bin" --log "$W/logs/l_client.log" 2>/dev/null
check "L  our client (receiver) under loss+reorder, exit 0" eq $? 0
check "L  file matches" same "$W/out/l_c.bin" "$W/www/big.bin"
on client curl -s --max-time 120 -o "$W/out/l_curl.bin" http://10.10.3.10:8080/big.bin
check "L  our server (sender) to curl under loss+reorder" same "$W/out/l_curl.bin" "$W/www/big.bin"
cp "$W/logs/server.log" "$W/logs/server_upto_E.log"
on client "$CLIENT" http://10.10.3.10:8080/big.bin -o "$W/out/l_e.bin" --log "$W/logs/l_e.log" 2>/dev/null
check "L  our client <- our server under loss+reorder, exit 0" eq $? 0
check "L  file matches" same "$W/out/l_e.bin" "$W/www/big.bin"
ndata=$(grep '^RECV' "$W/logs/l_client.log" | grep -vc ' len=0 ')
nacks=$(grep '^SEND' "$W/logs/l_client.log" | grep -c 'flags=0x10 .* len=0 ')
check "L  receiver ACKed every data segment ($nacks ACKs, $ndata data segments) (T11)" [ "$nacks" -ge "$ndata" ]
retx=$(grep '^SEND' "$W/logs/server.log" | awk '$NF=="mss=-" && $(NF-1)!="len=0" {print $7}' | sort | uniq -d | wc -l)
check "L  server retransmitted lost segments ($retx seqs resent)" [ "$retx" -gt 0 ]
on r1 tc qdisc del dev r1-b root; on r2 tc qdisc del dev r2-d root

echo "===== RESULT: $PASS passed, $FAIL failed ====="

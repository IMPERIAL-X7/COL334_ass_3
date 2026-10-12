#!/bin/bash
# Smoke tests that run ON THE CLIENT VM (NOT part of the submission).
# Needs, on the server VM, in ~/www (index.html, big.bin, big5.bin, ...):
#   python3 -m http.server 8000          and   our server on port 8080
# Usage: bash vm_client_smoke.sh MD5_INDEX MD5_BIG MD5_BIG5
M_INDEX="$1"; M_BIG="$2"; M_BIG5="$3"
C=~/COL334_ass_3/client/run-client
SRV=10.10.3.10
W=~/smoke; rm -rf "$W"; mkdir -p "$W"; cd "$W" || exit 1
PASS=0; FAIL=0
check() { local n="$1"; shift; if "$@"; then echo "PASS  $n"; PASS=$((PASS+1)); else echo "FAIL  $n"; FAIL=$((FAIL+1)); fi; }
eq() { [ "$1" = "$2" ]; }
md5() { md5sum "$1" | cut -d' ' -f1; }
now() { date +%s.%N; }
since() { awk -v a="$1" -v b="$(now)" 'BEGIN { printf "%.2f", b - a }'; }

echo "== client: our client vs python3 -m http.server (port 8000)"
sudo $C http://$SRV:8000/index.html -o index.html --log c_index.log 2>err1; rc=$?
check "html page, exit 0" eq $rc 0
check "html md5 = server's" eq "$(md5 index.html)" "$M_INDEX"
check "status line on stderr" grep -q "^HTTP/1.0 200 OK" err1
sudo $C http://$SRV:8000/big5.bin -o big5.bin --log c_big5.log 2>/dev/null; rc=$?
check "5 MB binary, exit 0" eq $rc 0
check "5 MB md5 = server's" eq "$(md5 big5.bin)" "$M_BIG5"
curl -s -o big5_curl.bin http://$SRV:8000/big5.bin
check "same as curl's download (R4)" eq "$(md5 big5_curl.bin)" "$(md5 big5.bin)"
check "body to stdout, nothing else (500 KB)" eq "$(sudo $C http://$SRV:8000/big.bin 2>/dev/null | md5sum | cut -d' ' -f1)" "$M_BIG"
(cd /tmp && sudo $C http://$SRV:8000/index.html -o /tmp/smoke_p.html 2>/dev/null); rc=$?
check "launcher works from another directory (/tmp)" eq $rc 0
grep -q '^10.10.3.10 server$' /etc/hosts || echo '10.10.3.10 server' | sudo tee -a /etc/hosts >/dev/null
sudo $C http://server:8000/index.html -o name.html 2>/dev/null; rc=$?
check "host name in URL (/etc/hosts), exit 0" eq $rc 0
sudo $C http://$SRV:8000/nope.html -o nope.html 2>/dev/null; rc=$?
check "404 -> exit 1" eq $rc 1
check "404 body saved" test -s nope.html
t=$(now); sudo $C http://$SRV:8999/ -o /dev/null 2>/dev/null; rc=$?; d=$(since $t)
check "refused port -> exit 2 (took ${d}s)" bash -c "[ $rc = 2 ] && awk 'BEGIN { exit !($d < 2) }'"
sudo $C ftp://$SRV/x -o /dev/null 2>/dev/null; rc=$?
check "invalid scheme -> exit 2" eq $rc 2
sudo $C http://$SRV:70000/ -o /dev/null 2>/dev/null; rc=$?
check "invalid port -> exit 2" eq $rc 2
t=$(now); sudo $C http://no-such-host.invalid/ -o /dev/null 2>/dev/null; rc=$?; d=$(since $t)
check "unknown host -> exit 2 (took ${d}s)" eq $rc 2

echo "== server: standard clients vs our server (port 8080)"
code() { curl -s -o /dev/null -w '%{http_code}' "$@"; }
ctype() { curl -s -o /dev/null -w '%{content_type}' "http://$SRV:8080/$1"; }
check "/ -> 200" eq "$(code http://$SRV:8080/)" 200
check "/sub -> 200 (dir index)" eq "$(code http://$SRV:8080/sub)" 200
check "/sub/ -> 200" eq "$(code http://$SRV:8080/sub/)" 200
check "query ignored -> 200" eq "$(code "http://$SRV:8080/index.html?x=1&y=2")" 200
check "empty file -> 200" eq "$(code http://$SRV:8080/empty.txt)" 200
check "missing -> 404" eq "$(code http://$SRV:8080/missing.html)" 404
check "POST -> 501" eq "$(code -X POST http://$SRV:8080/index.html)" 501
check "/../etc/passwd -> 403" eq "$(code --path-as-is http://$SRV:8080/../etc/passwd)" 403
check "/sub/../index.html -> 403" eq "$(code --path-as-is http://$SRV:8080/sub/../index.html)" 403
raw() {  # send an exact request with bash's /dev/tcp, print the status line
    exec 3<>/dev/tcp/$SRV/8080 || return
    printf "$1" >&3
    timeout 15 head -1 <&3 | tr -d '\r'
    exec 3<&-
}
check "no version -> 400" eq "$(raw 'GET /\r\n\r\n')" "HTTP/1.1 400 Bad Request"
check "target without / -> 400" eq "$(raw 'GET index.html HTTP/1.1\r\n\r\n')" "HTTP/1.1 400 Bad Request"
check "two spaces -> 400" eq "$(raw 'GET  / HTTP/1.1\r\n\r\n')" "HTTP/1.1 400 Bad Request"
check "501 before 403" eq "$(raw 'DELETE /../x HTTP/1.1\r\n\r\n')" "HTTP/1.1 501 Not Implemented"
check "403 before 404" eq "$(raw 'GET /../nothing HTTP/1.1\r\n\r\n')" "HTTP/1.1 403 Forbidden"
for f in index.html:text/html page.HTM:text/html small.txt:text/plain style.css:text/css \
         app.js:application/javascript data.json:application/json img.PNG:image/png \
         photo.jpeg:image/jpeg pic.gif:image/gif doc.pdf:application/pdf noext:application/octet-stream; do
    check "Content-Type ${f%%:*} -> ${f#*:}" eq "$(ctype ${f%%:*})" "${f#*:}"
done
# Raw HEAD request (curl -I would write the headers into its -o file).
exec 3<>/dev/tcp/$SRV/8080; printf 'HEAD /big5.bin HTTP/1.1\r\nHost: x\r\n\r\n' >&3
timeout 15 cat <&3 > head.txt; exec 3<&-
hlen=$(awk 'BEGIN { RS = "\r\n\r\n" } NR == 1 { print length($0) + 4 }' head.txt)
check "HEAD: Content-Length 5000000" grep -q "^Content-Length: 5000000" head.txt
check "HEAD: no body (received $(wc -c < head.txt) bytes, head is $hlen)" eq "$(wc -c < head.txt)" "$hlen"
check "error responses have an HTML body" bash -c "curl -s http://$SRV:8080/missing.html | grep -q '<h1>404 Not Found</h1>'"
curl -s -o r5_curl.bin http://$SRV:8080/big5.bin
wget -q -O r5_wget.bin http://$SRV:8080/big5.bin
sudo $C http://$SRV:8080/big5.bin -o r5_ours.bin --log e_big5.log 2>/dev/null; rc=$?
check "R5 curl md5 = original" eq "$(md5 r5_curl.bin)" "$M_BIG5"
check "R5 wget md5 = original" eq "$(md5 r5_wget.bin)" "$M_BIG5"
check "R5/Part E our client, exit 0" eq $rc 0
check "R5/Part E our client md5 = original" eq "$(md5 r5_ours.bin)" "$M_BIG5"
curl -s -o p1.bin http://$SRV:8080/big5.bin & p1=$!
curl -s -o p2.bin http://$SRV:8080/big5.bin & p2=$!
wait $p1 $p2
check "two curls at once (served one after the other)" bash -c "[ \$(md5sum p1.bin p2.bin | cut -d' ' -f1 | sort -u) = $M_BIG5 ]"
curl -s --limit-rate 50k --max-time 1 -o /dev/null http://$SRV:8080/big5.bin
check "client aborting mid-transfer: next request still 200" eq "$(code http://$SRV:8080/index.html)" 200
t=$(now)
exec 3<>/dev/tcp/$SRV/8080; got=$(timeout 20 cat <&3 | wc -c); exec 3<&-
d=$(since $t)
check "idle connection closed after ~10 s without response (${d}s, ${got} bytes)" \
    bash -c "[ $got = 0 ] && awk 'BEGIN { exit !($d > 9 && $d < 12) }'"

echo "== packet logs"
RE='^(SEND|RECV) [0-9.]+:[0-9]+ > [0-9.]+:[0-9]+ ttl=[0-9]+ id=[0-9]+ seq=[0-9]+ ack=[0-9]+ flags=0x[0-9a-f]{2} win=[0-9]+ len=[0-9]+ mss=([0-9]+|-)$'
check "every log line in §2.6 format" bash -c "! cat *.log | grep -Evq '$RE'"
check "our SENDs: win=65535, id!=0" bash -c "! grep -h '^SEND' *.log | grep -Eq 'win=[^6]| id=0 '"
check "no data segment > 1460 sent" bash -c "! grep -h '^SEND' *.log | grep -Eq 'len=(1[5-9][0-9]{2}|[2-9][0-9]{3}|[0-9]{5,})'"
check "RECV ttl=63 (1 router on the way back, A3)" bash -c "! grep -h '^RECV' *.log | grep -vq 'ttl=63'"
big=$(grep -h '^RECV' c_big5.log | awk '{split($(NF-1),a,"="); if (a[2]>1460) n++} END {print n+0}')
echo "      info: GRO-merged packets (>1460 B) received from Linux: $big"
echo "== RESULT: $PASS passed, $FAIL failed"

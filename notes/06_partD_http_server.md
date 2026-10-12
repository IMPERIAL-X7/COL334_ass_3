# Part D — HTTP Server

Code: `src/http_server.cpp` (+ `src/http_util.hpp`), launcher `server/run-server`.
Uses our TCP from Part B (`04_partB_tcp.md`). HTTP basics: `05_partC_http_client.md` §2.

---

## 1. Context: what and why
Now we're on the other side: a tiny web server, like `python3 -m http.server`, that
serves the files in a folder (the **document root**, DOCROOT) to **standard** clients
such as `curl`, `wget` or a browser. Standard clients are strict and use the kernel's
real TCP. If our TCP or HTTP is even slightly wrong, they fail. That makes this a good
test of Part B from the other direction: here **our** TCP does the sending, so our
retransmission and congestion control are used.

```
sudo ./server/run-server [-p PORT] [-d DOCROOT] [--log LOGFILE]     # defaults: 8080, ./www
```

**What you learn:** how a server parses a request, maps a URL to a file safely, and builds
a correct response; and how to keep a server alive whatever a client does.

---

## 2. Theory from zero

### 2.1 What the server does for each connection
```
wait for SYN → handshake → read the request head (max 10 s) → choose response
→ send it → close (FIN) → back to waiting
```
One connection at a time (allowed by the assignment). The next client's SYNs simply get
no answer until we're free, and its TCP retransmits them.

### 2.2 Choosing the response (Table 4, checked in this order)
| # | Condition | Status | Example |
|---|---|---|---|
| 1 | request line isn't exactly `METHOD SP TARGET SP HTTP/x.y`, or TARGET doesn't start with `/` | 400 Bad Request | `GET /` (no version), `GET  / HTTP/1.1` (two spaces), `GET index.html HTTP/1.1` |
| 2 | METHOD not GET or HEAD | 501 Not Implemented | `POST /x HTTP/1.1` |
| 3 | a path segment is `..` | 403 Forbidden | `/../etc/passwd`, `/sub/../index.html` |
| 4 | file doesn't exist | 404 Not Found | |
| 5 | otherwise | 200 OK | |

**Why the order matters:** `DELETE /../x HTTP/1.1` is 501, not 403, because rule 2 is
checked first. The tests check this.

**Why block `..`?** `..` means "parent folder". Without rule 3, `GET /../../etc/passwd`
would read files **outside** DOCROOT. That's a classic security hole ("path traversal").

### 2.3 URL → file
- Drop the query string (`/a.html?x=1` → `/a.html`). Percent-decoding (`%20`) isn't required.
- File = DOCROOT + path.
- A path ending in `/`, or naming a directory, means `index.html` inside it (`/` →
  `DOCROOT/index.html`, `/sub` → `DOCROOT/sub/index.html`).

### 2.4 The response
```
HTTP/1.1 200 OK\r\n
Content-Type: text/html\r\n        ← from the file extension (Table 5), case-insensitive
Content-Length: 1234\r\n           ← exact body size, so the client knows where it ends
Connection: close\r\n
Server: col334-server\r\n
\r\n
<body bytes>
```
- **HEAD** = "send me only the headers". The same headers as GET (including the real
  Content-Length) but **no body**. Clients use it to check size or type without downloading.
- **Error responses** carry a small HTML body such as `<h1>404 Not Found</h1>`, also with
  correct Content-Type/Length.
- **Content-Type** tells the client what the bytes are: `.html/.htm` text/html, `.txt`
  text/plain, `.css` text/css, `.js` application/javascript, `.json` application/json,
  `.png` image/png, `.jpg/.jpeg` image/jpeg, `.gif` image/gif, `.pdf` application/pdf,
  anything else application/octet-stream ("unknown binary").

---

## 3. Implementation
| Part | Code | Notes |
|---|---|---|
| Arguments | `main` | `-p` must be 1–65535 digits, `-d`, `--log`; trailing `/` removed from DOCROOT |
| Main loop | `main` | `while (true)`: a **new `TcpConnection` per client** (clean state every time), `accept(port)`, `serve_one`. Wrapped in `try/catch` so even an unexpected C++ exception can't end the server |
| Read head | `serve_one` | `recv` until `\r\n\r\n` (bare `\n\n` accepted too) with a deadline of **10 s from connection start**. On timeout, peer FIN or RST: close **without** a response. Over 64 KB of head → 400 |
| Request line | `handle_request` | split on single spaces → must be exactly 3 non-empty parts; version must be `HTTP/` digit `.` digit; target must start with `/` |
| Rules 2–5 | `handle_request` | method check → `..` segment scan → `stat()` (exists? directory? regular file?) → read the file |
| Content-Type | `content_type_for` | extension after the last `.` in the last path segment, lower-cased |
| Response | `serialize` | status line + 5 headers + body (no body for HEAD) |
| Send + close | `serve_one` | `conn.send(...)`, then `conn.close()`: all data acked, then FIN, ≤ 2 s (T9) |
| Logging | `serve_one` | one line per request on stderr: `10.10.1.10:54914 "GET /big.bin HTTP/1.1" -> 200` |

**"Reply from the address the SYN was sent to."** In `accept` (Part B) the server takes
its own source address from the SYN's **destination** address. If the server machine had
several addresses, the client would get replies from the one it contacted.

**"Never exits because of a misbehaving client."** Everything a client can do ends in one
of: a normal close; our TCP failing that connection (RST, 10 s without ACKs); or the 10 s
head timeout. Each returns to the loop. Exceptions are caught.

---

## 4. Observations and reasoning (from `tests/partBE_netns.sh`)

| Test | Result | Why |
|---|---|---|
| `curl`, `wget` and our client download the same 3 MB file | all three md5sums = original (R5) | our TCP sends reliably to Linux's TCP and to ours |
| `curl -I` (HEAD) | `Content-Length: 3000000`, no body | same headers as GET |
| 11 extensions incl. `.HTM`, `.PNG` and no extension | all Content-Types as in Table 5 | case-insensitive lookup |
| `/`, `/sub`, `/sub/` | 200 (index.html) | directory mapping |
| `/index.html?a=b` | 200 | query ignored |
| empty file | 200, Content-Length 0 | |
| missing file | 404 + HTML body | |
| `POST` | 501 | rule 2 |
| `/../etc/passwd`, `/sub/../index.html` (`curl --path-as-is` so curl doesn't clean the path itself) | 403 | rule 3 |
| `GET /`, `GET index.html HTTP/1.1`, `GET  / HTTP/1.1`, `GET / HTTX/1.1`, `BREW coffee HTTP/1.1` | 400 | rule 1 (the last: target doesn't start with `/`, so 400 before 501) |
| `DELETE /../x HTTP/1.1` | 501 | order: rule 2 before rule 3 |
| `GET /../nothing HTTP/1.1` | 403 | order: rule 3 before rule 4 |
| client connects and sends nothing | connection closed after **10.0 s**, no response | head timeout |
| curl aborted mid-download (`--max-time 1`, its kernel sends RST) | next request served normally, server still running | RST → that connection fails (T8) → back to `accept` |
| curl downloading under 5% loss + 25% reordering | file identical | our sender retransmits (T10); in one run 253 segments were resent |

## 5. Requirement checklist
| Requirement | Status |
|---|---|
| runs until killed, one connection at a time, never exits because of a client | ✓ |
| any local address on PORT; reply from the SYN's destination address | ✓ |
| read head, one response, close (T9); no head in 10 s → close without response | ✓ |
| Table 4 in order | ✓ (each rule and the ordering tested) |
| query ignored; `/` or directory → index.html | ✓ |
| HTTP/1.1, correct Content-Length, Content-Type, Connection: close on every response; HTML body on errors | ✓ |
| HEAD = GET headers, no body | ✓ |
| Content-Type table, case-insensitive | ✓ |

## 6. Likely viva questions
- *What stops `GET /../../etc/passwd`?* Rule 3: any `..` segment → 403, checked before touching the disk.
- *Why a new TcpConnection per client?* A clean state (sequence numbers, buffers, timers)
  for every connection, and no risk of leftovers from a failed one.
- *What if two clients connect at once?* The second one's SYNs are ignored while we're
  busy. Its TCP retransmits the SYN (1 s, 2 s, 4 s, … in Linux) until we accept it.
- *Why does HEAD need the real Content-Length?* It must be exactly what GET would send.
- *What does `--path-as-is` do in curl?* Stops curl from removing `..` itself before sending.

## 7. On the VMs (report R5)
```
# server VM
mkdir -p www && cp somefile.bin www/
sudo ./server/run-server -p 8080 -d ./www --log server.log
# client VM
curl -s -o f_curl.bin http://10.10.3.10:8080/somefile.bin
wget -q -O f_wget.bin http://10.10.3.10:8080/somefile.bin
sudo ./client/run-client http://10.10.3.10:8080/somefile.bin -o f_ours.bin; echo "exit=$?"
md5sum f_curl.bin f_wget.bin f_ours.bin      # compare with md5sum of the original on the server
```

# Part C — HTTP Client

Code: `src/http_client.cpp` (+ `src/http_util.hpp`), launcher `client/run-client`.
Uses our TCP from Part B (`04_partB_tcp.md`).

---

## 1. Context: what and why
**HTTP** (HyperText Transfer Protocol) is the language browsers and web servers speak.
It runs *on top of* TCP: TCP delivers a reliable byte stream, and HTTP decides what those
bytes mean. Our client is a tiny `curl`: give it a URL, it downloads the thing and saves
the **body** (the actual file, without the HTTP headers).

**What you learn:** the structure of HTTP messages, and the three ways a receiver can
know **where a response body ends** (that's the hard part of an HTTP client).

Usage:
```
sudo ./client/run-client URL [-o OUTFILE] [--log LOGFILE]
```

---

## 2. Theory from zero

### 2.1 URLs
```
http://10.10.3.10:8000/search?q=tcp
└─┬──┘ └───┬────┘ └┬─┘└───┬───┘└─┬─┘
scheme    host     port  path   query
```
- **host**: an IPv4 address or a name. A name is turned into an address with
  `getaddrinfo()`, the C library's lookup function. It reads `/etc/hosts` and asks DNS.
  It's not an HTTP or packet library, so it's allowed.
- **port**: 80 if not written. **path**: `/` if not written. The **query** (`?…`) is part of
  what we send.
- A `#fragment` is only for the browser and is never sent, so we drop it.

### 2.2 An HTTP request (what we send)
```
GET /search?q=tcp HTTP/1.1\r\n          ← request line: METHOD TARGET VERSION
Host: 10.10.3.10:8000\r\n               ← required in HTTP/1.1: the host exactly as in the URL
User-Agent: col334-client\r\n
Accept: */*\r\n
Connection: close\r\n                   ← "close the connection after this response"
\r\n                                    ← empty line = end of the head
```
`\r\n` (CR LF, carriage return + line feed) ends every line in HTTP. Rules from the
assignment: exactly one GET, target exactly as in the URL, Host exactly as written,
`Connection: close`, and **no `Accept-Encoding`**. Otherwise the server might compress
the body, and we'd save compressed bytes.

### 2.3 An HTTP response (what we receive)
```
HTTP/1.1 200 OK\r\n                     ← status line: VERSION CODE REASON
Content-Type: text/html\r\n
Content-Length: 52\r\n
\r\n
<html>...52 bytes...                    ← body
```
Status codes: 2xx success (200 OK), 3xx redirect (301), 4xx client error (404 Not
Found), 5xx server error. 1xx are "interim" responses (e.g. `100 Continue`) that come
before the real one.

### 2.4 Where does the body end? (response framing)
TCP is just a stream of bytes. The client must work out the body's length:
1. **`Content-Length: N`**: read exactly N bytes.
2. **`Transfer-Encoding: chunked`**: the body comes in pieces, each preceded by its size
   in **hexadecimal**:
   ```
   1a;name=value\r\n      ← 0x1a = 26 bytes follow (";name=value" = chunk extension, ignored)
   <26 bytes>\r\n
   0\r\n                  ← size 0 = last chunk
   X-Trailer: y\r\n       ← optional trailer headers (ignored)
   \r\n
   ```
   Servers use this when they don't know the length in advance.
3. **Neither:** the body ends when the server **closes** the connection (its FIN).

Header names are **case-insensitive** (`content-length`, `Content-Length` and
`CONTENT-LENGTH` mean the same), so we store them in lower case.
Responses `204`/`304` never have a body.

### 2.5 Exit codes (how scripts know what happened)
| Code | Meaning |
|---|---|
| 0 | complete response with a 2xx status |
| 1 | complete response with any other status (body still saved; redirects not followed) |
| 2 | anything else: invalid URL, DNS failure, refused, timeout, incomplete body |

---

## 3. Implementation
| Step | Code | Notes |
|---|---|---|
| Arguments | `main` | URL plus `-o` and `--log` in any order; anything else → usage, exit 2 |
| URL | `parse_url` | case-insensitive `http://`; host = up to `/`, `?` or `#`; port 1–65535 only; rejects empty host and `user@`; target `/` if empty; `?q` alone becomes `/?q` |
| Name → IP | `resolve` | `inet_pton` for dotted addresses, else `getaddrinfo(AF_INET)` |
| Connect | `TcpConnection::connect` | handshake from Part B; failure → print reason, exit 2 |
| Request | `main` | built as in §2.2 and passed to `conn.send()` |
| Reading | `ResponseReader` | keeps every received byte in `data`. `read_line` (until CRLF), `need(n)` (until n bytes), `read_more` (one `recv`, **15 s idle timeout** → exit 2) |
| Head | `main` | status line must look like `HTTP/x.y DDD …`; headers into a lower-case map; 1xx responses skipped |
| Body | `main`, `read_chunked` | chunked (checked first, as the standard says it wins over Content-Length) → Content-Length → read until close |
| Output | `main` | body to `-o` file (binary mode) or stdout; status line to **stderr** |
| Close | `conn.close()` | T9 teardown, also on errors |

Design choices and why:
- **The whole body is kept in memory, then written.** Simple to explain, and fine for files of
  tens of MB. A streaming design would be needed for multi-GB files.
- **15 s idle timeout.** If the server stops sending without closing, we must not hang
  forever (exit 2 = "timeout"). Our TCP gives up on *sending* after 10 s (T10). This is the
  matching rule for *receiving*.
- **An incomplete body is still written** (whatever arrived) but exits 2, so a script can tell.
- **Chunk sizes are validated** (hex digits only, sane length). A malformed chunk counts as an
  incomplete response.

---

## 4. Observations and reasoning
All from `tests/partBE_netns.sh` (client machine → server machine, through r1 and r2).
Standard servers: `python3 -m http.server` on port 8000, and a test-only helper
(`tests/test_server.py`, port 9000) for chunked/close/broken responses that
`http.server` can't produce.

| Test | Result | Why |
|---|---|---|
| html page from http.server | exit 0, identical file, `HTTP/1.0 200 OK` on stderr | Content-Length framing. (Python's http.server answers with HTTP/1.0, which we accept.) |
| 3 MB random binary | exit 0, md5 equals the original and **equals curl's download of the same URL** (R4) | Reliable TCP + exact framing; binary-safe (`std::string` holds any bytes, `fwrite` in "wb" mode) |
| no `-o` | body on stdout, identical | |
| `http://server.test:8000/…` (name in `/etc/hosts`) | exit 0 | `getaddrinfo` resolves names |
| 404 | exit 1, body saved | "complete response, other status" |
| chunked, with chunk extensions + trailer, chunk sizes 1 B … 70000 B | exit 0, body identical | extensions after `;` and trailers ignored |
| no length, body until close | exit 0, identical | the server's FIN ends the body (`recv` returns 0) |
| `cOnTeNt-LeNgTh` | identical | header names lower-cased |
| `100 Continue` before `200` | exit 0, body "ok" | interim response skipped |
| 301 redirect | exit 1, body "moved" saved, not followed | as required |
| `/echo?q=tcp&x=1` (server echoes our request) | `GET /echo?q=tcp&x=1 HTTP/1.1`, `Host: 10.10.3.10:9000`, `Connection: close`, no Accept-Encoding | request built exactly as required |
| Content-Length 1000 but only 10 bytes then close | exit 2 | incomplete body |
| chunked body cut off | exit 2 | incomplete body |
| `ftp://…`, port 99999, unknown host | exit 2 each | invalid URL / DNS failure |
| port with no server | exit 2 in **0.014 s** | RST → abort (T8) |
| unreachable 10.10.3.99 | exit 2 after 8 s, 8 SYNs | T7 |
| 3 MB under 5% loss + reordering | exit 0, md5 matches | Part B reliability (T10–T12) |

## 5. Requirement checklist
| Requirement | Status |
|---|---|
| URL forms, default port 80 / path `/`, query string kept | ✓ |
| one GET, HTTP/1.1, target exact, Host exact, Connection: close, no Accept-Encoding | ✓ (echo test) |
| Content-Length / chunked (ext + trailers ignored) / until close; case-insensitive names | ✓ |
| body to OUTFILE or stdout; status line to stderr | ✓ |
| exit codes 0 / 1 / 2 | ✓ |
| close the connection (T9) after the response | ✓ |

## 6. Likely viva questions
- *How does your client know the body has ended?* §2.4, the three cases.
- *Why no Accept-Encoding?* The server could then gzip the body, and we'd save compressed bytes.
- *Why is chunked checked before Content-Length?* The HTTP standard says Transfer-Encoding
  overrides Content-Length (a message with both is suspicious, and chunked is what's really
  on the wire).
- *What if the server sends more bytes than Content-Length?* We only use the first N.
- *Why does R4 compare with curl?* To prove the bytes we saved are exactly what a standard
  client gets for the same URL.

## 7. On the VMs (report R4)
```
# server VM
python3 -m http.server 8000        # in a folder with index.html and a ≥100 KB binary
# client VM
sudo ./client/run-client http://10.10.3.10:8000/index.html -o page.html; echo "exit=$?"
sudo ./client/run-client http://10.10.3.10:8000/big.bin -o big.bin;     echo "exit=$?"
curl -s -o page_curl.html http://10.10.3.10:8000/index.html
curl -s -o big_curl.bin  http://10.10.3.10:8000/big.bin
md5sum page.html page_curl.html big.bin big_curl.bin
```

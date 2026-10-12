// HTTP/1.1 client over our own TCP (assignment Part C).
//
//   run-client URL [-o OUTFILE] [--log LOGFILE]
//
// Exit codes: 0 = complete 2xx response, 1 = complete non-2xx response,
//             2 = anything else (bad URL, DNS failure, refused, timeout, cut short).
#include <arpa/inet.h>
#include <netdb.h>
#include <sys/socket.h>

#include <cstdio>
#include <cstdlib>
#include <map>
#include <string>

#include "http_util.hpp"
#include "packet.hpp"
#include "raw_socket.hpp"
#include "tcp.hpp"

namespace {

const int kExitOk = 0;
const int kExitHttpError = 1;
const int kExitFailure = 2;
const auto kIdleTimeout = std::chrono::seconds(15);  // give up if the server goes silent

struct Url {
    std::string host;         // name or IPv4 address
    std::string host_header;  // HOST[:PORT] exactly as written
    uint16_t port = 80;
    std::string target;       // PATH (+ query) exactly as written, "/" if absent
};

// http://HOST[:PORT][/PATH]
bool parse_url(const std::string& url, Url* out) {
    const std::string scheme = "http://";
    if (url.size() < scheme.size() || to_lower(url.substr(0, scheme.size())) != scheme) {
        return false;
    }
    std::string rest = url.substr(scheme.size());
    size_t auth_end = rest.find_first_of("/?#");
    std::string authority = rest.substr(0, auth_end);
    std::string target = auth_end == std::string::npos ? "" : rest.substr(auth_end);

    if (authority.empty() || authority.find('@') != std::string::npos) {
        return false;  // no host, or user:password@ (not supported)
    }
    out->host_header = authority;
    size_t colon = authority.find(':');
    if (colon == std::string::npos) {
        out->host = authority;
        out->port = 80;
    } else {
        out->host = authority.substr(0, colon);
        std::string port = authority.substr(colon + 1);
        if (port.empty()) {
            out->port = 80;
        } else {
            if (port.size() > 5 || port.find_first_not_of("0123456789") != std::string::npos) {
                return false;
            }
            long p = std::stol(port);
            if (p < 1 || p > 65535) {
                return false;
            }
            out->port = uint16_t(p);
        }
    }
    if (out->host.empty()) {
        return false;
    }
    // A "#fragment" is never sent to the server.
    size_t hash = target.find('#');
    if (hash != std::string::npos) {
        target.erase(hash);
    }
    if (target.empty() || target[0] == '?') {
        target = "/" + target;
    }
    out->target = target;
    return true;
}

// IPv4 literal, or a name looked up with the system resolver (/etc/hosts, DNS).
bool resolve(const std::string& host, uint32_t* ip) {
    in_addr a;
    if (inet_pton(AF_INET, host.c_str(), &a) == 1) {
        *ip = ntohl(a.s_addr);
        return true;
    }
    addrinfo hints = {};
    hints.ai_family = AF_INET;
    addrinfo* res = nullptr;
    if (getaddrinfo(host.c_str(), nullptr, &hints, &res) != 0 || res == nullptr) {
        return false;
    }
    *ip = ntohl(reinterpret_cast<sockaddr_in*>(res->ai_addr)->sin_addr.s_addr);
    freeaddrinfo(res);
    return true;
}

// Reads the response from the connection, keeping everything received in `data`.
class ResponseReader {
public:
    explicit ResponseReader(TcpConnection& conn) : conn_(conn) {}

    std::string data;  // bytes received so far
    bool eof = false;  // the server closed its side

    // Receives more bytes. False on EOF, error or timeout.
    bool read_more() {
        if (eof) {
            return false;
        }
        long n = conn_.recv(data, Clock::now() + kIdleTimeout);
        if (n == 0) {
            eof = true;
        }
        return n > 0;
    }

    // Makes sure at least `n` bytes are in `data`.
    bool need(size_t n) {
        while (data.size() < n) {
            if (!read_more()) {
                return false;
            }
        }
        return true;
    }

    // Finds the next CRLF at or after `pos` and returns the line before it.
    bool read_line(size_t* pos, std::string* line) {
        while (true) {
            size_t crlf = data.find("\r\n", *pos);
            if (crlf != std::string::npos) {
                *line = data.substr(*pos, crlf - *pos);
                *pos = crlf + 2;
                return true;
            }
            if (!read_more()) {
                return false;
            }
        }
    }

private:
    TcpConnection& conn_;
};

// Transfer-Encoding: chunked. Each chunk is "<hex size>[;ext]\r\n<data>\r\n";
// a chunk of size 0 ends the body, followed by optional trailers and "\r\n".
bool read_chunked(ResponseReader& rd, size_t pos, std::string* body) {
    while (true) {
        std::string line;
        if (!rd.read_line(&pos, &line)) {
            return false;
        }
        size_t semi = line.find(';');
        std::string hex = trim(line.substr(0, semi));  // ignore chunk extensions
        if (hex.empty() || hex.find_first_not_of("0123456789abcdefABCDEF") != std::string::npos ||
            hex.size() > 15) {
            return false;
        }
        size_t size = std::stoull(hex, nullptr, 16);
        if (size == 0) {
            break;
        }
        if (!rd.need(pos + size + 2)) {
            return false;
        }
        body->append(rd.data, pos, size);
        if (rd.data.compare(pos + size, 2, "\r\n") != 0) {
            return false;
        }
        pos += size + 2;
    }
    // Trailer lines (ignored) until an empty line.
    while (true) {
        std::string line;
        if (!rd.read_line(&pos, &line)) {
            return false;
        }
        if (line.empty()) {
            return true;
        }
    }
}

void usage() {
    fprintf(stderr, "usage: run-client URL [-o OUTFILE] [--log LOGFILE]\n");
}

}  // namespace

int main(int argc, char** argv) {
    std::string url_text, outfile, logfile;
    for (int i = 1; i < argc; i++) {
        std::string arg = argv[i];
        if ((arg == "-o" || arg == "--log") && i + 1 < argc) {
            (arg == "-o" ? outfile : logfile) = argv[++i];
        } else if (url_text.empty() && !arg.empty() && arg[0] != '-') {
            url_text = arg;
        } else {
            usage();
            return kExitFailure;
        }
    }
    if (url_text.empty()) {
        usage();
        return kExitFailure;
    }

    Url url;
    if (!parse_url(url_text, &url)) {
        fprintf(stderr, "error: invalid URL: %s\n", url_text.c_str());
        return kExitFailure;
    }
    uint32_t ip = 0;
    if (!resolve(url.host, &ip)) {
        fprintf(stderr, "error: cannot resolve host: %s\n", url.host.c_str());
        return kExitFailure;
    }

    RawSocket sock;
    std::string err;
    if (!sock.open(&err)) {
        fprintf(stderr, "error: %s\n", err.c_str());
        return kExitFailure;
    }
    PacketLog log;
    if (!logfile.empty() && !log.open(logfile)) {
        fprintf(stderr, "error: cannot open log file %s\n", logfile.c_str());
        return kExitFailure;
    }

    TcpConnection conn(sock, log);
    if (!conn.connect(ip, url.port)) {
        fprintf(stderr, "error: %s\n", conn.error().c_str());
        return kExitFailure;
    }

    // Exactly one GET; Host as written; Connection: close; no Accept-Encoding.
    std::string request = "GET " + url.target + " HTTP/1.1\r\n"
                          "Host: " + url.host_header + "\r\n"
                          "User-Agent: col334-client\r\n"
                          "Accept: */*\r\n"
                          "Connection: close\r\n"
                          "\r\n";
    conn.send(request);

    ResponseReader rd(conn);
    size_t pos = 0;
    std::string status_line;
    int status = 0;
    std::map<std::string, std::string> headers;
    bool complete = false;
    std::string body;

    // Read the response head; skip interim 1xx responses (e.g. 100 Continue).
    bool head_ok = false;
    while (true) {
        if (!rd.read_line(&pos, &status_line)) {
            break;
        }
        // "HTTP/1.1 200 OK"
        if (status_line.compare(0, 5, "HTTP/") != 0 || status_line.size() < 12 ||
            status_line[8] != ' ' || !is_digit(status_line[9]) || !is_digit(status_line[10]) ||
            !is_digit(status_line[11])) {
            break;
        }
        status = std::atoi(status_line.substr(9, 3).c_str());
        headers.clear();
        bool headers_ok = true;
        std::string line;
        while (true) {
            if (!rd.read_line(&pos, &line)) {
                headers_ok = false;
                break;
            }
            if (line.empty()) {
                break;  // end of head
            }
            size_t colon = line.find(':');
            if (colon != std::string::npos) {
                // Header names are case-insensitive: store them in lower case.
                headers[to_lower(trim(line.substr(0, colon)))] = trim(line.substr(colon + 1));
            }
        }
        if (!headers_ok) {
            break;
        }
        if (status >= 100 && status < 200 && status != 101) {
            continue;  // interim response; the real one follows
        }
        head_ok = true;
        break;
    }

    if (head_ok) {
        fprintf(stderr, "%s\n", status_line.c_str());
        std::string te = to_lower(headers.count("transfer-encoding") ? headers["transfer-encoding"] : "");
        if (status == 204 || status == 304) {
            complete = true;  // these never have a body
        } else if (te.find("chunked") != std::string::npos) {
            complete = read_chunked(rd, pos, &body);
        } else if (headers.count("content-length")) {
            const std::string& cl = headers["content-length"];
            if (!cl.empty() && cl.find_first_not_of("0123456789") == std::string::npos &&
                cl.size() < 19) {
                size_t len = std::stoull(cl);
                complete = rd.need(pos + len);
                body = rd.data.substr(pos, len);
            }
        } else {
            // Body ends when the server closes the connection.
            while (rd.read_more()) {
            }
            complete = rd.eof;
            body = rd.data.substr(pos);
        }
    } else {
        fprintf(stderr, "error: no valid HTTP response received\n");
    }

    // Save the body (even for non-2xx statuses).
    if (head_ok) {
        FILE* out = outfile.empty() ? stdout : fopen(outfile.c_str(), "wb");
        if (!out) {
            fprintf(stderr, "error: cannot open %s\n", outfile.c_str());
            conn.close();
            return kExitFailure;
        }
        fwrite(body.data(), 1, body.size(), out);
        if (out == stdout) {
            fflush(stdout);
        } else {
            fclose(out);
        }
    }

    conn.close();  // T9
    if (!complete) {
        if (conn.failed()) {
            fprintf(stderr, "error: %s\n", conn.error().c_str());
        } else if (head_ok) {
            fprintf(stderr, "error: incomplete response body\n");
        }
        return kExitFailure;
    }
    return (status >= 200 && status < 300) ? kExitOk : kExitHttpError;
}

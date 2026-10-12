// HTTP/1.1 file server over our own TCP (assignment Part D).
//
//   run-server [-p PORT] [-d DOCROOT] [--log LOGFILE]
//
// One connection at a time: accept, read the request head, send one
// response, close. Runs until killed.
#include <sys/stat.h>

#include <cstdio>
#include <exception>
#include <fstream>
#include <sstream>
#include <string>
#include <vector>

#include "http_util.hpp"
#include "packet.hpp"
#include "raw_socket.hpp"
#include "tcp.hpp"

namespace {

const auto kHeadTimeout = std::chrono::seconds(10);  // request head must arrive within 10 s
const size_t kMaxHead = 64 * 1024;                   // refuse absurdly large request heads

struct Response {
    int status = 200;
    std::string reason = "OK";
    std::string content_type = "text/html";
    std::string body;
};

// Table 5: Content-Type by file extension (case-insensitive).
std::string content_type_for(const std::string& path) {
    size_t slash = path.rfind('/');
    size_t dot = path.rfind('.');
    if (dot == std::string::npos || (slash != std::string::npos && dot < slash)) {
        return "application/octet-stream";
    }
    std::string ext = to_lower(path.substr(dot + 1));
    if (ext == "html" || ext == "htm") return "text/html";
    if (ext == "txt") return "text/plain";
    if (ext == "css") return "text/css";
    if (ext == "js") return "application/javascript";
    if (ext == "json") return "application/json";
    if (ext == "png") return "image/png";
    if (ext == "jpg" || ext == "jpeg") return "image/jpeg";
    if (ext == "gif") return "image/gif";
    if (ext == "pdf") return "application/pdf";
    return "application/octet-stream";
}

Response error_response(int status, const std::string& reason) {
    Response r;
    r.status = status;
    r.reason = reason;
    r.content_type = "text/html";
    std::string title = std::to_string(status) + " " + reason;
    r.body = "<html><head><title>" + title + "</title></head><body><h1>" + title +
             "</h1></body></html>\n";
    return r;
}

// "HTTP/x.y" with single digits.
bool valid_version(const std::string& v) {
    return v.size() == 8 && v.compare(0, 5, "HTTP/") == 0 && is_digit(v[5]) && v[6] == '.' &&
           is_digit(v[7]);
}

bool read_file(const std::string& path, std::string* out) {
    std::ifstream in(path, std::ios::binary);
    if (!in) {
        return false;
    }
    std::ostringstream ss;
    ss << in.rdbuf();
    *out = ss.str();
    return !in.bad();
}

// Chooses the response for a request line, checking Table 4 in order.
// *head_only is set for HEAD requests.
Response handle_request(const std::string& request_line, const std::string& docroot,
                        bool* head_only) {
    *head_only = false;

    // 1. METHOD SP TARGET SP HTTP/x.y, and TARGET starts with "/".
    std::vector<std::string> parts;
    size_t start = 0;
    while (true) {
        size_t sp = request_line.find(' ', start);
        parts.push_back(request_line.substr(start, sp - start));
        if (sp == std::string::npos) {
            break;
        }
        start = sp + 1;
    }
    if (parts.size() != 3 || parts[0].empty() || !valid_version(parts[2]) ||
        parts[1].empty() || parts[1][0] != '/') {
        return error_response(400, "Bad Request");
    }
    const std::string& method = parts[0];
    const std::string& target = parts[1];

    // 2. Only GET and HEAD.
    if (method != "GET" && method != "HEAD") {
        return error_response(501, "Not Implemented");
    }
    *head_only = method == "HEAD";

    // Ignore the query string.
    std::string path = target.substr(0, target.find('?'));

    // 3. No ".." path segment (would escape DOCROOT).
    size_t seg_start = 1;
    while (seg_start <= path.size()) {
        size_t slash = path.find('/', seg_start);
        size_t seg_end = slash == std::string::npos ? path.size() : slash;
        if (path.compare(seg_start, seg_end - seg_start, "..") == 0 && seg_end - seg_start == 2) {
            return error_response(403, "Forbidden");
        }
        seg_start = seg_end + 1;
    }

    // 4. Map to a file: DOCROOT + path; a directory means its index.html.
    std::string file = docroot + path;
    struct stat st;
    if (path.back() == '/') {
        file += "index.html";
    } else if (stat(file.c_str(), &st) == 0 && S_ISDIR(st.st_mode)) {
        file += "/index.html";
    }
    Response r;
    if (stat(file.c_str(), &st) != 0 || !S_ISREG(st.st_mode) || !read_file(file, &r.body)) {
        return error_response(404, "Not Found");
    }

    // 5. 200 OK.
    r.status = 200;
    r.reason = "OK";
    r.content_type = content_type_for(file);
    return r;
}

std::string serialize(const Response& r, bool head_only) {
    std::string out = "HTTP/1.1 " + std::to_string(r.status) + " " + r.reason + "\r\n";
    out += "Content-Type: " + r.content_type + "\r\n";
    out += "Content-Length: " + std::to_string(r.body.size()) + "\r\n";
    out += "Connection: close\r\n";
    out += "Server: col334-server\r\n";
    out += "\r\n";
    if (!head_only) {
        out += r.body;  // HEAD: same headers, no body
    }
    return out;
}

// Position just after the blank line ending the request head, or npos.
size_t head_end(const std::string& data) {
    size_t p = data.find("\r\n\r\n");
    if (p != std::string::npos) {
        return p + 4;
    }
    p = data.find("\n\n");  // be lenient with clients that send bare LF
    return p == std::string::npos ? std::string::npos : p + 2;
}

void serve_one(TcpConnection& conn, const std::string& docroot) {
    std::string peer = ip_to_string(conn.peer_ip()) + ":" + std::to_string(conn.peer_port());
    Clock::time_point deadline = Clock::now() + kHeadTimeout;
    std::string data;
    while (head_end(data) == std::string::npos) {
        if (data.size() > kMaxHead) {
            conn.send(serialize(error_response(400, "Bad Request"), false));
            conn.close();
            fprintf(stderr, "%s request head too large -> 400\n", peer.c_str());
            return;
        }
        long n = conn.recv(data, deadline);
        if (n <= 0) {
            // Timed out, peer closed early, or reset: close without a response.
            fprintf(stderr, "%s no complete request head (%s)\n", peer.c_str(),
                    conn.failed() ? conn.error().c_str() : (n == 0 ? "peer closed" : "timeout"));
            conn.close();
            return;
        }
    }
    std::string request_line = data.substr(0, data.find('\n'));
    if (!request_line.empty() && request_line.back() == '\r') {
        request_line.pop_back();
    }
    bool head_only = false;
    Response r = handle_request(request_line, docroot, &head_only);
    conn.send(serialize(r, head_only));
    conn.close();
    fprintf(stderr, "%s \"%s\" -> %d%s\n", peer.c_str(), request_line.c_str(), r.status,
            conn.failed() ? (" (" + conn.error() + ")").c_str() : "");
}

void usage() {
    fprintf(stderr, "usage: run-server [-p PORT] [-d DOCROOT] [--log LOGFILE]\n");
}

}  // namespace

int main(int argc, char** argv) {
    long port = 8080;
    std::string docroot = "./www";
    std::string logfile;
    for (int i = 1; i < argc; i++) {
        std::string arg = argv[i];
        if (arg == "-p" && i + 1 < argc) {
            std::string p = argv[++i];
            if (p.empty() || p.size() > 5 || p.find_first_not_of("0123456789") != std::string::npos) {
                usage();
                return 2;
            }
            port = std::stol(p);
        } else if (arg == "-d" && i + 1 < argc) {
            docroot = argv[++i];
        } else if (arg == "--log" && i + 1 < argc) {
            logfile = argv[++i];
        } else {
            usage();
            return 2;
        }
    }
    if (port < 1 || port > 65535) {
        usage();
        return 2;
    }
    while (docroot.size() > 1 && docroot.back() == '/') {
        docroot.pop_back();  // the request path brings its own leading "/"
    }

    RawSocket sock;
    std::string err;
    if (!sock.open(&err)) {
        fprintf(stderr, "error: %s\n", err.c_str());
        return 2;
    }
    PacketLog log;
    if (!logfile.empty() && !log.open(logfile)) {
        fprintf(stderr, "error: cannot open log file %s\n", logfile.c_str());
        return 2;
    }
    fprintf(stderr, "serving %s on port %ld\n", docroot.c_str(), port);

    while (true) {
        // A fresh connection object per client; nothing a client does can end the loop.
        try {
            TcpConnection conn(sock, log);
            conn.accept(uint16_t(port));
            serve_one(conn, docroot);
        } catch (const std::exception& e) {
            fprintf(stderr, "error while serving: %s\n", e.what());
        }
    }
}

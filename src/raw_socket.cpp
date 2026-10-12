#include "raw_socket.hpp"

#include <arpa/inet.h>
#include <netinet/in.h>
#include <poll.h>
#include <sys/socket.h>
#include <unistd.h>

#include <cerrno>
#include <cstring>

RawSocket::~RawSocket() {
    if (fd_ >= 0) {
        close(fd_);
    }
}

bool RawSocket::open(std::string* error) {
    fd_ = socket(AF_INET, SOCK_RAW, IPPROTO_TCP);
    if (fd_ < 0) {
        *error = std::string("raw socket: ") + strerror(errno) + " (run as root)";
        return false;
    }
    // We supply the complete IPv4 header ourselves (assignment §6.2).
    int on = 1;
    if (setsockopt(fd_, IPPROTO_IP, IP_HDRINCL, &on, sizeof on) < 0) {
        *error = std::string("IP_HDRINCL: ") + strerror(errno);
        return false;
    }
    // A bigger receive buffer so bursts of packets aren't dropped before we read them.
    int rcvbuf = 4 * 1024 * 1024;
    setsockopt(fd_, SOL_SOCKET, SO_RCVBUF, &rcvbuf, sizeof rcvbuf);
    return true;
}

bool RawSocket::send(const std::vector<uint8_t>& packet, uint32_t dst_ip) {
    sockaddr_in to;
    memset(&to, 0, sizeof to);
    to.sin_family = AF_INET;
    to.sin_addr.s_addr = htonl(dst_ip);
    ssize_t n = sendto(fd_, packet.data(), packet.size(), 0,
                       reinterpret_cast<sockaddr*>(&to), sizeof to);
    return n == ssize_t(packet.size());
}

long RawSocket::receive(uint8_t* buf, size_t cap, int timeout_ms) {
    pollfd p;
    p.fd = fd_;
    p.events = POLLIN;
    p.revents = 0;
    int r = poll(&p, 1, timeout_ms);
    if (r < 0) {
        return errno == EINTR ? 0 : -1;
    }
    if (r == 0) {
        return 0;
    }
    ssize_t n = recv(fd_, buf, cap, MSG_DONTWAIT);
    if (n < 0) {
        return (errno == EAGAIN || errno == EWOULDBLOCK || errno == EINTR) ? 0 : -1;
    }
    return n;
}

bool local_address_for(uint32_t dst_ip, uint32_t* src_ip) {
    int fd = socket(AF_INET, SOCK_DGRAM, 0);
    if (fd < 0) {
        return false;
    }
    sockaddr_in to;
    memset(&to, 0, sizeof to);
    to.sin_family = AF_INET;
    to.sin_port = htons(9);  // any port; a UDP connect sends no packet
    to.sin_addr.s_addr = htonl(dst_ip);
    bool ok = false;
    if (connect(fd, reinterpret_cast<sockaddr*>(&to), sizeof to) == 0) {
        sockaddr_in me;
        socklen_t len = sizeof me;
        if (getsockname(fd, reinterpret_cast<sockaddr*>(&me), &len) == 0) {
            *src_ip = ntohl(me.sin_addr.s_addr);
            ok = true;
        }
    }
    close(fd);
    return ok;
}

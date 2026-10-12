// Thin wrapper around the raw IP socket all our TCP traffic goes through.
#pragma once
#include <cstddef>
#include <cstdint>
#include <string>
#include <vector>

class RawSocket {
public:
    RawSocket() = default;
    ~RawSocket();
    RawSocket(const RawSocket&) = delete;
    RawSocket& operator=(const RawSocket&) = delete;

    // Opens socket(AF_INET, SOCK_RAW, IPPROTO_TCP) with IP_HDRINCL, so it
    // receives a copy of every incoming TCP packet and sends packets whose
    // IPv4 header we built ourselves. Needs root. On failure, *error is set.
    bool open(std::string* error);

    // Sends a complete IPv4 packet to dst_ip (host byte order).
    bool send(const std::vector<uint8_t>& packet, uint32_t dst_ip);

    // Waits up to timeout_ms (0 = don't wait) for one packet and copies it,
    // IPv4 header included, into buf. Returns its length, 0 if nothing
    // arrived in time, or -1 on error.
    long receive(uint8_t* buf, size_t cap, int timeout_ms);

private:
    int fd_ = -1;
};

// Asks the kernel's routing table which of our addresses it would use to
// reach dst_ip (by connecting a UDP socket, which sends nothing, and reading
// its local address). Returns false if there is no route.
bool local_address_for(uint32_t dst_ip, uint32_t* src_ip);

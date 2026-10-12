// Building and parsing IPv4 + TCP packets byte by byte, and the packet log.
#pragma once
#include <cstdint>
#include <cstdio>
#include <string>
#include <vector>

// TCP flag bits (byte 13 of the TCP header).
namespace tcpflag {
const uint8_t FIN = 0x01;
const uint8_t SYN = 0x02;
const uint8_t RST = 0x04;
const uint8_t PSH = 0x08;
const uint8_t ACK = 0x10;
}

// One TCP segment together with the IPv4 fields we care about.
// All numbers are in host byte order; conversion happens in build/parse.
struct Segment {
    uint32_t src_ip = 0;
    uint32_t dst_ip = 0;
    uint8_t ttl = 64;
    uint16_t ip_id = 0;
    uint16_t sport = 0;
    uint16_t dport = 0;
    uint32_t seq = 0;
    uint32_t ack = 0;
    uint8_t flags = 0;
    uint16_t window = 0;
    uint16_t mss = 0;     // MSS option value; 0 means "no MSS option"
    std::string payload;  // TCP payload bytes
};

// Builds a complete IPv4 packet (IPv4 header + TCP header + payload) with
// both checksums filled in. If seg.mss != 0 the TCP header carries exactly
// one option, MSS (kind 2, length 4).
std::vector<uint8_t> build_packet(const Segment& seg);

// Parses a received IPv4 packet. Returns false (packet must be dropped) if it
// is not a well-formed, unfragmented IPv4/TCP packet or a checksum is wrong.
bool parse_packet(const uint8_t* buf, size_t len, Segment& seg);

// "10.10.1.10" from a host-byte-order address.
std::string ip_to_string(uint32_t ip);

// Writes one line per segment in the format required by assignment §2.6.
class PacketLog {
public:
    PacketLog() = default;
    ~PacketLog();
    PacketLog(const PacketLog&) = delete;
    PacketLog& operator=(const PacketLog&) = delete;

    bool open(const std::string& path);
    // dir is "SEND" or "RECV".
    void write(const char* dir, const Segment& seg);

private:
    FILE* file_ = nullptr;
};

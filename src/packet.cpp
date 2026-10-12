#include "packet.hpp"

#include <arpa/inet.h>

#include "checksum.hpp"

namespace {

const size_t kIpHeaderLen = 20;   // we never send IP options
const size_t kTcpHeaderLen = 20;  // TCP header without options
const uint8_t kProtoTcp = 6;
const uint16_t kDontFragment = 0x4000;
const size_t kMaxWirePayload = 1460;  // the MSS we announce: no single segment is larger

// Network byte order = big-endian: most significant byte first.
void put16(uint8_t* p, uint16_t v) {
    p[0] = uint8_t(v >> 8);
    p[1] = uint8_t(v);
}

void put32(uint8_t* p, uint32_t v) {
    p[0] = uint8_t(v >> 24);
    p[1] = uint8_t(v >> 16);
    p[2] = uint8_t(v >> 8);
    p[3] = uint8_t(v);
}

uint16_t get16(const uint8_t* p) {
    return uint16_t((p[0] << 8) | p[1]);
}

uint32_t get32(const uint8_t* p) {
    return (uint32_t(p[0]) << 24) | (uint32_t(p[1]) << 16) | (uint32_t(p[2]) << 8) | p[3];
}

// Reads the options area of a TCP header. Only MSS is used, others are skipped.
void parse_tcp_options(const uint8_t* opt, size_t len, Segment& seg) {
    size_t i = 0;
    while (i < len) {
        uint8_t kind = opt[i];
        if (kind == 0) {  // End of option list
            break;
        }
        if (kind == 1) {  // No-operation (padding)
            i++;
            continue;
        }
        if (i + 1 >= len) {
            break;  // truncated option
        }
        uint8_t olen = opt[i + 1];
        if (olen < 2 || i + olen > len) {
            break;  // malformed option: ignore the rest
        }
        if (kind == 2 && olen == 4) {
            seg.mss = get16(opt + i + 2);
        }
        i += olen;
    }
}

// GRO (generic receive offload): the receiving kernel may merge several
// consecutive segments of a flow into one big packet before our raw socket
// sees it. It verifies each original segment's checksum first, and leaves
// only the pseudo-header sum in the merged packet's checksum field. Such a
// packet is recognisable: its payload is bigger than any segment the peer may
// send us (our MSS), and the field holds exactly that pseudo-header sum.
// Every packet of normal size must still carry a fully correct checksum.
bool is_gro_merged(uint32_t src_ip, uint32_t dst_ip, const uint8_t* tcp, size_t tcp_len,
                   size_t tcp_hlen) {
    if (tcp_len - tcp_hlen <= kMaxWirePayload) {
        return false;
    }
    uint16_t field = get16(tcp + 16);
    return field == checksum_fold(pseudo_header_sum(src_ip, dst_ip, uint16_t(tcp_len)));
}

}  // namespace

std::vector<uint8_t> build_packet(const Segment& seg) {
    size_t tcp_hlen = kTcpHeaderLen + (seg.mss != 0 ? 4 : 0);
    size_t tcp_len = tcp_hlen + seg.payload.size();
    size_t total = kIpHeaderLen + tcp_len;
    std::vector<uint8_t> pkt(total, 0);

    // ---- IPv4 header (RFC 791) ----
    uint8_t* ip = pkt.data();
    ip[0] = 0x45;                 // version 4, header length 5 words (20 bytes)
    ip[1] = 0;                    // type of service
    put16(ip + 2, uint16_t(total));
    put16(ip + 4, seg.ip_id);     // identification
    put16(ip + 6, kDontFragment); // flags + fragment offset
    ip[8] = seg.ttl;
    ip[9] = kProtoTcp;
    // ip[10..11] = checksum, filled in below
    put32(ip + 12, seg.src_ip);
    put32(ip + 16, seg.dst_ip);
    put16(ip + 10, internet_checksum(ip, kIpHeaderLen));

    // ---- TCP header (RFC 9293) ----
    uint8_t* tcp = ip + kIpHeaderLen;
    put16(tcp + 0, seg.sport);
    put16(tcp + 2, seg.dport);
    put32(tcp + 4, seg.seq);
    put32(tcp + 8, seg.ack);
    tcp[12] = uint8_t((tcp_hlen / 4) << 4);  // data offset in 32-bit words
    tcp[13] = seg.flags;
    put16(tcp + 14, seg.window);
    // tcp[16..17] = checksum, tcp[18..19] = urgent pointer (0)
    if (seg.mss != 0) {
        tcp[20] = 2;  // kind: MSS
        tcp[21] = 4;  // length
        put16(tcp + 22, seg.mss);
    }
    for (size_t i = 0; i < seg.payload.size(); i++) {
        tcp[tcp_hlen + i] = uint8_t(seg.payload[i]);
    }
    put16(tcp + 16, tcp_checksum(seg.src_ip, seg.dst_ip, tcp, tcp_len));
    return pkt;
}

bool parse_packet(const uint8_t* buf, size_t len, Segment& seg) {
    // ---- IPv4 header ----
    if (len < kIpHeaderLen || (buf[0] >> 4) != 4) {
        return false;
    }
    size_t ip_hlen = size_t(buf[0] & 0x0F) * 4;
    size_t total = get16(buf + 2);
    if (ip_hlen < kIpHeaderLen || total < ip_hlen + kTcpHeaderLen || total > len) {
        return false;
    }
    if (buf[9] != kProtoTcp) {
        return false;
    }
    // A header with a correct checksum sums (including the checksum) to 0xFFFF,
    // so the finished checksum over it is 0.
    if (internet_checksum(buf, ip_hlen) != 0) {
        return false;
    }
    uint16_t frag = get16(buf + 6);
    if ((frag & 0x2000) || (frag & 0x1FFF)) {
        return false;  // fragments are not supported (§2.7)
    }
    seg.ip_id = get16(buf + 4);
    seg.ttl = buf[8];
    seg.src_ip = get32(buf + 12);
    seg.dst_ip = get32(buf + 16);

    // ---- TCP header ----
    const uint8_t* tcp = buf + ip_hlen;
    size_t tcp_len = total - ip_hlen;
    size_t tcp_hlen = size_t(tcp[12] >> 4) * 4;
    if (tcp_hlen < kTcpHeaderLen || tcp_hlen > tcp_len) {
        return false;
    }
    if (tcp_checksum(seg.src_ip, seg.dst_ip, tcp, tcp_len) != 0 &&
        !is_gro_merged(seg.src_ip, seg.dst_ip, tcp, tcp_len, tcp_hlen)) {
        return false;
    }
    seg.sport = get16(tcp + 0);
    seg.dport = get16(tcp + 2);
    seg.seq = get32(tcp + 4);
    seg.ack = get32(tcp + 8);
    seg.flags = tcp[13];
    seg.window = get16(tcp + 14);
    seg.mss = 0;
    parse_tcp_options(tcp + kTcpHeaderLen, tcp_hlen - kTcpHeaderLen, seg);
    seg.payload.assign(reinterpret_cast<const char*>(tcp + tcp_hlen), tcp_len - tcp_hlen);
    return true;
}

std::string ip_to_string(uint32_t ip) {
    in_addr a;
    a.s_addr = htonl(ip);
    char text[INET_ADDRSTRLEN];
    inet_ntop(AF_INET, &a, text, sizeof text);
    return text;
}

PacketLog::~PacketLog() {
    if (file_) {
        fclose(file_);
    }
}

bool PacketLog::open(const std::string& path) {
    file_ = fopen(path.c_str(), "w");
    return file_ != nullptr;
}

void PacketLog::write(const char* dir, const Segment& seg) {
    if (!file_) {
        return;
    }
    std::string mss = seg.mss != 0 ? std::to_string(seg.mss) : "-";
    fprintf(file_, "%s %s:%u > %s:%u ttl=%u id=%u seq=%u ack=%u flags=0x%02x win=%u len=%zu mss=%s\n",
            dir, ip_to_string(seg.src_ip).c_str(), unsigned(seg.sport),
            ip_to_string(seg.dst_ip).c_str(), unsigned(seg.dport), unsigned(seg.ttl),
            unsigned(seg.ip_id), unsigned(seg.seq), unsigned(seg.ack), unsigned(seg.flags),
            unsigned(seg.window), seg.payload.size(), mss.c_str());
    fflush(file_);
}

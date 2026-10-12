#include "checksum.hpp"

uint64_t checksum_add(uint64_t sum, const uint8_t* data, size_t len) {
    size_t i = 0;
    for (; i + 1 < len; i += 2) {
        sum += (uint32_t(data[i]) << 8) | data[i + 1];
    }
    if (i < len) {
        sum += uint32_t(data[i]) << 8;  // pad the odd byte with zero
    }
    return sum;
}

uint16_t checksum_fold(uint64_t sum) {
    while (sum >> 16) {
        sum = (sum & 0xFFFF) + (sum >> 16);  // end-around carry
    }
    return uint16_t(sum);
}

uint16_t checksum_finish(uint64_t sum) {
    return uint16_t(~checksum_fold(sum));
}

uint16_t internet_checksum(const uint8_t* data, size_t len) {
    return checksum_finish(checksum_add(0, data, len));
}

uint64_t pseudo_header_sum(uint32_t src_ip, uint32_t dst_ip, uint16_t tcp_len) {
    uint64_t sum = 0;
    sum += src_ip >> 16;
    sum += src_ip & 0xFFFF;
    sum += dst_ip >> 16;
    sum += dst_ip & 0xFFFF;
    sum += 6;  // zero byte + protocol number of TCP
    sum += tcp_len;
    return sum;
}

uint16_t tcp_checksum(uint32_t src_ip, uint32_t dst_ip, const uint8_t* tcp, size_t tcp_len) {
    uint64_t sum = pseudo_header_sum(src_ip, dst_ip, uint16_t(tcp_len));
    return checksum_finish(checksum_add(sum, tcp, tcp_len));
}

// Internet checksum (RFC 1071), used by both the IPv4 and the TCP header.
#pragma once
#include <cstddef>
#include <cstdint>

// Adds the bytes to a running sum as big-endian 16-bit words (an odd last
// byte is padded with a zero byte). The result is not folded or inverted.
uint64_t checksum_add(uint64_t sum, const uint8_t* data, size_t len);

// Folds the carries back into 16 bits (one's-complement addition).
uint16_t checksum_fold(uint64_t sum);

// Folds and returns the one's complement: the value put in a header.
uint16_t checksum_finish(uint64_t sum);

// Checksum of a plain block of bytes (used for the IPv4 header).
uint16_t internet_checksum(const uint8_t* data, size_t len);

// Sum of the TCP pseudo-header: source, destination, zero, protocol (6) and
// TCP length. IP addresses are in host byte order.
uint64_t pseudo_header_sum(uint32_t src_ip, uint32_t dst_ip, uint16_t tcp_len);

// TCP checksum over pseudo-header + TCP header + payload.
uint16_t tcp_checksum(uint32_t src_ip, uint32_t dst_ip, const uint8_t* tcp, size_t tcp_len);

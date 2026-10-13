// Our own TCP, running over a raw IP socket (assignment Part B).
//
// The whole connection lives in one object and runs single-threaded: every
// public call runs the same small event loop (poll_once) until it is done.
// The loop waits for a packet or for the retransmission timer, whichever
// comes first, and feeds packets to the state machine.
#pragma once
#include <chrono>
#include <cstdint>
#include <map>
#include <string>
#include <vector>

#include "packet.hpp"
#include "raw_socket.hpp"

using Clock = std::chrono::steady_clock;

class TcpConnection {
public:
    TcpConnection(RawSocket& sock, PacketLog& log);

    // Client: three-way handshake with dst_ip:dst_port (host byte order) from a
    // random port in 61000-65535. Returns false if it fails (see error()).
    bool connect(uint32_t dst_ip, uint16_t dst_port);

    // Server: waits for a SYN to `port` on any local address and completes the
    // handshake. Returns once a connection is established.
    void accept(uint16_t port);

    // Queues bytes for sending; they are sent as the windows allow while the
    // other calls run the event loop.
    void send(const std::string& data);

    // Waits until in-order bytes from the peer are available or `deadline`
    // passes. Appends them to `out` and returns how many. Returns 0 once the
    // peer has closed (FIN) and all data has been read, and -1 if the
    // connection failed or the deadline passed.
    long recv(std::string& out, Clock::time_point deadline);

    // Sends all queued data, then our FIN, and waits (at most 2 s after the
    // FIN) for the FIN to be acknowledged and for the peer's FIN.
    void close();

    bool failed() const { return failed_; }
    const std::string& error() const { return error_; }
    uint32_t peer_ip() const { return peer_ip_; }
    uint16_t peer_port() const { return peer_port_; }

private:
    enum class State {
        Closed, Listen, SynSent, SynRcvd, Established,
        FinWait1, FinWait2, Closing, CloseWait, LastAck, Done
    };

    // --- event loop and packet dispatch ---
    void poll_once(Clock::time_point deadline);
    void process_packet(const Segment& seg);
    bool synchronized() const;
    void become_established(const Segment& seg);
    void back_to_listen();
    void update_close_state();
    void fail(const std::string& why);

    // --- sending side ---
    uint32_t snd_seq(uint64_t offset) const;
    uint32_t rcv_nxt() const;
    void transmit(uint8_t flags, uint32_t seq, const std::string& payload, bool with_mss);
    void send_syn();
    void send_syn_ack();
    void send_ack();
    uint64_t send_segment(uint64_t offset, uint64_t max_len, bool retransmission);
    void try_send();
    void handle_ack(const Segment& seg);
    void on_new_ack(uint64_t acked, uint64_t ack_off);
    void on_dup_ack();
    void on_timer();
    uint64_t flight() const { return snd_nxt_ - snd_una_; }

    // --- retransmission timer and RTT estimate (RFC 6298) ---
    void start_timer(Clock::duration after);
    void stop_timer() { timer_on_ = false; }
    void update_rtt(Clock::duration sample);

    // --- receiving side ---
    void handle_data(const Segment& seg);

    RawSocket& sock_;
    PacketLog& log_;
    std::vector<uint8_t> rxbuf_;

    State state_ = State::Closed;
    bool failed_ = false;
    std::string error_;

    // Connection identity (host byte order).
    uint32_t local_ip_ = 0;
    uint32_t peer_ip_ = 0;
    uint16_t local_port_ = 0;
    uint16_t peer_port_ = 0;
    uint16_t next_ip_id_ = 1;
    Clock::time_point open_time_;    // when our first SYN / SYN-ACK was sent
    bool syn_retransmitted_ = false;

    // Sequence numbers. Internally we count bytes of the stream from 0 (an
    // "offset") with 64-bit integers, so there is no wrap-around to handle;
    // only the wire values are 32-bit: seq = iss + 1 + offset.
    uint32_t iss_ = 0;  // our initial sequence number
    uint32_t irs_ = 0;  // peer's initial sequence number
    uint16_t mss_ = 536;  // largest payload we send: min(1460, peer's MSS)

    // Sending. snd_buf_ holds every byte ever queued; the FIN occupies
    // offset snd_buf_.size() once it has been sent.
    std::string snd_buf_;
    uint64_t snd_una_ = 0;  // oldest unacknowledged offset
    uint64_t snd_nxt_ = 0;  // next offset to send
    uint64_t snd_max_ = 0;  // highest offset sent so far (+1)
    uint32_t peer_wnd_ = 0; // peer's advertised receive window
    bool fin_queued_ = false;
    bool fin_sent_ = false;
    bool fin_acked_ = false;
    bool peer_closed_first_ = false;
    Clock::time_point fin_time_;
    Clock::time_point last_progress_;  // last time something new was acknowledged

    // Congestion control (Reno with NewReno partial-ACK handling), in bytes.
    uint64_t cwnd_ = 0;
    uint64_t ssthresh_ = 0;
    int dupacks_ = 0;
    bool in_recovery_ = false;
    uint64_t recover_ = 0;  // snd_max_ when fast recovery started
    uint64_t bytes_acked_ = 0;  // byte counting in congestion avoidance (RFC 3465)

    // Retransmission timer and RTT estimation.
    bool timer_on_ = false;
    Clock::time_point timer_deadline_;
    bool have_rtt_ = false;
    double srtt_ = 0;    // seconds
    double rttvar_ = 0;  // seconds
    Clock::duration rto_;
    bool timing_ = false;          // is one segment being timed?
    uint64_t timed_end_ = 0;       // its end offset
    Clock::time_point timed_start_;

    // Receiving. rcv_off_ counts the in-order bytes received so far.
    uint64_t rcv_off_ = 0;
    std::map<uint64_t, std::string> out_of_order_;  // start offset -> bytes
    std::string app_;  // in order, not yet handed to the application
    bool fin_rcvd_ = false;
    bool have_fin_off_ = false;
    uint64_t fin_off_ = 0;
};

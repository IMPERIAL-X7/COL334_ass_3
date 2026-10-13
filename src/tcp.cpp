#include "tcp.hpp"

#include <algorithm>
#include <cmath>
#include <random>

using std::chrono::duration;
using std::chrono::duration_cast;
using std::chrono::milliseconds;
using std::chrono::seconds;

namespace {

const uint16_t kOurMss = 1460;         // T3: the MSS we announce
const uint16_t kDefaultPeerMss = 536;  // RFC 9293 default if the peer sends no MSS
const uint16_t kWindow = 65535;        // T11: fixed advertised window
const auto kHandshakeRetry = seconds(1);   // T7: retransmit SYN / SYN-ACK every 1 s
const auto kHandshakeGiveUp = seconds(8);  // T7: ...and keep trying for at least 6 s
const auto kNoProgress = seconds(10);      // T10: give up if nothing is acked for 10 s
const auto kCloseTimeout = seconds(2);     // T9: wait at most 2 s after our FIN
const double kMinRto = 0.2;                // seconds (same lower bound as Linux)
const double kMaxRto = 1.0;                // T10: retransmission timeout of at most 1 s

uint32_t random_u32() {
    static std::mt19937 gen(std::random_device{}());
    return uint32_t(gen());
}

}  // namespace

TcpConnection::TcpConnection(RawSocket& sock, PacketLog& log)
    : sock_(sock), log_(log), rxbuf_(65536) {
    rto_ = duration_cast<Clock::duration>(seconds(1));  // RFC 6298 initial RTO
    next_ip_id_ = uint16_t(random_u32() % 65535 + 1);   // T1: never zero
}

// ======================================================================
// Public calls
// ======================================================================

bool TcpConnection::connect(uint32_t dst_ip, uint16_t dst_port) {
    if (!local_address_for(dst_ip, &local_ip_)) {
        fail("no route to host");
        return false;
    }
    peer_ip_ = dst_ip;
    peer_port_ = dst_port;
    local_port_ = uint16_t(61000 + random_u32() % (65535 - 61000 + 1));  // T13
    iss_ = random_u32();                                                // T6
    state_ = State::SynSent;
    open_time_ = Clock::now();
    send_syn();
    start_timer(kHandshakeRetry);
    while (state_ == State::SynSent && !failed_) {
        poll_once(open_time_ + kHandshakeGiveUp + seconds(1));
    }
    return !failed_;
}

void TcpConnection::accept(uint16_t port) {
    local_port_ = port;
    state_ = State::Listen;
    while (state_ == State::Listen || state_ == State::SynRcvd) {
        poll_once(Clock::now() + seconds(1));
    }
}

void TcpConnection::send(const std::string& data) {
    snd_buf_ += data;
    try_send();
}

long TcpConnection::recv(std::string& out, Clock::time_point deadline) {
    while (true) {
        if (!app_.empty()) {
            long n = long(app_.size());
            out += app_;
            app_.clear();
            return n;
        }
        if (fin_rcvd_) {
            return 0;
        }
        if (failed_ || Clock::now() >= deadline) {
            return -1;
        }
        poll_once(deadline);
    }
}

void TcpConnection::close() {
    if (failed_ || !synchronized()) {
        stop_timer();
        return;
    }
    fin_queued_ = true;
    try_send();
    // 1) The FIN goes out once all data is acknowledged (see try_send).
    while (!failed_ && !fin_sent_) {
        if (Clock::now() - last_progress_ >= kNoProgress) {
            fail("no acknowledgement for 10 s");
            break;
        }
        poll_once(Clock::now() + milliseconds(100));
    }
    // 2) T9: wait for the ACK of our FIN and for the peer's FIN, at most 2 s.
    //    Lost FINs are retransmitted by the normal retransmission timer.
    while (!failed_ && fin_sent_ && !(fin_acked_ && fin_rcvd_)) {
        Clock::time_point deadline = fin_time_ + kCloseTimeout;
        if (Clock::now() >= deadline) {
            break;
        }
        poll_once(deadline);
    }
    state_ = State::Done;  // no TIME_WAIT (not required)
    stop_timer();
}

// ======================================================================
// Event loop and packet dispatch
// ======================================================================

void TcpConnection::poll_once(Clock::time_point deadline) {
    Clock::time_point until = deadline;
    if (timer_on_ && timer_deadline_ < until) {
        until = timer_deadline_;
    }
    Clock::time_point now = Clock::now();
    int timeout_ms = 0;
    if (until > now) {
        // +1 rounds up, so we don't wake up just before the deadline and spin.
        long long ms = duration_cast<milliseconds>(until - now).count() + 1;
        timeout_ms = int(std::min<long long>(ms, 1000));
    }
    long n = sock_.receive(rxbuf_.data(), rxbuf_.size(), timeout_ms);
    int budget = 256;  // don't starve the timer under a flood of packets
    while (n > 0 && !failed_) {
        Segment seg;
        if (parse_packet(rxbuf_.data(), size_t(n), seg)) {  // T4: bad checksums dropped here
            process_packet(seg);
        }
        if (--budget == 0) {
            break;
        }
        n = sock_.receive(rxbuf_.data(), rxbuf_.size(), 0);
    }
    if (n < 0) {
        fail("raw socket receive error");
    }
    if (!failed_ && timer_on_ && Clock::now() >= timer_deadline_) {
        on_timer();
    }
}

void TcpConnection::process_packet(const Segment& seg) {
    if (state_ == State::Listen) {
        bool plain_syn = (seg.flags & tcpflag::SYN) && !(seg.flags & (tcpflag::ACK | tcpflag::RST));
        if (seg.dport != local_port_ || !plain_syn) {
            return;
        }
        log_.write("RECV", seg);
        peer_ip_ = seg.src_ip;
        peer_port_ = seg.sport;
        local_ip_ = seg.dst_ip;  // reply from the address the SYN was sent to
        irs_ = seg.seq;
        mss_ = std::min(kOurMss, seg.mss != 0 ? seg.mss : kDefaultPeerMss);
        iss_ = random_u32();
        state_ = State::SynRcvd;
        open_time_ = Clock::now();
        syn_retransmitted_ = false;
        send_syn_ack();
        start_timer(kHandshakeRetry);
        return;
    }
    if (state_ == State::Closed || state_ == State::Done) {
        return;
    }
    // T5: only packets of this connection.
    if (seg.src_ip != peer_ip_ || seg.dst_ip != local_ip_ ||
        seg.sport != peer_port_ || seg.dport != local_port_) {
        return;
    }
    log_.write("RECV", seg);

    if (seg.flags & tcpflag::RST) {  // T8
        if (state_ == State::SynSent) {
            // Only believe a RST that acknowledges our SYN ("connection refused").
            if ((seg.flags & tcpflag::ACK) && seg.ack == iss_ + 1) {
                fail("connection refused");
            }
        } else if (state_ == State::SynRcvd) {
            back_to_listen();
        } else {
            fail("connection reset by peer");
        }
        return;
    }

    if (state_ == State::SynSent) {
        if ((seg.flags & tcpflag::SYN) && (seg.flags & tcpflag::ACK) && seg.ack == iss_ + 1) {
            irs_ = seg.seq;
            mss_ = std::min(kOurMss, seg.mss != 0 ? seg.mss : kDefaultPeerMss);
            become_established(seg);
            send_ack();  // third step of the handshake
        }
        return;
    }
    if (state_ == State::SynRcvd) {
        if ((seg.flags & tcpflag::SYN) && !(seg.flags & tcpflag::ACK)) {
            if (seg.seq == irs_) {
                send_syn_ack();  // the client didn't get our SYN-ACK
            }
            return;
        }
        if (!(seg.flags & tcpflag::ACK) || seg.ack != iss_ + 1) {
            return;
        }
        become_established(seg);
        // This ACK may already carry data, so continue below.
    } else if (seg.flags & tcpflag::SYN) {
        // A repeated SYN-ACK means our ACK got lost: send it again.
        send_ack();
        return;
    }

    handle_ack(seg);
    if (failed_) {
        return;
    }
    handle_data(seg);
    try_send();
    update_close_state();
}

bool TcpConnection::synchronized() const {
    switch (state_) {
        case State::Established:
        case State::FinWait1:
        case State::FinWait2:
        case State::Closing:
        case State::CloseWait:
        case State::LastAck:
            return true;
        default:
            return false;
    }
}

void TcpConnection::become_established(const Segment& seg) {
    Clock::time_point now = Clock::now();
    state_ = State::Established;
    stop_timer();
    if (!syn_retransmitted_) {
        update_rtt(now - open_time_);  // Karn: only time unretransmitted SYNs
    }
    peer_wnd_ = seg.window;
    last_progress_ = now;
    // RFC 5681 initial window: 3 segments for an MSS of 1460.
    if (mss_ > 2190) {
        cwnd_ = 2 * uint64_t(mss_);
    } else if (mss_ > 1095) {
        cwnd_ = 3 * uint64_t(mss_);
    } else {
        cwnd_ = 4 * uint64_t(mss_);
    }
    ssthresh_ = uint64_t(1) << 30;  // "arbitrarily high" until the first loss
}

void TcpConnection::back_to_listen() {
    // The handshake failed before anything was exchanged; wait for a new SYN.
    state_ = State::Listen;
    peer_ip_ = 0;
    peer_port_ = 0;
    local_ip_ = 0;
    syn_retransmitted_ = false;
    stop_timer();
}

void TcpConnection::update_close_state() {
    if (!synchronized()) {
        return;
    }
    if (!fin_sent_) {
        state_ = fin_rcvd_ ? State::CloseWait : State::Established;
    } else if (fin_acked_) {
        state_ = fin_rcvd_ ? State::Done : State::FinWait2;
    } else if (fin_rcvd_) {
        state_ = peer_closed_first_ ? State::LastAck : State::Closing;
    } else {
        state_ = State::FinWait1;
    }
}

void TcpConnection::fail(const std::string& why) {
    if (!failed_) {
        failed_ = true;
        error_ = why;
    }
    stop_timer();
}

// ======================================================================
// Sending
// ======================================================================

uint32_t TcpConnection::snd_seq(uint64_t offset) const {
    return iss_ + 1 + uint32_t(offset);  // +1: the SYN used one sequence number
}

uint32_t TcpConnection::rcv_nxt() const {
    return irs_ + 1 + uint32_t(rcv_off_) + (fin_rcvd_ ? 1 : 0);  // the FIN uses one too
}

void TcpConnection::transmit(uint8_t flags, uint32_t seq, const std::string& payload, bool with_mss) {
    Segment seg;
    seg.src_ip = local_ip_;
    seg.dst_ip = peer_ip_;
    seg.ttl = 64;
    seg.ip_id = next_ip_id_++;
    if (next_ip_id_ == 0) {
        next_ip_id_ = 1;  // T1: identification must be non-zero
    }
    seg.sport = local_port_;
    seg.dport = peer_port_;
    seg.seq = seq;
    seg.ack = (flags & tcpflag::ACK) ? rcv_nxt() : 0;
    seg.flags = flags;
    seg.window = kWindow;
    seg.mss = with_mss ? kOurMss : 0;
    seg.payload = payload;
    sock_.send(build_packet(seg), peer_ip_);
    log_.write("SEND", seg);
}

void TcpConnection::send_syn() {
    transmit(tcpflag::SYN, iss_, "", true);
}

void TcpConnection::send_syn_ack() {
    transmit(tcpflag::SYN | tcpflag::ACK, iss_, "", true);
}

void TcpConnection::send_ack() {
    transmit(tcpflag::ACK, snd_seq(snd_nxt_), "", false);
}

// Sends one segment starting at `offset`: data if there is data there,
// otherwise our FIN. Returns how much sequence space it used.
uint64_t TcpConnection::send_segment(uint64_t offset, uint64_t max_len, bool retransmission) {
    if (retransmission) {
        timing_ = false;  // Karn: an RTT sample would be ambiguous now
    }
    uint64_t size = snd_buf_.size();
    if (offset < size) {
        uint64_t len = std::min<uint64_t>({max_len, mss_, size - offset});
        uint8_t flags = tcpflag::ACK;
        if (offset + len == size) {
            flags |= tcpflag::PSH;  // last queued byte: tell the peer to deliver
        }
        transmit(flags, snd_seq(offset), snd_buf_.substr(offset, len), false);
        return len;
    }
    transmit(tcpflag::FIN | tcpflag::ACK, snd_seq(size), "", false);
    if (!fin_sent_) {
        fin_sent_ = true;
        fin_time_ = Clock::now();
        peer_closed_first_ = fin_rcvd_;
    }
    return 1;
}

// Sends as much new (or, after a timeout, resent) data as the congestion
// window and the peer's window allow (T10).
void TcpConnection::try_send() {
    if (!synchronized() || failed_) {
        return;
    }
    uint64_t size = snd_buf_.size();
    while (true) {
        // Limited Transmit (RFC 3042, recommended by RFC 5681 3.2): each of the
        // first two duplicate ACKs means a segment has left the network, so one
        // extra *new* segment may be sent for each, without growing cwnd. In a
        // small window this produces the 3 duplicate ACKs that fast retransmit
        // needs; otherwise the loss would wait for the (much slower) timeout.
        uint64_t extra = 0;
        if (!in_recovery_ && dupacks_ > 0 && dupacks_ < 3 && snd_nxt_ == snd_max_) {
            extra = uint64_t(dupacks_) * mss_;
        }
        uint64_t wnd = std::min<uint64_t>(cwnd_ + extra, peer_wnd_);
        if (snd_una_ == snd_max_) {
            last_progress_ = Clock::now();  // starting a new flight: restart the 10 s clock
        }
        if (snd_nxt_ < size) {
            uint64_t len = std::min<uint64_t>(mss_, size - snd_nxt_);
            if (flight() + len > wnd) {
                if (flight() == 0 && wnd > 0) {
                    len = wnd;  // window smaller than one segment: send what fits
                } else {
                    break;      // wait for ACKs to open the window
                }
            }
            bool retransmission = snd_nxt_ < snd_max_;
            if (!retransmission && !timing_) {
                timing_ = true;  // time this segment for an RTT sample
                timed_start_ = Clock::now();
                timed_end_ = snd_nxt_ + len;
            }
            snd_nxt_ += send_segment(snd_nxt_, len, retransmission);
        } else if (fin_queued_ && snd_una_ == size && snd_nxt_ == size) {
            snd_nxt_ += send_segment(size, 1, fin_sent_);
        } else {
            break;
        }
        snd_max_ = std::max(snd_max_, snd_nxt_);
        if (!timer_on_) {
            start_timer(rto_);
        }
    }
}

void TcpConnection::handle_ack(const Segment& seg) {
    if (!(seg.flags & tcpflag::ACK)) {
        return;
    }
    // How far beyond snd_una does this ACK reach? (signed 32-bit difference
    // handles sequence number wrap-around)
    int32_t diff = int32_t(seg.ack - snd_seq(snd_una_));
    if (diff < 0) {
        return;  // older than what we already know
    }
    uint64_t ack_off = snd_una_ + uint64_t(diff);
    if (ack_off > snd_max_) {
        return;  // acknowledges something we never sent
    }
    if (ack_off > snd_una_) {
        Clock::time_point now = Clock::now();
        uint64_t acked = ack_off - snd_una_;
        if (timing_ && ack_off >= timed_end_) {
            update_rtt(now - timed_start_);
            timing_ = false;
        }
        snd_una_ = ack_off;
        if (snd_nxt_ < snd_una_) {
            snd_nxt_ = snd_una_;  // after a timeout the receiver may be ahead of us
        }
        if (fin_sent_ && snd_una_ == snd_buf_.size() + 1) {
            fin_acked_ = true;
        }
        last_progress_ = now;
        peer_wnd_ = seg.window;
        on_new_ack(acked, ack_off);
        // RFC 6298 5.2/5.3: stop the timer when all is acked, else restart it.
        if (snd_una_ == snd_max_) {
            stop_timer();
        } else {
            start_timer(rto_);
        }
    } else {
        // Same ACK as before. It is a "duplicate ACK" (a hint that a segment
        // was lost) only if it carries nothing else (RFC 5681).
        bool duplicate = seg.payload.empty() && !(seg.flags & (tcpflag::SYN | tcpflag::FIN)) &&
                         snd_una_ < snd_max_ && seg.window == peer_wnd_;
        peer_wnd_ = seg.window;
        if (duplicate) {
            on_dup_ack();
        }
    }
}

// ---- Congestion control (T14): Reno, RFC 5681, with NewReno (RFC 6582) ----

void TcpConnection::on_new_ack(uint64_t acked, uint64_t ack_off) {
    if (in_recovery_) {
        if (ack_off >= recover_) {
            // Everything outstanding at the loss is now acked: leave recovery.
            cwnd_ = ssthresh_;
            in_recovery_ = false;
            dupacks_ = 0;
        } else {
            // Partial ACK: the next segment was lost too. Resend it at once.
            send_segment(snd_una_, mss_, true);
            cwnd_ = (cwnd_ > acked ? cwnd_ - acked : 0) + mss_;
        }
        return;
    }
    dupacks_ = 0;
    // Byte counting (RFC 3465, allowed by RFC 5681 3.1): grow by the bytes
    // acknowledged, not by the number of ACKs, so a receiver that ACKs every
    // second segment (delayed ACKs, e.g. Linux under curl) doesn't halve our growth.
    if (cwnd_ < ssthresh_) {
        cwnd_ += std::min<uint64_t>(acked, 2 * uint64_t(mss_));  // slow start: doubles per RTT
    } else {
        bytes_acked_ += acked;                                   // congestion avoidance:
        if (bytes_acked_ >= cwnd_) {                             // +1 MSS per window acked,
            bytes_acked_ -= cwnd_;                               // i.e. +1 MSS per RTT
            cwnd_ += mss_;
        }
    }
}

void TcpConnection::on_dup_ack() {
    dupacks_++;
    if (in_recovery_) {
        cwnd_ += mss_;  // each dup ACK means one more segment has left the network
        return;
    }
    if (dupacks_ == 3 && snd_una_ >= recover_) {
        // Fast retransmit + fast recovery: halve the window, resend the hole.
        ssthresh_ = std::max<uint64_t>(flight() / 2, 2 * uint64_t(mss_));
        recover_ = snd_max_;
        in_recovery_ = true;
        bytes_acked_ = 0;
        send_segment(snd_una_, mss_, true);
        cwnd_ = ssthresh_ + 3 * uint64_t(mss_);
    }
}

void TcpConnection::on_timer() {
    Clock::time_point now = Clock::now();
    timer_on_ = false;
    if (state_ == State::SynSent) {
        if (now - open_time_ >= kHandshakeGiveUp) {
            fail("connection timed out");
            return;
        }
        syn_retransmitted_ = true;
        send_syn();
        start_timer(kHandshakeRetry);
        return;
    }
    if (state_ == State::SynRcvd) {
        if (now - open_time_ >= kHandshakeGiveUp) {
            back_to_listen();
            return;
        }
        syn_retransmitted_ = true;
        send_syn_ack();
        start_timer(kHandshakeRetry);
        return;
    }
    if (!synchronized() || snd_una_ >= snd_max_) {
        return;
    }
    if (now - last_progress_ >= kNoProgress) {
        fail("no acknowledgement for 10 s");
        return;
    }
    // Retransmission timeout: the strongest congestion signal (RFC 5681 3.1).
    ssthresh_ = std::max<uint64_t>((snd_max_ - snd_una_) / 2, 2 * uint64_t(mss_));
    cwnd_ = mss_;
    dupacks_ = 0;
    in_recovery_ = false;
    recover_ = snd_max_;
    bytes_acked_ = 0;
    timing_ = false;
    rto_ = std::min(rto_ * 2, duration_cast<Clock::duration>(duration<double>(kMaxRto)));
    snd_nxt_ = snd_una_;  // go back and resend from the first unacknowledged byte
    try_send();
    if (!timer_on_) {
        start_timer(rto_);
    }
}

// ======================================================================
// Timer and RTT estimation (RFC 6298)
// ======================================================================

void TcpConnection::start_timer(Clock::duration after) {
    timer_on_ = true;
    timer_deadline_ = Clock::now() + after;
}

void TcpConnection::update_rtt(Clock::duration sample) {
    double r = duration<double>(sample).count();
    if (!have_rtt_) {
        srtt_ = r;
        rttvar_ = r / 2;
        have_rtt_ = true;
    } else {
        rttvar_ = 0.75 * rttvar_ + 0.25 * std::abs(srtt_ - r);
        srtt_ = 0.875 * srtt_ + 0.125 * r;
    }
    double rto = srtt_ + std::max(0.001, 4 * rttvar_);
    rto = std::min(std::max(rto, kMinRto), kMaxRto);
    rto_ = duration_cast<Clock::duration>(duration<double>(rto));
}

// ======================================================================
// Receiving (T11, T12)
// ======================================================================

void TcpConnection::handle_data(const Segment& seg) {
    bool has_fin = seg.flags & tcpflag::FIN;
    if (seg.payload.empty() && !has_fin) {
        return;  // pure ACK: nothing to receive, nothing to acknowledge
    }
    if (fin_rcvd_) {
        send_ack();  // the peer is repeating something we already have
        return;
    }
    // Where does this segment start in the peer's byte stream? A signed
    // difference to rcv_nxt handles wrap-around; negative = old data.
    int32_t diff = int32_t(seg.seq - (irs_ + 1 + uint32_t(rcv_off_)));
    int64_t start = int64_t(rcv_off_) + diff;
    int64_t end = start + int64_t(seg.payload.size());
    int64_t window_end = int64_t(rcv_off_) + kWindow;
    uint64_t rcv_off_before = rcv_off_;

    if (has_fin && end >= int64_t(rcv_off_) && end <= window_end) {
        have_fin_off_ = true;  // the FIN comes right after the last data byte
        fin_off_ = uint64_t(end);
    }
    // Keep only the part that is new and inside our window.
    int64_t from = std::max<int64_t>(start, int64_t(rcv_off_));
    int64_t to = std::min(end, window_end);
    if (from < to) {
        std::string part = seg.payload.substr(size_t(from - start), size_t(to - from));
        if (from == int64_t(rcv_off_)) {
            app_ += part;  // in order: deliver
            rcv_off_ = uint64_t(to);
        } else {
            std::string& slot = out_of_order_[uint64_t(from)];  // T12: keep it for later
            if (part.size() > slot.size()) {
                slot = part;
            }
        }
    }
    // Move buffered segments that are now in order to the application.
    while (!out_of_order_.empty()) {
        auto it = out_of_order_.begin();
        if (it->first > rcv_off_) {
            break;  // there is still a hole before this one
        }
        uint64_t seg_end = it->first + it->second.size();
        if (seg_end > rcv_off_) {
            app_ += it->second.substr(size_t(rcv_off_ - it->first));
            rcv_off_ = seg_end;
        }
        out_of_order_.erase(it);
    }
    if (have_fin_off_ && rcv_off_ == fin_off_) {
        fin_rcvd_ = true;
    }
    // T11: a cumulative ACK for every data segment, even duplicates and
    // out-of-order ones (those produce the duplicate ACKs the sender needs).
    // If the data didn't advance rcv_nxt and the packet is a GRO merge of
    // several segments (see packet.cpp), send one (duplicate) ACK per
    // original segment, as the sender would have got without the merge.
    // An in-order packet gets one ACK: repeating it would look like false
    // duplicate ACKs.
    size_t acks = 1;
    if (rcv_off_ == rcv_off_before && !fin_rcvd_) {
        acks = std::max<size_t>(1, (seg.payload.size() + kOurMss - 1) / kOurMss);
    }
    for (size_t i = 0; i < acks; i++) {
        send_ack();
    }
}

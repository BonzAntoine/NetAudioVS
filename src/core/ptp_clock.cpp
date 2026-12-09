#include "dvs/ptp_clock.hpp"

#include <chrono>
#include <cmath>
#include <cstdio>
#include <cstring>

#ifdef _WIN32
  #ifndef WIN32_LEAN_AND_MEAN
    #define WIN32_LEAN_AND_MEAN
  #endif
  #include <windows.h>
#elif defined(__APPLE__)
  #include <pthread.h>
#endif

namespace dvs {

namespace {

inline uint16_t read_be16(const uint8_t* p) {
    return static_cast<uint16_t>((uint16_t(p[0]) << 8) | uint16_t(p[1]));
}

inline uint32_t read_be32(const uint8_t* p) {
    return (uint32_t(p[0]) << 24) | (uint32_t(p[1]) << 16) |
           (uint32_t(p[2]) << 8) | uint32_t(p[3]);
}

inline uint64_t read_be48(const uint8_t* p) {
    return (uint64_t(p[0]) << 40) | (uint64_t(p[1]) << 32) |
           (uint64_t(p[2]) << 24) | (uint64_t(p[3]) << 16) |
           (uint64_t(p[4]) << 8) | uint64_t(p[5]);
}

inline int64_t read_be64_signed(const uint8_t* p) {
    uint64_t u = (uint64_t(p[0]) << 56) | (uint64_t(p[1]) << 48) |
                 (uint64_t(p[2]) << 40) | (uint64_t(p[3]) << 32) |
                 (uint64_t(p[4]) << 24) | (uint64_t(p[5]) << 16) |
                 (uint64_t(p[6]) << 8) | uint64_t(p[7]);
    return static_cast<int64_t>(u);
}

inline void write_be16(uint8_t* p, uint16_t v) {
    p[0] = static_cast<uint8_t>((v >> 8) & 0xFF);
    p[1] = static_cast<uint8_t>(v & 0xFF);
}

inline void write_be32(uint8_t* p, uint32_t v) {
    p[0] = static_cast<uint8_t>((v >> 24) & 0xFF);
    p[1] = static_cast<uint8_t>((v >> 16) & 0xFF);
    p[2] = static_cast<uint8_t>((v >> 8) & 0xFF);
    p[3] = static_cast<uint8_t>(v & 0xFF);
}

inline void write_be48(uint8_t* p, uint64_t v) {
    p[0] = static_cast<uint8_t>((v >> 40) & 0xFF);
    p[1] = static_cast<uint8_t>((v >> 32) & 0xFF);
    p[2] = static_cast<uint8_t>((v >> 24) & 0xFF);
    p[3] = static_cast<uint8_t>((v >> 16) & 0xFF);
    p[4] = static_cast<uint8_t>((v >> 8) & 0xFF);
    p[5] = static_cast<uint8_t>(v & 0xFF);
}

constexpr uint8_t kMsgSync = 0x0;
constexpr uint8_t kMsgFollowUp = 0x8;
constexpr uint8_t kMsgAnnounce = 0xB;
constexpr uint16_t kFlagTwoStep = 0x0200;

} // namespace

PtpClock::PtpClock() = default;

PtpClock::~PtpClock() {
    stop();
}

std::string PtpClock::format_clock_id(const std::array<uint8_t, 8>& id) {
    char buf[32]{};
    std::snprintf(buf, sizeof(buf),
                  "%02X-%02X-%02X-%02X-%02X-%02X-%02X-%02X",
                  id[0], id[1], id[2], id[3], id[4], id[5], id[6], id[7]);
    return std::string(buf);
}

uint32_t PtpClock::ptp_ns_to_rtp_timestamp(uint64_t ptp_ns, uint32_t sample_rate) {
    const uint64_t sec = ptp_ns / 1000000000ULL;
    const uint64_t rem_ns = ptp_ns % 1000000000ULL;
    const uint64_t ticks = sec * static_cast<uint64_t>(sample_rate) +
                           (rem_ns * static_cast<uint64_t>(sample_rate)) / 1000000000ULL;
    return static_cast<uint32_t>(ticks & 0xFFFFFFFFULL);
}

bool PtpClock::parse_ptp_message(const uint8_t* buf, size_t len,
                                 PtpPacketHeader& hdr, uint64_t& timestamp_ns) {
    if (len < 34) return false;
    hdr.message_type = buf[0] & 0x0F;
    hdr.version = buf[1] & 0x0F;
    if (hdr.version != 2) return false;

    hdr.message_length = read_be16(buf + 2);
    if (hdr.message_length < 34 || hdr.message_length > len) return false;

    hdr.domain_number = buf[4];
    hdr.flags = read_be16(buf + 6);
    hdr.correction_ns = read_be64_signed(buf + 8) >> 16;
    std::memcpy(hdr.clock_id.data(), buf + 20, 8);
    hdr.port_number = read_be16(buf + 28);
    hdr.sequence_id = read_be16(buf + 30);

    timestamp_ns = 0;
    if ((hdr.message_type == kMsgSync || hdr.message_type == kMsgFollowUp) && len >= 44) {
        uint64_t sec = read_be48(buf + 34);
        uint32_t ns = read_be32(buf + 40);
        timestamp_ns = sec * 1000000000ULL + static_cast<uint64_t>(ns);
    }
    return true;
}

bool PtpClock::start(const std::string& iface_ip, uint8_t domain, bool leader_fallback) {
    stop();
    iface_ip_ = iface_ip;
    domain_ = domain;
    leader_fallback_ = leader_fallback;

    // Build EUI-64 clock ID from active interface MAC if available
    local_clock_id_ = {0x02, 0x00, 0x00, 0xFF, 0xFE, 0x00, 0x00, 0x01};
    for (const auto& ni : NetSocket::list_interfaces()) {
        if ((iface_ip.empty() || iface_ip == "0.0.0.0" || ni.ipv4 == iface_ip) && !ni.is_loopback && ni.is_up) {
            local_clock_id_[0] = ni.mac[0];
            local_clock_id_[1] = ni.mac[1];
            local_clock_id_[2] = ni.mac[2];
            local_clock_id_[3] = 0xFF;
            local_clock_id_[4] = 0xFE;
            local_clock_id_[5] = ni.mac[3];
            local_clock_id_[6] = ni.mac[4];
            local_clock_id_[7] = ni.mac[5];
            break;
        }
    }

    if (!event_sock_.open_udp() || !event_sock_.bind_any(kPtpEventPort, true) ||
        !event_sock_.join_multicast(kPtpMulticastIp, iface_ip_) ||
        !event_sock_.set_recv_timeout_ms(200)) {
        // Non-fatal if another PTP daemon owns port 319 on this host; continue safely
        event_sock_.close();
    }

    if (!general_sock_.open_udp() || !general_sock_.bind_any(kPtpGeneralPort, true) ||
        !general_sock_.join_multicast(kPtpMulticastIp, iface_ip_) ||
        !general_sock_.set_recv_timeout_ms(200)) {
        general_sock_.close();
    }

    if (leader_fallback_) {
        if (leader_sock_.open_udp()) {
            leader_sock_.set_multicast_interface(iface_ip_);
            leader_sock_.set_multicast_ttl(1);
            leader_sock_.set_dscp(46); // EF
        }
    }

    {
        std::lock_guard<std::mutex> lk(mu_);
        locked_ = false;
        is_leader_ = false;
        gm_id_ = local_clock_id_;
        offset_ns_ = 0;
        servo_err_ns_ = 0;
        freq_ratio_ = 1.0;
        sync_count_ = 0;
        has_pending_sync_ = false;
    }

    running_ = true;
    if (event_sock_.is_open()) {
        event_thread_ = std::thread(&PtpClock::event_loop, this);
    }
    if (general_sock_.is_open()) {
        general_thread_ = std::thread(&PtpClock::general_loop, this);
    }
    if (leader_fallback_ && leader_sock_.is_open()) {
        leader_thread_ = std::thread(&PtpClock::leader_loop, this);
    }
    return true;
}

void PtpClock::stop() {
    running_ = false;
    event_sock_.close();
    general_sock_.close();
    leader_sock_.close();
    if (event_thread_.joinable()) event_thread_.join();
    if (general_thread_.joinable()) general_thread_.join();
    if (leader_thread_.joinable()) leader_thread_.join();
}

void PtpClock::event_loop() {
#ifdef _WIN32
    ::SetThreadPriority(::GetCurrentThread(), THREAD_PRIORITY_HIGHEST);
#elif defined(__APPLE__)
    ::pthread_set_qos_class_self_np(QOS_CLASS_USER_INTERACTIVE, 0);
#endif
    uint8_t buf[512]{};
    while (running_) {
        int n = event_sock_.recv_from(buf, sizeof(buf));
        if (n > 0) {
            uint64_t now_ns = steady_clock_ns();
            handle_packet(buf, static_cast<size_t>(n), now_ns);
        }
    }
}

void PtpClock::general_loop() {
    uint8_t buf[512]{};
    while (running_) {
        int n = general_sock_.recv_from(buf, sizeof(buf));
        if (n > 0) {
            uint64_t now_ns = steady_clock_ns();
            handle_packet(buf, static_cast<size_t>(n), now_ns);
        }
    }
}

void PtpClock::handle_packet(const uint8_t* buf, size_t len, uint64_t local_recv_ns) {
    PtpPacketHeader hdr{};
    uint64_t ts_ns = 0;
    if (!parse_ptp_message(buf, len, hdr, ts_ns)) return;
    if (hdr.domain_number != domain_) return;
    if (hdr.clock_id == local_clock_id_) return; // Ignore own fallback packets

    std::lock_guard<std::mutex> lk(mu_);
    if (hdr.message_type == kMsgAnnounce) {
        if (!locked_) {
            gm_id_ = hdr.clock_id;
        }
        return;
    }

    if (hdr.message_type == kMsgSync) {
        gm_id_ = hdr.clock_id;
        is_leader_ = false;
        if ((hdr.flags & kFlagTwoStep) != 0) {
            last_sync_seq_ = hdr.sequence_id;
            pending_sync_local_ns_ = local_recv_ns;
            pending_sync_corr_ns_ = hdr.correction_ns;
            has_pending_sync_ = true;
        } else {
            uint64_t master_ns = ts_ns + static_cast<uint64_t>(hdr.correction_ns);
            update_servo(master_ns, local_recv_ns);
        }
    } else if (hdr.message_type == kMsgFollowUp) {
        if (has_pending_sync_ && hdr.sequence_id == last_sync_seq_ && hdr.clock_id == gm_id_) {
            uint64_t master_ns = ts_ns + static_cast<uint64_t>(pending_sync_corr_ns_ + hdr.correction_ns);
            update_servo(master_ns, pending_sync_local_ns_);
            has_pending_sync_ = false;
        }
    }
}

void PtpClock::update_servo(uint64_t master_ptp_ns, uint64_t local_recv_ns) {
    int64_t measured_offset = static_cast<int64_t>(master_ptp_ns) - static_cast<int64_t>(local_recv_ns);

    if (!locked_ || std::llabs(measured_offset - offset_ns_) > 50000000LL) {
        // Step clock on initial lock or large (>50ms) jump
        offset_ns_ = measured_offset;
        servo_err_ns_ = 0;
        freq_ratio_ = 1.0;
        locked_ = true;
    } else {
        // Smooth PI-like alpha/beta filter to suppress OS socket wakeup jitter
        int64_t err = measured_offset - offset_ns_;
        servo_err_ns_ = err;
        offset_ns_ += err / 8;
        if (last_servo_local_ns_ > 0 && local_recv_ns > last_servo_local_ns_) {
            double dt = static_cast<double>(local_recv_ns - last_servo_local_ns_);
            double dfreq = (static_cast<double>(err) / dt) * 0.05;
            freq_ratio_ = std::max(0.9995, std::min(1.0005, freq_ratio_ + dfreq));
        }
    }

    last_servo_local_ns_ = local_recv_ns;
    sync_count_++;
    last_sync_ms_ = steady_clock_ms();
}

void PtpClock::leader_loop() {
    uint16_t seq = 0;
    while (running_) {
        bool external_recent = false;
        {
            std::lock_guard<std::mutex> lk(mu_);
            if (locked_ && !is_leader_ && (steady_clock_ms() - last_sync_ms_) < 3000) {
                external_recent = true;
            } else {
                is_leader_ = true;
                locked_ = true;
                gm_id_ = local_clock_id_;
                servo_err_ns_ = 0;
            }
        }

        if (!external_recent) {
            uint64_t wall_ns = static_cast<uint64_t>(
                std::chrono::duration_cast<std::chrono::nanoseconds>(
                    std::chrono::system_clock::now().time_since_epoch())
                    .count());
            uint8_t pkt[44]{};
            pkt[0] = kMsgSync;
            pkt[1] = 2;
            write_be16(pkt + 2, sizeof(pkt));
            pkt[4] = domain_;
            std::memcpy(pkt + 20, local_clock_id_.data(), 8);
            write_be16(pkt + 28, 1);
            write_be16(pkt + 30, seq++);
            write_be48(pkt + 34, wall_ns / 1000000000ULL);
            write_be32(pkt + 40, static_cast<uint32_t>(wall_ns % 1000000000ULL));
            leader_sock_.send_to(pkt, sizeof(pkt), kPtpMulticastIp, kPtpEventPort);
        }

        std::this_thread::sleep_for(std::chrono::milliseconds(250));
    }
}

uint64_t PtpClock::current_ptp_ns() const {
    uint64_t now = steady_clock_ns();
    std::lock_guard<std::mutex> lk(mu_);
    if (!locked_ || is_leader_) {
        return static_cast<uint64_t>(
            std::chrono::duration_cast<std::chrono::nanoseconds>(
                std::chrono::system_clock::now().time_since_epoch())
                .count());
    }
    int64_t dt = static_cast<int64_t>(now - last_servo_local_ns_);
    int64_t drift = static_cast<int64_t>(static_cast<double>(dt) * (freq_ratio_ - 1.0));
    return static_cast<uint64_t>(static_cast<int64_t>(now) + offset_ns_ + drift);
}

PtpStatus PtpClock::status() const {
    std::lock_guard<std::mutex> lk(mu_);
    PtpStatus s;
    s.locked = locked_;
    s.is_leader = is_leader_;
    s.domain = domain_;
    s.grandmaster_id = format_clock_id(gm_id_);
    s.offset_ns = is_leader_ ? 0 : servo_err_ns_;
    s.freq_ppm = (freq_ratio_ - 1.0) * 1e6;
    s.sync_count = sync_count_;
    s.last_sync_local_ms = last_sync_ms_;
    return s;
}

std::string PtpClock::grandmaster_id_string() const {
    std::lock_guard<std::mutex> lk(mu_);
    return format_clock_id(gm_id_);
}

} // namespace dvs


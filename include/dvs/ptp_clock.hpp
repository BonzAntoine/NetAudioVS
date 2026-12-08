#pragma once

#include "dvs/net_socket.hpp"
#include "dvs/types.hpp"

#include <atomic>
#include <cstdint>
#include <mutex>
#include <string>
#include <thread>

namespace dvs {

struct PtpStatus {
    bool locked = false;
    bool is_leader = false;
    uint8_t domain = 0;
    std::string grandmaster_id;
    int64_t offset_ns = 0; // Servo tracking phase error relative to Grandmaster (0 when Leader)
    double freq_ppm = 0.0;
    uint64_t sync_count = 0;
    uint64_t last_sync_local_ms = 0;
};

struct PtpPacketHeader {
    uint8_t message_type = 0;
    uint8_t version = 0;
    uint16_t message_length = 0;
    uint8_t domain_number = 0;
    uint16_t flags = 0;
    int64_t correction_ns = 0;
    std::array<uint8_t, 8> clock_id{};
    uint16_t port_number = 0;
    uint16_t sequence_id = 0;
};

class PtpClock {
public:
    PtpClock();
    ~PtpClock();

    bool start(const std::string& iface_ip, uint8_t domain = kAes67PtpDomain, bool leader_fallback = false);
    void stop();

    // Returns estimated PTP media clock nanoseconds at current instant
    uint64_t current_ptp_ns() const;

    // Converts PTP nanoseconds to 32-bit RTP media timestamp at given sample rate
    static uint32_t ptp_ns_to_rtp_timestamp(uint64_t ptp_ns, uint32_t sample_rate);

    // Format clock identity as IEEE 1588-2008 hex string (e.g. "00-1D-C1-FF-FE-00-00-01")
    static std::string format_clock_id(const std::array<uint8_t, 8>& id);

    // Parse PTPv2 packet header & originTimestamp (returns false if invalid or non-PTPv2)
    static bool parse_ptp_message(const uint8_t* buf, size_t len,
                                  PtpPacketHeader& hdr, uint64_t& timestamp_ns);

    // Feed a received PTPv2 message (exposed for unit testing & socket threads)
    void handle_packet(const uint8_t* buf, size_t len, uint64_t local_recv_ns);

    PtpStatus status() const;
    std::string grandmaster_id_string() const;

private:
    void event_loop();
    void general_loop();
    void leader_loop();
    void update_servo(uint64_t master_ptp_ns, uint64_t local_recv_ns);

    std::string iface_ip_;
    uint8_t domain_ = 0;
    bool leader_fallback_ = false;
    std::array<uint8_t, 8> local_clock_id_{};

    NetSocket event_sock_;
    NetSocket general_sock_;
    NetSocket leader_sock_;

    std::atomic<bool> running_{false};
    std::thread event_thread_;
    std::thread general_thread_;
    std::thread leader_thread_;

    mutable std::mutex mu_;
    bool locked_ = false;
    bool is_leader_ = false;
    std::array<uint8_t, 8> gm_id_{};
    uint64_t last_sync_seq_ = 0;
    uint64_t pending_sync_local_ns_ = 0;
    int64_t pending_sync_corr_ns_ = 0;
    bool has_pending_sync_ = false;

    int64_t offset_ns_ = 0;
    int64_t servo_err_ns_ = 0;
    double freq_ratio_ = 1.0; // Estimated PTP / local rate
    uint64_t last_servo_local_ns_ = 0;
    uint64_t sync_count_ = 0;
    uint64_t last_sync_ms_ = 0;
};

} // namespace dvs


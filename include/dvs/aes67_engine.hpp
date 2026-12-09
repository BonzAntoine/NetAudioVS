#pragma once

#include "dvs/net_socket.hpp"
#include "dvs/ptp_clock.hpp"
#include "dvs/rtp_audio.hpp"
#include "dvs/sap_sdp.hpp"
#include "dvs/shm_bridge.hpp"
#include "dvs/types.hpp"
#include "dvs/wasapi_bridge.hpp"
#include "dvs/wdm_bridge.hpp"

#include <array>
#include <atomic>
#include <mutex>
#include <string>
#include <thread>
#include <vector>

namespace dvs {

struct EngineStats {
    uint64_t tx_packets = 0;
    uint64_t tx_bytes = 0;
    uint64_t rx_packets = 0;
    uint64_t rx_sequence_lost = 0;
    uint64_t tx_shm_underruns = 0;
    uint64_t rx_shm_overruns = 0;
    uint64_t late_ticks = 0;
    uint64_t tx_clips = 0;
    uint64_t rx_clips = 0;
    uint64_t tx_signal_mask = 0;
    uint64_t rx_signal_mask = 0;
    uint16_t active_tx_channels = 0;
    uint16_t active_rx_channels = 0;
    std::array<float, kMaxChannels> tx_peaks{};
    std::array<float, kMaxChannels> rx_peaks{};
    PtpStatus ptp;
};

// Owns the network side of NetAudioVS: 1 ms TX pacing, per-route RX listeners,
// PTPv2 media clock, SAP announcements and the shared-memory audio bridge.
class Aes67Engine {
public:
    Aes67Engine() = default;
    ~Aes67Engine();
    Aes67Engine(const Aes67Engine&) = delete;
    Aes67Engine& operator=(const Aes67Engine&) = delete;

    bool start(const EngineConfig& config, std::string* error = nullptr);
    void stop();
    bool running() const { return running_.load(); }

    bool add_tx_flow(const TxFlowConfig& flow, std::string* error = nullptr);
    bool add_rx_route(const RxRouteConfig& route, std::string* error = nullptr);

    // Splits `channels` into AES67 flows of at most 8 channels (Brooklyn II / Dante limit).
    static std::string default_tx_multicast_prefix(const std::string& bind_interface_ip);
    static std::vector<TxFlowConfig> plan_tx_flows(uint16_t channels,
                                                   const std::string& multicast_prefix = kDefaultTxMulticastPrefix);
    // Updates `last_seq` / `has_last` and returns missing packet count (ignoring out-of-order / resets).
    static uint64_t track_rx_sequence(uint16_t& last_seq, bool& has_last, uint16_t seq);
    // Advances continuous TX RTP timestamp by `frames` samples, resyncing only on >50 ms jumps.
    static uint32_t next_tx_timestamp(uint32_t& tx_ts, bool& has_ts, uint64_t ptp_ns, uint32_t sample_rate,
                                      uint32_t frames);

    // Auto-subscribe to AES67 streams discovered via SAP (Dante AES67 transmit flows).
    // Each stream is mapped to the next free local RX channels.
    void set_rx_follow(bool enabled) { rx_follow_.store(enabled); }
    bool rx_follow() const { return rx_follow_.load(); }
    std::vector<RxRouteConfig> rx_routes() const;
    // Why discovered streams were not auto-subscribed (empty until --rx-follow sees traffic).
    std::vector<std::string> rx_follow_notes() const;

    // Dante-Controller-style per-channel RX routing matrix (safe to call while running or stopped).
    bool set_rx_patch(const RxPatchEntry& patch, std::string* error = nullptr);
    void clear_rx_patch(uint16_t local_rx_channel);
    void clear_all_rx_patches();
    bool apply_rx_patch_list(const std::vector<RxPatchEntry>& patches, std::string* error = nullptr);
    std::vector<RxPatchEntry> rx_patches() const;
    void reconcile_stream_metadata(const Aes67StreamInfo& stream);

    void set_test_tone(bool enabled, uint16_t channel = 0);

    // Encodes a linear peak sample [0..1+] into 0..255 (-60..0 dBFS, 255 = clip).
    static uint8_t encode_meter_level(float peak);

    EngineStats stats() const;
    std::vector<Aes67StreamInfo> discovered_streams() const;
    ShmBridge& shm() { return shm_; }

private:
    struct TxFlowState {
        TxFlowConfig config;
        Aes67StreamInfo info;
        std::vector<float> scratch;    // reused per-tick interleave buffer (no alloc in the IO loop)
        std::vector<uint8_t> packet;   // reused per-tick encoded RTP packet buffer
        uint16_t sequence = 0;
        uint32_t ssrc = 0;
    };

    struct RxRouteState {
        RxRouteConfig config;
        NetSocket socket;
        JitterBuffer jitter;
        std::vector<float> scratch;
        std::mutex mutex; // jitter buffer is written by the RX thread, read by the IO thread
        uint16_t last_sequence = 0;
        bool has_last_sequence = false;
        uint32_t active_ssrc = 0;
        bool has_active_ssrc = false;
        uint64_t last_packet_ms = 0;
        std::thread thread;
        std::atomic<bool> active{false};
        bool last_pull_ok = false;
    };

    void io_loop();
    void rx_loop(RxRouteState* route);
    void tx_tick(uint64_t tick, uint32_t frames, uint64_t ptp_ns);
    void rx_tick(uint32_t frames);
    bool ensure_rx_route_locked(const RxRouteConfig& route, RxRouteState** out_route, std::string* error = nullptr);
    void prune_unused_rx_routes_locked();
    bool spawn_rx_route(const RxRouteConfig& route, std::string* error = nullptr);
    void reconcile_stream_metadata_locked(const Aes67StreamInfo& stream);
    void follow_discovered_streams();
    Aes67StreamInfo make_stream_info(const TxFlowConfig& flow) const;

    EngineConfig config_;
    ShmBridge shm_;
    WdmBridge wdm_;
    WasapiBridge wasapi_;
    PtpClock ptp_;
    std::atomic<bool> rx_follow_{false};
    mutable std::mutex routes_mutex_;

    std::vector<RxPatchEntry> rx_patches_;
    mutable std::vector<std::string> follow_notes_;

    SapSdpManager sap_;

    NetSocket tx_socket_;
    std::vector<TxFlowState> tx_flows_;
    std::vector<RxRouteState*> rx_routes_;
    uint16_t next_rx_local_ = 0;

    std::atomic<bool> running_{false};
    std::atomic<bool> test_tone_{false};
    std::atomic<uint16_t> test_tone_channel_{0};
    std::thread io_thread_;

    mutable std::mutex stats_mutex_;
    EngineStats stats_;
    std::atomic<uint64_t> tx_packets_atomic_{0};
    std::atomic<uint64_t> tx_bytes_atomic_{0};
    std::atomic<uint64_t> rx_packets_atomic_{0};
    std::atomic<uint64_t> rx_sequence_lost_atomic_{0};
    std::atomic<uint64_t> tx_shm_underruns_atomic_{0};
    std::atomic<uint64_t> late_ticks_atomic_{0};
    std::atomic<uint64_t> tx_clips_atomic_{0};
    std::atomic<uint64_t> rx_clips_atomic_{0};
    std::vector<float> tx_block_;
    std::vector<float> wdm_tx_block_;
    std::vector<float> wasapi_tx_block_;
    std::vector<float> rx_block_;
    double tone_phase_ = 0.0;
    uint32_t tx_rtp_ts_ = 0;
    bool has_tx_rtp_ts_ = false;
    bool tx_shm_primed_ = false;
    uint32_t prev_tx_shm_avail_ = 0;
    uint32_t tx_shm_burst_frames_ = 0;
    uint64_t tx_sig_window_ = 0;
    uint64_t rx_sig_window_ = 0;
    std::array<float, kMaxChannels> tx_peak_window_{};
    std::array<float, kMaxChannels> rx_peak_window_{};
};

} // namespace dvs

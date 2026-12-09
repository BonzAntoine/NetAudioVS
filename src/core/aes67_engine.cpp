#include "dvs/aes67_engine.hpp"

#include <algorithm>
#include <chrono>
#include <cmath>
#include <cstdio>
#include <cstring>
#include <random>

#ifdef _WIN32
  #include <windows.h>
  #include <mmsystem.h>
#elif defined(__APPLE__)
  #include <pthread/qos.h>
#endif

namespace dvs {

namespace {
constexpr double kPi = 3.14159265358979323846;

uint32_t random_ssrc() {
    static std::mt19937 rng(
        static_cast<uint32_t>(std::random_device{}()) ^ static_cast<uint32_t>(steady_clock_ns()));
    return rng();
}
} // namespace

Aes67Engine::~Aes67Engine() {
    stop();
}

std::string Aes67Engine::default_tx_multicast_prefix(const std::string& bind_interface_ip) {
    unsigned int octets[4]{};
    size_t idx = 0;
    const size_t n = bind_interface_ip.size();
    bool ok = !bind_interface_ip.empty();
    for (int part = 0; part < 4 && ok; ++part) {
        if (idx >= n || bind_interface_ip[idx] < '0' || bind_interface_ip[idx] > '9') {
            ok = false;
            break;
        }
        unsigned int val = 0;
        while (idx < n && bind_interface_ip[idx] >= '0' && bind_interface_ip[idx] <= '9') {
            val = val * 10u + static_cast<unsigned int>(bind_interface_ip[idx] - '0');
            if (val > 255u) {
                ok = false;
                break;
            }
            ++idx;
        }
        octets[part] = val;
        if (part < 3) {
            if (idx >= n || bind_interface_ip[idx] != '.') ok = false;
            ++idx;
        }
    }
    if (ok && idx == n && !(octets[0] == 0 && octets[1] == 0 && octets[2] == 0 && octets[3] == 0) &&
        octets[0] != 127u) {
        const unsigned int host_octet = (octets[3] >= 1u && octets[3] <= 254u) ? octets[3] : 10u;
        return "239.69." + std::to_string(host_octet);
    }
    return kDefaultTxMulticastPrefix;
}

uint64_t Aes67Engine::track_rx_sequence(uint16_t& last_seq, bool& has_last, uint16_t seq) {
    if (!has_last) {
        last_seq = seq;
        has_last = true;
        return 0;
    }
    const uint16_t expected = static_cast<uint16_t>(last_seq + 1);
    const int16_t delta = static_cast<int16_t>(seq - expected);
    if (delta == 0) {
        last_seq = seq;
        return 0;
    }
    if (delta > 0 && delta < 5000) {
        last_seq = seq;
        return static_cast<uint64_t>(delta);
    }
    if (delta >= 5000 || delta < -5000) {
        // Sender restarted or jumped far away; resync instead of reporting wraparound packet loss.
        last_seq = seq;
    }
    // Small negative delta (-5000 <= delta < 0): late/reordered/duplicate packet, not a forward loss.
    return 0;
}

uint32_t Aes67Engine::next_tx_timestamp(uint32_t& tx_ts, bool& has_ts, uint64_t ptp_ns,
                                          uint32_t sample_rate, uint32_t frames) {
    const uint32_t ptp_ts = PtpClock::ptp_ns_to_rtp_timestamp(ptp_ns, sample_rate);
    if (!has_ts) {
        tx_ts = ptp_ts;
        has_ts = true;
    } else {
        // Phase-lock monotonically to the sample count (+frames per tick) so OS sleep jitter
        // never makes RX JitterBuffer stuff silence gaps or drop catch-up packets. Resync only
        // on real clock step discontinuities (> 50 ms).
        const int32_t drift = static_cast<int32_t>(ptp_ts - tx_ts);
        const int32_t max_drift = static_cast<int32_t>(std::max<uint32_t>(1, sample_rate / 20));
        if (drift > max_drift || drift < -max_drift) {
            tx_ts = ptp_ts;
        }
    }
    const uint32_t current = tx_ts;
    tx_ts += frames;
    return current;
}

std::vector<TxFlowConfig> Aes67Engine::plan_tx_flows(uint16_t channels,
                                                     const std::string& multicast_prefix) {
    std::vector<TxFlowConfig> flows;
    if (channels == 0) return flows;
    channels = std::min<uint16_t>(channels, kMaxChannels);
    const uint16_t per_flow = kMaxChannelsPerAes67Flow;
    const uint16_t count = static_cast<uint16_t>((channels + per_flow - 1) / per_flow);
    for (uint16_t i = 0; i < count && i < kMaxFlows; ++i) {
        TxFlowConfig flow;
        flow.name = "NetAudioVS-TX-" + std::to_string(i + 1);
        flow.multicast_ip = multicast_prefix + "." + std::to_string(i + 1);
        flow.rtp_port = kDefaultRtpPort;
        flow.start_channel = static_cast<uint16_t>(i * per_flow);
        flow.channel_count = std::min<uint16_t>(per_flow, channels - flow.start_channel);
        flows.push_back(flow);
    }
    return flows;
}

bool Aes67Engine::start(const EngineConfig& config, std::string* error) {
    if (running_.load()) stop();

    config_ = config;
    if (config_.sample_rate == 0) config_.sample_rate = 48000;
    if (config_.tx_channels == 0) config_.tx_channels = 1;
    if (config_.rx_channels == 0) config_.rx_channels = 1;
    config_.tx_channels = std::min<uint16_t>(config_.tx_channels, kMaxChannels);
    config_.rx_channels = std::min<uint16_t>(config_.rx_channels, kMaxChannels);

    NetSocket::init_networking();

    // No explicit flows: split the requested TX channels into 8-channel AES67 flows,
    // which is what Dante (Brooklyn II) accepts.
    if (tx_flows_.empty()) {
        const std::string prefix = default_tx_multicast_prefix(config_.bind_interface_ip);
        for (const auto& flow : plan_tx_flows(config_.tx_channels, prefix)) {
            if (!add_tx_flow(flow, error)) return false;
        }
    }

    if (!shm_.create(config_.sample_rate, config_.tx_channels, config_.rx_channels,
                     static_cast<uint32_t>(config_.latency_ms))) {
        if (error) *error = "cannot create shared memory segment " + ShmBridge::object_name();
        return false;
    }

    if (!tx_socket_.open_udp() || !tx_socket_.set_multicast_interface(config_.bind_interface_ip) ||
        !tx_socket_.set_multicast_ttl(1) || !tx_socket_.set_multicast_loop(false)) {
        if (error) *error = "cannot open TX socket on interface " + config_.bind_interface_ip;
        shm_.detach();
        return false;
    }
    tx_socket_.set_dscp(46); // EF
    tx_socket_.set_socket_buffers(0, 1024 * 1024);

    ptp_.start(config_.bind_interface_ip, kAes67PtpDomain, config_.ptp_leader_fallback);

    std::vector<Aes67StreamInfo> local;
    for (auto& flow : tx_flows_) {
        flow.info = make_stream_info(flow.config);
        local.push_back(flow.info);
    }
    sap_.set_local_streams(local);
    sap_.start(config_.bind_interface_ip);

    test_tone_.store(config_.test_tone_enabled);
    test_tone_channel_.store(config_.test_tone_channel);
    tone_phase_ = 0.0;
    has_tx_rtp_ts_ = false;
    tx_rtp_ts_ = 0;
    tx_shm_primed_ = false;
    prev_tx_shm_avail_ = 0;
    tx_shm_burst_frames_ = 0;
    tx_sig_window_ = 0;
    rx_sig_window_ = 0;
    tx_peak_window_.fill(0.0f);
    rx_peak_window_.fill(0.0f);
    next_rx_local_ = 0;
    {
        std::lock_guard<std::mutex> lk(stats_mutex_);
        stats_ = EngineStats{};
        stats_.active_tx_channels = config_.tx_channels;
        stats_.active_rx_channels = config_.rx_channels;
    }
    tx_packets_atomic_.store(0, std::memory_order_relaxed);
    tx_bytes_atomic_.store(0, std::memory_order_relaxed);
    rx_packets_atomic_.store(0, std::memory_order_relaxed);
    rx_sequence_lost_atomic_.store(0, std::memory_order_relaxed);
    tx_shm_underruns_atomic_.store(0, std::memory_order_relaxed);
    late_ticks_atomic_.store(0, std::memory_order_relaxed);
    tx_clips_atomic_.store(0, std::memory_order_relaxed);
    rx_clips_atomic_.store(0, std::memory_order_relaxed);

    const uint32_t frames = std::max<uint32_t>(1, config_.sample_rate / 1000);
    tx_block_.assign(static_cast<size_t>(frames) * config_.tx_channels, 0.0f);
    wdm_tx_block_.assign(static_cast<size_t>(frames) * config_.tx_channels, 0.0f);
    wasapi_tx_block_.assign(static_cast<size_t>(frames) * config_.tx_channels, 0.0f);
    rx_block_.assign(static_cast<size_t>(frames) * config_.rx_channels, 0.0f);
    wdm_.open();
    if (!config_.wasapi_in_device.empty() || !config_.wasapi_out_device.empty()) {
        WasapiConfig wc;
        wc.in_device = config_.wasapi_in_device;
        wc.in_loopback = config_.wasapi_in_loopback;
        wc.out_device = config_.wasapi_out_device;
        wc.sample_rate = config_.sample_rate;
        wc.tx_channels = config_.tx_channels;
        wc.rx_channels = config_.rx_channels;
        wc.latency_ms = static_cast<uint32_t>(config_.latency_ms);
        if (!wasapi_.start(wc, error)) {
            sap_.stop();
            ptp_.stop();
            tx_socket_.close();
            wdm_.close();
            shm_.detach();
            NetSocket::shutdown_networking();
            return false;
        }
        if (wasapi_.self_input_prevented()) {
            std::printf("  Note: WASAPI In disabled (matches NetAudioVS WDM Line input; avoids RX->TX feedback)\n");
            std::fflush(stdout);
        }
        if (wasapi_.feedback_prevented()) {
            if (wasapi_.out_is_netaudiovs()) {
                std::printf("  Note: WASAPI Out disabled (target is NetAudioVS Speakers; avoids RX->TX feedback)\n");
            } else {
                std::printf("  Note: WASAPI Out disabled (matches WASAPI In Loopback; avoids feedback)\n");
            }
            std::fflush(stdout);
        }
        if (wdm_.is_open() && wc.in_loopback && wasapi_.in_is_netaudiovs()) {
            std::printf("  Note: WASAPI In Loopback on NetAudioVS ignored while WDM WaveRT is active (avoids +6 dB double-sum)\n");
            std::fflush(stdout);
        }
    }
    for (auto& flow : tx_flows_) {
        flow.scratch.assign(static_cast<size_t>(frames) * flow.config.channel_count, 0.0f);
        flow.packet.reserve(RtpCodec::kRtpHeaderBytes +
                            static_cast<size_t>(frames) * flow.config.channel_count * 4);
    }
    // Mark running before RX threads start so their loop condition is already true.
    running_.store(true);
    for (auto* route : rx_routes_) {
        route->scratch.assign(static_cast<size_t>(frames) * route->config.channel_count, 0.0f);
        route->jitter.configure(route->config.channel_count, route->config.sample_rate,
                                static_cast<uint32_t>(config_.latency_ms));
        route->socket.close();
        if (route->socket.open_udp() && route->socket.bind_any(route->config.rtp_port, true) &&
            route->socket.join_multicast(route->config.multicast_ip, config_.bind_interface_ip) &&
            route->socket.set_recv_timeout_ms(100)) {
            route->active.store(true);
            route->thread = std::thread(&Aes67Engine::rx_loop, this, route);
            next_rx_local_ = std::max<uint16_t>(
                next_rx_local_,
                static_cast<uint16_t>(route->config.local_start_channel + route->config.channel_count));
        } else if (error) {
            *error = "cannot join " + route->config.multicast_ip + ":" +
                     std::to_string(route->config.rtp_port);
        }
    }

    shm_.note_daemon_heartbeat();
    io_thread_ = std::thread(&Aes67Engine::io_loop, this);
    return true;
}

void Aes67Engine::stop() {
    running_.store(false);
    {
        std::lock_guard<std::mutex> routes_lock(routes_mutex_);
        for (auto* route : rx_routes_) {
            route->active.store(false);
            route->socket.close();
        }
    }
    if (io_thread_.joinable()) io_thread_.join();
    {
        std::lock_guard<std::mutex> routes_lock(routes_mutex_);
        for (auto* route : rx_routes_) {
            if (route->thread.joinable()) route->thread.join();
            delete route;
        }
        rx_routes_.clear();
        rx_patches_.clear();
        follow_notes_.clear();
        next_rx_local_ = 0;
    }
    sap_.stop();
    ptp_.stop();
    tx_socket_.close();
    tx_flows_.clear();
    wasapi_.stop();
    wdm_.close();
    shm_.detach();
    NetSocket::shutdown_networking();
}

bool Aes67Engine::add_tx_flow(const TxFlowConfig& flow, std::string* error) {
    if (running_.load()) {
        if (error) *error = "stop engine before changing TX flows";
        return false;
    }
    if (tx_flows_.size() >= kMaxFlows || flow.channel_count == 0 ||
        flow.channel_count > kMaxChannelsPerAes67Flow ||
        static_cast<uint32_t>(flow.start_channel) + flow.channel_count > kMaxChannels ||
        flow.multicast_ip.empty() || flow.rtp_port == 0) {
        if (error) *error = "invalid TX flow (max 8 channels per flow, valid channel range required)";
        return false;
    }
    TxFlowState state;
    state.config = flow;
    state.info = make_stream_info(flow);
    state.ssrc = random_ssrc();
    tx_flows_.push_back(std::move(state));
    return true;
}

bool Aes67Engine::ensure_rx_route_locked(const RxRouteConfig& route, RxRouteState** out_route, std::string* error) {
    for (auto* existing : rx_routes_) {
        if (existing->config.multicast_ip == route.multicast_ip &&
            existing->config.rtp_port == route.rtp_port) {
            if (route.channel_count > existing->config.channel_count &&
                route.channel_count <= kMaxChannelsPerAes67Flow &&
                !running_.load()) {
                existing->config.channel_count = route.channel_count;
            }
            if (out_route) *out_route = existing;
            return true;
        }
    }
    if (rx_routes_.size() >= kMaxFlows) {
        if (error) *error = "maximum RX route count reached";
        return false;
    }
    if (route.channel_count == 0 || route.channel_count > kMaxChannelsPerAes67Flow ||
        route.sample_rate == 0 || route.multicast_ip.empty() || route.rtp_port == 0) {
        if (error) *error = "invalid RX flow specification";
        return false;
    }

    auto* state = new RxRouteState;
    state->config = route;
    state->jitter.configure(route.channel_count, route.sample_rate,
                            static_cast<uint32_t>(config_.latency_ms));
    const uint32_t frames = std::max<uint32_t>(1, config_.sample_rate / 1000);
    state->scratch.assign(static_cast<size_t>(frames) * route.channel_count, 0.0f);
    if (running_.load()) {
        if (!state->socket.open_udp() || !state->socket.bind_any(route.rtp_port, true) ||
            !state->socket.join_multicast(route.multicast_ip, config_.bind_interface_ip) ||
            !state->socket.set_recv_timeout_ms(100)) {
            if (error) *error = "cannot join " + route.multicast_ip + ":" + std::to_string(route.rtp_port);
            delete state;
            return false;
        }
        state->socket.set_socket_buffers(2 * 1024 * 1024, 0);
        state->active.store(true);
        state->thread = std::thread(&Aes67Engine::rx_loop, this, state);
    }

    rx_routes_.push_back(state);
    if (out_route) *out_route = state;
    return true;
}

void Aes67Engine::prune_unused_rx_routes_locked() {
    std::vector<RxRouteState*> kept;
    kept.reserve(rx_routes_.size());
    for (auto* r : rx_routes_) {
        bool in_use = false;
        for (const auto& p : rx_patches_) {
            if (p.multicast_ip == r->config.multicast_ip && p.rtp_port == r->config.rtp_port) {
                in_use = true;
                break;
            }
        }
        if (in_use) {
            kept.push_back(r);
        } else {
            r->active.store(false);
            r->socket.close();
            if (r->thread.joinable()) r->thread.join();
            delete r;
        }
    }
    rx_routes_.swap(kept);
}

bool Aes67Engine::spawn_rx_route(const RxRouteConfig& route, std::string* error) {
    if (static_cast<uint32_t>(route.local_start_channel) + route.channel_count >
        (running_.load() ? config_.rx_channels : kMaxChannels)) {
        if (error) *error = "invalid RX route or local channel range";
        return false;
    }
    if (!ensure_rx_route_locked(route, nullptr, error)) return false;

    for (uint16_t c = 0; c < route.channel_count; ++c) {
        const uint16_t local_ch = static_cast<uint16_t>(route.local_start_channel + c);
        rx_patches_.erase(
            std::remove_if(rx_patches_.begin(), rx_patches_.end(),
                           [local_ch](const RxPatchEntry& p) { return p.local_rx_channel == local_ch; }),
            rx_patches_.end());
        RxPatchEntry entry;
        entry.stream_id = route.stream_id;
        entry.multicast_ip = route.multicast_ip;
        entry.rtp_port = route.rtp_port;
        entry.stream_channels = route.channel_count;
        entry.bit_depth = route.bit_depth;
        entry.sample_rate = route.sample_rate;
        entry.src_channel = static_cast<uint16_t>(route.stream_channel_offset + c);
        entry.local_rx_channel = local_ch;
        rx_patches_.push_back(std::move(entry));
    }
    return true;
}

bool Aes67Engine::add_rx_route(const RxRouteConfig& route, std::string* error) {
    if (running_.load()) {
        if (error) *error = "stop engine before adding RX routes";
        return false;
    }
    std::lock_guard<std::mutex> routes_lock(routes_mutex_);
    return spawn_rx_route(route, error);
}

bool Aes67Engine::set_rx_patch(const RxPatchEntry& patch, std::string* error) {
    std::lock_guard<std::mutex> routes_lock(routes_mutex_);
    const uint16_t maxRx = running_.load() ? config_.rx_channels : static_cast<uint16_t>(kMaxChannels);
    if (patch.local_rx_channel >= maxRx || patch.src_channel >= patch.stream_channels ||
        patch.stream_channels == 0 || patch.stream_channels > kMaxChannelsPerAes67Flow ||
        patch.multicast_ip.empty() || patch.rtp_port == 0) {
        if (error) *error = "invalid RX patch channel or stream flow";
        return false;
    }

    RxRouteConfig rc;
    rc.stream_id = patch.stream_id;
    rc.multicast_ip = patch.multicast_ip;
    rc.rtp_port = patch.rtp_port;
    rc.channel_count = patch.stream_channels;
    rc.bit_depth = patch.bit_depth;
    rc.sample_rate = patch.sample_rate ? patch.sample_rate : config_.sample_rate;
    rc.local_start_channel = 0;
    if (!ensure_rx_route_locked(rc, nullptr, error)) return false;

    rx_patches_.erase(
        std::remove_if(rx_patches_.begin(), rx_patches_.end(),
                       [&](const RxPatchEntry& p) { return p.local_rx_channel == patch.local_rx_channel; }),
        rx_patches_.end());
    rx_patches_.push_back(patch);
    prune_unused_rx_routes_locked();
    return true;
}

void Aes67Engine::clear_rx_patch(uint16_t local_rx_channel) {
    std::lock_guard<std::mutex> routes_lock(routes_mutex_);
    const size_t before = rx_patches_.size();
    rx_patches_.erase(
        std::remove_if(rx_patches_.begin(), rx_patches_.end(),
                       [local_rx_channel](const RxPatchEntry& p) {
                           return p.local_rx_channel == local_rx_channel;
                       }),
        rx_patches_.end());
    if (rx_patches_.size() != before) {
        prune_unused_rx_routes_locked();
    }
}

void Aes67Engine::clear_all_rx_patches() {
    std::lock_guard<std::mutex> routes_lock(routes_mutex_);
    rx_patches_.clear();
    next_rx_local_ = 0;
    prune_unused_rx_routes_locked();
}

bool Aes67Engine::apply_rx_patch_list(const std::vector<RxPatchEntry>& patches, std::string* error) {
    std::lock_guard<std::mutex> routes_lock(routes_mutex_);
    rx_patches_.clear();
    for (const auto& patch : patches) {
        const uint16_t maxRx = running_.load() ? config_.rx_channels : static_cast<uint16_t>(kMaxChannels);
        if (patch.local_rx_channel >= maxRx || patch.src_channel >= patch.stream_channels ||
            patch.stream_channels == 0 || patch.stream_channels > kMaxChannelsPerAes67Flow ||
            patch.multicast_ip.empty() || patch.rtp_port == 0) {
            continue;
        }
        RxRouteConfig rc;
        rc.stream_id = patch.stream_id;
        rc.multicast_ip = patch.multicast_ip;
        rc.rtp_port = patch.rtp_port;
        rc.channel_count = patch.stream_channels;
        rc.bit_depth = patch.bit_depth;
        rc.sample_rate = patch.sample_rate ? patch.sample_rate : config_.sample_rate;
        if (!ensure_rx_route_locked(rc, nullptr, error)) {
            prune_unused_rx_routes_locked();
            return false;
        }
        rx_patches_.erase(
            std::remove_if(rx_patches_.begin(), rx_patches_.end(),
                           [&](const RxPatchEntry& p) { return p.local_rx_channel == patch.local_rx_channel; }),
            rx_patches_.end());
        rx_patches_.push_back(patch);
    }
    prune_unused_rx_routes_locked();
    return true;
}

std::vector<RxPatchEntry> Aes67Engine::rx_patches() const {
    std::lock_guard<std::mutex> lk(routes_mutex_);
    return rx_patches_;
}

std::vector<RxRouteConfig> Aes67Engine::rx_routes() const {
    std::lock_guard<std::mutex> lk(routes_mutex_);
    std::vector<RxRouteConfig> out;
    out.reserve(rx_routes_.size());
    for (const auto* route : rx_routes_) out.push_back(route->config);
    return out;
}



std::vector<std::string> Aes67Engine::rx_follow_notes() const {
    std::lock_guard<std::mutex> lk(routes_mutex_);
    return follow_notes_;
}

void Aes67Engine::reconcile_stream_metadata(const Aes67StreamInfo& stream) {
    std::lock_guard<std::mutex> routes_lock(routes_mutex_);
    reconcile_stream_metadata_locked(stream);
}

void Aes67Engine::reconcile_stream_metadata_locked(const Aes67StreamInfo& stream) {
    const uint32_t engineRate = config_.sample_rate ? config_.sample_rate : 48000;
    if (stream.channels == 0 || stream.channels > kMaxChannelsPerAes67Flow) return;
    if (stream.sample_rate != engineRate) return;
    const uint32_t frames = std::max<uint32_t>(1, engineRate / 1000);

    bool changed = false;
    for (auto* route : rx_routes_) {
        if (route->config.multicast_ip != stream.multicast_ip ||
            route->config.rtp_port != stream.rtp_port) {
            continue;
        }
        if (route->config.channel_count != stream.channels ||
            route->config.bit_depth != stream.bit_depth ||
            route->config.sample_rate != stream.sample_rate) {
            std::lock_guard<std::mutex> lk(route->mutex);
            route->config.channel_count = stream.channels;
            route->config.bit_depth = stream.bit_depth;
            route->config.sample_rate = stream.sample_rate;
            route->scratch.assign(static_cast<size_t>(frames) * stream.channels, 0.0f);
            route->jitter.configure(stream.channels, stream.sample_rate,
                                    static_cast<uint32_t>(config_.latency_ms));
            changed = true;
        }
        for (auto& p : rx_patches_) {
            if (p.multicast_ip == stream.multicast_ip && p.rtp_port == stream.rtp_port) {
                p.stream_channels = stream.channels;
                p.bit_depth = stream.bit_depth;
                p.sample_rate = stream.sample_rate;
                if (!stream.session_name.empty()) p.source_device = stream.session_name;
            }
        }
        rx_patches_.erase(
            std::remove_if(rx_patches_.begin(), rx_patches_.end(),
                           [&](const RxPatchEntry& p) {
                               return p.multicast_ip == stream.multicast_ip &&
                                      p.rtp_port == stream.rtp_port &&
                                      p.src_channel >= stream.channels;
                           }),
            rx_patches_.end());
    }
    if (changed) prune_unused_rx_routes_locked();
}

void Aes67Engine::follow_discovered_streams() {
    const auto streams = sap_.discovered_streams();
    std::lock_guard<std::mutex> routes_lock(routes_mutex_);

    auto note = [this](const Aes67StreamInfo& stream, const std::string& reason) {
        const std::string line = stream.session_name + " (" + stream.multicast_ip + ":" +
                                 std::to_string(stream.rtp_port) + "): " + reason;
        for (const auto& existing : follow_notes_) {
            if (existing == line) return; // avoid repeating every 50 ms
        }
        if (follow_notes_.size() < 32) follow_notes_.push_back(line);
    };

    for (const auto& stream : streams) {
        if (stream.is_local || stream.origin_ip == config_.bind_interface_ip) continue;
        reconcile_stream_metadata_locked(stream);
    }

    if (!rx_follow_.load()) return;

    for (const auto& stream : streams) {
        // Skip our own announcements.
        if (stream.is_local || stream.origin_ip == config_.bind_interface_ip) continue;
        if (stream.channels == 0) {
            note(stream, "no channels in SDP");
            continue;
        }
        if (stream.channels > kMaxChannelsPerAes67Flow) {
            note(stream, "more than 8 channels per flow; create 8-channel AES67 flows on the mixer");
            continue;
        }
        if (stream.sample_rate != config_.sample_rate) {
            note(stream, "sample rate " + std::to_string(stream.sample_rate) + " != engine " +
                             std::to_string(config_.sample_rate));
            continue;
        }

        bool known = false;
        for (const auto* route : rx_routes_) {
            if (route->config.multicast_ip == stream.multicast_ip &&
                route->config.rtp_port == stream.rtp_port) {
                known = true;
                break;
            }
        }
        if (known) continue;

        bool used[kMaxChannels]{};
        for (const auto& p : rx_patches_) {
            if (p.local_rx_channel < kMaxChannels) used[p.local_rx_channel] = true;
        }
        std::vector<uint16_t> free_slots;
        for (uint16_t ch = 0; ch < config_.rx_channels && ch < kMaxChannels; ++ch) {
            if (!used[ch]) free_slots.push_back(ch);
        }
        if (free_slots.size() < stream.channels) {
            note(stream, "no free local RX channels left (raise --rx)");
            continue;
        }

        // Prefer contiguous block starting at next_rx_local_ if available, else first free slots.
        uint16_t contiguous_start = config_.rx_channels;
        for (uint16_t start = 0; start + stream.channels <= config_.rx_channels; ++start) {
            bool ok = true;
            for (uint16_t c = 0; c < stream.channels; ++c) {
                if (used[start + c]) { ok = false; break; }
            }
            if (ok) { contiguous_start = start; break; }
        }

        RxRouteConfig route;
        route.stream_id = stream.id;
        route.multicast_ip = stream.multicast_ip;
        route.rtp_port = stream.rtp_port;
        route.stream_channel_offset = 0;
        route.local_start_channel = (contiguous_start < config_.rx_channels) ? contiguous_start : free_slots[0];
        route.channel_count = stream.channels;
        route.payload_type = stream.payload_type;
        route.bit_depth = stream.bit_depth;
        route.sample_rate = stream.sample_rate;
        std::string error;
        if (ensure_rx_route_locked(route, nullptr, &error)) {
            for (uint16_t c = 0; c < stream.channels; ++c) {
                RxPatchEntry entry;
                entry.stream_id = stream.id;
                entry.source_device = stream.session_name;
                entry.multicast_ip = stream.multicast_ip;
                entry.rtp_port = stream.rtp_port;
                entry.stream_channels = stream.channels;
                entry.bit_depth = stream.bit_depth;
                entry.sample_rate = stream.sample_rate;
                entry.src_channel = c;
                entry.local_rx_channel = (contiguous_start < config_.rx_channels)
                    ? static_cast<uint16_t>(contiguous_start + c)
                    : free_slots[c];
                rx_patches_.push_back(std::move(entry));
            }
            if (contiguous_start < config_.rx_channels) {
                next_rx_local_ = std::max<uint16_t>(
                    next_rx_local_,
                    static_cast<uint16_t>(contiguous_start + stream.channels));
            }
        } else {
            note(stream, "subscribe failed: " + error);
        }
    }
}

void Aes67Engine::set_test_tone(bool enabled, uint16_t channel) {
    test_tone_channel_.store(channel);
    test_tone_.store(enabled);
}

Aes67StreamInfo Aes67Engine::make_stream_info(const TxFlowConfig& flow) const {
    Aes67StreamInfo info;
    info.session_name = config_.device_name + " : " + flow.name;
    info.origin_ip = config_.bind_interface_ip;
    info.multicast_ip = flow.multicast_ip;
    info.rtp_port = flow.rtp_port;
    info.payload_type = flow.payload_type;
    info.sample_rate = config_.sample_rate;
    info.channels = flow.channel_count;
    info.bit_depth = flow.bit_depth;
    info.ptime_ms = 1.0;
    info.ptp_domain = kAes67PtpDomain;
    info.ptp_grandmaster = ptp_.grandmaster_id_string();
    for (uint16_t ch = 0; ch < flow.channel_count; ++ch)
        info.channel_labels.push_back("Ch " + std::to_string(flow.start_channel + ch + 1));

    info.is_local = true;
    return info;
}


void Aes67Engine::io_loop() {
#ifdef _WIN32
    // Default Windows timer resolution is ~15.6 ms; request 1 ms and prefer the Win10
    // high-resolution waitable timer so 1 ms AES67 pacing avoids ~2 ms STL sleep_until overshoots.
    ::timeBeginPeriod(1);
    ::SetThreadPriority(::GetCurrentThread(), THREAD_PRIORITY_TIME_CRITICAL);
#ifndef CREATE_WAITABLE_TIMER_HIGH_RESOLUTION
  #define CREATE_WAITABLE_TIMER_HIGH_RESOLUTION 0x00000002
#endif
    HANDLE hi_res_timer = ::CreateWaitableTimerExW(
        nullptr, nullptr, CREATE_WAITABLE_TIMER_HIGH_RESOLUTION, TIMER_ALL_ACCESS);
#elif defined(__APPLE__)
    ::pthread_set_qos_class_self_np(QOS_CLASS_USER_INTERACTIVE, 0);
#endif
    const uint32_t frames = std::max<uint32_t>(1, config_.sample_rate / 1000);
    const auto period = std::chrono::microseconds(1000);
    auto next = std::chrono::steady_clock::now();
    uint64_t tick = 0;

    while (running_.load()) {
        next += period;
#ifdef _WIN32
        if (hi_res_timer != nullptr) {
            const auto now = std::chrono::steady_clock::now();
            if (next > now) {
                const auto wait_ns =
                    std::chrono::duration_cast<std::chrono::nanoseconds>(next - now).count();
                if (wait_ns > 100) {
                    LARGE_INTEGER due{};
                    due.QuadPart = -(wait_ns / 100);
                    if (::SetWaitableTimer(hi_res_timer, &due, 0, nullptr, nullptr, FALSE)) {
                        ::WaitForSingleObject(hi_res_timer, 50);
                    }
                }
            }
        } else {
            std::this_thread::sleep_until(next);
        }
#else
        std::this_thread::sleep_until(next);
#endif
        if (!running_.load()) break;

        const uint64_t ptp_ns = ptp_.current_ptp_ns();
        tx_tick(tick, frames, ptp_ns);
        rx_tick(frames);
        ++tick;
        if ((tick % 50) == 0) follow_discovered_streams();

        if (std::chrono::steady_clock::now() > next + std::chrono::milliseconds(15)) {
            // Fell severely behind (>15 ms stall): resync instead of bursting.
            late_ticks_atomic_.fetch_add(1, std::memory_order_relaxed);
            next = std::chrono::steady_clock::now();
        }
        if ((tick % 100) == 0) {
            shm_.note_daemon_heartbeat();
            std::lock_guard<std::mutex> lk(stats_mutex_);
            stats_.active_tx_channels = config_.tx_channels;
            stats_.active_rx_channels = config_.rx_channels;
            stats_.tx_signal_mask = tx_sig_window_;
            stats_.rx_signal_mask = rx_sig_window_;
            stats_.tx_peaks = tx_peak_window_;
            stats_.rx_peaks = rx_peak_window_;
            tx_sig_window_ = 0;
            rx_sig_window_ = 0;
            tx_peak_window_.fill(0.0f);
            rx_peak_window_.fill(0.0f);
        }
        if (!wdm_.is_open() && (tick % 1000) == 0) wdm_.open();
    }
#ifdef _WIN32
    if (hi_res_timer != nullptr) ::CloseHandle(hi_res_timer);
    ::timeEndPeriod(1);
#endif
}

void Aes67Engine::tx_tick(uint64_t tick, uint32_t frames, uint64_t ptp_ns) {
    (void)tick;
    const uint16_t tx_channels = config_.tx_channels;
    uint64_t tick_tx_underruns = 0;
    uint64_t tick_tx_clips = 0;
    bool has_tx_audio = false;

    if (test_tone_.load()) {
        std::fill(tx_block_.begin(), tx_block_.end(), 0.0f);
        const uint16_t channel = std::min<uint16_t>(test_tone_channel_.load(), tx_channels - 1);
        const double step = 2.0 * kPi * 1000.0 / static_cast<double>(config_.sample_rate);
        for (uint32_t f = 0; f < frames; ++f) {
            tx_block_[static_cast<size_t>(f) * tx_channels + channel] =
                static_cast<float>(0.25 * std::sin(tone_phase_));
            tone_phase_ += step;
            if (tone_phase_ >= 2.0 * kPi) tone_phase_ -= 2.0 * kPi;
        }
        has_tx_audio = true;
    } else {
        const uint32_t shm_avail = shm_.tx_buffered_frames();
        if (shm_avail > prev_tx_shm_avail_) {
            const uint32_t delta = shm_avail - prev_tx_shm_avail_;
            const uint32_t max_burst = std::max<uint32_t>(frames * 4, (config_.sample_rate * 50) / 1000);
            if (delta > tx_shm_burst_frames_) {
                tx_shm_burst_frames_ = std::min(delta, max_burst);
            }
        }
        const uint32_t base_prime = std::max<uint32_t>(frames * 4, (config_.sample_rate * 12) / 1000);
        const uint32_t shm_prime_frames = std::max<uint32_t>(base_prime, tx_shm_burst_frames_ + frames * 4);
        if (!tx_shm_primed_ && shm_avail >= shm_prime_frames) {
            tx_shm_primed_ = true;
        } else if (tx_shm_primed_ && shm_avail == 0) {
            tx_shm_primed_ = false;
            tx_shm_burst_frames_ = 0;
        }
        uint32_t got = 0;
        if (tx_shm_primed_) {
            got = shm_.read_tx(tx_block_.data(), frames);
            prev_tx_shm_avail_ = (shm_avail >= got) ? (shm_avail - got) : 0;
        } else {
            std::fill(tx_block_.begin(), tx_block_.end(), 0.0f);
            prev_tx_shm_avail_ = shm_avail;
        }
        uint32_t wdm_got = 0;
        bool wdm_active = false;
        const size_t total = static_cast<size_t>(frames) * tx_channels;
        auto mix_tx = [&](const float* src, uint32_t src_frames, uint32_t prior_got) {
            if (src_frames == 0) return;
            if (prior_got == 0) {
                std::memcpy(tx_block_.data(), src, total * sizeof(float));
            } else {
                for (size_t i = 0; i < total; ++i) {
                    const float sum = tx_block_[i] + src[i];
                    if (sum > 1.0f || sum < -1.0f) ++tick_tx_clips;
                    tx_block_[i] = std::clamp(sum, -1.0f, 1.0f);
                }
            }
        };
        if (wdm_.is_open()) {
            wdm_.exchange(nullptr, 0, 0, wdm_tx_block_.data(), frames, tx_channels, &wdm_got, &wdm_active);
            mix_tx(wdm_tx_block_.data(), wdm_got, got);
        }
        uint32_t wasapi_got = 0;
        const bool skip_wasapi_dup = wasapi_.in_is_netaudiovs() && (wdm_.is_open() || !config_.wasapi_in_loopback);
        if (wasapi_.has_input() && !skip_wasapi_dup) {
            wasapi_got = wasapi_.read_tx(wasapi_tx_block_.data(), frames);
            mix_tx(wasapi_tx_block_.data(), wasapi_got, std::max(got, wdm_got));
        }
        const uint32_t effective_got = std::max({got, wdm_got, wasapi_got});
        if (effective_got < frames) {
            tick_tx_underruns = frames - effective_got;
        }
        has_tx_audio = (effective_got > 0);
    }
    if (has_tx_audio) {
        const uint16_t lim = std::min<uint16_t>(tx_channels, kMaxChannels);
        for (uint32_t f = 0; f < frames; ++f) {
            const float* row = &tx_block_[static_cast<size_t>(f) * tx_channels];
            for (uint16_t c = 0; c < lim; ++c) {
                const float a = std::fabs(row[c]);
                if (a > tx_peak_window_[c]) tx_peak_window_[c] = a;
                if (a >= 0.99995f) ++tick_tx_clips;
                if (a > 0.0005f) tx_sig_window_ |= (1ULL << c);
            }
        }
    }

    if (tx_flows_.empty()) {
        if (tick_tx_underruns > 0) tx_shm_underruns_atomic_.fetch_add(tick_tx_underruns, std::memory_order_relaxed);
        if (tick_tx_clips > 0) tx_clips_atomic_.fetch_add(tick_tx_clips, std::memory_order_relaxed);
        return;
    }
    const uint32_t timestamp = next_tx_timestamp(tx_rtp_ts_, has_tx_rtp_ts_, ptp_ns,
                                                 config_.sample_rate, frames);

    uint64_t tick_tx_packets = 0;
    uint64_t tick_tx_bytes = 0;
    for (auto& flow : tx_flows_) {
        const uint16_t count = flow.config.channel_count;
        for (uint32_t f = 0; f < frames; ++f) {
            std::memcpy(&flow.scratch[static_cast<size_t>(f) * count],
                        &tx_block_[static_cast<size_t>(f) * tx_channels + flow.config.start_channel],
                        sizeof(float) * count);
        }

        RtpHeader header;
        header.payload_type = flow.config.payload_type;
        header.sequence = flow.sequence++;
        header.timestamp = timestamp;
        header.ssrc = flow.ssrc;

        RtpCodec::pack_packet_into(header, flow.scratch.data(), frames, count,
                                   flow.config.bit_depth, flow.packet);
        const int sent = tx_socket_.send_to(flow.packet.data(), flow.packet.size(),
                                            flow.config.multicast_ip, flow.config.rtp_port);
        if (sent > 0) {
            ++tick_tx_packets;
            tick_tx_bytes += static_cast<uint64_t>(sent);
        }
    }

    if (tick_tx_packets > 0) tx_packets_atomic_.fetch_add(tick_tx_packets, std::memory_order_relaxed);
    if (tick_tx_bytes > 0) tx_bytes_atomic_.fetch_add(tick_tx_bytes, std::memory_order_relaxed);
    if (tick_tx_underruns > 0) tx_shm_underruns_atomic_.fetch_add(tick_tx_underruns, std::memory_order_relaxed);
    if (tick_tx_clips > 0) tx_clips_atomic_.fetch_add(tick_tx_clips, std::memory_order_relaxed);
}

void Aes67Engine::rx_tick(uint32_t frames) {
    std::lock_guard<std::mutex> routes_lock(routes_mutex_);
    if (rx_routes_.empty() && rx_patches_.empty()) return;
    const uint16_t rx_channels = config_.rx_channels;
    std::fill(rx_block_.begin(), rx_block_.end(), 0.0f);

    for (auto* route : rx_routes_) {
        route->last_pull_ok = false;
        if (!route->active.load()) continue;
        std::lock_guard<std::mutex> lk(route->mutex);
        route->last_pull_ok = route->jitter.pull_frames(route->scratch.data(), frames);
    }

    for (const auto& patch : rx_patches_) {
        if (patch.local_rx_channel >= rx_channels) continue;
        RxRouteState* src_route = nullptr;
        for (auto* r : rx_routes_) {
            if (r->config.multicast_ip == patch.multicast_ip &&
                r->config.rtp_port == patch.rtp_port) {
                src_route = r;
                break;
            }
        }
        if (!src_route || !src_route->last_pull_ok) continue;
        const uint16_t src_ch_count = src_route->config.channel_count;
        if (patch.src_channel >= src_ch_count) continue;
        for (uint32_t f = 0; f < frames; ++f) {
            rx_block_[static_cast<size_t>(f) * rx_channels + patch.local_rx_channel] =
                src_route->scratch[static_cast<size_t>(f) * src_ch_count + patch.src_channel];
        }
    }

    const uint16_t rx_lim = std::min<uint16_t>(rx_channels, kMaxChannels);
    for (uint32_t f = 0; f < frames; ++f) {
        const float* row = &rx_block_[static_cast<size_t>(f) * rx_channels];
        for (uint16_t c = 0; c < rx_lim; ++c) {
            const float a = std::fabs(row[c]);
            if (a > rx_peak_window_[c]) rx_peak_window_[c] = a;
            if (a > 0.0005f) rx_sig_window_ |= (1ULL << c);
        }
    }

    shm_.write_rx(rx_block_.data(), frames);
    if (wdm_.is_open()) {
        wdm_.exchange(rx_block_.data(), frames, rx_channels, nullptr, 0, 0, nullptr);
    }
    if (wasapi_.has_output()) {
        wasapi_.write_rx(rx_block_.data(), frames);
    }
}

void Aes67Engine::rx_loop(RxRouteState* route) {
#ifdef _WIN32
    ::SetThreadPriority(::GetCurrentThread(), THREAD_PRIORITY_HIGHEST);
#elif defined(__APPLE__)
    ::pthread_set_qos_class_self_np(QOS_CLASS_USER_INTERACTIVE, 0);
#endif
    std::vector<uint8_t> buffer(2048);
    std::vector<float> decoded;
    decoded.reserve(static_cast<size_t>(kMaxChannelsPerAes67Flow) * 256);

    while (running_.load() && route->active.load()) {
        const int n = route->socket.recv_from(buffer.data(), buffer.size());
        if (n <= 0) continue;

        uint16_t count = 0;
        BitDepth depth = BitDepth::Pcm24;
        {
            std::lock_guard<std::mutex> lk(route->mutex);
            count = route->config.channel_count;
            depth = route->config.bit_depth;
        }
        if (count == 0) continue;

        RtpHeader header;
        if (!RtpCodec::unpack_packet(buffer.data(), static_cast<size_t>(n), count,
                                     depth, header, decoded)) {
            continue;
        }
        const uint32_t frames = static_cast<uint32_t>(decoded.size() / count);
        if (frames == 0) continue;

        bool is_local_tx = false;
        for (const auto& f : tx_flows_) {
            if (f.ssrc == header.ssrc) {
                is_local_tx = true;
                break;
            }
        }
        if (is_local_tx) continue;

        uint64_t rx_clip_samples = 0;
        for (float s : decoded) {
            if (s >= 0.99995f || s <= -0.99995f) ++rx_clip_samples;
        }

        uint64_t lost = 0;
        const uint64_t now_ms = steady_clock_ms();
        {
            std::lock_guard<std::mutex> lk(route->mutex);
            // Skip packet if SAP just updated channel layout mid-flight; next packet uses new layout.
            if (route->config.channel_count != count || route->config.bit_depth != depth) {
                continue;
            }
            if (route->has_active_ssrc && header.ssrc != route->active_ssrc) {
                if (now_ms - route->last_packet_ms < 1000ULL) {
                    continue;
                }
                route->has_last_sequence = false;
                route->jitter.reset();
            }
            route->active_ssrc = header.ssrc;
            route->has_active_ssrc = true;
            route->last_packet_ms = now_ms;
            lost = track_rx_sequence(route->last_sequence, route->has_last_sequence, header.sequence);
            route->jitter.push_packet(header.timestamp, decoded.data(), frames);
        }

        rx_packets_atomic_.fetch_add(1, std::memory_order_relaxed);
        if (lost > 0) rx_sequence_lost_atomic_.fetch_add(lost, std::memory_order_relaxed);
        if (rx_clip_samples > 0) rx_clips_atomic_.fetch_add(rx_clip_samples, std::memory_order_relaxed);
    }
}

uint8_t Aes67Engine::encode_meter_level(float peak) {
    if (peak >= 0.9999f) return 255u;
    if (peak < 0.001f) return 0u;
    const double db = std::clamp(20.0 * std::log10(static_cast<double>(peak)), -60.0, 0.0);
    const long code = std::lround(1.0 + ((db + 60.0) / 60.0) * 253.0);
    return static_cast<uint8_t>(std::clamp<long>(code, 1L, 254L));
}

EngineStats Aes67Engine::stats() const {
    EngineStats s;
    {
        std::lock_guard<std::mutex> lk(stats_mutex_);
        s = stats_;
    }
    s.tx_packets = tx_packets_atomic_.load(std::memory_order_relaxed);
    s.tx_bytes = tx_bytes_atomic_.load(std::memory_order_relaxed);
    s.rx_packets = rx_packets_atomic_.load(std::memory_order_relaxed);
    s.rx_sequence_lost = rx_sequence_lost_atomic_.load(std::memory_order_relaxed);
    s.tx_shm_underruns = tx_shm_underruns_atomic_.load(std::memory_order_relaxed);
    s.late_ticks = late_ticks_atomic_.load(std::memory_order_relaxed);
    s.tx_clips = tx_clips_atomic_.load(std::memory_order_relaxed);
    s.rx_clips = rx_clips_atomic_.load(std::memory_order_relaxed);
    s.ptp = ptp_.status();
    return s;
}

std::vector<Aes67StreamInfo> Aes67Engine::discovered_streams() const {
    return sap_.discovered_streams();
}

} // namespace dvs

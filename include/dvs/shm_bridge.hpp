#pragma once

#include "dvs/types.hpp"

#include <atomic>
#include <cstdint>
#include <string>

namespace dvs {

// Cross-process audio bridge between the OS audio driver and the network daemon.
// Layout: [ShmHeader][TX ring (driver -> engine)][RX ring (engine -> driver)]
// Samples are float32 interleaved, `channels` floats per frame.
class ShmBridge {
public:
    static constexpr uint64_t kMagic = 0x4F44565353484D31ULL; // "ODVSSHM1"
    static constexpr uint32_t kVersion = 1;
    static constexpr uint32_t kRingCapacityMs = 200;

    // Portable object name (macOS/Linux: POSIX shm name; Windows: Local\ or Global\ mapping).
    static std::string object_name(const std::string& base = "NetAudioVSShmV1", bool global = false);

    ShmBridge() = default;
    ~ShmBridge();
    ShmBridge(const ShmBridge&) = delete;
    ShmBridge& operator=(const ShmBridge&) = delete;

    // Daemon side: create (or re-create) the segment and publish its layout.
    bool create(uint32_t sample_rate, uint16_t tx_channels, uint16_t rx_channels, uint32_t latency_ms,
                bool global = false);
    // Driver side: attach to an existing segment created by the daemon.
    bool attach(bool global = false);
    void detach();

    bool is_open() const { return base_ != nullptr; }
    bool is_creator() const { return creator_; }

    uint32_t sample_rate() const;
    uint16_t tx_channels() const;
    uint16_t rx_channels() const;
    uint32_t capacity_frames() const;
    uint64_t session_id() const;
    uint32_t tx_buffered_frames() const;
    uint32_t rx_buffered_frames() const;

    // Driver -> engine (audio the DAW plays into the virtual device).
    void write_tx(const float* interleaved, uint32_t frames);
    // Engine -> driver (audio received from the network).
    void write_rx(const float* interleaved, uint32_t frames);

    // Engine side pull / driver side pull. Returns frames actually read; the remainder
    // of `out` is zero-filled so a starved reader gets silence instead of stale audio.
    uint32_t read_tx(float* out_interleaved, uint32_t frames);
    uint32_t read_rx(float* out_interleaved, uint32_t frames);

    // Shared health counters (driver and daemon both bump these).
    void note_daemon_heartbeat();
    void note_driver_heartbeat();
    uint64_t daemon_heartbeat_ms() const;
    uint64_t driver_heartbeat_ms() const;
    uint64_t tx_underruns() const;
    uint64_t rx_overruns() const;
    void add_tx_underruns(uint64_t n);
    void add_rx_overruns(uint64_t n);

private:
    struct alignas(64) Header {
        uint64_t magic = 0;
        uint32_t version = 0;
        uint32_t sample_rate = 48000;
        uint32_t capacity_frames = 0;
        uint32_t latency_ms = 4;
        uint16_t tx_channels = 0;
        uint16_t rx_channels = 0;
        uint32_t reserved = 0;
        std::atomic<uint64_t> tx_write{0};
        std::atomic<uint64_t> tx_read{0};
        std::atomic<uint64_t> rx_write{0};
        std::atomic<uint64_t> rx_read{0};
        std::atomic<uint64_t> tx_underruns{0};
        std::atomic<uint64_t> rx_overruns{0};
        std::atomic<uint64_t> daemon_heartbeat_ms{0};
        std::atomic<uint64_t> driver_heartbeat_ms{0};
        uint64_t session_id = 0;
    };

    static size_t bytes_needed(uint32_t capacity_frames, uint16_t tx_channels, uint16_t rx_channels);
    void init_header(uint32_t sample_rate, uint16_t tx_channels, uint16_t rx_channels,
                     uint32_t latency_ms, uint32_t capacity_frames);

    Header* header() { return static_cast<Header*>(base_); }
    const Header* header() const { return static_cast<const Header*>(base_); }
    float* tx_ring();
    float* rx_ring();

    void ring_write(float* ring, uint16_t channels, std::atomic<uint64_t>& write_pos,
                    std::atomic<uint64_t>& read_pos, std::atomic<uint64_t>& overruns,
                    const float* interleaved, uint32_t frames);
    uint32_t ring_read(float* ring, uint16_t channels, std::atomic<uint64_t>& write_pos,
                       std::atomic<uint64_t>& read_pos, std::atomic<uint64_t>& underruns,
                       float* out_interleaved, uint32_t frames);

    void* base_ = nullptr;
    size_t mapped_bytes_ = 0;
    bool creator_ = false;
    std::string name_;
#ifdef _WIN32
    void* win_handle_ = nullptr;
#else
    int fd_ = -1;
#endif
};

} // namespace dvs

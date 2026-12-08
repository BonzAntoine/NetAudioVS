#pragma once

#include <cstdint>
#include <string>
#include <vector>
#include <array>

namespace dvs {

inline constexpr const char* kVersionString = "0.3.5";

// Basic DVS feature constants (AES67 compatible)
inline constexpr uint32_t kMaxChannels = 64;
inline constexpr uint32_t kMaxFlows = 64;
inline constexpr uint32_t kMaxChannelsPerAes67Flow = 8;
inline constexpr uint32_t kSamplesPerPacket1ms = 48; // 48 kHz * 1 ms

// Standard AES67 / Dante multicast addresses & ports
inline constexpr const char* kSapMulticastIp = "239.255.255.255";
inline constexpr uint16_t kSapPort = 9875;

inline constexpr const char* kPtpMulticastIp = "224.0.1.129";
inline constexpr uint16_t kPtpEventPort = 319;
inline constexpr uint16_t kPtpGeneralPort = 320;
inline constexpr uint8_t kAes67PtpDomain = 0;

inline constexpr const char* kDefaultTxMulticastPrefix = "239.69.10";
inline constexpr uint16_t kDefaultRtpPort = 5004;

enum class SampleRate : uint32_t {
    Hz44100 = 44100,
    Hz48000 = 48000,
    Hz88200 = 88200,
    Hz96000 = 96000
};

enum class BitDepth : uint8_t {
    Pcm16 = 16,
    Pcm24 = 24,
    Pcm32 = 32
};

enum class LatencyMs : uint32_t {
    Ms4 = 4,
    Ms6 = 6,
    Ms10 = 10
};

struct NetworkInterface {
    std::string name;
    std::string ipv4;
    std::array<uint8_t, 6> mac{};
    bool is_up = false;
    bool is_loopback = false;
};

struct Aes67StreamInfo {
    std::string id;              // Unique key: origin_ip + session_id
    std::string session_name;    // SDP s=
    std::string origin_ip;       // SDP o=
    std::string multicast_ip;    // SDP c=
    uint16_t rtp_port = 5004;    // SDP m=audio <port>
    uint8_t payload_type = 96;   // Dynamic RTP payload type (e.g. 96/97/98)
    uint32_t sample_rate = 48000;
    uint16_t channels = 2;
    BitDepth bit_depth = BitDepth::Pcm24;
    double ptime_ms = 1.0;
    uint32_t ptp_domain = 0;
    std::string ptp_grandmaster;
    std::vector<std::string> channel_labels;
    uint64_t last_seen_ms = 0;
    bool is_local = false;
};

struct TxFlowConfig {
    std::string name = "OpenDVS-TX-1";
    std::string multicast_ip = "239.69.10.1";
    uint16_t rtp_port = 5004;
    uint16_t start_channel = 0; // 0-based index into virtual soundcard outputs
    uint16_t channel_count = 8; // Max 8 per AES67 flow for Dante compatibility
    uint8_t payload_type = 96;
    BitDepth bit_depth = BitDepth::Pcm24;
    bool enabled = true;
};

struct RxRouteConfig {
    std::string stream_id;
    std::string multicast_ip;
    uint16_t rtp_port = 5004;
    uint16_t stream_channel_offset = 0; // 0-based channel inside remote stream
    uint16_t local_start_channel = 0;   // 0-based channel inside virtual soundcard inputs
    uint16_t channel_count = 8;
    uint8_t payload_type = 96;
    BitDepth bit_depth = BitDepth::Pcm24;
    uint32_t sample_rate = 48000;
    bool enabled = true;
};

struct RxPatchEntry {
    std::string stream_id;
    std::string source_device;
    std::string multicast_ip;
    uint16_t rtp_port = 5004;
    uint16_t stream_channels = 8;
    BitDepth bit_depth = BitDepth::Pcm24;
    uint32_t sample_rate = 48000;
    uint16_t src_channel = 0;      // 0-based channel inside remote flow
    uint16_t local_rx_channel = 0; // 0-based channel inside local RX device
};

struct EngineConfig {
    std::string device_name = "OpenDVS-Church";
    std::string bind_interface_ip = "0.0.0.0";
    uint32_t sample_rate = 48000;
    uint16_t tx_channels = 16; // Virtual soundcard outputs (to network)
    uint16_t rx_channels = 16; // Virtual soundcard inputs (from network)
    LatencyMs latency_ms = LatencyMs::Ms4;
    bool ptp_leader_fallback = false;
    bool test_tone_enabled = false;
    uint16_t test_tone_channel = 0;
    std::string wasapi_in_device;
    bool wasapi_in_loopback = false;
    std::string wasapi_out_device;
};

uint64_t steady_clock_ns();
uint64_t steady_clock_ms();

} // namespace dvs

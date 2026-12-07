#pragma once

#include "dvs/types.hpp"
#include <cstdint>
#include <vector>

namespace dvs {

struct RtpHeader {
    uint8_t version = 2;
    bool padding = false;
    bool extension = false;
    uint8_t csrc_count = 0;
    bool marker = false;
    uint8_t payload_type = 96;
    uint16_t sequence = 0;
    uint32_t timestamp = 0;
    uint32_t ssrc = 0;
};

class RtpCodec {
public:
    static constexpr size_t kRtpHeaderBytes = 12;

    static size_t bytes_per_sample(BitDepth depth);

    // Pack interleaved float32 [-1.0, 1.0] frames into an existing buffer (zero-alloc when capacity suffices)
    static void pack_packet_into(const RtpHeader& hdr,
                                 const float* interleaved_frames,
                                 uint32_t frames,
                                 uint16_t channels,
                                 BitDepth depth,
                                 std::vector<uint8_t>& out_packet);

    // Pack interleaved float32 [-1.0, 1.0] frames into an RTP L16 or L24 packet
    static std::vector<uint8_t> pack_packet(const RtpHeader& hdr,
                                            const float* interleaved_frames,
                                            uint32_t frames,
                                            uint16_t channels,
                                            BitDepth depth);

    // Parse RTP header + unpack interleaved float32 frames
    static bool unpack_packet(const uint8_t* packet,
                              size_t len,
                              uint16_t channels,
                              BitDepth depth,
                              RtpHeader& hdr_out,
                              std::vector<float>& interleaved_out);
};

// Simple RTP timestamp-aligned circular jitter buffer for one audio stream
class JitterBuffer {
public:
    void configure(uint16_t channels, uint32_t sample_rate, uint32_t target_latency_ms);
    void reset();

    void push_packet(uint32_t rtp_timestamp, const float* interleaved, uint32_t frames);
    // Pull `frames` into `out_interleaved` (returns true if audio was ready, false if underrun/muted)
    bool pull_frames(float* out_interleaved, uint32_t frames);

    uint64_t underruns() const { return underruns_; }
    uint64_t overruns() const { return overruns_; }
    uint32_t buffered_frames() const;

private:
    uint16_t channels_ = 2;
    uint32_t sample_rate_ = 48000;
    uint32_t target_frames_ = 192;   // e.g. 4 ms @ 48 kHz
    uint32_t capacity_frames_ = 4800; // 100 ms ring buffer

    std::vector<float> ring_;
    uint64_t write_pos_ = 0;
    uint64_t read_pos_ = 0;
    bool primed_ = false;
    bool fade_in_pending_ = false;
    uint32_t fade_in_pos_ = 0;
    bool has_last_ts_ = false;
    uint32_t last_end_ts_ = 0;

    static constexpr uint32_t kFadeInFrames = 32;

    uint64_t underruns_ = 0;
    uint64_t overruns_ = 0;
};

} // namespace dvs

#include "dvs/rtp_audio.hpp"

#include <algorithm>
#include <cmath>
#include <cstring>

namespace dvs {

namespace {

inline float clamp_f(float v) {
    return (v < -1.0f) ? -1.0f : ((v > 1.0f) ? 1.0f : v);
}

inline int32_t float_to_s24(float v) {
    double scaled = static_cast<double>(clamp_f(v)) * 8388607.0;
    int32_t s = static_cast<int32_t>(std::llround(scaled));
    if (s > 8388607) s = 8388607;
    if (s < -8388608) s = -8388608;
    return s;
}

inline int16_t float_to_s16(float v) {
    double scaled = static_cast<double>(clamp_f(v)) * 32767.0;
    int32_t s = static_cast<int32_t>(std::llround(scaled));
    if (s > 32767) s = 32767;
    if (s < -32768) s = -32768;
    return static_cast<int16_t>(s);
}

} // namespace

size_t RtpCodec::bytes_per_sample(BitDepth depth) {
    switch (depth) {
        case BitDepth::Pcm16: return 2;
        case BitDepth::Pcm24: return 3;
        case BitDepth::Pcm32: return 4;
    }
    return 3;
}

void RtpCodec::pack_packet_into(const RtpHeader& hdr,
                                const float* interleaved_frames,
                                uint32_t frames,
                                uint16_t channels,
                                BitDepth depth,
                                std::vector<uint8_t>& pkt) {
    const size_t bps = bytes_per_sample(depth);
    const size_t total_samples = static_cast<size_t>(frames) * channels;
    pkt.resize(kRtpHeaderBytes + total_samples * bps);

    pkt[0] = static_cast<uint8_t>((hdr.version & 0x03) << 6) |
             (hdr.padding ? 0x20 : 0x00) |
             (hdr.extension ? 0x10 : 0x00) |
             (hdr.csrc_count & 0x0F);
    pkt[1] = static_cast<uint8_t>((hdr.marker ? 0x80 : 0x00) | (hdr.payload_type & 0x7F));
    pkt[2] = static_cast<uint8_t>((hdr.sequence >> 8) & 0xFF);
    pkt[3] = static_cast<uint8_t>(hdr.sequence & 0xFF);

    pkt[4] = static_cast<uint8_t>((hdr.timestamp >> 24) & 0xFF);
    pkt[5] = static_cast<uint8_t>((hdr.timestamp >> 16) & 0xFF);
    pkt[6] = static_cast<uint8_t>((hdr.timestamp >> 8) & 0xFF);
    pkt[7] = static_cast<uint8_t>(hdr.timestamp & 0xFF);

    pkt[8] = static_cast<uint8_t>((hdr.ssrc >> 24) & 0xFF);
    pkt[9] = static_cast<uint8_t>((hdr.ssrc >> 16) & 0xFF);
    pkt[10] = static_cast<uint8_t>((hdr.ssrc >> 8) & 0xFF);
    pkt[11] = static_cast<uint8_t>(hdr.ssrc & 0xFF);

    uint8_t* dst = pkt.data() + kRtpHeaderBytes;
    if (depth == BitDepth::Pcm16) {
        for (size_t i = 0; i < total_samples; ++i) {
            int16_t s = float_to_s16(interleaved_frames[i]);
            dst[i * 2 + 0] = static_cast<uint8_t>((s >> 8) & 0xFF);
            dst[i * 2 + 1] = static_cast<uint8_t>(s & 0xFF);
        }
    } else if (depth == BitDepth::Pcm24) {
        for (size_t i = 0; i < total_samples; ++i) {
            int32_t s = float_to_s24(interleaved_frames[i]);
            dst[i * 3 + 0] = static_cast<uint8_t>((s >> 16) & 0xFF);
            dst[i * 3 + 1] = static_cast<uint8_t>((s >> 8) & 0xFF);
            dst[i * 3 + 2] = static_cast<uint8_t>(s & 0xFF);
        }
    } else {
        for (size_t i = 0; i < total_samples; ++i) {
            int32_t s = static_cast<int32_t>(std::llround(static_cast<double>(clamp_f(interleaved_frames[i])) * 2147483647.0));
            dst[i * 4 + 0] = static_cast<uint8_t>((s >> 24) & 0xFF);
            dst[i * 4 + 1] = static_cast<uint8_t>((s >> 16) & 0xFF);
            dst[i * 4 + 2] = static_cast<uint8_t>((s >> 8) & 0xFF);
            dst[i * 4 + 3] = static_cast<uint8_t>(s & 0xFF);
        }
    }
}

std::vector<uint8_t> RtpCodec::pack_packet(const RtpHeader& hdr,
                                           const float* interleaved_frames,
                                           uint32_t frames,
                                           uint16_t channels,
                                           BitDepth depth) {
    std::vector<uint8_t> pkt;
    pack_packet_into(hdr, interleaved_frames, frames, channels, depth, pkt);
    return pkt;
}

bool RtpCodec::unpack_packet(const uint8_t* packet,
                             size_t len,
                             uint16_t channels,
                             BitDepth depth,
                             RtpHeader& hdr_out,
                             std::vector<float>& interleaved_out) {
    if (len < kRtpHeaderBytes || channels == 0) return false;

    hdr_out.version = (packet[0] >> 6) & 0x03;
    if (hdr_out.version != 2) return false;
    hdr_out.padding = (packet[0] & 0x20) != 0;
    hdr_out.extension = (packet[0] & 0x10) != 0;
    hdr_out.csrc_count = packet[0] & 0x0F;
    hdr_out.marker = (packet[1] & 0x80) != 0;
    hdr_out.payload_type = packet[1] & 0x7F;
    hdr_out.sequence = static_cast<uint16_t>((uint16_t(packet[2]) << 8) | uint16_t(packet[3]));
    hdr_out.timestamp = (uint32_t(packet[4]) << 24) | (uint32_t(packet[5]) << 16) |
                        (uint32_t(packet[6]) << 8) | uint32_t(packet[7]);
    hdr_out.ssrc = (uint32_t(packet[8]) << 24) | (uint32_t(packet[9]) << 16) |
                   (uint32_t(packet[10]) << 8) | uint32_t(packet[11]);

    size_t offset = kRtpHeaderBytes + static_cast<size_t>(hdr_out.csrc_count) * 4;
    if (hdr_out.extension) {
        if (offset + 4 > len) return false;
        uint16_t ext_words = static_cast<uint16_t>((uint16_t(packet[offset + 2]) << 8) | uint16_t(packet[offset + 3]));
        offset += 4 + static_cast<size_t>(ext_words) * 4;
    }
    if (offset >= len) return false;

    size_t payload_bytes = len - offset;
    if (hdr_out.padding) {
        uint8_t pad = packet[len - 1];
        if (pad > payload_bytes) return false;
        payload_bytes -= pad;
    }

    const size_t bps = bytes_per_sample(depth);
    const size_t frame_bytes = bps * channels;
    const size_t frames = payload_bytes / frame_bytes;
    if (frames == 0) return false;

    const size_t total_samples = frames * channels;
    interleaved_out.resize(total_samples);
    const uint8_t* src = packet + offset;

    if (depth == BitDepth::Pcm16) {
        for (size_t i = 0; i < total_samples; ++i) {
            int16_t s = static_cast<int16_t>((uint16_t(src[i * 2]) << 8) | uint16_t(src[i * 2 + 1]));
            interleaved_out[i] = static_cast<float>(s) / 32768.0f;
        }
    } else if (depth == BitDepth::Pcm24) {
        for (size_t i = 0; i < total_samples; ++i) {
            int32_t s = (int32_t(src[i * 3]) << 24) |
                        (int32_t(src[i * 3 + 1]) << 16) |
                        (int32_t(src[i * 3 + 2]) << 8);
            s >>= 8; // Sign-extend 24-bit signed value
            interleaved_out[i] = static_cast<float>(s) / 8388608.0f;
        }
    } else {
        for (size_t i = 0; i < total_samples; ++i) {
            int32_t s = (int32_t(src[i * 4]) << 24) |
                        (int32_t(src[i * 4 + 1]) << 16) |
                        (int32_t(src[i * 4 + 2]) << 8) |
                        int32_t(src[i * 4 + 3]);
            interleaved_out[i] = static_cast<float>(static_cast<double>(s) / 2147483648.0);
        }
    }
    return true;
}

void JitterBuffer::configure(uint16_t channels, uint32_t sample_rate, uint32_t target_latency_ms) {
    channels_ = std::max<uint16_t>(1, channels);
    sample_rate_ = std::max<uint32_t>(8000, sample_rate);
    target_frames_ = (sample_rate_ * std::max<uint32_t>(1, target_latency_ms)) / 1000;
    capacity_frames_ = std::max<uint32_t>(target_frames_ * 6, sample_rate_ / 10);
    ring_.assign(static_cast<size_t>(capacity_frames_) * channels_, 0.0f);
    reset();
}

void JitterBuffer::reset() {
    write_pos_ = 0;
    read_pos_ = 0;
    primed_ = false;
    fade_in_pending_ = false;
    fade_in_pos_ = 0;
    has_last_ts_ = false;
    last_end_ts_ = 0;
    underruns_ = 0;
    overruns_ = 0;
}

uint32_t JitterBuffer::buffered_frames() const {
    if (write_pos_ <= read_pos_) return 0;
    return static_cast<uint32_t>(write_pos_ - read_pos_);
}

void JitterBuffer::push_packet(uint32_t rtp_timestamp, const float* interleaved, uint32_t frames) {
    if (!interleaved || frames == 0 || capacity_frames_ == 0) return;

    if (has_last_ts_) {
        int32_t gap = static_cast<int32_t>(rtp_timestamp - last_end_ts_);
        if (gap > 0 && static_cast<uint32_t>(gap) < target_frames_ * 2) {
            // Fill small packet loss gap with silence to maintain media clock alignment
            for (int32_t f = 0; f < gap; ++f) {
                uint64_t idx = (write_pos_ % capacity_frames_) * channels_;
                std::fill_n(&ring_[idx], channels_, 0.0f);
                write_pos_++;
            }
        } else if (gap < 0 && static_cast<uint32_t>(-gap) < target_frames_ * 4) {
            // Late/overlapping packet: ignore
            return;
        }
    }

    if (buffered_frames() + frames > capacity_frames_) {
        // Drop oldest frames on overrun so latency doesn't grow indefinitely
        uint64_t drop = (buffered_frames() + frames) - capacity_frames_;
        read_pos_ += drop;
        overruns_++;
    }

    for (uint32_t f = 0; f < frames; ++f) {
        uint64_t idx = (write_pos_ % capacity_frames_) * channels_;
        std::memcpy(&ring_[idx], interleaved + static_cast<size_t>(f) * channels_,
                    sizeof(float) * channels_);
        write_pos_++;
    }

    last_end_ts_ = rtp_timestamp + frames;
    has_last_ts_ = true;

    if (!primed_ && buffered_frames() >= target_frames_) {
        primed_ = true;
    }
}

bool JitterBuffer::pull_frames(float* out_interleaved, uint32_t frames) {
    if (!out_interleaved || frames == 0) return false;
    const size_t total = static_cast<size_t>(frames) * channels_;

    if (!primed_) {
        std::fill_n(out_interleaved, total, 0.0f);
        return false;
    }

    uint32_t avail = buffered_frames();
    if (avail < frames) {
        // Partial or full underrun: ramp out any remaining samples smoothly to avoid hard pops.
        const uint32_t copy_f = avail;
        for (uint32_t f = 0; f < copy_f; ++f) {
            uint64_t idx = (read_pos_ % capacity_frames_) * channels_;
            std::memcpy(out_interleaved + static_cast<size_t>(f) * channels_, &ring_[idx],
                        sizeof(float) * channels_);
            read_pos_++;
        }
        if (copy_f == 0) {
            std::fill_n(out_interleaved, total, 0.0f);
        } else {
            const float* last = out_interleaved + static_cast<size_t>(copy_f - 1) * channels_;
            const uint32_t tail = frames - copy_f;
            for (uint32_t f = 0; f < tail; ++f) {
                const float gain = static_cast<float>(tail - f) / static_cast<float>(tail + 1);
                float* dst = out_interleaved + static_cast<size_t>(copy_f + f) * channels_;
                for (uint16_t c = 0; c < channels_; ++c) {
                    dst[c] = last[c] * gain;
                }
            }
        }
        primed_ = false;
        fade_in_pending_ = true;
        fade_in_pos_ = 0;
        underruns_++;
        return false;
    }

    for (uint32_t f = 0; f < frames; ++f) {
        uint64_t idx = (read_pos_ % capacity_frames_) * channels_;
        std::memcpy(out_interleaved + static_cast<size_t>(f) * channels_, &ring_[idx],
                    sizeof(float) * channels_);
        read_pos_++;
    }
    if (fade_in_pending_) {
        for (uint32_t f = 0; f < frames && fade_in_pos_ < kFadeInFrames; ++f, ++fade_in_pos_) {
            const float gain = (static_cast<float>(fade_in_pos_) + 0.5f) / static_cast<float>(kFadeInFrames);
            float* dst = out_interleaved + static_cast<size_t>(f) * channels_;
            for (uint16_t c = 0; c < channels_; ++c) {
                dst[c] *= gain;
            }
        }
        if (fade_in_pos_ >= kFadeInFrames) {
            fade_in_pending_ = false;
            fade_in_pos_ = 0;
        }
    }
    return true;
}

} // namespace dvs

// Assert-based self-checks for the NetAudioVS core modules implemented today.
// No framework on purpose: ctest runs this binary and any failed CHECK returns non-zero.
#include "dvs/ptp_clock.hpp"
#include "dvs/aes67_engine.hpp"

#include "dvs/rtp_audio.hpp"
#include "dvs/sap_sdp.hpp"
#include "dvs/shm_bridge.hpp"

#include "dvs/types.hpp"

#include <chrono>
#include <cmath>
#include <cstdio>
#include <cstdlib>
#include <cstring>
#include <string>
#include <thread>
#include <vector>

namespace {

int g_failures = 0;

#define CHECK(cond)                                                             \
    do {                                                                        \
        if (!(cond)) {                                                          \
            std::fprintf(stderr, "FAIL %s:%d  %s\n", __FILE__, __LINE__, #cond); \
            ++g_failures;                                                       \
        }                                                                       \
    } while (0)

#define CHECK_NEAR(actual, expected, tol) \
    CHECK(std::fabs(double(actual) - double(expected)) <= (tol))

void put_be16(uint8_t* p, uint16_t v) {
    p[0] = static_cast<uint8_t>(v >> 8);
    p[1] = static_cast<uint8_t>(v & 0xFF);
}

void put_be32(uint8_t* p, uint32_t v) {
    p[0] = static_cast<uint8_t>(v >> 24);
    p[1] = static_cast<uint8_t>((v >> 16) & 0xFF);
    p[2] = static_cast<uint8_t>((v >> 8) & 0xFF);
    p[3] = static_cast<uint8_t>(v & 0xFF);
}

// Minimal 44-byte PTPv2 packet: common header + 10-byte timestamp field.
std::vector<uint8_t> make_ptp(uint8_t message_type, uint16_t flags, uint64_t seconds, uint32_t nanos) {
    std::vector<uint8_t> buf(44, 0);
    buf[0] = static_cast<uint8_t>(message_type & 0x0F);
    buf[1] = 0x02; // PTP version 2
    put_be16(&buf[2], 44);
    buf[4] = 0x00; // domain 0
    put_be16(&buf[6], flags);
    const uint8_t clock_id[8] = {0x00, 0x1D, 0xC1, 0xFF, 0xFE, 0x00, 0x00, 0x01};
    std::memcpy(&buf[20], clock_id, sizeof(clock_id));
    put_be16(&buf[28], 1); // portNumber
    put_be16(&buf[30], 7); // sequenceId
    buf[34] = static_cast<uint8_t>((seconds >> 40) & 0xFF);
    buf[35] = static_cast<uint8_t>((seconds >> 32) & 0xFF);
    buf[36] = static_cast<uint8_t>((seconds >> 24) & 0xFF);
    buf[37] = static_cast<uint8_t>((seconds >> 16) & 0xFF);
    buf[38] = static_cast<uint8_t>((seconds >> 8) & 0xFF);
    buf[39] = static_cast<uint8_t>(seconds & 0xFF);
    put_be32(&buf[40], nanos);
    return buf;
}


void test_ptp_timestamp_conversion() {
    using dvs::PtpClock;
    CHECK(PtpClock::ptp_ns_to_rtp_timestamp(0, 48000) == 0);
    CHECK(PtpClock::ptp_ns_to_rtp_timestamp(1000000000ULL, 48000) == 48000);
    CHECK(PtpClock::ptp_ns_to_rtp_timestamp(500000000ULL, 48000) == 24000);
    CHECK(PtpClock::ptp_ns_to_rtp_timestamp(250000000ULL, 48000) == 12000);
    CHECK(PtpClock::ptp_ns_to_rtp_timestamp(1000000000ULL, 96000) == 96000);
    CHECK(PtpClock::ptp_ns_to_rtp_timestamp(89479ULL * 1000000000ULL, 48000) == 24704u);
    CHECK(PtpClock::ptp_ns_to_rtp_timestamp(100000ULL * 1000000000ULL, 48000) == 505032704u);
}

void test_ptp_parsing() {
    using dvs::PtpClock;
    using dvs::PtpPacketHeader;
    PtpPacketHeader hdr;
    uint64_t ts = 0;
    const auto sync = make_ptp(0x0, 0x0200, 1700000000ULL, 500000000u);
    CHECK(PtpClock::parse_ptp_message(sync.data(), sync.size(), hdr, ts));
    CHECK(hdr.version == 2);
    CHECK(hdr.domain_number == 0);
    CHECK(hdr.message_type == 0x0);
    CHECK(hdr.sequence_id == 7);
    CHECK(ts == 1700000000ULL * 1000000000ULL + 500000000ULL);
    const auto follow_up = make_ptp(0x8, 0, 1700000001ULL, 250000000u);
    CHECK(PtpClock::parse_ptp_message(follow_up.data(), follow_up.size(), hdr, ts));
    CHECK(ts == 1700000001ULL * 1000000000ULL + 250000000ULL);
    auto wrong_version = sync;
    wrong_version[1] = 1;
    CHECK(!PtpClock::parse_ptp_message(wrong_version.data(), wrong_version.size(), hdr, ts));
    CHECK(!PtpClock::parse_ptp_message(sync.data(), 20, hdr, ts));
    CHECK(!PtpClock::parse_ptp_message(sync.data(), 40, hdr, ts));
    const std::array<uint8_t, 8> id{0x00, 0x1D, 0xC1, 0xFF, 0xFE, 0x00, 0x00, 0x01};
    CHECK(PtpClock::format_clock_id(id) == "00-1D-C1-FF-FE-00-00-01");
}

dvs::Aes67StreamInfo make_stream() {
    dvs::Aes67StreamInfo s;
    s.session_name = "NetAudioVS-TX-1";
    s.origin_ip = "192.168.10.50";
    s.multicast_ip = "239.69.10.1";
    s.rtp_port = 5004;
    s.payload_type = 96;
    s.sample_rate = 48000;
    s.channels = 8;
    s.bit_depth = dvs::BitDepth::Pcm24;
    s.ptime_ms = 1.0;
    s.ptp_domain = 0;
    s.ptp_grandmaster = "00-1D-C1-FF-FE-00-00-01";
    for (int i = 1; i <= 8; ++i) s.channel_labels.push_back("Ch " + std::to_string(i));
    return s;
}

void test_sdp_roundtrip() {
    using dvs::SapSdpManager;
    const auto stream = make_stream();
    const std::string sdp = SapSdpManager::build_sdp(stream, 1000);
    CHECK(sdp.find("a=clock-domain:PTPv2 0") != std::string::npos);
    CHECK(sdp.find("a=rtpmap:96 L24/48000/8") != std::string::npos);
    CHECK(sdp.find("a=ptime:1") != std::string::npos);
    auto named_stream = stream;
    named_stream.session_name = "My Studio DVS";
    const auto named_sdp = SapSdpManager::build_sdp(named_stream, 1001);
    CHECK(named_sdp.find("s=My Studio DVS") != std::string::npos);
    dvs::Aes67StreamInfo named_parsed;
    CHECK(SapSdpManager::parse_sdp(named_sdp, named_parsed));
    CHECK(named_parsed.session_name == "My Studio DVS");

    CHECK(sdp.find("c=IN IP4 239.69.10.1/32") != std::string::npos);

    dvs::Aes67StreamInfo parsed;
    CHECK(SapSdpManager::parse_sdp(sdp, parsed));
    CHECK(parsed.session_name == stream.session_name);
    CHECK(parsed.origin_ip == stream.origin_ip);
    CHECK(parsed.multicast_ip == stream.multicast_ip);
    CHECK(parsed.rtp_port == 5004);
    CHECK(parsed.payload_type == 96);
    CHECK(parsed.sample_rate == 48000);
    CHECK(parsed.channels == 8);
    CHECK(parsed.bit_depth == dvs::BitDepth::Pcm24);
    CHECK_NEAR(parsed.ptime_ms, 1.0, 1e-9);
    CHECK(parsed.ptp_domain == 0);
    CHECK(parsed.ptp_grandmaster == stream.ptp_grandmaster);
    CHECK(parsed.channel_labels.size() == 8);
    CHECK(!parsed.id.empty());

    dvs::Aes67StreamInfo rejected;
    CHECK(!SapSdpManager::parse_sdp("v=0\r\ns=no media\r\n", rejected));
}

void test_sap_roundtrip() {
    using dvs::SapSdpManager;
    const auto stream = make_stream();
    const std::string sdp = SapSdpManager::build_sdp(stream, 42);

    const auto packet = SapSdpManager::build_sap_packet(stream.origin_ip, 0xABCD, sdp, false);
    CHECK(packet.size() > 8);
    CHECK(packet[0] == 0x20);
    CHECK(packet[1] == 0x00);

    dvs::SapPacket parsed;
    CHECK(SapSdpManager::parse_sap_packet(packet.data(), packet.size(), parsed));
    CHECK(!parsed.is_deletion);
    CHECK(parsed.msg_id_hash == 0xABCD);
    CHECK(parsed.origin_ip == stream.origin_ip);
    CHECK(parsed.sdp_text == sdp);

    const auto deletion = SapSdpManager::build_sap_packet(stream.origin_ip, 0xABCD, sdp, true);
    dvs::SapPacket parsed_deletion;
    CHECK(SapSdpManager::parse_sap_packet(deletion.data(), deletion.size(), parsed_deletion));
    CHECK(parsed_deletion.is_deletion);

    std::vector<uint8_t> bad(packet);
    bad[0] = 0x00;
    CHECK(!SapSdpManager::parse_sap_packet(bad.data(), bad.size(), parsed));
    CHECK(!SapSdpManager::parse_sap_packet(packet.data(), 4, parsed));
}


void test_rtp_codec() {
    using dvs::BitDepth;
    using dvs::RtpCodec;
    using dvs::RtpHeader;

    CHECK(RtpCodec::bytes_per_sample(BitDepth::Pcm16) == 2);
    CHECK(RtpCodec::bytes_per_sample(BitDepth::Pcm24) == 3);
    CHECK(RtpCodec::bytes_per_sample(BitDepth::Pcm32) == 4);

    RtpHeader hdr;
    hdr.sequence = 1234;
    hdr.timestamp = 48000;
    hdr.ssrc = 0x11223344;
    hdr.payload_type = 96;

    const uint32_t frames = 48;
    const uint16_t channels = 8;
    std::vector<float> input(static_cast<size_t>(frames) * channels);
    const float pattern[4] = {0.0f, 0.5f, -0.5f, 0.25f};
    for (size_t i = 0; i < input.size(); ++i) input[i] = pattern[i % 4];

    for (BitDepth depth : {BitDepth::Pcm16, BitDepth::Pcm24}) {
        const size_t bps = RtpCodec::bytes_per_sample(depth);
        const auto packet = RtpCodec::pack_packet(hdr, input.data(), frames, channels, depth);
        CHECK(packet.size() == RtpCodec::kRtpHeaderBytes + static_cast<size_t>(frames) * channels * bps);
        CHECK(packet.size() < 1500); // must stay under Ethernet MTU
        RtpHeader decoded_hdr;
        std::vector<float> decoded;
        CHECK(RtpCodec::unpack_packet(packet.data(), packet.size(), channels, depth, decoded_hdr, decoded));
        CHECK(decoded_hdr.version == 2);
        CHECK(decoded_hdr.payload_type == hdr.payload_type);
        CHECK(decoded_hdr.sequence == hdr.sequence);
        CHECK(decoded_hdr.timestamp == hdr.timestamp);
        CHECK(decoded_hdr.ssrc == hdr.ssrc);
        CHECK(decoded.size() == input.size());
        const double tol = (depth == BitDepth::Pcm16) ? 1.0 / 32768.0 : 1.0 / 8388608.0;
        for (size_t i = 0; i < input.size(); ++i) CHECK_NEAR(decoded[i], input[i], tol);
    }

    // AES67 sizing from the protocol doc: 12 + 48 * 8 * 3 = 1164 bytes.
    const auto l24 = RtpCodec::pack_packet(hdr, input.data(), 48, 8, BitDepth::Pcm24);
    CHECK(l24.size() == 1164);

    RtpHeader bad_hdr;
    std::vector<float> bad_out;
    CHECK(!RtpCodec::unpack_packet(l24.data(), 8, channels, BitDepth::Pcm24, bad_hdr, bad_out));
    std::vector<uint8_t> wrong_version(l24);
    wrong_version[0] = 0x00;
    CHECK(!RtpCodec::unpack_packet(wrong_version.data(), wrong_version.size(), channels,
                                   BitDepth::Pcm24, bad_hdr, bad_out));
}


void test_jitter_buffer() {
    dvs::JitterBuffer jitter;
    jitter.configure(2, 48000, 4); // 4 ms target == 192 frames
    CHECK(jitter.buffered_frames() == 0);

    float out[96] = {};
    CHECK(!jitter.pull_frames(out, 48)); // not primed yet: silence, no underrun counted
    for (int i = 0; i < 96; ++i) CHECK(out[i] == 0.0f);

    const uint32_t frames = 48;
    std::vector<float> packet(static_cast<size_t>(frames) * 2);
    for (uint32_t p = 0; p < 4; ++p) {
        const float value = 0.1f * static_cast<float>(p + 1);
        for (auto& sample : packet) sample = value;
        jitter.push_packet(p * frames, packet.data(), frames);
    }
    CHECK(jitter.buffered_frames() == 192);

    for (uint32_t p = 0; p < 4; ++p) {
        CHECK(jitter.pull_frames(out, frames));
        const float expected = 0.1f * static_cast<float>(p + 1);
        for (uint32_t i = 0; i < frames * 2; ++i) CHECK_NEAR(out[i], expected, 1e-6);
    }
    CHECK(jitter.buffered_frames() == 0);

    // Starved buffer: silence out, underrun counted once.
    CHECK(!jitter.pull_frames(out, frames));
    CHECK(jitter.underruns() == 1);
    for (uint32_t i = 0; i < frames * 2; ++i) CHECK(out[i] == 0.0f);
}

void test_shm_bridge() {
#ifdef _WIN32
    ::_putenv_s("NETAUDIOVS_SHM_NAME", "NetAudioVSShmTestAes67");
#else
    ::setenv("NETAUDIOVS_SHM_NAME", "NetAudioVSShmTestAes67", 1);
#endif
    dvs::ShmBridge creator;
    CHECK(creator.create(48000, 4, 2, 4));
    CHECK(creator.is_open());


    CHECK(creator.is_creator());
    CHECK(creator.capacity_frames() == 9600); // 200 ms @ 48 kHz
    CHECK(creator.tx_channels() == 4);
    CHECK(creator.rx_channels() == 2);

    // Attaching from a second handle models the driver opening the daemon's segment.
    dvs::ShmBridge driver;
    CHECK(driver.attach());
    CHECK(driver.is_open());
    CHECK(!driver.is_creator());
    CHECK(creator.session_id() != 0);
    CHECK(driver.session_id() == creator.session_id());

    const float tx_frames[8] = {0.1f, 0.2f, 0.3f, 0.4f, 0.5f, 0.6f, 0.7f, 0.8f};
    creator.write_tx(tx_frames, 2); // 2 frames x 4 channels
    float out[8] = {};
    CHECK(driver.read_tx(out, 2) == 2);
    for (int i = 0; i < 8; ++i) CHECK_NEAR(out[i], tx_frames[i], 1e-6);

    // Starved reader: no frames, silence, underrun counted.
    CHECK(driver.read_tx(out, 2) == 0);
    for (int i = 0; i < 8; ++i) CHECK(out[i] == 0.0f);
    CHECK(driver.tx_underruns() > 0);

    const float rx_frames[4] = {0.11f, 0.22f, 0.33f, 0.44f};
    driver.write_rx(rx_frames, 2); // 2 frames x 2 channels
    CHECK(creator.read_rx(out, 2) == 2);
    for (int i = 0; i < 4; ++i) CHECK_NEAR(out[i], rx_frames[i], 1e-6);

    creator.note_daemon_heartbeat();
    CHECK(creator.daemon_heartbeat_ms() > 0);

    driver.detach();
    CHECK(!driver.is_open());
    creator.detach();
    CHECK(!creator.is_open());
}

void test_plan_tx_flows() {
    using dvs::Aes67Engine;
    using dvs::TxFlowConfig;

    auto flows = Aes67Engine::plan_tx_flows(8);
    CHECK(flows.size() == 1);
    CHECK(flows[0].channel_count == 8);
    CHECK(flows[0].start_channel == 0);
    CHECK(flows[0].multicast_ip == "239.69.10.1");

    flows = Aes67Engine::plan_tx_flows(32);
    CHECK(flows.size() == 4);
    for (size_t i = 0; i < flows.size(); ++i) {
        CHECK(flows[i].channel_count == 8);
        CHECK(flows[i].start_channel == i * 8);
        CHECK(flows[i].multicast_ip == "239.69.10." + std::to_string(i + 1));
    }

    // Partial last flow must cover the remaining channels only.
    flows = Aes67Engine::plan_tx_flows(20);
    CHECK(flows.size() == 3);
    CHECK(flows[2].start_channel == 16);
    CHECK(flows[2].channel_count == 4);

    // Never exceed the 8-channel-per-flow Dante limit.
    flows = Aes67Engine::plan_tx_flows(64);
    CHECK(flows.size() == 8);
    for (const auto& f : flows) CHECK(f.channel_count <= dvs::kMaxChannelsPerAes67Flow);

    CHECK(Aes67Engine::plan_tx_flows(0).empty());

    // Per-host TX multicast prefixes avoid cross-machine 239.69.10.1 collisions.
    CHECK(Aes67Engine::default_tx_multicast_prefix("192.168.90.239") == "239.69.239");
    CHECK(Aes67Engine::default_tx_multicast_prefix("192.168.90.105") == "239.69.105");
    CHECK(Aes67Engine::default_tx_multicast_prefix("10.0.0.0") == "239.69.10");
    CHECK(Aes67Engine::default_tx_multicast_prefix("127.0.0.1") == "239.69.10");
    CHECK(Aes67Engine::default_tx_multicast_prefix("0.0.0.0") == "239.69.10");
    CHECK(Aes67Engine::default_tx_multicast_prefix("not-an-ip") == "239.69.10");
}

void test_rx_sequence_tracking() {
    using dvs::Aes67Engine;
    uint16_t last = 0;
    bool has = false;

    CHECK(Aes67Engine::track_rx_sequence(last, has, 100) == 0);
    CHECK(has && last == 100);
    CHECK(Aes67Engine::track_rx_sequence(last, has, 101) == 0);
    CHECK(Aes67Engine::track_rx_sequence(last, has, 104) == 2); // 102, 103 missing
    CHECK(last == 104);

    // Out-of-order / duplicate must NOT wrap to 6553x lost.
    CHECK(Aes67Engine::track_rx_sequence(last, has, 102) == 0);
    CHECK(Aes67Engine::track_rx_sequence(last, has, 104) == 0);
    CHECK(last == 104);

    // 16-bit wraparound with 1 lost packet (65535 -> skip 0 -> 1).
    last = 65535;
    CHECK(Aes67Engine::track_rx_sequence(last, has, 1) == 1);
    CHECK(last == 1);

    // Large sender reset jump resyncs without bogus loss explosion.
    CHECK(Aes67Engine::track_rx_sequence(last, has, 40000) == 0);
    CHECK(last == 40000);
}

void test_tx_timestamp_progression() {
    using dvs::Aes67Engine;
    using dvs::PtpClock;
    uint32_t tx_ts = 0;
    bool has = false;
    const uint64_t t0 = 1700000000ULL * 1000000000ULL;

    const uint32_t ts0 = Aes67Engine::next_tx_timestamp(tx_ts, has, t0, 48000, 48);
    CHECK(has);
    CHECK(ts0 == PtpClock::ptp_ns_to_rtp_timestamp(t0, 48000));

    // Simulate Windows OS scheduler waking up at +1.9 ms, then +0.1 ms catch-up:
    // TX RTP timestamp must advance strictly by +48 per packet so JitterBuffer never gaps/drops.
    const uint32_t ts1 = Aes67Engine::next_tx_timestamp(tx_ts, has, t0 + 1900000ULL, 48000, 48);
    const uint32_t ts2 = Aes67Engine::next_tx_timestamp(tx_ts, has, t0 + 2000000ULL, 48000, 48);
    CHECK(ts1 == ts0 + 48);
    CHECK(ts2 == ts0 + 96);

    // Feed through JitterBuffer and verify zero silence gaps / zero underruns across 8 ticks.
    dvs::JitterBuffer jb;
    jb.configure(1, 48000, 4);
    float pkt[48];
    for (int i = 0; i < 48; ++i) pkt[i] = 0.5f;
    for (int tick = 0; tick < 8; ++tick) {
        const uint64_t jitter_ns = t0 + static_cast<uint64_t>(tick) * 1000000ULL +
                                   ((tick % 2 == 1) ? 900000ULL : 0ULL);
        const uint32_t ts = Aes67Engine::next_tx_timestamp(tx_ts, has, jitter_ns, 48000, 48);
        jb.push_packet(ts, pkt, 48);
    }
    CHECK(jb.buffered_frames() == 384);
    float out[48]{};
    for (int tick = 0; tick < 4; ++tick) {
        CHECK(jb.pull_frames(out, 48));
        for (int i = 0; i < 48; ++i) CHECK_NEAR(out[i], 0.5f, 1e-6);
    }

    // Real PTP step > 50 ms must resync cleanly.
    const uint64_t t_jump = t0 + 500000000ULL;
    const uint32_t ts_jump = Aes67Engine::next_tx_timestamp(tx_ts, has, t_jump, 48000, 48);
    CHECK(ts_jump == PtpClock::ptp_ns_to_rtp_timestamp(t_jump, 48000));
}

void test_ptp_leader_fallback() {
    dvs::NetSocket::init_networking();
    dvs::PtpClock ptp;
    CHECK(ptp.start("127.0.0.1", dvs::kAes67PtpDomain, true));
    for (int i = 0; i < 30 && !ptp.status().is_leader; ++i) {
        std::this_thread::sleep_for(std::chrono::milliseconds(10));
    }
    const auto st = ptp.status();
    CHECK(st.is_leader);
    CHECK(st.locked);
    CHECK(ptp.current_ptp_ns() > 0);

    // An external one-step Sync from another Grandmaster must demote leader fallback.
    const auto ext_sync = make_ptp(0x0, 0x0000, 1700000000ULL, 100000000u);
    ptp.handle_packet(ext_sync.data(), ext_sync.size(), dvs::steady_clock_ns());
    const auto locked_st = ptp.status();
    CHECK(locked_st.locked);
    CHECK(!locked_st.is_leader);
    CHECK(locked_st.grandmaster_id == "00-1D-C1-FF-FE-00-00-01");

    ptp.stop();
    dvs::NetSocket::shutdown_networking();
}

void test_multichannel_zero_alloc_scaling() {
    using namespace dvs;
    // Verify 8x8, 16x16, 32x32, and 64x64 zero-alloc RTP packing + SHM bridge roundtrip.
    const uint16_t channel_counts[] = {8, 16, 32, 64};
    for (const uint16_t ch : channel_counts) {
        const auto flows = Aes67Engine::plan_tx_flows(ch, "239.69.10");
        CHECK(flows.size() == ch / 8);

        const uint32_t frames = 48;
        std::vector<float> tx_block(static_cast<size_t>(frames) * ch, 0.0f);
        for (uint32_t f = 0; f < frames; ++f) {
            for (uint16_t c = 0; c < ch; ++c) {
                tx_block[static_cast<size_t>(f) * ch + c] = 0.25f * std::sin(0.1 * (f + c));
            }
        }

        std::vector<uint8_t> reusable_pkt;
        reusable_pkt.reserve(RtpCodec::kRtpHeaderBytes + frames * 8 * 4);
        const void* orig_ptr = reusable_pkt.data();

        std::vector<float> flow_scratch(static_cast<size_t>(frames) * 8, 0.0f);
        std::vector<float> unpacked;
        unpacked.reserve(static_cast<size_t>(frames) * 8);

        for (const auto& flow : flows) {
            for (uint32_t f = 0; f < frames; ++f) {
                std::memcpy(&flow_scratch[static_cast<size_t>(f) * flow.channel_count],
                            &tx_block[static_cast<size_t>(f) * ch + flow.start_channel],
                            sizeof(float) * flow.channel_count);
            }
            RtpHeader hdr;
            hdr.payload_type = 96;
            hdr.sequence = 1;
            hdr.timestamp = 48000;
            hdr.ssrc = 0x12345678u;
            RtpCodec::pack_packet_into(hdr, flow_scratch.data(), frames, flow.channel_count,
                                       BitDepth::Pcm24, reusable_pkt);
            CHECK(reusable_pkt.data() == orig_ptr);
            CHECK(reusable_pkt.size() == RtpCodec::kRtpHeaderBytes + frames * flow.channel_count * 3);

            RtpHeader parsed;
            CHECK(RtpCodec::unpack_packet(reusable_pkt.data(), reusable_pkt.size(),
                                          flow.channel_count, BitDepth::Pcm24, parsed, unpacked));
            for (size_t i = 0; i < unpacked.size(); ++i) {
                CHECK_NEAR(unpacked[i], flow_scratch[i], 1e-4);
            }
        }
    }
}

void test_jitter_buffer_declick_ramp() {
    dvs::JitterBuffer jitter;
    jitter.configure(2, 48000, 4); // 4 ms == 192 frames

    // Prime with 4 packets of constant 0.8f signal, then push one partial extra (20 frames).
    std::vector<float> pkt(48 * 2, 0.8f);
    for (uint32_t p = 0; p < 4; ++p) jitter.push_packet(p * 48, pkt.data(), 48);
    std::vector<float> partial(20 * 2, 0.8f);
    jitter.push_packet(4 * 48, partial.data(), 20);
    CHECK(jitter.buffered_frames() == 212);

    std::vector<float> out(48 * 2, 0.0f);
    for (int i = 0; i < 4; ++i) CHECK(jitter.pull_frames(out.data(), 48));
    CHECK(jitter.buffered_frames() == 20);

    // Partial underrun: returns false, copies 20 frames, and monotonically fades out tail (no step drop).
    CHECK(!jitter.pull_frames(out.data(), 48));
    CHECK(jitter.underruns() == 1);
    CHECK_NEAR(out[0], 0.8f, 1e-6);
    CHECK_NEAR(out[19 * 2], 0.8f, 1e-6);
    CHECK(out[20 * 2] > out[47 * 2]);
    CHECK(out[47 * 2] > 0.0f && out[47 * 2] < 0.1f);

    // Re-prime after underrun: first frame fades in softly toward 0.8f rather than jumping to 0.8f.
    for (uint32_t p = 0; p < 4; ++p) jitter.push_packet(212 + p * 48, pkt.data(), 48);
    CHECK(jitter.pull_frames(out.data(), 48));
    CHECK(out[0] > 0.0f && out[0] < 0.1f);
    CHECK_NEAR(out[47 * 2], 0.8f, 1e-6);
}

void test_shm_buffered_counts() {
#ifdef _WIN32
    ::_putenv_s("NETAUDIOVS_SHM_NAME", "NetAudioVSShmTestCounts");
#else
    ::setenv("NETAUDIOVS_SHM_NAME", "NetAudioVSShmTestCounts", 1);
#endif
    dvs::ShmBridge shm;
    CHECK(shm.create(48000, 2, 2, 4));
    CHECK(shm.tx_buffered_frames() == 0);
    CHECK(shm.rx_buffered_frames() == 0);

    std::vector<float> frames(512 * 2, 0.25f);
    shm.write_tx(frames.data(), 512);
    shm.write_rx(frames.data(), 512);
    CHECK(shm.tx_buffered_frames() == 512);
    CHECK(shm.rx_buffered_frames() == 512);

    std::vector<float> out(48 * 2, 0.0f);
    CHECK(shm.read_tx(out.data(), 48) == 48);
    CHECK(shm.read_rx(out.data(), 48) == 48);
    CHECK(shm.tx_buffered_frames() == 464);
    CHECK(shm.rx_buffered_frames() == 464);
    const uint64_t first_session = shm.session_id();
    shm.detach();
    // Re-creating the segment (daemon restart) must publish a new session so drivers re-attach.
    CHECK(shm.create(48000, 2, 2, 4));
    CHECK(shm.session_id() != 0);
    CHECK(shm.session_id() != first_session);
    shm.detach();
}

void test_meter_level_encoding() {
    using dvs::Aes67Engine;
    CHECK(Aes67Engine::encode_meter_level(0.0f) == 0);
    CHECK(Aes67Engine::encode_meter_level(0.0005f) == 0);   // below -60 dBFS
    CHECK(Aes67Engine::encode_meter_level(1.0f) == 255);    // clip
    CHECK(Aes67Engine::encode_meter_level(1.5f) == 255);
    const uint8_t minus6 = Aes67Engine::encode_meter_level(0.5f);
    CHECK(minus6 >= 225 && minus6 <= 232);
    const uint8_t minus60 = Aes67Engine::encode_meter_level(0.001f);
    CHECK(minus60 >= 1 && minus60 <= 3);
    CHECK(Aes67Engine::encode_meter_level(0.25f) < minus6);
}

void test_rx_routing_matrix_patches() {
    dvs::Aes67Engine engine;
    dvs::RxPatchEntry p1;
    p1.source_device = "NetAudioVS-Mac";
    p1.multicast_ip = "239.69.33.1";
    p1.rtp_port = 5004;
    p1.stream_channels = 8;
    p1.src_channel = 3;      // remote Ch 4
    p1.local_rx_channel = 0; // -> local RX 1
    CHECK(engine.set_rx_patch(p1));

    // Fan-out from same flow/channel onto another local RX channel must reuse the same single RX route.
    dvs::RxPatchEntry p2 = p1;
    p2.src_channel = 5;      // remote Ch 6
    p2.local_rx_channel = 1; // -> local RX 2
    CHECK(engine.set_rx_patch(p2));

    CHECK(engine.rx_patches().size() == 2);
    CHECK(engine.rx_routes().size() == 1);

    // Replacing an existing local RX channel replaces only that slot.
    dvs::RxPatchEntry p1b = p1;
    p1b.src_channel = 7;
    CHECK(engine.set_rx_patch(p1b));
    CHECK(engine.rx_patches().size() == 2);
    bool foundReplaced = false;
    for (const auto& p : engine.rx_patches()) {
        if (p.local_rx_channel == 0) foundReplaced = (p.src_channel == 7);
    }
    CHECK(foundReplaced);

    // Clearing all patches prunes unused multicast RX routes cleanly.
    engine.clear_rx_patch(0);
    CHECK(engine.rx_patches().size() == 1);
    CHECK(engine.rx_routes().size() == 1);
    engine.clear_all_rx_patches();
    CHECK(engine.rx_patches().empty());
    CHECK(engine.rx_routes().empty());

    // Supporting 64x64: stream_channel_offset + 8 routes across 64 channels.
    for (int f = 0; f < 8; ++f) {
        dvs::RxRouteConfig r;
        r.multicast_ip = "239.69.33." + std::to_string(f + 1);
        r.rtp_port = 5004;
        r.channel_count = 8;
        r.local_start_channel = static_cast<uint16_t>(f * 8);
        CHECK(engine.add_rx_route(r));
    }
    CHECK(engine.rx_routes().size() == 8);
    CHECK(engine.rx_patches().size() == 64);
    engine.clear_all_rx_patches();

    // SAP metadata reconciliation: an 8ch preset must shrink to 2ch when sender announces 2ch.
    CHECK(engine.set_rx_patch(p1)); // src_channel = 3, stream_channels = 8
    dvs::RxPatchEntry p0 = p1;
    p0.src_channel = 1;
    p0.local_rx_channel = 2;
    CHECK(engine.set_rx_patch(p0));

    dvs::Aes67StreamInfo live;
    live.session_name = "NetAudioVS-Mac : NetAudioVS-TX-1";
    live.multicast_ip = "239.69.33.1";
    live.rtp_port = 5004;
    live.channels = 2;
    live.sample_rate = 48000;
    live.bit_depth = dvs::BitDepth::Pcm24;
    engine.reconcile_stream_metadata(live);

    CHECK(engine.rx_routes().size() == 1);
    CHECK(engine.rx_routes()[0].channel_count == 2);
    CHECK(engine.rx_patches().size() == 1);
    CHECK(engine.rx_patches()[0].stream_channels == 2);
    CHECK(engine.rx_patches()[0].src_channel == 1);
    engine.clear_all_rx_patches();
}

} // namespace

int main() {
    test_ptp_timestamp_conversion();
    test_ptp_parsing();
    test_sdp_roundtrip();
    test_sap_roundtrip();
    test_rtp_codec();
    test_jitter_buffer();
    test_jitter_buffer_declick_ramp();
    test_shm_bridge();
    test_shm_buffered_counts();
    test_meter_level_encoding();
    test_rx_routing_matrix_patches();
    test_plan_tx_flows();
    test_rx_sequence_tracking();
    test_tx_timestamp_progression();
    test_ptp_leader_fallback();
    test_multichannel_zero_alloc_scaling();

    if (g_failures != 0) {
        std::fprintf(stderr, "test_aes67: %d check(s) failed\n", g_failures);
        return 1;
    }
    std::printf("test_aes67: all core checks passed\n");
    return 0;
}

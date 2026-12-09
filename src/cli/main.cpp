// NetAudioVS command line daemon: interfaces / discover / run.
#include "dvs/aes67_engine.hpp"
#include "dvs/net_socket.hpp"
#include "dvs/types.hpp"
#include "dvs/wasapi_bridge.hpp"

#include <algorithm>
#include <atomic>
#include <chrono>
#include <cmath>
#include <csignal>
#include <cstdio>
#include <cstdlib>
#include <cstring>
#include <fstream>
#include <iostream>
#include <mutex>
#include <string>
#include <thread>
#include <vector>

namespace {

volatile std::sig_atomic_t g_stop = 0;

void on_signal(int) { g_stop = 1; }

void print_usage() {
    std::printf(
        "NetAudioVS v%s - AES67 virtual soundcard daemon\n"
        "\n"
        "Usage:\n",
        dvs::kVersionString);
    std::printf(
        "  netaudiovs interfaces\n"
        "      List usable IPv4 interfaces.\n"
        "\n"
        "  netaudiovs wasapi-list\n"
        "      List Windows WASAPI playback and capture endpoints.\n"
        "\n"
        "  netaudiovs discover <iface-ip> [seconds]\n"
        "      Listen for SAP/SDP AES67 announcements on the LAN.\n"
        "\n"
        "  netaudiovs run [options]\n"
        "      Run the AES67 engine (Ctrl+C to stop).\n"
        "      --iface <ip>       Local IPv4 of the audio NIC (required)\n"
        "      --tx <n>           Virtual outputs, computer -> mixer (default 16)\n"
        "      --rx <n>           Virtual inputs, mixer -> computer (default 16)\n"
        "      --latency <ms>     4 | 6 | 10 (default 4)\n"
        "      --rate <hz>        Sample rate (default 48000)\n"
        "      --name <text>      Device name shown in Dante Controller\n"
        "      --ptp-leader       Act as PTPv2 Grandmaster if no external clock exists\n"
        "      --tone             Send a 1 kHz test tone instead of shared-memory audio\n"
        "      --tone-ch <n>      1-based channel for the test tone (default 1)\n"
        "      --tx-flow <ip:port:start:count>   Add a TX flow (repeatable)\n"
        "      --rx-route <ip:port:count[:local]> Add an RX route (repeatable)\n"
        "      --rx-patch <ip:port:ch:src:local[:rate[:depth]]> Map remote channel to local RX\n"
        "      --rx-follow        Auto-subscribe to AES67 flows discovered via SAP\n"
        "                         (Dante AES67 transmit flows), mapped to free RX channels\n"
        "      --control          Enable live stdin patch commands and structured UI status\n"
        "      --wasapi-in <dev>  Capture WASAPI input (<name|id|default>) into AES67 TX\n"
        "      --wasapi-loopback [dev]  Capture WASAPI playback loopback into AES67 TX\n"
        "      --wasapi-out <dev> Play AES67 RX audio to a WASAPI playback endpoint\n"
        "      --seconds <n>      Exit after n seconds (useful for field tests)\n"
        "\n"
        "  netaudiovs bench [options]\n"
        "      Run a timed AES67 soak/benchmark test and print quantitative stats.\n"
        "      --iface <ip>       Local IPv4 of the audio NIC (required)\n"
        "      --channels <n>     Symmetric TX & RX channels, 2..64 (default 16)\n"
        "      --tx <n> / --rx <n> Override TX or RX channels separately\n"
        "      --latency <ms>     4 | 6 | 10 (default 4)\n"
        "      --seconds <n>      Benchmark duration after warmup (default 60)\n"
        "      --warmup <n>       Warmup seconds for SAP/PTP lock (default 3)\n"
        "      --ptp-leader       Act as PTPv2 Leader fallback (use on 1 PC in Win<->Mac)\n"
        "      --no-tone          Disable 1 kHz test tone (use live DAW/SHM audio)\n"
        "      --no-rx-follow     Disable auto-subscribe to discovered SAP streams\n"
        "      --rx-route <ip:port:count[:local]> Add explicit RX route (repeatable)\n"
        "      --name <text>      Device name (default NetAudioVS-Bench)\n"
        "      --label <text>     Scenario label for report (e.g. \"Win11 <-> M32\")\n"
        "      --out <file.md>    Append Markdown summary row to file\n"
        "\n"
        "Defaults with no --tx-flow: TX channels are split into 8-channel flows\n"
        "(239.69.<host-octet>.1, .2, ...) because Dante accepts at most 8 channels per AES67 flow.\n");
}

bool parse_channel_spec(const std::string& spec, dvs::TxFlowConfig* tx, dvs::RxRouteConfig* rx,
                        std::string* error) {
    // ip:port:start:count (tx) or ip:port:count[:local] (rx)
    std::vector<std::string> parts;
    size_t start = 0;
    while (true) {
        const size_t sep = spec.find(':', start);
        parts.push_back(spec.substr(start, sep == std::string::npos ? std::string::npos : sep - start));
        if (sep == std::string::npos) break;
        start = sep + 1;
    }
    if (parts.size() < 3 || parts.size() > 4) {
        *error = "expected ip:port:start:count";
        return false;
    }
    const int port = std::atoi(parts[1].c_str());
    if (port <= 0 || port > 65535) {
        *error = "invalid port in " + spec;
        return false;
    }
    if (tx) {
        if (parts.size() != 4) {
            *error = "TX flow needs ip:port:start:count";
            return false;
        }
        tx->multicast_ip = parts[0];
        tx->rtp_port = static_cast<uint16_t>(port);
        tx->start_channel = static_cast<uint16_t>(std::max(0, std::atoi(parts[2].c_str()) - 1));
        tx->channel_count = static_cast<uint16_t>(std::max(1, std::atoi(parts[3].c_str())));
    } else {
        rx->multicast_ip = parts[0];
        rx->rtp_port = static_cast<uint16_t>(port);
        rx->channel_count = static_cast<uint16_t>(std::max(1, std::atoi(parts[2].c_str())));
        rx->local_start_channel = static_cast<uint16_t>(
            parts.size() == 4 ? std::max(0, std::atoi(parts[3].c_str()) - 1) : 0);
    }
    return true;
}

std::vector<std::string> split_delim(const std::string& s, char sep) {
    std::vector<std::string> out;
    size_t pos = 0;
    while (true) {
        size_t next = s.find(sep, pos);
        out.push_back(s.substr(pos, next == std::string::npos ? std::string::npos : next - pos));
        if (next == std::string::npos) break;
        pos = next + 1;
    }
    return out;
}

bool parse_rx_patch_spec(const std::string& spec, dvs::RxPatchEntry& out, std::string* error) {
    // mcast_ip:port:stream_ch:src_ch_1based:local_rx_1based[:rate[:depth]]
    const auto parts = split_delim(spec, ':');
    if (parts.size() < 5 || parts.size() > 7) {
        if (error) *error = "expected ip:port:stream_ch:src_ch:local_rx[:rate[:depth]]";
        return false;
    }
    const int port = std::atoi(parts[1].c_str());
    const int stream_ch = std::atoi(parts[2].c_str());
    const int src_ch = std::atoi(parts[3].c_str());
    const int local_ch = std::atoi(parts[4].c_str());
    if (parts[0].empty() || port <= 0 || port > 65535 ||
        stream_ch <= 0 || stream_ch > static_cast<int>(dvs::kMaxChannelsPerAes67Flow) ||
        src_ch <= 0 || src_ch > stream_ch || local_ch <= 0) {
        if (error) *error = "invalid patch fields in " + spec;
        return false;
    }
    out.multicast_ip = parts[0];
    out.rtp_port = static_cast<uint16_t>(port);
    out.stream_channels = static_cast<uint16_t>(stream_ch);
    out.src_channel = static_cast<uint16_t>(src_ch - 1);
    out.local_rx_channel = static_cast<uint16_t>(local_ch - 1);
    out.sample_rate = (parts.size() >= 6 && !parts[5].empty())
        ? static_cast<uint32_t>(std::max(8000, std::atoi(parts[5].c_str())))
        : 48000;
    const int depth = (parts.size() >= 7 && !parts[6].empty()) ? std::atoi(parts[6].c_str()) : 24;
    out.bit_depth = (depth == 16) ? dvs::BitDepth::Pcm16 : ((depth == 32) ? dvs::BitDepth::Pcm32 : dvs::BitDepth::Pcm24);
    return true;
}

std::string sanitize_tab(std::string s) {
    for (char& c : s) {
        if (c == '\t' || c == '\r' || c == '\n') c = ' ';
    }
    return s;
}

void emit_control_snapshot(dvs::Aes67Engine& engine, std::mutex& out_mu, bool include_streams) {
    std::lock_guard<std::mutex> lk(out_mu);
    if (include_streams) {
        std::printf("@STREAMS_BEGIN\n");
        for (const auto& s : engine.discovered_streams()) {
            std::string labels;
            for (size_t i = 0; i < s.channel_labels.size(); ++i) {
                if (i > 0) labels += ',';
                labels += sanitize_tab(s.channel_labels[i]);
            }
            std::printf("@STREAM\t%s\t%s\t%s\t%s\t%u\t%u\t%u\t%u\t%d\t%s\n",
                        sanitize_tab(s.id).c_str(),
                        sanitize_tab(s.session_name).c_str(),
                        sanitize_tab(s.origin_ip).c_str(),
                        sanitize_tab(s.multicast_ip).c_str(),
                        static_cast<unsigned>(s.rtp_port),
                        static_cast<unsigned>(s.channels),
                        static_cast<unsigned>(s.sample_rate),
                        static_cast<unsigned>(s.bit_depth),
                        s.is_local ? 1 : 0,
                        labels.c_str());
        }
        std::printf("@STREAMS_END\n");
    }
    std::printf("@PATCH_BEGIN\n");
    for (const auto& p : engine.rx_patches()) {
        std::printf("@PATCH\t%u\t%s\t%u\t%u\t%u\t%s\n",
                    static_cast<unsigned>(p.local_rx_channel + 1),
                    sanitize_tab(p.multicast_ip).c_str(),
                    static_cast<unsigned>(p.rtp_port),
                    static_cast<unsigned>(p.src_channel + 1),
                    static_cast<unsigned>(p.stream_channels),
                    sanitize_tab(p.source_device).c_str());
    }
    std::printf("@PATCH_END\n");
    std::fflush(stdout);
}

void emit_control_meters(const dvs::EngineStats& s, std::mutex& out_mu) {
    static constexpr char kHex[] = "0123456789ABCDEF";
    const uint16_t tx_n = std::min<uint16_t>(s.active_tx_channels, dvs::kMaxChannels);
    const uint16_t rx_n = std::min<uint16_t>(s.active_rx_channels, dvs::kMaxChannels);
    std::string tx_hex, rx_hex;
    tx_hex.reserve(static_cast<size_t>(tx_n) * 2);
    rx_hex.reserve(static_cast<size_t>(rx_n) * 2);
    for (uint16_t c = 0; c < tx_n; ++c) {
        const uint8_t v = dvs::Aes67Engine::encode_meter_level(s.tx_peaks[c]);
        tx_hex.push_back(kHex[(v >> 4) & 0xF]);
        tx_hex.push_back(kHex[v & 0xF]);
    }
    for (uint16_t c = 0; c < rx_n; ++c) {
        const uint8_t v = dvs::Aes67Engine::encode_meter_level(s.rx_peaks[c]);
        rx_hex.push_back(kHex[(v >> 4) & 0xF]);
        rx_hex.push_back(kHex[v & 0xF]);
    }
    std::lock_guard<std::mutex> lk(out_mu);
    std::printf("@SIG\t%llx\t%llx\t%llu\t%s\n",
                static_cast<unsigned long long>(s.tx_signal_mask),
                static_cast<unsigned long long>(s.rx_signal_mask),
                static_cast<unsigned long long>(s.late_ticks),
                sanitize_tab(s.ptp.grandmaster_id).c_str());
    std::printf("@MTR\t%u\t%u\t%s\t%s\n",
                static_cast<unsigned>(tx_n),
                static_cast<unsigned>(rx_n),
                tx_hex.c_str(),
                rx_hex.c_str());
    std::fflush(stdout);
}

int cmd_interfaces() {
    const auto ifaces = dvs::NetSocket::list_interfaces();
    bool any = false;
    for (const auto& ni : ifaces) {
        if (ni.is_loopback) continue;
        any = true;
        std::printf("%-10s %-16s %s%s\n", ni.name.c_str(), ni.ipv4.c_str(),
                    ni.is_up ? "up" : "down", ni.is_up ? "" : " (not running)");
    }
    if (!any) std::printf("No non-loopback IPv4 interfaces found.\n");
    return 0;
}

int cmd_wasapi_list() {
    const auto devs = dvs::WasapiBridge::list_devices();
    if (devs.empty()) {
        std::printf("No WASAPI endpoints found (or not running on Windows).\n");
        return 0;
    }
    for (const auto& d : devs) {
        std::printf("%-4s %-7s %5u Hz  %2uch  %-44s  id=%s\n",
                    d.is_capture ? "IN" : "OUT",
                    d.is_default ? "DEFAULT" : "",
                    d.sample_rate,
                    d.channels,
                    d.name.c_str(),
                    d.id.c_str());
    }
    return 0;
}

int cmd_discover(const std::string& iface_ip, int seconds) {
    dvs::NetSocket::init_networking();
    dvs::SapSdpManager sap;
    if (!sap.start(iface_ip)) {
        std::fprintf(stderr, "Cannot start SAP/SDP discovery on %s\n", iface_ip.c_str());
        return 1;
    }
    std::printf("Listening for AES67 announcements on %s for %d s...\n", iface_ip.c_str(), seconds);
    const auto deadline = std::chrono::steady_clock::now() + std::chrono::seconds(seconds);
    std::vector<dvs::Aes67StreamInfo> seen;
    while (std::chrono::steady_clock::now() < deadline && !g_stop) {
        for (const auto& s : sap.discovered_streams()) {
            bool known = false;
            for (const auto& k : seen) if (k.id == s.id) known = true;
            if (known) continue;
            seen.push_back(s);
            std::printf("Found: %-28s %s:%u  %u ch  %u Hz  %s\n", s.session_name.c_str(),
                        s.multicast_ip.c_str(), s.rtp_port, s.channels, s.sample_rate,
                        s.ptp_grandmaster.c_str());
            std::fflush(stdout);
        }
        std::this_thread::sleep_for(std::chrono::milliseconds(250));
    }
    std::printf("%zu stream(s) discovered.\n", seen.size());
    sap.stop();
    dvs::NetSocket::shutdown_networking();
    return 0;
}

int cmd_run(int argc, char** argv) {
    bool rx_follow = false;
    bool control_mode = false;

    dvs::EngineConfig config;
    std::vector<dvs::TxFlowConfig> tx_flows;
    std::vector<dvs::RxRouteConfig> rx_routes;
    std::vector<dvs::RxPatchEntry> rx_patches;
    bool have_tx_flow = false;
    int seconds = 0;

    for (int i = 0; i < argc; ++i) {
        const std::string arg = argv[i];
        auto next = [&](const char* option) -> std::string {
            if (i + 1 >= argc) { std::fprintf(stderr, "Missing value for %s\n", option); std::exit(2); }
            return argv[++i];
        };
        if (arg == "--iface") config.bind_interface_ip = next("--iface");
        else if (arg == "--tx") config.tx_channels = static_cast<uint16_t>(std::max(1, std::atoi(next("--tx").c_str())));
        else if (arg == "--rx") config.rx_channels = static_cast<uint16_t>(std::max(1, std::atoi(next("--rx").c_str())));
        else if (arg == "--latency") {
            const int ms = std::atoi(next("--latency").c_str());
            if (ms == 4) config.latency_ms = dvs::LatencyMs::Ms4;
            else if (ms == 6) config.latency_ms = dvs::LatencyMs::Ms6;
            else if (ms == 10) config.latency_ms = dvs::LatencyMs::Ms10;
            else { std::fprintf(stderr, "--latency must be 4, 6 or 10\n"); return 2; }
        } else if (arg == "--rate") config.sample_rate = static_cast<uint32_t>(std::atoi(next("--rate").c_str()));
        else if (arg == "--name") config.device_name = next("--name");
        else if (arg == "--ptp-leader") config.ptp_leader_fallback = true;
        else if (arg == "--tone") config.test_tone_enabled = true;
        else if (arg == "--tone-ch") config.test_tone_channel = static_cast<uint16_t>(std::max(0, std::atoi(next("--tone-ch").c_str()) - 1));
        else if (arg == "--seconds") seconds = std::atoi(next("--seconds").c_str());
        else if (arg == "--tx-flow") {
            dvs::TxFlowConfig flow;
            std::string error;
            if (!parse_channel_spec(next("--tx-flow"), &flow, nullptr, &error)) {
                std::fprintf(stderr, "Bad --tx-flow: %s\n", error.c_str()); return 2;
            }
            tx_flows.push_back(flow); have_tx_flow = true;
        } else if (arg == "--rx-route") {
            dvs::RxRouteConfig route;
            std::string error;
            if (!parse_channel_spec(next("--rx-route"), nullptr, &route, &error)) {
                std::fprintf(stderr, "Bad --rx-route: %s\n", error.c_str()); return 2;
            }
            rx_routes.push_back(route);
        } else if (arg == "--rx-patch") {
            dvs::RxPatchEntry patch;
            std::string error;
            if (!parse_rx_patch_spec(next("--rx-patch"), patch, &error)) {
                std::fprintf(stderr, "Bad --rx-patch: %s\n", error.c_str()); return 2;
            }
            rx_patches.push_back(std::move(patch));
        } else if (arg == "--rx-follow") rx_follow = true;
        else if (arg == "--control") control_mode = true;
        else if (arg == "--wasapi-in") {
            config.wasapi_in_device = next("--wasapi-in");
            config.wasapi_in_loopback = false;
        } else if (arg == "--wasapi-loopback") {
            config.wasapi_in_loopback = true;
            if (i + 1 < argc && std::strncmp(argv[i + 1], "--", 2) != 0) {
                config.wasapi_in_device = argv[++i];
            } else {
                config.wasapi_in_device = "default";
            }
        } else if (arg == "--wasapi-out") config.wasapi_out_device = next("--wasapi-out");
        else { std::fprintf(stderr, "Unknown option: %s\n", arg.c_str()); return 2; }
    }

    if (config.bind_interface_ip.empty() || config.bind_interface_ip == "0.0.0.0") {
        std::fprintf(stderr, "--iface <local IPv4> is required (see `netaudiovs interfaces`).\n");
        return 2;
    }


    dvs::Aes67Engine engine;
    if (!have_tx_flow) {
        tx_flows = dvs::Aes67Engine::plan_tx_flows(
            config.tx_channels,
            dvs::Aes67Engine::default_tx_multicast_prefix(config.bind_interface_ip));
    }
    for (const auto& flow : tx_flows) {
        std::string error;
        if (!engine.add_tx_flow(flow, &error)) {
            std::fprintf(stderr, "Cannot add TX flow: %s\n", error.c_str());
            return 1;
        }
    }
    for (const auto& route : rx_routes) {
        std::string error;
        if (!engine.add_rx_route(route, &error)) {
            std::fprintf(stderr, "Cannot add RX route: %s\n", error.c_str());
            return 1;
        }
    }
    for (const auto& patch : rx_patches) {
        std::string error;
        if (!engine.set_rx_patch(patch, &error)) {
            std::fprintf(stderr, "Cannot add RX patch: %s\n", error.c_str());
            return 1;
        }
    }
    engine.set_rx_follow(rx_follow);

    std::string error;
    if (!engine.start(config, &error)) {
        std::fprintf(stderr, "Cannot start engine: %s\n", error.c_str());
        return 1;
    }

    std::printf("NetAudioVS v%s running on %s | %u Hz | %u out / %u in | latency %u ms\n",
                dvs::kVersionString, config.bind_interface_ip.c_str(), config.sample_rate, config.tx_channels,
                config.rx_channels, static_cast<unsigned>(config.latency_ms));
    std::printf("Shared memory segment: %s\n", dvs::ShmBridge::object_name().c_str());
    for (const auto& flow : tx_flows) {
        std::printf("  TX -> %s:%u  channels %u..%u\n", flow.multicast_ip.c_str(), flow.rtp_port,
                    flow.start_channel + 1, flow.start_channel + flow.channel_count);
    }
    for (const auto& route : rx_routes) {
        std::printf("  RX <- %s:%u  channels %u..%u\n", route.multicast_ip.c_str(), route.rtp_port,
                    route.local_start_channel + 1, route.local_start_channel + route.channel_count);
    }
    if (rx_follow) std::printf("  RX follow: ON (auto-subscribing discovered AES67 flows)\n");
    if (config.ptp_leader_fallback) {
        std::printf("  PTP clock: LEADER fallback ON (becomes PTPv2 Grandmaster if no external clock)\n");
    }
    if (!config.wasapi_in_device.empty()) {
        std::printf("  WASAPI IN %s <- %s\n",
                    config.wasapi_in_loopback ? "(loopback)" : "(capture)",
                    config.wasapi_in_device.c_str());
    }
    if (!config.wasapi_out_device.empty()) {
        std::printf("  WASAPI OUT -> %s\n", config.wasapi_out_device.c_str());
    }
    std::fflush(stdout);

    std::mutex out_mu;
    std::mutex engine_mu;
    std::atomic<bool> engine_alive{true};
    std::thread ctrl_thread;
    if (control_mode) {
        ctrl_thread = std::thread([&]() {
            std::string line;
            while (engine_alive.load() && !g_stop && std::getline(std::cin, line)) {
                while (!line.empty() && (line.back() == '\r' || line.back() == '\n')) line.pop_back();
                if (line.empty()) continue;
                const char sep = (line.find('\t') != std::string::npos) ? '\t' : ' ';
                const auto f = split_delim(line, sep);
                if (f.empty()) continue;
                std::lock_guard<std::mutex> lk(engine_mu);
                if (!engine_alive.load()) break;
                if (f[0] == "PATCH" && f.size() >= 6) {
                    dvs::RxPatchEntry p;
                    const int local_ch = std::atoi(f[1].c_str());
                    p.multicast_ip = f[2];
                    p.rtp_port = static_cast<uint16_t>(std::atoi(f[3].c_str()));
                    p.stream_channels = static_cast<uint16_t>(std::atoi(f[4].c_str()));
                    const int src_ch = std::atoi(f[5].c_str());
                    p.sample_rate = (f.size() >= 7 && !f[6].empty())
                        ? static_cast<uint32_t>(std::atoi(f[6].c_str()))
                        : config.sample_rate;
                    const int d = (f.size() >= 8 && !f[7].empty()) ? std::atoi(f[7].c_str()) : 24;
                    p.bit_depth = (d == 16) ? dvs::BitDepth::Pcm16 : ((d == 32) ? dvs::BitDepth::Pcm32 : dvs::BitDepth::Pcm24);
                    if (f.size() >= 9) p.source_device = f[8];
                    if (local_ch > 0 && src_ch > 0) {
                        p.local_rx_channel = static_cast<uint16_t>(local_ch - 1);
                        p.src_channel = static_cast<uint16_t>(src_ch - 1);
                        std::string err;
                        if (!engine.set_rx_patch(p, &err)) {
                            std::lock_guard<std::mutex> olk(out_mu);
                            std::printf("  RX patch error: %s\n", err.c_str());
                        }
                    }
                    emit_control_snapshot(engine, out_mu, false);
                } else if (f[0] == "UNPATCH" && f.size() >= 2) {
                    const int local_ch = std::atoi(f[1].c_str());
                    if (local_ch > 0) engine.clear_rx_patch(static_cast<uint16_t>(local_ch - 1));
                    emit_control_snapshot(engine, out_mu, false);
                } else if (f[0] == "CLEAR_PATCHES") {
                    engine.clear_all_rx_patches();
                    emit_control_snapshot(engine, out_mu, false);
                } else if (f[0] == "RX_FOLLOW" && f.size() >= 2) {
                    engine.set_rx_follow(std::atoi(f[1].c_str()) != 0);
                    emit_control_snapshot(engine, out_mu, false);
                } else if (f[0] == "TONE" && f.size() >= 2) {
                    const bool on = std::atoi(f[1].c_str()) != 0;
                    const int tch = (f.size() >= 3) ? std::max(1, std::atoi(f[2].c_str())) : 1;
                    engine.set_test_tone(on, static_cast<uint16_t>(tch - 1));
                } else if (f[0] == "QUIT") {
                    g_stop = 1;
                    break;
                }
            }
        });
    }

    const int run_secs = (seconds > 0) ? seconds : (control_mode ? 86400 * 30 : 3600);
    const auto deadline = std::chrono::steady_clock::now() + std::chrono::seconds(run_secs);
    size_t printed_routes = rx_routes.size();
    size_t printed_notes = 0;
    int sub_tick = 0;
    const int sub_interval_ms = control_mode ? 100 : 1000;
    const int sub_per_sec = control_mode ? 10 : 1;
    while (!g_stop && std::chrono::steady_clock::now() < deadline) {
        std::this_thread::sleep_for(std::chrono::milliseconds(sub_interval_ms));
        ++sub_tick;
        const auto s = engine.stats();
        if (control_mode) {
            emit_control_meters(s, out_mu);
            if (sub_tick < sub_per_sec) continue;
        }
        sub_tick = 0;
        if (control_mode) {
            emit_control_snapshot(engine, out_mu, true);
        }
        std::lock_guard<std::mutex> olk(out_mu);
        const auto active_routes = engine.rx_routes();
        for (size_t i = printed_routes; i < active_routes.size(); ++i) {
            std::printf("  RX <- %s:%u  channels %u..%u (subscribed)\n",
                        active_routes[i].multicast_ip.c_str(), active_routes[i].rtp_port,
                        active_routes[i].local_start_channel + 1,
                        active_routes[i].local_start_channel + active_routes[i].channel_count);
        }
        printed_routes = std::max(printed_routes, active_routes.size());
        const auto notes = engine.rx_follow_notes();
        for (size_t i = printed_notes; i < notes.size(); ++i) {
            std::printf("  RX skip: %s\n", notes[i].c_str());
        }
        printed_notes = std::max(printed_notes, notes.size());
        std::printf("tx=%llu pkt  rx=%llu pkt  lost=%llu  shm_under=%llu  tx_clip=%llu  rx_clip=%llu  ptp=%s off=%lldns\n",
                    static_cast<unsigned long long>(s.tx_packets),
                    static_cast<unsigned long long>(s.rx_packets),
                    static_cast<unsigned long long>(s.rx_sequence_lost),
                    static_cast<unsigned long long>(s.tx_shm_underruns),
                    static_cast<unsigned long long>(s.tx_clips),
                    static_cast<unsigned long long>(s.rx_clips),
                    s.ptp.is_leader ? "LEADER" : (s.ptp.locked ? "LOCKED" : "free"),
                    static_cast<long long>(s.ptp.offset_ns));
        std::fflush(stdout);
    }

    {
        std::lock_guard<std::mutex> lk(engine_mu);
        engine_alive.store(false);
    }
    if (ctrl_thread.joinable()) ctrl_thread.detach();
    engine.stop();
    std::printf("Stopped.\n");
    return 0;
}

int cmd_bench(int argc, char** argv) {
    dvs::EngineConfig config;
    config.device_name = "NetAudioVS-Bench";
    config.test_tone_enabled = true;
    config.test_tone_channel = 0;

    bool rx_follow = true;
    int seconds = 60;
    int warmup = 3;
    std::string label = "NetAudioVS Benchmark";
    std::string out_path;
    std::vector<dvs::RxRouteConfig> rx_routes;

    for (int i = 0; i < argc; ++i) {
        const std::string arg = argv[i];
        auto next = [&](const char* option) -> std::string {
            if (i + 1 >= argc) { std::fprintf(stderr, "Missing value for %s\n", option); std::exit(2); }
            return argv[++i];
        };
        if (arg == "--iface") config.bind_interface_ip = next("--iface");
        else if (arg == "--channels") {
            const uint16_t ch = static_cast<uint16_t>(std::min<int>(64, std::max<int>(1, std::atoi(next("--channels").c_str()))));
            config.tx_channels = ch;
            config.rx_channels = ch;
        } else if (arg == "--tx") config.tx_channels = static_cast<uint16_t>(std::min<int>(64, std::max<int>(1, std::atoi(next("--tx").c_str()))));
        else if (arg == "--rx") config.rx_channels = static_cast<uint16_t>(std::min<int>(64, std::max<int>(1, std::atoi(next("--rx").c_str()))));
        else if (arg == "--latency") {
            const int ms = std::atoi(next("--latency").c_str());
            if (ms == 4) config.latency_ms = dvs::LatencyMs::Ms4;
            else if (ms == 6) config.latency_ms = dvs::LatencyMs::Ms6;
            else if (ms == 10) config.latency_ms = dvs::LatencyMs::Ms10;
            else { std::fprintf(stderr, "--latency must be 4, 6 or 10\n"); return 2; }
        } else if (arg == "--seconds") seconds = std::max(1, std::atoi(next("--seconds").c_str()));
        else if (arg == "--warmup") warmup = std::max(0, std::atoi(next("--warmup").c_str()));
        else if (arg == "--ptp-leader") config.ptp_leader_fallback = true;
        else if (arg == "--tone") config.test_tone_enabled = true;
        else if (arg == "--no-tone") config.test_tone_enabled = false;
        else if (arg == "--no-rx-follow") rx_follow = false;
        else if (arg == "--name") config.device_name = next("--name");
        else if (arg == "--label") label = next("--label");
        else if (arg == "--out") out_path = next("--out");
        else if (arg == "--rx-route") {
            dvs::RxRouteConfig route;
            std::string error;
            if (!parse_channel_spec(next("--rx-route"), nullptr, &route, &error)) {
                std::fprintf(stderr, "Bad --rx-route: %s\n", error.c_str()); return 2;
            }
            rx_routes.push_back(route);
            rx_follow = false;
        } else {
            std::fprintf(stderr, "Unknown option: %s\n", arg.c_str());
            return 2;
        }
    }

    if (config.bind_interface_ip.empty()) {
        std::fprintf(stderr, "--iface <ip> is required.\n");
        return 2;
    }

    dvs::Aes67Engine engine;
    std::string error;
    if (!engine.start(config, &error)) {
        std::fprintf(stderr, "Failed to start engine: %s\n", error.c_str());
        return 1;
    }

    const auto tx_flows = dvs::Aes67Engine::plan_tx_flows(
        config.tx_channels, dvs::Aes67Engine::default_tx_multicast_prefix(config.bind_interface_ip));
    for (const auto& flow : tx_flows) engine.add_tx_flow(flow);
    for (const auto& route : rx_routes) engine.add_rx_route(route);
    if (rx_follow) engine.set_rx_follow(true);

    std::printf("NetAudioVS v%s Benchmark: \"%s\"\n", dvs::kVersionString, label.c_str());
    std::printf("  NIC=%s  Channels=%ux%u (%zu TX flows)  Latency=%ums  PTP=%s  Tone=%s  Duration=%ds (warmup %ds)\n",
                config.bind_interface_ip.c_str(), config.tx_channels, config.rx_channels, tx_flows.size(),
                static_cast<unsigned>(config.latency_ms),
                config.ptp_leader_fallback ? "Follower+LeaderFallback" : "FollowerOnly",
                config.test_tone_enabled ? "1kHz" : "LiveSHM",
                seconds, warmup);
    std::fflush(stdout);

    if (warmup > 0) {
        std::printf("Warming up %ds (waiting for SAP/SDP & PTPv2 lock)...\n", warmup);
        std::fflush(stdout);
        for (int i = 0; i < warmup * 10 && !g_stop; ++i) {
            std::this_thread::sleep_for(std::chrono::milliseconds(100));
        }
    }

    const auto t0 = std::chrono::steady_clock::now();
    const auto s0 = engine.stats();

    std::vector<int64_t> abs_offsets;
    abs_offsets.reserve(static_cast<size_t>(seconds) * 10);
    int64_t off_sum = 0;
    int64_t off_min = 0;
    int64_t off_max = 0;
    size_t total_samples = 0;
    size_t locked_samples = 0;
    size_t leader_samples = 0;
    std::string gm_id = s0.ptp.grandmaster_id;

    for (int tick = 0; tick < seconds * 10 && !g_stop; ++tick) {
        std::this_thread::sleep_for(std::chrono::milliseconds(100));
        const auto s = engine.stats();
        ++total_samples;
        if (s.ptp.is_leader) {
            ++leader_samples;
            gm_id = s.ptp.grandmaster_id;
        } else if (s.ptp.locked) {
            ++locked_samples;
            gm_id = s.ptp.grandmaster_id;
            const int64_t a = std::llabs(s.ptp.offset_ns);
            if (abs_offsets.empty() || a < off_min) off_min = a;
            if (abs_offsets.empty() || a > off_max) off_max = a;
            off_sum += a;
            abs_offsets.push_back(a);
        }

        if ((tick + 1) % 50 == 0 || (tick + 1) == seconds * 10) {
            const double elapsed = std::chrono::duration<double>(std::chrono::steady_clock::now() - t0).count();
            std::printf("[%5.1fs] tx=%llu rx=%llu lost=%llu late=%llu rx_over=%llu ptp=%s off=%lldns\n",
                        elapsed,
                        static_cast<unsigned long long>(s.tx_packets - s0.tx_packets),
                        static_cast<unsigned long long>(s.rx_packets - s0.rx_packets),
                        static_cast<unsigned long long>(s.rx_sequence_lost - s0.rx_sequence_lost),
                        static_cast<unsigned long long>(s.late_ticks - s0.late_ticks),
                        static_cast<unsigned long long>(s.rx_shm_overruns - s0.rx_shm_overruns),
                        s.ptp.is_leader ? "LEADER" : (s.ptp.locked ? "LOCKED" : "FREE"),
                        static_cast<long long>(s.ptp.offset_ns));
            std::fflush(stdout);
        }
    }

    const double elapsed_s = std::max(0.001, std::chrono::duration<double>(std::chrono::steady_clock::now() - t0).count());
    const auto s1 = engine.stats();
    const auto routes = engine.rx_routes();
    engine.stop();

    const uint64_t d_tx_pkt = s1.tx_packets - s0.tx_packets;
    const uint64_t d_tx_bytes = s1.tx_bytes - s0.tx_bytes;
    const uint64_t d_rx_pkt = s1.rx_packets - s0.rx_packets;
    const uint64_t d_lost = s1.rx_sequence_lost - s0.rx_sequence_lost;
    const uint64_t d_late = s1.late_ticks - s0.late_ticks;
    const uint64_t d_rx_over = s1.rx_shm_overruns - s0.rx_shm_overruns;
    const uint64_t d_tx_under = s1.tx_shm_underruns - s0.tx_shm_underruns;
    const uint64_t d_tx_clip = s1.tx_clips - s0.tx_clips;
    const uint64_t d_rx_clip = s1.rx_clips - s0.rx_clips;

    const double tx_pps = static_cast<double>(d_tx_pkt) / elapsed_s;
    const double rx_pps = static_cast<double>(d_rx_pkt) / elapsed_s;
    const double tx_mbps = (static_cast<double>(d_tx_bytes) * 8.0) / (elapsed_s * 1e6);
    const double loss_pct = (d_rx_pkt + d_lost) > 0
                                ? (static_cast<double>(d_lost) * 100.0 / static_cast<double>(d_rx_pkt + d_lost))
                                : 0.0;
    const double lock_pct = total_samples > 0
                                ? (static_cast<double>(locked_samples + leader_samples) * 100.0 / static_cast<double>(total_samples))
                                : 0.0;

    int64_t off_avg = 0, off_p95 = 0;
    if (!abs_offsets.empty()) {
        std::sort(abs_offsets.begin(), abs_offsets.end());
        off_avg = off_sum / static_cast<int64_t>(abs_offsets.size());
        const size_t idx95 = std::min(abs_offsets.size() - 1, (abs_offsets.size() * 95) / 100);
        off_p95 = abs_offsets[idx95];
    }

    const char* ptp_role = (leader_samples >= locked_samples && leader_samples > 0)
                               ? "LEADER"
                               : (locked_samples > 0 ? "LOCKED" : "FREE");
    const char* verdict = "PASS";
    if (d_lost > 0 || d_rx_over > 0 || (locked_samples == 0 && leader_samples == 0)) {
        verdict = "FAIL";
    } else if (d_late > 0 || lock_pct < 99.0 || d_tx_clip > 0 || d_rx_clip > 0) {
        verdict = "WARN";
    }

    std::printf("\n=== NetAudioVS Benchmark Report ===\n");
    std::printf("Scenario      : %s\n", label.c_str());
    std::printf("Config        : %ux%u @ %u Hz, %ums latency, %zu TX flows, %zu RX routes\n",
                config.tx_channels, config.rx_channels, config.sample_rate,
                static_cast<unsigned>(config.latency_ms), tx_flows.size(), routes.size());
    std::printf("Duration      : %.2f s\n", elapsed_s);
    std::printf("TX Throughput : %llu pkt (%.1f pkt/s, %.2f Mbps)\n",
                static_cast<unsigned long long>(d_tx_pkt), tx_pps, tx_mbps);
    std::printf("RX Throughput : %llu pkt (%.1f pkt/s) | Lost: %llu (%.4f%%)\n",
                static_cast<unsigned long long>(d_rx_pkt), rx_pps,
                static_cast<unsigned long long>(d_lost), loss_pct);
    std::printf("Timing/Audio  : late_ticks=%llu  rx_overruns=%llu  tx_underruns=%llu  tx_clip=%llu  rx_clip=%llu\n",
                static_cast<unsigned long long>(d_late),
                static_cast<unsigned long long>(d_rx_over),
                static_cast<unsigned long long>(d_tx_under),
                static_cast<unsigned long long>(d_tx_clip),
                static_cast<unsigned long long>(d_rx_clip));
    if (std::strcmp(ptp_role, "LOCKED") == 0) {
        std::printf("PTPv2 Clock   : %s (GM %s, Lock %.1f%%) | |off| min=%.1fus avg=%.1fus p95=%.1fus max=%.1fus\n",
                    ptp_role, gm_id.c_str(), lock_pct,
                    static_cast<double>(off_min) / 1000.0,
                    static_cast<double>(off_avg) / 1000.0,
                    static_cast<double>(off_p95) / 1000.0,
                    static_cast<double>(off_max) / 1000.0);
    } else {
        std::printf("PTPv2 Clock   : %s (GM %s, Lock %.1f%%)\n", ptp_role, gm_id.c_str(), lock_pct);
    }
    std::printf("Verdict       : %s\n", verdict);

    if (!out_path.empty()) {
        std::ifstream chk(out_path);
        const bool need_header = !chk.good() || chk.peek() == std::ifstream::traits_type::eof();
        chk.close();
        std::ofstream ofs(out_path, std::ios::app);
        if (ofs) {
            if (need_header) {
                ofs << "| Scenario | Channels | Latency | Duration | TX pkt/s (Mbps) | RX pkt | Lost | Late | PTP Role (Lock%) | PTP avg / p95 / max | Verdict |\n"
                    << "| :--- | :---: | :---: | :---: | :---: | :---: | :---: | :---: | :---: | :---: | :---: |\n";
            }
            char row[512];
            std::snprintf(row, sizeof(row),
                          "| %s | %ux%u | %ums | %.0fs | %.0f (%.2f) | %llu | %llu | %llu | %s (%.1f%%) | %.1fus / %.1fus / %.1fus | **%s** |\n",
                          label.c_str(), config.tx_channels, config.rx_channels,
                          static_cast<unsigned>(config.latency_ms), elapsed_s, tx_pps, tx_mbps,
                          static_cast<unsigned long long>(d_rx_pkt),
                          static_cast<unsigned long long>(d_lost),
                          static_cast<unsigned long long>(d_late),
                          ptp_role, lock_pct,
                          static_cast<double>(off_avg) / 1000.0,
                          static_cast<double>(off_p95) / 1000.0,
                          static_cast<double>(off_max) / 1000.0,
                          verdict);
            ofs << row;
            std::printf("Appended Markdown row to %s\n", out_path.c_str());
        } else {
            std::fprintf(stderr, "Warning: could not write --out %s\n", out_path.c_str());
        }
    }

    return std::strcmp(verdict, "FAIL") == 0 ? 1 : 0;
}

} // namespace

int main(int argc, char** argv) {
    std::signal(SIGINT, on_signal);
    std::signal(SIGTERM, on_signal);

    if (argc < 2) {
        print_usage();
        return 2;
    }
    const std::string command = argv[1];
    if (command == "interfaces") return cmd_interfaces();
    if (command == "wasapi-list") return cmd_wasapi_list();
    if (command == "discover") {
        if (argc < 3) {
            std::fprintf(stderr, "Usage: netaudiovs discover <iface-ip> [seconds]\n");
            return 2;
        }
        const int seconds = (argc >= 4) ? std::max(1, std::atoi(argv[3])) : 10;
        return cmd_discover(argv[2], seconds);
    }
    if (command == "run") return cmd_run(argc - 2, argv + 2);
    if (command == "bench") return cmd_bench(argc - 2, argv + 2);
    if (command == "--version" || command == "-v" || command == "version") {
        std::printf("NetAudioVS v%s\n", dvs::kVersionString);
        return 0;
    }
    if (command == "--help" || command == "-h" || command == "help") {
        print_usage();
        return 0;
    }
    std::fprintf(stderr, "Unknown command: %s\n\n", command.c_str());
    print_usage();
    return 2;
}

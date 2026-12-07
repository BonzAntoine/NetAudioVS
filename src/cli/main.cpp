// OpenDVS command line daemon: interfaces / discover / run.
#include "dvs/aes67_engine.hpp"
#include "dvs/net_socket.hpp"
#include "dvs/types.hpp"
#include "dvs/wasapi_bridge.hpp"

#include <chrono>
#include <csignal>
#include <cstdio>
#include <cstdlib>
#include <cstring>
#include <string>
#include <algorithm>
#include <thread>
#include <vector>

namespace {

volatile std::sig_atomic_t g_stop = 0;

void on_signal(int) { g_stop = 1; }

void print_usage() {
    std::printf(
        "OpenDVS v%s - AES67 virtual soundcard daemon\n"
        "\n"
        "Usage:\n",
        dvs::kVersionString);
    std::printf(
        "  opendvs interfaces\n"
        "      List usable IPv4 interfaces.\n"
        "\n"
        "  opendvs wasapi-list\n"
        "      List Windows WASAPI playback and capture endpoints.\n"
        "\n"
        "  opendvs discover <iface-ip> [seconds]\n"
        "      Listen for SAP/SDP AES67 announcements on the LAN.\n"
        "\n"
        "  opendvs run [options]\n"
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
        "      --rx-follow        Auto-subscribe to AES67 flows discovered via SAP\n"
        "                         (Dante AES67 transmit flows), mapped to free RX channels\n"
        "      --wasapi-in <dev>  Capture WASAPI input (<name|id|default>) into AES67 TX\n"
        "      --wasapi-loopback [dev]  Capture WASAPI playback loopback into AES67 TX\n"
        "      --wasapi-out <dev> Play AES67 RX audio to a WASAPI playback endpoint\n"
        "      --seconds <n>      Exit after n seconds (useful for field tests)\n"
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

    dvs::EngineConfig config;
    std::vector<dvs::TxFlowConfig> tx_flows;
    std::vector<dvs::RxRouteConfig> rx_routes;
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
        } else if (arg == "--rx-follow") rx_follow = true;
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
        std::fprintf(stderr, "--iface <local IPv4> is required (see `opendvs interfaces`).\n");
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
    engine.set_rx_follow(rx_follow);

    std::string error;
    if (!engine.start(config, &error)) {
        std::fprintf(stderr, "Cannot start engine: %s\n", error.c_str());
        return 1;
    }

    std::printf("OpenDVS v%s running on %s | %u Hz | %u out / %u in | latency %u ms\n",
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

    const auto deadline = std::chrono::steady_clock::now() +
        std::chrono::seconds(seconds > 0 ? seconds : 3600);
    size_t printed_routes = rx_routes.size();
    size_t printed_notes = 0;
    while (!g_stop && std::chrono::steady_clock::now() < deadline) {
        std::this_thread::sleep_for(std::chrono::seconds(1));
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
        const auto s = engine.stats();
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

    engine.stop();
    std::printf("Stopped.\n");
    return 0;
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
            std::fprintf(stderr, "Usage: opendvs discover <iface-ip> [seconds]\n");
            return 2;
        }
        const int seconds = (argc >= 4) ? std::max(1, std::atoi(argv[3])) : 10;
        return cmd_discover(argv[2], seconds);
    }
    if (command == "run") return cmd_run(argc - 2, argv + 2);
    if (command == "--version" || command == "-v" || command == "version") {
        std::printf("OpenDVS v%s\n", dvs::kVersionString);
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

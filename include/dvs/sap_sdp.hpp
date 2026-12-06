#pragma once

#include "dvs/net_socket.hpp"
#include "dvs/types.hpp"

#include <atomic>
#include <functional>
#include <map>
#include <mutex>
#include <string>
#include <thread>
#include <vector>

namespace dvs {

struct SapPacket {
    bool is_deletion = false;
    uint16_t msg_id_hash = 0;
    std::string origin_ip;
    std::string sdp_text;
};

class SapSdpManager {
public:
    using StreamCallback = std::function<void(const Aes67StreamInfo&, bool removed)>;

    SapSdpManager();
    ~SapSdpManager();

    bool start(const std::string& iface_ip, StreamCallback on_stream_change = nullptr);
    void stop();

    void set_local_streams(const std::vector<Aes67StreamInfo>& streams);
    std::vector<Aes67StreamInfo> discovered_streams() const;

    // Pure helpers for testing & external inspection
    static std::string build_sdp(const Aes67StreamInfo& stream, uint64_t session_id = 1);
    static bool parse_sdp(const std::string& sdp, Aes67StreamInfo& out);
    static std::vector<uint8_t> build_sap_packet(const std::string& origin_ip,
                                                 uint16_t msg_id_hash,
                                                 const std::string& sdp,
                                                 bool is_deletion = false);
    static bool parse_sap_packet(const uint8_t* data, size_t len, SapPacket& out);

    void handle_sap_datagram(const uint8_t* data, size_t len, uint64_t now_ms);

private:
    void recv_loop();
    void announce_loop();
    void send_announcements(bool deletion);

    std::string iface_ip_;
    NetSocket recv_sock_;
    NetSocket send_sock_;
    StreamCallback callback_;

    std::atomic<bool> running_{false};
    std::thread recv_thread_;
    std::thread announce_thread_;

    mutable std::mutex mu_;
    std::vector<Aes67StreamInfo> local_streams_;
    std::map<std::string, Aes67StreamInfo> remote_streams_;
};

} // namespace dvs


#pragma once

#include "dvs/types.hpp"
#include <cstdint>
#include <string>
#include <vector>

namespace dvs {

class NetSocket {
public:
    NetSocket();
    ~NetSocket();

    NetSocket(const NetSocket&) = delete;
    NetSocket& operator=(const NetSocket&) = delete;
    NetSocket(NetSocket&& other) noexcept;
    NetSocket& operator=(NetSocket&& other) noexcept;

    bool open_udp();
    void close();
    bool is_open() const;

    bool bind_any(uint16_t port, bool reuse_port = true);
    bool join_multicast(const std::string& multicast_ip, const std::string& iface_ip);
    bool set_multicast_interface(const std::string& iface_ip);
    bool set_multicast_ttl(uint8_t ttl);
    bool set_multicast_loop(bool enabled);
    bool set_dscp(uint8_t dscp_value);
    bool set_recv_timeout_ms(uint32_t timeout_ms);
    bool set_socket_buffers(int rcvbuf_bytes, int sndbuf_bytes);

    int send_to(const uint8_t* data, size_t len, const std::string& dest_ip, uint16_t dest_port);
    int recv_from(uint8_t* data, size_t max_len, std::string* src_ip = nullptr, uint16_t* src_port = nullptr);

    static bool init_networking();
    static void shutdown_networking();
    static std::vector<NetworkInterface> list_interfaces();

private:
#ifdef _WIN32
    uintptr_t fd_ = ~uintptr_t(0);
#else
    int fd_ = -1;
#endif
};

} // namespace dvs


#ifndef OPENDVS_NET_SOCKET_HPP
#define OPENDVS_NET_SOCKET_HPP

#include <cstdint>
#include <string>
#include <vector>

namespace dvs {

struct NetworkInterface {
    std::string name;
    std::string ipv4;
    bool is_up = false;
    bool is_loopback = false;
};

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

    bool bind_any(uint16_t port, bool reuse_port = false);
    bool join_multicast(const std::string& group_ip, const std::string& interface_ip = "0.0.0.0");
    bool leave_multicast(const std::string& group_ip, const std::string& interface_ip = "0.0.0.0");
    bool set_multicast_interface(const std::string& interface_ip);
    bool set_multicast_ttl(uint8_t ttl);
    bool set_multicast_loop(bool enabled);
    bool set_dscp(uint8_t dscp);
    bool set_recv_timeout_ms(uint32_t timeout_ms);

    int send_to(const uint8_t* data, size_t size, const std::string& ip, uint16_t port);
    int recv_from(uint8_t* data, size_t capacity, std::string* source_ip = nullptr,
                  uint16_t* source_port = nullptr);

    static bool init_networking();
    static void shutdown_networking();
    static std::vector<NetworkInterface> list_interfaces();

private:
#ifdef _WIN32
    uintptr_t socket_ = ~uintptr_t(0);
#else
    int socket_ = -1;
#endif
};

uint64_t steady_clock_ns();
uint64_t steady_clock_ms();

} // namespace dvs
#endif

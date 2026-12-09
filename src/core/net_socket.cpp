#include "dvs/net_socket.hpp"

#include <chrono>
#include <cstring>

#ifdef _WIN32
  #include <winsock2.h>
  #include <ws2tcpip.h>
  #include <iphlpapi.h>
  using socklen_t_os = int;
  #define INVALID_SOCK_VAL (static_cast<uintptr_t>(INVALID_SOCKET))
#else
  #include <arpa/inet.h>
  #include <ifaddrs.h>
  #include <net/if.h>
  #include <net/if_dl.h>
  #include <netinet/in.h>
  #include <sys/socket.h>
  #include <sys/time.h>
  #include <unistd.h>
  using socklen_t_os = socklen_t;
  #define INVALID_SOCK_VAL (-1)
#endif

namespace dvs {

uint64_t steady_clock_ns() {
    auto now = std::chrono::steady_clock::now().time_since_epoch();
    return static_cast<uint64_t>(std::chrono::duration_cast<std::chrono::nanoseconds>(now).count());
}

uint64_t steady_clock_ms() {
    return steady_clock_ns() / 1000000ULL;
}

bool NetSocket::init_networking() {
#ifdef _WIN32
    WSADATA wsa{};
    return WSAStartup(MAKEWORD(2, 2), &wsa) == 0;
#else
    return true;
#endif
}

void NetSocket::shutdown_networking() {
#ifdef _WIN32
    WSACleanup();
#endif
}

NetSocket::NetSocket() = default;

NetSocket::~NetSocket() {
    close();
}

NetSocket::NetSocket(NetSocket&& other) noexcept : fd_(other.fd_) {
    other.fd_ = INVALID_SOCK_VAL;
}

NetSocket& NetSocket::operator=(NetSocket&& other) noexcept {
    if (this != &other) {
        close();
        fd_ = other.fd_;
        other.fd_ = INVALID_SOCK_VAL;
    }
    return *this;
}

bool NetSocket::is_open() const {
    return fd_ != INVALID_SOCK_VAL;
}

bool NetSocket::open_udp() {
    close();
#ifdef _WIN32
    SOCKET s = ::socket(AF_INET, SOCK_DGRAM, IPPROTO_UDP);
    if (s == INVALID_SOCKET) return false;
    fd_ = static_cast<uintptr_t>(s);
#else
    int s = ::socket(AF_INET, SOCK_DGRAM, IPPROTO_UDP);
    if (s < 0) return false;
    fd_ = s;
#endif
    return true;
}

void NetSocket::close() {
    if (!is_open()) return;
#ifdef _WIN32
    ::closesocket(static_cast<SOCKET>(fd_));
#else
    ::close(fd_);
#endif
    fd_ = INVALID_SOCK_VAL;
}

bool NetSocket::bind_any(uint16_t port, bool reuse_port) {
    if (!is_open()) return false;
    int yes = 1;
    setsockopt(fd_, SOL_SOCKET, SO_REUSEADDR, reinterpret_cast<const char*>(&yes), sizeof(yes));
#ifdef SO_REUSEPORT
    if (reuse_port) {
        setsockopt(fd_, SOL_SOCKET, SO_REUSEPORT, reinterpret_cast<const char*>(&yes), sizeof(yes));
    }
#else
    (void)reuse_port;
#endif
    sockaddr_in addr{};
    addr.sin_family = AF_INET;
    addr.sin_addr.s_addr = htonl(INADDR_ANY);
    addr.sin_port = htons(port);
    return ::bind(fd_, reinterpret_cast<const sockaddr*>(&addr), sizeof(addr)) == 0;
}

bool NetSocket::join_multicast(const std::string& multicast_ip, const std::string& iface_ip) {
    if (!is_open()) return false;
    ip_mreq mreq{};
    if (::inet_pton(AF_INET, multicast_ip.c_str(), &mreq.imr_multiaddr) != 1) return false;
    if (iface_ip.empty() || iface_ip == "0.0.0.0") {
        mreq.imr_interface.s_addr = htonl(INADDR_ANY);
    } else {
        if (::inet_pton(AF_INET, iface_ip.c_str(), &mreq.imr_interface) != 1) return false;
    }
    return ::setsockopt(fd_, IPPROTO_IP, IP_ADD_MEMBERSHIP,
                        reinterpret_cast<const char*>(&mreq), sizeof(mreq)) == 0;
}

bool NetSocket::set_multicast_interface(const std::string& iface_ip) {
    if (!is_open()) return false;
    in_addr addr{};
    if (iface_ip.empty() || iface_ip == "0.0.0.0") {
        addr.s_addr = htonl(INADDR_ANY);
    } else {
        if (::inet_pton(AF_INET, iface_ip.c_str(), &addr) != 1) return false;
    }
    return ::setsockopt(fd_, IPPROTO_IP, IP_MULTICAST_IF,
                        reinterpret_cast<const char*>(&addr), sizeof(addr)) == 0;
}

bool NetSocket::set_multicast_ttl(uint8_t ttl) {
    if (!is_open()) return false;
#ifdef _WIN32
    DWORD val = ttl;
    return ::setsockopt(fd_, IPPROTO_IP, IP_MULTICAST_TTL,
                        reinterpret_cast<const char*>(&val), sizeof(val)) == 0;
#else
    unsigned char val = ttl;
    return ::setsockopt(fd_, IPPROTO_IP, IP_MULTICAST_TTL,
                        reinterpret_cast<const char*>(&val), sizeof(val)) == 0;
#endif
}

bool NetSocket::set_multicast_loop(bool enabled) {
    if (!is_open()) return false;
#ifdef _WIN32
    DWORD val = enabled ? 1 : 0;
    return ::setsockopt(fd_, IPPROTO_IP, IP_MULTICAST_LOOP,
                        reinterpret_cast<const char*>(&val), sizeof(val)) == 0;
#else
    unsigned char val = enabled ? 1 : 0;
    return ::setsockopt(fd_, IPPROTO_IP, IP_MULTICAST_LOOP,
                        reinterpret_cast<const char*>(&val), sizeof(val)) == 0;
#endif
}

bool NetSocket::set_dscp(uint8_t dscp_value) {
    if (!is_open()) return false;
    int tos = static_cast<int>(dscp_value & 0x3F) << 2;
    return ::setsockopt(fd_, IPPROTO_IP, IP_TOS,
                        reinterpret_cast<const char*>(&tos), sizeof(tos)) == 0;
}

bool NetSocket::set_recv_timeout_ms(uint32_t timeout_ms) {
    if (!is_open()) return false;
#ifdef _WIN32
    DWORD tv = timeout_ms;
    return ::setsockopt(fd_, SOL_SOCKET, SO_RCVTIMEO,
                        reinterpret_cast<const char*>(&tv), sizeof(tv)) == 0;
#else
    struct timeval tv{};
    tv.tv_sec = static_cast<long>(timeout_ms / 1000);
    tv.tv_usec = static_cast<suseconds_t>((timeout_ms % 1000) * 1000);
    return ::setsockopt(fd_, SOL_SOCKET, SO_RCVTIMEO,
                        reinterpret_cast<const char*>(&tv), sizeof(tv)) == 0;
#endif
}

bool NetSocket::set_socket_buffers(int rcvbuf_bytes, int sndbuf_bytes) {
    if (!is_open()) return false;
    bool ok = true;
    if (rcvbuf_bytes > 0) {
        if (::setsockopt(fd_, SOL_SOCKET, SO_RCVBUF,
                         reinterpret_cast<const char*>(&rcvbuf_bytes), sizeof(rcvbuf_bytes)) != 0) {
            ok = false;
        }
    }
    if (sndbuf_bytes > 0) {
        if (::setsockopt(fd_, SOL_SOCKET, SO_SNDBUF,
                         reinterpret_cast<const char*>(&sndbuf_bytes), sizeof(sndbuf_bytes)) != 0) {
            ok = false;
        }
    }
    return ok;
}

int NetSocket::send_to(const uint8_t* data, size_t len, const std::string& dest_ip, uint16_t dest_port) {
    if (!is_open()) return -1;
    sockaddr_in addr{};
    addr.sin_family = AF_INET;
    addr.sin_port = htons(dest_port);
    if (::inet_pton(AF_INET, dest_ip.c_str(), &addr.sin_addr) != 1) return -1;
    return static_cast<int>(::sendto(fd_, reinterpret_cast<const char*>(data),
#ifdef _WIN32
        static_cast<int>(len),
#else
        len,
#endif
        0, reinterpret_cast<const sockaddr*>(&addr), sizeof(addr)));
}

int NetSocket::recv_from(uint8_t* data, size_t max_len, std::string* src_ip, uint16_t* src_port) {
    if (!is_open()) return -1;
    sockaddr_in addr{};
    socklen_t_os addr_len = sizeof(addr);
    int n = static_cast<int>(::recvfrom(fd_, reinterpret_cast<char*>(data),
#ifdef _WIN32
        static_cast<int>(max_len),
#else
        max_len,
#endif
        0, reinterpret_cast<sockaddr*>(&addr), &addr_len));
    if (n >= 0) {
        if (src_ip) {
            char buf[INET_ADDRSTRLEN]{};
            ::inet_ntop(AF_INET, &addr.sin_addr, buf, sizeof(buf));
            *src_ip = buf;
        }
        if (src_port) {
            *src_port = ntohs(addr.sin_port);
        }
    }
    return n;
}

std::vector<NetworkInterface> NetSocket::list_interfaces() {
    std::vector<NetworkInterface> result;
#ifdef _WIN32
    ULONG size = 15000;
    std::vector<uint8_t> buf(size);
    auto* addrs = reinterpret_cast<IP_ADAPTER_ADDRESSES*>(buf.data());
    if (GetAdaptersAddresses(AF_INET, GAA_FLAG_INCLUDE_PREFIX, nullptr, addrs, &size) == ERROR_BUFFER_OVERFLOW) {
        buf.resize(size);
        addrs = reinterpret_cast<IP_ADAPTER_ADDRESSES*>(buf.data());
    }
    if (GetAdaptersAddresses(AF_INET, GAA_FLAG_INCLUDE_PREFIX, nullptr, addrs, &size) == NO_ERROR) {
        for (auto* a = addrs; a != nullptr; a = a->Next) {
            for (auto* ua = a->FirstUnicastAddress; ua != nullptr; ua = ua->Next) {
                if (ua->Address.lpSockaddr && ua->Address.lpSockaddr->sa_family == AF_INET) {
                    NetworkInterface ni;
                    char name_buf[256]{};
                    WideCharToMultiByte(CP_UTF8, 0, a->FriendlyName, -1, name_buf, sizeof(name_buf), nullptr, nullptr);
                    ni.name = name_buf;
                    auto* sin = reinterpret_cast<sockaddr_in*>(ua->Address.lpSockaddr);
                    char ip_buf[INET_ADDRSTRLEN]{};
                    inet_ntop(AF_INET, &sin->sin_addr, ip_buf, sizeof(ip_buf));
                    ni.ipv4 = ip_buf;
                    ni.is_up = (a->OperStatus == IfOperStatusUp);
                    ni.is_loopback = (a->IfType == IF_TYPE_SOFTWARE_LOOPBACK);
                    if (a->PhysicalAddressLength >= 6) {
                        std::memcpy(ni.mac.data(), a->PhysicalAddress, 6);
                    }
                    result.push_back(ni);
                }
            }
        }
    }
#else
    struct ifaddrs* ifa_list = nullptr;
    if (getifaddrs(&ifa_list) != 0) return result;

    // Collect MAC addresses first from AF_LINK
    std::vector<std::pair<std::string, std::array<uint8_t, 6>>> macs;
    for (auto* ifa = ifa_list; ifa != nullptr; ifa = ifa->ifa_next) {
        if (ifa->ifa_addr && ifa->ifa_addr->sa_family == AF_LINK) {
            auto* sdl = reinterpret_cast<struct sockaddr_dl*>(ifa->ifa_addr);
            if (sdl->sdl_alen == 6) {
                std::array<uint8_t, 6> m{};
                std::memcpy(m.data(), LLADDR(sdl), 6);
                macs.emplace_back(ifa->ifa_name, m);
            }
        }
    }

    for (auto* ifa = ifa_list; ifa != nullptr; ifa = ifa->ifa_next) {
        if (!ifa->ifa_addr || ifa->ifa_addr->sa_family != AF_INET) continue;
        NetworkInterface ni;
        ni.name = ifa->ifa_name;
        auto* sin = reinterpret_cast<sockaddr_in*>(ifa->ifa_addr);
        char ip_buf[INET_ADDRSTRLEN]{};
        ::inet_ntop(AF_INET, &sin->sin_addr, ip_buf, sizeof(ip_buf));
        ni.ipv4 = ip_buf;
        ni.is_up = (ifa->ifa_flags & IFF_UP) != 0 && (ifa->ifa_flags & IFF_RUNNING) != 0;
        ni.is_loopback = (ifa->ifa_flags & IFF_LOOPBACK) != 0;
        for (const auto& entry : macs) {
            if (entry.first == ni.name) {
                ni.mac = entry.second;
                break;
            }
        }
        result.push_back(ni);
    }
    freeifaddrs(ifa_list);
#endif
    return result;
}

} // namespace dvs


#include "dvs/sap_sdp.hpp"

#include <algorithm>
#include <cctype>
#include <cstdio>
#include <cstring>
#include <sstream>

#ifdef _WIN32
  #include <winsock2.h>
  #include <ws2tcpip.h>
#else
  #include <arpa/inet.h>
#endif

namespace dvs {

namespace {

std::string trim(const std::string& s) {
    size_t start = 0;
    while (start < s.size() && (s[start] == ' ' || s[start] == '\t' || s[start] == '\r' || s[start] == '\n')) {
        ++start;
    }
    size_t end = s.size();
    while (end > start && (s[end - 1] == ' ' || s[end - 1] == '\t' || s[end - 1] == '\r' || s[end - 1] == '\n')) {
        --end;
    }
    return s.substr(start, end - start);
}

uint16_t fnv1a_16(const std::string& s) {
    uint32_t h = 2166136261u;
    for (unsigned char c : s) {
        h ^= c;
        h *= 16777619u;
    }
    return static_cast<uint16_t>((h >> 16) ^ (h & 0xFFFFu));
}

} // namespace

SapSdpManager::SapSdpManager() = default;

SapSdpManager::~SapSdpManager() {
    stop();
}

std::string SapSdpManager::build_sdp(const Aes67StreamInfo& stream, uint64_t session_id) {
    const std::string codec = (stream.bit_depth == BitDepth::Pcm16) ? "L16" : "L24";
    const std::string gm = stream.ptp_grandmaster.empty() ? "00-00-00-00-00-00-00-00" : stream.ptp_grandmaster;

    std::ostringstream oss;
    oss << "v=0\r\n";
    oss << "o=- " << session_id << " 0 IN IP4 " << stream.origin_ip << "\r\n";
    oss << "s=" << stream.session_name << "\r\n";
    if (!stream.channel_labels.empty()) {
        oss << "i=" << stream.channels << " channels: ";
        for (size_t i = 0; i < stream.channel_labels.size(); ++i) {
            if (i > 0) oss << ", ";
            oss << stream.channel_labels[i];
        }
        oss << "\r\n";
    }
    oss << "c=IN IP4 " << stream.multicast_ip << "/32\r\n";
    oss << "t=0 0\r\n";
    oss << "a=clock-domain:PTPv2 " << stream.ptp_domain << "\r\n";
    oss << "m=audio " << stream.rtp_port << " RTP/AVP " << static_cast<int>(stream.payload_type) << "\r\n";
    oss << "a=rtpmap:" << static_cast<int>(stream.payload_type) << " "
        << codec << "/" << stream.sample_rate << "/" << stream.channels << "\r\n";
    oss << "a=ptime:" << stream.ptime_ms << "\r\n";
    oss << "a=ts-refclk:ptp=IEEE1588-2008:" << gm << ":" << stream.ptp_domain << "\r\n";
    oss << "a=mediaclk:direct=0\r\n";
    return oss.str();
}

bool SapSdpManager::parse_sdp(const std::string& sdp, Aes67StreamInfo& out) {
    out = Aes67StreamInfo{};
    std::istringstream iss(sdp);
    std::string line;
    std::string sess_id;
    bool has_media = false;

    while (std::getline(iss, line)) {
        line = trim(line);
        if (line.size() < 2 || line[1] != '=') continue;
        char key = line[0];
        std::string val = line.substr(2);

        if (key == 'o') {
            // o=<username> <sess-id> <sess-version> <nettype> <addrtype> <unicast-address>
            std::istringstream os(val);
            std::string user, ver, nettype, addrtype;
            os >> user >> sess_id >> ver >> nettype >> addrtype >> out.origin_ip;
        } else if (key == 's') {
            out.session_name = val;
        } else if (key == 'i') {
            // e.g. "8 channels: Ch1, Ch2, ..."
            auto colon = val.find(':');
            if (colon != std::string::npos) {
                std::istringstream cs(val.substr(colon + 1));
                std::string lbl;
                while (std::getline(cs, lbl, ',')) {
                    lbl = trim(lbl);
                    if (!lbl.empty()) out.channel_labels.push_back(lbl);
                }
            }
        } else if (key == 'c') {
            // c=IN IP4 239.69.1.1/32
            std::istringstream cs(val);
            std::string net, ipver, addr;
            cs >> net >> ipver >> addr;
            auto slash = addr.find('/');
            out.multicast_ip = (slash != std::string::npos) ? addr.substr(0, slash) : addr;
        } else if (key == 'm') {
            // m=audio 5004 RTP/AVP 96
            std::istringstream ms(val);
            std::string media, proto;
            int port = 0, pt = 96;
            ms >> media >> port >> proto >> pt;
            if (media == "audio" && port > 0) {
                out.rtp_port = static_cast<uint16_t>(port);
                out.payload_type = static_cast<uint8_t>(pt);
                has_media = true;
            }
        } else if (key == 'a') {
            if (val.rfind("rtpmap:", 0) == 0) {
                // a=rtpmap:96 L24/48000/8
                auto sp = val.find(' ');
                if (sp != std::string::npos) {
                    std::string spec = val.substr(sp + 1);
                    std::istringstream ss(spec);
                    std::string enc, rate_s, ch_s;
                    std::getline(ss, enc, '/');
                    std::getline(ss, rate_s, '/');
                    std::getline(ss, ch_s, '/');
                    if (enc == "L16") out.bit_depth = BitDepth::Pcm16;
                    else if (enc == "L24") out.bit_depth = BitDepth::Pcm24;
                    if (!rate_s.empty()) out.sample_rate = static_cast<uint32_t>(std::stoul(rate_s));
                    out.channels = ch_s.empty() ? 1 : static_cast<uint16_t>(std::stoul(ch_s));
                }
            } else if (val.rfind("ptime:", 0) == 0) {
                out.ptime_ms = std::stod(val.substr(6));
            } else if (val.rfind("ts-refclk:ptp=IEEE1588-2008:", 0) == 0) {
                std::string rest = val.substr(std::strlen("ts-refclk:ptp=IEEE1588-2008:"));
                auto colon = rest.find(':');
                if (colon != std::string::npos) {
                    out.ptp_grandmaster = rest.substr(0, colon);
                    out.ptp_domain = static_cast<uint32_t>(std::stoul(rest.substr(colon + 1)));
                } else {
                    out.ptp_grandmaster = rest;
                }
            }
        }
    }

    if (!has_media || out.multicast_ip.empty()) return false;
    out.id = out.origin_ip + ":" + (sess_id.empty() ? out.multicast_ip : sess_id) + ":" + std::to_string(out.rtp_port);
    return true;
}

std::vector<uint8_t> SapSdpManager::build_sap_packet(const std::string& origin_ip,
                                                     uint16_t msg_id_hash,
                                                     const std::string& sdp,
                                                     bool is_deletion) {
    std::vector<uint8_t> pkt;
    pkt.reserve(8 + 16 + sdp.size());

    // Header byte 0: Version=1 (0x20), A=0 (IPv4), R=0, T=deletion (0x04), E=0, C=0
    uint8_t flags = 0x20 | (is_deletion ? 0x04 : 0x00);
    pkt.push_back(flags);
    pkt.push_back(0x00); // auth length
    pkt.push_back(static_cast<uint8_t>((msg_id_hash >> 8) & 0xFF));
    pkt.push_back(static_cast<uint8_t>(msg_id_hash & 0xFF));

    in_addr addr{};
    ::inet_pton(AF_INET, origin_ip.c_str(), &addr);
    const uint8_t* ip_bytes = reinterpret_cast<const uint8_t*>(&addr.s_addr);
    pkt.insert(pkt.end(), ip_bytes, ip_bytes + 4);

    const char* mime = "application/sdp";
    pkt.insert(pkt.end(), mime, mime + std::strlen(mime) + 1); // null-terminated
    pkt.insert(pkt.end(), sdp.begin(), sdp.end());
    return pkt;
}

bool SapSdpManager::parse_sap_packet(const uint8_t* data, size_t len, SapPacket& out) {
    if (len < 8) return false;
    uint8_t ver = (data[0] >> 5) & 0x07;
    if (ver != 1) return false;
    bool is_ipv6 = (data[0] & 0x10) != 0;
    out.is_deletion = (data[0] & 0x04) != 0;
    bool encrypted = (data[0] & 0x02) != 0;
    bool compressed = (data[0] & 0x01) != 0;
    if (is_ipv6 || encrypted || compressed) return false;

    uint8_t auth_len = data[1];
    out.msg_id_hash = static_cast<uint16_t>((uint16_t(data[2]) << 8) | uint16_t(data[3]));

    char ip_buf[INET_ADDRSTRLEN]{};
    ::inet_ntop(AF_INET, data + 4, ip_buf, sizeof(ip_buf));
    out.origin_ip = ip_buf;

    size_t offset = 8 + static_cast<size_t>(auth_len) * 4;
    if (offset >= len) return false;

    // Optional MIME type string ("application/sdp\0")
    if (data[offset] != 'v') {
        const void* nul = std::memchr(data + offset, '\0', len - offset);
        if (!nul) return false;
        offset = static_cast<const uint8_t*>(nul) - data + 1;
    }
    if (offset >= len) return false;

    out.sdp_text.assign(reinterpret_cast<const char*>(data + offset), len - offset);
    return true;
}

bool SapSdpManager::start(const std::string& iface_ip, StreamCallback on_stream_change) {
    stop();
    iface_ip_ = iface_ip;
    callback_ = std::move(on_stream_change);

    if (!recv_sock_.open_udp() || !recv_sock_.bind_any(kSapPort, true) ||
        !recv_sock_.join_multicast(kSapMulticastIp, iface_ip_) ||
        !recv_sock_.set_recv_timeout_ms(250)) {
        recv_sock_.close();
        return false;
    }

    if (!send_sock_.open_udp()) {
        recv_sock_.close();
        return false;
    }
    send_sock_.set_multicast_interface(iface_ip_);
    send_sock_.set_multicast_ttl(1);
    send_sock_.set_multicast_loop(true);

    running_ = true;
    recv_thread_ = std::thread(&SapSdpManager::recv_loop, this);
    announce_thread_ = std::thread(&SapSdpManager::announce_loop, this);
    return true;
}

void SapSdpManager::stop() {
    if (running_) {
        send_announcements(true);
    }
    running_ = false;
    recv_sock_.close();
    send_sock_.close();
    if (recv_thread_.joinable()) recv_thread_.join();
    if (announce_thread_.joinable()) announce_thread_.join();
}

void SapSdpManager::set_local_streams(const std::vector<Aes67StreamInfo>& streams) {
    {
        std::lock_guard<std::mutex> lk(mu_);
        local_streams_ = streams;
    }
    if (running_) {
        send_announcements(false);
    }
}

std::vector<Aes67StreamInfo> SapSdpManager::discovered_streams() const {
    std::lock_guard<std::mutex> lk(mu_);
    std::vector<Aes67StreamInfo> out;
    out.reserve(remote_streams_.size());
    for (const auto& kv : remote_streams_) {
        out.push_back(kv.second);
    }
    return out;
}

void SapSdpManager::handle_sap_datagram(const uint8_t* data, size_t len, uint64_t now_ms) {
    SapPacket sap;
    if (!parse_sap_packet(data, len, sap)) return;
    Aes67StreamInfo info;
    if (!parse_sdp(sap.sdp_text, info)) return;
    info.last_seen_ms = now_ms;

    bool notify = false;
    bool removed = sap.is_deletion;
    {
        std::lock_guard<std::mutex> lk(mu_);
        // Check if this matches one of our own announced streams
        for (const auto& ls : local_streams_) {
            if (ls.multicast_ip == info.multicast_ip && ls.rtp_port == info.rtp_port && ls.origin_ip == info.origin_ip) {
                info.is_local = true;
                break;
            }
        }
        if (sap.is_deletion) {
            notify = (remote_streams_.erase(info.id) > 0);
        } else {
            notify = (remote_streams_.find(info.id) == remote_streams_.end());
            remote_streams_[info.id] = info;
        }
    }

    if (notify && callback_) {
        callback_(info, removed);
    }
}

void SapSdpManager::recv_loop() {
    uint8_t buf[4096]{};
    while (running_) {
        int n = recv_sock_.recv_from(buf, sizeof(buf));
        if (n > 0) {
            handle_sap_datagram(buf, static_cast<size_t>(n), steady_clock_ms());
        }
    }
}

void SapSdpManager::send_announcements(bool deletion) {
    std::vector<Aes67StreamInfo> copy;
    {
        std::lock_guard<std::mutex> lk(mu_);
        copy = local_streams_;
    }
    for (size_t i = 0; i < copy.size(); ++i) {
        const auto& s = copy[i];
        uint64_t sess_id = 1000 + i;
        std::string sdp = build_sdp(s, sess_id);
        uint16_t hash = fnv1a_16(s.session_name + s.multicast_ip + std::to_string(s.rtp_port));
        auto pkt = build_sap_packet(s.origin_ip, hash, sdp, deletion);
        send_sock_.send_to(pkt.data(), pkt.size(), kSapMulticastIp, kSapPort);
    }
}

void SapSdpManager::announce_loop() {
    while (running_) {
        send_announcements(false);
        // Prune stale streams (> 30 seconds without SAP refresh = ~3 missed 10s announcements)
        uint64_t now = steady_clock_ms();
        std::vector<Aes67StreamInfo> expired;
        {
            std::lock_guard<std::mutex> lk(mu_);
            for (auto it = remote_streams_.begin(); it != remote_streams_.end();) {
                if (now - it->second.last_seen_ms > 30000ULL) {
                    expired.push_back(it->second);
                    it = remote_streams_.erase(it);
                } else {
                    ++it;
                }
            }
        }
        if (callback_) {
            for (const auto& ex : expired) callback_(ex, true);
        }

        // AES67/SAP typical announcement interval (~10s for responsive discovery)
        for (int i = 0; i < 40 && running_; ++i) {
            std::this_thread::sleep_for(std::chrono::milliseconds(250));
        }
    }
}

} // namespace dvs


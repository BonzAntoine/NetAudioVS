#include "dvs/shm_bridge.hpp"

#include <algorithm>
#include <cstdlib>
#include <cstring>

#ifdef _WIN32
  #include <windows.h>
#else
  #include <fcntl.h>
  #include <sys/mman.h>
  #include <sys/stat.h>
  #include <unistd.h>
#endif

namespace dvs {
namespace {
constexpr size_t kRingHeaderBytes = 1024;

std::string effective_shm_base() {
#ifdef _WIN32
    char buf[128]{};
    const DWORD n = ::GetEnvironmentVariableA("NETAUDIOVS_SHM_NAME", buf, sizeof(buf));
    if (n > 0 && n < sizeof(buf)) return std::string(buf, n);
#else
    if (const char* env = std::getenv("NETAUDIOVS_SHM_NAME"); env && env[0]) return env;
#endif
    return "NetAudioVSShmV1";
}
} // namespace

std::string ShmBridge::object_name(const std::string& base, bool global) {
#ifdef _WIN32
    return std::string(global ? "Global\\" : "Local\\") + base;
#else
    (void)global;
    return "/" + base;
#endif
}


size_t ShmBridge::bytes_needed(uint32_t capacity_frames, uint16_t tx_channels, uint16_t rx_channels) {
    return kRingHeaderBytes + (static_cast<size_t>(capacity_frames) *
        (static_cast<size_t>(tx_channels) + rx_channels) * sizeof(float));
}

ShmBridge::~ShmBridge() { detach(); }

float* ShmBridge::tx_ring() {
    return reinterpret_cast<float*>(static_cast<char*>(base_) + kRingHeaderBytes);
}

float* ShmBridge::rx_ring() {
    const size_t n = static_cast<size_t>(header()->capacity_frames) * header()->tx_channels;
    return reinterpret_cast<float*>(static_cast<char*>(base_) + kRingHeaderBytes + n * sizeof(float));
}

uint32_t ShmBridge::sample_rate() const { return base_ ? header()->sample_rate : 0; }
uint16_t ShmBridge::tx_channels() const { return base_ ? header()->tx_channels : 0; }
uint16_t ShmBridge::rx_channels() const { return base_ ? header()->rx_channels : 0; }
uint32_t ShmBridge::capacity_frames() const { return base_ ? header()->capacity_frames : 0; }
uint64_t ShmBridge::session_id() const { return base_ ? header()->session_id : 0; }

uint32_t ShmBridge::tx_buffered_frames() const {
    if (!is_open()) return 0;
    const Header* h = header();
    const uint64_t w = h->tx_write.load(std::memory_order_acquire);
    const uint64_t r = h->tx_read.load(std::memory_order_relaxed);
    return (w >= r) ? static_cast<uint32_t>(std::min<uint64_t>(w - r, h->capacity_frames)) : 0;
}

uint32_t ShmBridge::rx_buffered_frames() const {
    if (!is_open()) return 0;
    const Header* h = header();
    const uint64_t w = h->rx_write.load(std::memory_order_acquire);
    const uint64_t r = h->rx_read.load(std::memory_order_relaxed);
    return (w >= r) ? static_cast<uint32_t>(std::min<uint64_t>(w - r, h->capacity_frames)) : 0;
}

void ShmBridge::init_header(uint32_t sample_rate, uint16_t tx_channels, uint16_t rx_channels,
                            uint32_t latency_ms, uint32_t capacity) {
    // Scalar fields and atomics are initialized individually; memset on live atomics is UB.
    Header* h = header();
    h->magic = kMagic;
    h->version = kVersion;
    h->sample_rate = sample_rate;
    h->capacity_frames = capacity;
    h->latency_ms = latency_ms;
    h->tx_channels = tx_channels;
    h->rx_channels = rx_channels;
    h->tx_write.store(0);
    h->tx_read.store(0);
    h->rx_write.store(0);
    h->rx_read.store(0);
    h->tx_underruns.store(0);
    h->rx_overruns.store(0);
    h->daemon_heartbeat_ms.store(0);
    h->driver_heartbeat_ms.store(0);
    static std::atomic<uint64_t> seq{1};
    const uint64_t sid = steady_clock_ns() ^ (seq.fetch_add(1, std::memory_order_relaxed) << 40);
    h->session_id = sid ? sid : 1ULL;
    const size_t samples = static_cast<size_t>(capacity) * (tx_channels + rx_channels);
    std::memset(static_cast<void*>(tx_ring()), 0, samples * sizeof(float));
}

#ifdef _WIN32
bool ShmBridge::create(uint32_t sample_rate, uint16_t tx_channels, uint16_t rx_channels,
                       uint32_t latency_ms, bool global) {
    detach();
    if (sample_rate == 0 || tx_channels == 0 || rx_channels == 0) return false;
    const uint32_t capacity =
        static_cast<uint32_t>(static_cast<uint64_t>(sample_rate) * kRingCapacityMs / 1000);
    const size_t bytes = bytes_needed(capacity, tx_channels, rx_channels);
    name_ = object_name(effective_shm_base(), global);

    HANDLE hMap = ::CreateFileMappingA(INVALID_HANDLE_VALUE, nullptr, PAGE_READWRITE,
                                       0, static_cast<DWORD>(bytes), name_.c_str());
    if (hMap == nullptr) return false;
    void* p = ::MapViewOfFile(hMap, FILE_MAP_ALL_ACCESS, 0, 0, bytes);
    if (p == nullptr) {
        ::CloseHandle(hMap);
        return false;
    }
    base_ = p;
    mapped_bytes_ = bytes;
    creator_ = true;
    win_handle_ = static_cast<void*>(hMap);
    init_header(sample_rate, tx_channels, rx_channels, latency_ms, capacity);
    return true;
}

bool ShmBridge::attach(bool global) {
    detach();
    name_ = object_name(effective_shm_base(), global);
    HANDLE hMap = ::OpenFileMappingA(FILE_MAP_ALL_ACCESS, FALSE, name_.c_str());
    if (hMap == nullptr) return false;
    void* p = ::MapViewOfFile(hMap, FILE_MAP_ALL_ACCESS, 0, 0, 0);
    if (p == nullptr) {
        ::CloseHandle(hMap);
        return false;
    }
    MEMORY_BASIC_INFORMATION mbi{};
    if (::VirtualQuery(p, &mbi, sizeof(mbi)) == 0 || mbi.RegionSize < sizeof(Header)) {
        ::UnmapViewOfFile(p);
        ::CloseHandle(hMap);
        return false;
    }
    base_ = p;
    mapped_bytes_ = mbi.RegionSize;
    creator_ = false;
    win_handle_ = static_cast<void*>(hMap);
    if (header()->magic != kMagic || header()->version != kVersion) {
        detach();
        return false;
    }
    return true;
}


void ShmBridge::detach() {
    if (base_ != nullptr) {
        ::UnmapViewOfFile(base_);
        base_ = nullptr;
    }
    if (win_handle_ != nullptr) {
        ::CloseHandle(static_cast<HANDLE>(win_handle_));
        win_handle_ = nullptr;
    }
    creator_ = false;
    mapped_bytes_ = 0;
}
#else
bool ShmBridge::create(uint32_t sample_rate, uint16_t tx_channels, uint16_t rx_channels,
                       uint32_t latency_ms, bool global) {
    (void)global;
    detach();
    if (sample_rate == 0 || tx_channels == 0 || rx_channels == 0) return false;
    const uint32_t capacity =
        static_cast<uint32_t>(static_cast<uint64_t>(sample_rate) * kRingCapacityMs / 1000);
    const size_t bytes = bytes_needed(capacity, tx_channels, rx_channels);
    name_ = object_name(effective_shm_base(), false);
    ::shm_unlink(name_.c_str());
    const int fd = ::shm_open(name_.c_str(), O_CREAT | O_EXCL | O_RDWR, 0666);
    if (fd < 0) return false;
    if (::ftruncate(fd, static_cast<off_t>(bytes)) != 0) {
        ::close(fd);
        ::shm_unlink(name_.c_str());
        return false;
    }
    // coreaudiod runs as _coreaudiod while the daemon runs as the login user: both need rw.
    ::fchmod(fd, 0666);
    void* p = ::mmap(nullptr, bytes, PROT_READ | PROT_WRITE, MAP_SHARED, fd, 0);
    if (p == MAP_FAILED) {
        ::close(fd);
        ::shm_unlink(name_.c_str());
        return false;
    }
    base_ = p;
    mapped_bytes_ = bytes;
    creator_ = true;
    fd_ = fd;
    init_header(sample_rate, tx_channels, rx_channels, latency_ms, capacity);
    return true;
}

bool ShmBridge::attach(bool global) {
    (void)global;
    detach();
    name_ = object_name(effective_shm_base(), false);
    const int fd = ::shm_open(name_.c_str(), O_RDWR, 0666);
    if (fd < 0) return false;
    struct stat st {};
    if (::fstat(fd, &st) != 0 || static_cast<size_t>(st.st_size) < sizeof(Header)) {
        ::close(fd);
        return false;
    }
    void* p = ::mmap(nullptr, static_cast<size_t>(st.st_size), PROT_READ | PROT_WRITE, MAP_SHARED, fd, 0);
    if (p == MAP_FAILED) {
        ::close(fd);
        return false;
    }
    base_ = p;
    mapped_bytes_ = static_cast<size_t>(st.st_size);
    creator_ = false;
    fd_ = fd;
    if (header()->magic != kMagic || header()->version != kVersion) {
        detach();
        return false;
    }
    return true;
}

void ShmBridge::detach() {
    if (base_ != nullptr) {
        ::munmap(base_, mapped_bytes_);
        base_ = nullptr;
    }
    if (fd_ != -1) {
        ::close(fd_);
        fd_ = -1;
    }
    if (creator_ && !name_.empty()) {
        ::shm_unlink(name_.c_str());
    }
    creator_ = false;
    mapped_bytes_ = 0;
}
#endif

void ShmBridge::ring_write(float* ring, uint16_t channels, std::atomic<uint64_t>& write_pos,
                           std::atomic<uint64_t>& read_pos, std::atomic<uint64_t>& overruns,
                           const float* interleaved, uint32_t frames) {
    const uint32_t capacity = header()->capacity_frames;
    if (ring == nullptr || channels == 0 || capacity == 0 || interleaved == nullptr || frames == 0) return;
    if (frames > capacity) frames = capacity;

    uint64_t w = write_pos.load(std::memory_order_relaxed);
    const uint64_t r = read_pos.load(std::memory_order_acquire);
    const uint64_t buffered = (w >= r) ? (w - r) : 0;

    // Writer never blocks: drop the oldest frames so latency cannot grow without bound.
    if (buffered + frames > capacity) {
        const uint64_t drop = buffered + frames - capacity;
        read_pos.fetch_add(drop, std::memory_order_release);
        overruns.fetch_add(drop, std::memory_order_relaxed);
    }

    for (uint32_t f = 0; f < frames; ++f) {
        const size_t dst = static_cast<size_t>(w % capacity) * channels;
        std::memcpy(ring + dst, interleaved + static_cast<size_t>(f) * channels,
                    sizeof(float) * channels);
        ++w;
    }
    write_pos.store(w, std::memory_order_release);
}

uint32_t ShmBridge::ring_read(float* ring, uint16_t channels, std::atomic<uint64_t>& write_pos,
                              std::atomic<uint64_t>& read_pos, std::atomic<uint64_t>& underruns,
                              float* out_interleaved, uint32_t frames) {
    const uint32_t capacity = header()->capacity_frames;
    const size_t total = static_cast<size_t>(frames) * channels;
    if (ring == nullptr || out_interleaved == nullptr || channels == 0 || capacity == 0) {
        if (out_interleaved != nullptr) std::fill_n(out_interleaved, total, 0.0f);
        return 0;
    }

    const uint64_t w = write_pos.load(std::memory_order_acquire);
    uint64_t r = read_pos.load(std::memory_order_relaxed);
    const uint64_t buffered = (w >= r) ? (w - r) : 0;
    const uint32_t available = static_cast<uint32_t>(std::min<uint64_t>(buffered, frames));

    for (uint32_t f = 0; f < available; ++f) {
        const size_t src = static_cast<size_t>(r % capacity) * channels;
        std::memcpy(out_interleaved + static_cast<size_t>(f) * channels, ring + src,
                    sizeof(float) * channels);
        ++r;
    }
    read_pos.store(r, std::memory_order_release);

    if (available < frames) {
        // Starved reader: silence, never stale audio.
        std::fill_n(out_interleaved + static_cast<size_t>(available) * channels,
                    static_cast<size_t>(frames - available) * channels, 0.0f);
        underruns.fetch_add(frames - available, std::memory_order_relaxed);
    }
    return available;
}

void ShmBridge::write_tx(const float* interleaved, uint32_t frames) {
    if (!is_open()) return;
    Header* h = header();
    ring_write(tx_ring(), h->tx_channels, h->tx_write, h->tx_read, h->tx_underruns, interleaved, frames);
}

void ShmBridge::write_rx(const float* interleaved, uint32_t frames) {
    if (!is_open()) return;
    Header* h = header();
    ring_write(rx_ring(), h->rx_channels, h->rx_write, h->rx_read, h->rx_overruns, interleaved, frames);
}

uint32_t ShmBridge::read_tx(float* out_interleaved, uint32_t frames) {
    if (!is_open()) return 0;
    Header* h = header();
    return ring_read(tx_ring(), h->tx_channels, h->tx_write, h->tx_read, h->tx_underruns,
                     out_interleaved, frames);
}

uint32_t ShmBridge::read_rx(float* out_interleaved, uint32_t frames) {
    if (!is_open()) return 0;
    Header* h = header();
    return ring_read(rx_ring(), h->rx_channels, h->rx_write, h->rx_read, h->rx_overruns,
                     out_interleaved, frames);
}

void ShmBridge::note_daemon_heartbeat() {
    if (is_open()) header()->daemon_heartbeat_ms.store(steady_clock_ms(), std::memory_order_relaxed);
}

void ShmBridge::note_driver_heartbeat() {
    if (is_open()) header()->driver_heartbeat_ms.store(steady_clock_ms(), std::memory_order_relaxed);
}

uint64_t ShmBridge::daemon_heartbeat_ms() const {
    return base_ ? header()->daemon_heartbeat_ms.load(std::memory_order_relaxed) : 0;
}

uint64_t ShmBridge::driver_heartbeat_ms() const {
    return base_ ? header()->driver_heartbeat_ms.load(std::memory_order_relaxed) : 0;
}

uint64_t ShmBridge::tx_underruns() const {
    return base_ ? header()->tx_underruns.load(std::memory_order_relaxed) : 0;
}

uint64_t ShmBridge::rx_overruns() const {
    return base_ ? header()->rx_overruns.load(std::memory_order_relaxed) : 0;
}

void ShmBridge::add_tx_underruns(uint64_t n) {
    if (is_open()) header()->tx_underruns.fetch_add(n, std::memory_order_relaxed);
}

void ShmBridge::add_rx_overruns(uint64_t n) {
    if (is_open()) header()->rx_overruns.fetch_add(n, std::memory_order_relaxed);
}

} // namespace dvs

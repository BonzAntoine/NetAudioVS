#include "dvs/wdm_bridge.hpp"

#ifdef _WIN32
#include "dvs/wdm_ioctl.hpp"

#include <algorithm>
#include <cmath>
#include <cstring>

namespace dvs {

namespace {

inline int32_t float_to_q31(float v) {
    if (v > 1.0f) v = 1.0f;
    if (v < -1.0f) v = -1.0f;
    return static_cast<int32_t>(std::llround(static_cast<double>(v) * 2147483647.0));
}

inline float q31_to_float(int32_t v) {
    return static_cast<float>(static_cast<double>(v) / 2147483648.0);
}

} // namespace

WdmBridge::~WdmBridge() { close(); }

bool WdmBridge::open() {
    if (handle_ != nullptr) return true;
    HANDLE h = ::CreateFileA(
        NETAUDIOVS_WDM_USER_PATH,
        GENERIC_READ | GENERIC_WRITE,
        0,
        nullptr,
        OPEN_EXISTING,
        FILE_ATTRIBUTE_NORMAL,
        nullptr);
    if (h == INVALID_HANDLE_VALUE) {
        return false;
    }
    handle_ = static_cast<void*>(h);
    const size_t maxPayload = static_cast<size_t>(NETAUDIOVS_WDM_MAX_FRAMES) *
                              NETAUDIOVS_WDM_MAX_CHANNELS * sizeof(int32_t);
    const size_t maxHeader = std::max(sizeof(NetAudioVSWdmExchangeRequest), sizeof(NetAudioVSWdmExchangeReply));
    ioctl_buf_.resize(maxHeader + maxPayload);
    return true;
}

void WdmBridge::close() {
    if (handle_ != nullptr) {
        ::CloseHandle(static_cast<HANDLE>(handle_));
        handle_ = nullptr;
    }
}

bool WdmBridge::exchange(const float* rx_interleaved,
                         uint32_t rx_frames,
                         uint16_t rx_channels,
                         float* tx_interleaved,
                         uint32_t max_tx_frames,
                         uint16_t tx_channels,
                         uint32_t* tx_frames_out,
                         bool* render_active_out) {
    if (tx_frames_out) *tx_frames_out = 0;
    if (render_active_out) *render_active_out = false;
    if (handle_ == nullptr) return false;

    const uint32_t clampedRxFrames = std::min<uint32_t>(rx_frames, NETAUDIOVS_WDM_MAX_FRAMES);
    const uint16_t clampedRxCh = std::min<uint16_t>(rx_channels, NETAUDIOVS_WDM_MAX_CHANNELS);
    const uint32_t clampedTxFrames = std::min<uint32_t>(max_tx_frames, NETAUDIOVS_WDM_MAX_FRAMES);

    const size_t inBytes = sizeof(NetAudioVSWdmExchangeRequest) +
        static_cast<size_t>(clampedRxFrames) * clampedRxCh * sizeof(int32_t);
    const size_t outCap = sizeof(NetAudioVSWdmExchangeReply) +
        static_cast<size_t>(clampedTxFrames) * NETAUDIOVS_WDM_MAX_CHANNELS * sizeof(int32_t);
    const size_t needed = std::max(inBytes, outCap);
    if (ioctl_buf_.size() < needed) ioctl_buf_.resize(needed);

    auto* req = reinterpret_cast<NetAudioVSWdmExchangeRequest*>(ioctl_buf_.data());
    req->version = NETAUDIOVS_WDM_IOCTL_VERSION;
    req->rx_frames = (rx_interleaved && clampedRxCh > 0) ? clampedRxFrames : 0;
    req->rx_channels = (rx_interleaved && clampedRxCh > 0) ? clampedRxCh : 0;
    req->max_tx_frames = static_cast<unsigned short>(tx_interleaved ? clampedTxFrames : 0);

    if (req->rx_frames > 0 && req->rx_channels > 0) {
        auto* dst = reinterpret_cast<int32_t*>(ioctl_buf_.data() + sizeof(NetAudioVSWdmExchangeRequest));
        for (uint32_t f = 0; f < req->rx_frames; ++f) {
            for (uint16_t c = 0; c < req->rx_channels; ++c) {
                dst[static_cast<size_t>(f) * req->rx_channels + c] =
                    float_to_q31(rx_interleaved[static_cast<size_t>(f) * rx_channels + c]);
            }
        }
    }

    DWORD bytesReturned = 0;
    if (!::DeviceIoControl(
            static_cast<HANDLE>(handle_),
            IOCTL_NETAUDIOVS_EXCHANGE_AUDIO,
            ioctl_buf_.data(),
            static_cast<DWORD>(inBytes),
            ioctl_buf_.data(),
            static_cast<DWORD>(outCap),
            &bytesReturned,
            nullptr)) {
        const DWORD err = ::GetLastError();
        if (err == ERROR_DEVICE_NOT_CONNECTED || err == ERROR_FILE_NOT_FOUND || err == ERROR_INVALID_HANDLE) {
            close();
        }
        return false;
    }

    if (bytesReturned < sizeof(NetAudioVSWdmExchangeReply)) return false;
    const auto* reply = reinterpret_cast<const NetAudioVSWdmExchangeReply*>(ioctl_buf_.data());
    if (render_active_out) *render_active_out = (reply->status.render_active != 0);

    if (tx_interleaved && tx_channels > 0 && reply->tx_frames > 0 && reply->tx_channels > 0) {
        const uint32_t copyFrames = std::min<uint32_t>(reply->tx_frames, max_tx_frames);
        const uint16_t copyCh = std::min<uint16_t>(reply->tx_channels, tx_channels);
        const auto* src = reinterpret_cast<const int32_t*>(
            ioctl_buf_.data() + sizeof(NetAudioVSWdmExchangeReply));
        std::fill_n(tx_interleaved, static_cast<size_t>(max_tx_frames) * tx_channels, 0.0f);
        for (uint32_t f = 0; f < copyFrames; ++f) {
            for (uint16_t c = 0; c < copyCh; ++c) {
                tx_interleaved[static_cast<size_t>(f) * tx_channels + c] =
                    q31_to_float(src[static_cast<size_t>(f) * reply->tx_channels + c]);
            }
        }
        if (tx_frames_out) *tx_frames_out = copyFrames;
    }
    return true;
}

#else

namespace dvs {

WdmBridge::~WdmBridge() { close(); }
bool WdmBridge::open() { return false; }
void WdmBridge::close() {}
bool WdmBridge::exchange(const float*, uint32_t, uint16_t, float*, uint32_t, uint16_t,
                         uint32_t* tx_frames_out, bool* render_active_out) {
    if (tx_frames_out) *tx_frames_out = 0;
    if (render_active_out) *render_active_out = false;
    return false;
}

#endif

} // namespace dvs

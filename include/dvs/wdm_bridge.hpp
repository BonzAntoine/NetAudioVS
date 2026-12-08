#pragma once

#include <cstdint>
#include <vector>

namespace dvs {

// User-space bridge to the Windows WDM WaveRT driver (\\.\NetAudioVSWaveRT).
// On non-Windows platforms this is a lightweight no-op.
class WdmBridge {
public:
    WdmBridge() = default;
    ~WdmBridge();
    WdmBridge(const WdmBridge&) = delete;
    WdmBridge& operator=(const WdmBridge&) = delete;

    bool open();
    void close();
    bool is_open() const { return handle_ != nullptr; }

    // Exchanges audio with the kernel WDM WaveRT ring buffers in a single IOCTL.
    // - `rx_interleaved`: AES67 RX audio to feed into Windows Capture (may be null if rx_frames == 0)
    // - `tx_interleaved`: receives Windows Render audio (may be null if max_tx_frames == 0)
    bool exchange(const float* rx_interleaved,
                  uint32_t rx_frames,
                  uint16_t rx_channels,
                  float* tx_interleaved,
                  uint32_t max_tx_frames,
                  uint16_t tx_channels,
                  uint32_t* tx_frames_out,
                  bool* render_active_out = nullptr);

private:
    void* handle_ = nullptr;
    std::vector<uint8_t> ioctl_buf_;
};

} // namespace dvs

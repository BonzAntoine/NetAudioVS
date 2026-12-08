#pragma once

#include <cstdint>
#include <string>
#include <vector>

namespace dvs {

struct WasapiDeviceInfo {
    std::string id;
    std::string name;
    bool is_capture = false;
    bool is_default = false;
    uint32_t sample_rate = 48000;
    uint16_t channels = 2;
};

struct WasapiConfig {
    // Capture endpoint name/id/"default", or Render endpoint when `in_loopback` is true.
    // Leave empty to disable WASAPI input -> AES67 TX.
    std::string in_device;
    bool in_loopback = false;

    // Render (playback) endpoint name/id/"default".
    // Leave empty to disable AES67 RX -> WASAPI output.
    std::string out_device;

    uint32_t sample_rate = 48000;
    uint16_t tx_channels = 16;
    uint16_t rx_channels = 16;
    uint32_t latency_ms = 10;
};

// Direct Windows WASAPI audio endpoint bridge (Shared Mode + Loopback).
// Allows NetAudioVS to exchange audio with any Windows sound device or desktop audio
// even without installing a kernel WDM driver. On non-Windows platforms this is a no-op.
class WasapiBridge {
public:
    WasapiBridge() = default;
    ~WasapiBridge();
    WasapiBridge(const WasapiBridge&) = delete;
    WasapiBridge& operator=(const WasapiBridge&) = delete;

    static std::vector<WasapiDeviceInfo> list_devices();

    bool start(const WasapiConfig& config, std::string* error = nullptr);
    void stop();

    bool is_active() const;
    bool has_input() const;
    bool has_output() const;
    bool in_is_netaudiovs() const;
    bool out_is_netaudiovs() const;
    bool feedback_prevented() const;
    bool self_input_prevented() const;
    std::string resolved_in_id() const;
    std::string resolved_out_id() const;

    // Engine TX pull: reads interleaved float32 (`tx_channels` per frame) captured from WASAPI.
    uint32_t read_tx(float* out_interleaved, uint32_t frames);
    // Engine RX push: queues interleaved float32 (`rx_channels` per frame) to WASAPI playback.
    void write_rx(const float* in_interleaved, uint32_t frames);

private:
#ifdef _WIN32
    struct Impl;
    Impl* impl_ = nullptr;
#endif
};

} // namespace dvs

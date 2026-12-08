#include "dvs/wasapi_bridge.hpp"

#include <cassert>
#include <cstdio>
#include <string>
#include <vector>

int main() {
    // 1. Device enumeration must never crash and each returned entry must have valid metadata.
    const auto devices = dvs::WasapiBridge::list_devices();
    std::printf("WASAPI endpoints discovered: %zu\n", devices.size());
    for (const auto& dev : devices) {
        assert(!dev.id.empty());
        assert(!dev.name.empty());
        assert(dev.sample_rate > 0);
        assert(dev.channels > 0);
    }

    // 2. Starting with empty endpoints must fail cleanly without leaving active state.
    dvs::WasapiBridge bridge;
    assert(!bridge.is_active());
    assert(!bridge.has_input());
    assert(!bridge.has_output());

    std::string err;
    dvs::WasapiConfig empty_cfg;
    const bool empty_ok = bridge.start(empty_cfg, &err);
    assert(!empty_ok);
    assert(!err.empty());
    assert(!bridge.is_active());

    // 3. Starting with a nonexistent device name/id must fail cleanly.
    err.clear();
    dvs::WasapiConfig bad_cfg;
    bad_cfg.in_device = "netaudiovs_nonexistent_device_99999";
    bad_cfg.sample_rate = 48000;
    bad_cfg.tx_channels = 2;
    bad_cfg.rx_channels = 2;
    const bool bad_ok = bridge.start(bad_cfg, &err);
    assert(!bad_ok);
    assert(!err.empty());
    assert(!bridge.is_active());
    assert(!bridge.has_input());
    assert(!bridge.has_output());

    // 4. Starting with NetAudioVS WDM endpoint must suppress RX->TX feedback loops automatically.
    const bool has_netaudiovs_out = [&]() {
        for (const auto& d : devices) {
            if (!d.is_capture && d.name.find("NetAudioVS") != std::string::npos) return true;
        }
        return false;
    }();
    if (has_netaudiovs_out) {
        dvs::WasapiBridge guard_bridge;
        dvs::WasapiConfig guard_cfg;
        guard_cfg.out_device = "NetAudioVS";
        guard_cfg.sample_rate = 48000;
        guard_cfg.tx_channels = 8;
        guard_cfg.rx_channels = 8;
        assert(guard_bridge.start(guard_cfg, &err));
        assert(guard_bridge.out_is_netaudiovs());
        assert(guard_bridge.feedback_prevented());
        assert(!guard_bridge.has_output());
        guard_bridge.stop();
    }

    // 5. Safe no-op calls when stopped / inactive.
    float buf[64]{};
    assert(bridge.read_tx(buf, 16) == 0);
    bridge.write_rx(buf, 16);
    bridge.stop();
    bridge.stop();

    std::printf("test_wasapi_bridge: PASSED\n");
    return 0;
}

#include "dvs/wdm_bridge.hpp"
#include "dvs/wdm_ioctl.hpp"

#include <cassert>
#include <cstdio>

int main() {
    static_assert(NETAUDIOVS_WDM_IOCTL_VERSION == 1U, "Unexpected IOCTL version");
    static_assert(NETAUDIOVS_WDM_MAX_CHANNELS == 16U, "Unexpected max channels");
    static_assert(NETAUDIOVS_WDM_MAX_FRAMES == 512U, "Unexpected max frames");
    static_assert(sizeof(NetAudioVSWdmStatus) >= 32, "Status struct unexpected size");
    static_assert(sizeof(NetAudioVSWdmExchangeRequest) == 12, "Request struct size mismatch");

    assert(IOCTL_NETAUDIOVS_GET_STATUS != IOCTL_NETAUDIOVS_EXCHANGE_AUDIO);

    dvs::WdmBridge bridge;
    if (!bridge.open()) {
        // Expected when the kernel WDM driver is not installed on the build machine.
        float buf[48 * 2]{};
        uint32_t tx_frames = 99;
        bool active = true;
        assert(!bridge.exchange(buf, 48, 2, buf, 48, 2, &tx_frames, &active));
        assert(tx_frames == 0);
        assert(!active);
        std::puts("test_wdm_contract: passed (driver offline path verified)");
    } else {
        float rx[48 * 2]{};
        float tx[48 * 2]{};
        uint32_t tx_frames = 0;
        bool active = false;
        assert(bridge.exchange(rx, 48, 2, tx, 48, 2, &tx_frames, &active));
        bridge.close();
        std::puts("test_wdm_contract: passed (live WDM device verified)");
    }
    return 0;
}

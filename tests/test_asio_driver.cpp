// In-process check for the Windows ASIO driver DLL: loads it, drives the COM
// interface and verifies audio actually flows through ShmBridge both ways.
#include "dvs/shm_bridge.hpp"

#include <windows.h>
#include <objbase.h>

#include "asiosys.h"
#include "asio.h"
#include "iasiodrv.h"

#include <atomic>
#include <cstdio>
#include <cstdlib>
#include <cstring>
#include <thread>
#include <vector>

namespace {

int g_failures = 0;

#define CHECK(cond)                                                             \
    do {                                                                        \
        if (!(cond)) {                                                          \
            std::fprintf(stderr, "FAIL %s:%d  %s\n", __FILE__, __LINE__, #cond); \
            ++g_failures;                                                       \
        }                                                                       \
    } while (0)

constexpr long kChannels = 2;
constexpr long kFrames = 256;

std::atomic<int> g_switches{0};
std::vector<int32_t> g_host_input;   // captured inside bufferSwitch (stable at that point)
long g_last_index = 0;
// Host input buffers for channel 0: ASIO gives two separate halves.
const int32_t* volatile g_input_buf0 = nullptr;
const int32_t* volatile g_input_buf1 = nullptr;

void capture_input(long index) {
    const int32_t* buf = index ? g_input_buf1 : g_input_buf0;
    if (!buf) return;
    // ASIO guarantees input[index] is the buffer to read during this callback.
    for (long f = 0; f < kFrames; ++f) {
        if (buf[f] != 0) {
            g_host_input.assign(buf, buf + kFrames);
            return;
        }
    }
}

void on_buffer_switch(long index, ASIOBool) {
    g_last_index = index;
    ++g_switches;
    capture_input(index);
}

ASIOTime* on_buffer_switch_time(ASIOTime*, long index, ASIOBool) {
    g_last_index = index;
    ++g_switches;
    capture_input(index);
    return nullptr;
}

long on_asio_message(long selector, long, void*, double*) {
    // Decline time-info mode so the driver uses the plain bufferSwitch path.
    if (selector == kAsioSupportsTimeInfo) return 0;
    if (selector == kAsioEngineVersion) return 2;
    return 0;
}

using DllGetClassObjectFn = HRESULT(__stdcall*)(REFCLSID, REFIID, LPVOID*);

// {6F2A9C41-3D5B-4E7A-8C19-2B4E6D8A0F31}
const CLSID kDriverClsid = {
    0x6f2a9c41, 0x3d5b, 0x4e7a, {0x8c, 0x19, 0x2b, 0x4e, 0x6d, 0x8a, 0x0f, 0x31}};

} // namespace

int main(int argc, char** argv) {
    if (argc < 2) {
        std::fprintf(stderr, "usage: test_asio_driver <NetAudioVS_ASIO.dll>\n");
        return 2;
    }
    ::_putenv_s("NETAUDIOVS_SHM_NAME", "NetAudioVSShmTestAsio");

    // Stand in for the daemon: create the shared segment the driver attaches to.
    dvs::ShmBridge daemon;
    CHECK(daemon.create(48000, kChannels, kChannels, 4));

    HMODULE dll = ::LoadLibraryA(argv[1]);
    CHECK(dll != nullptr);
    if (!dll) return 1;

    auto get_class_object =
        reinterpret_cast<DllGetClassObjectFn>(::GetProcAddress(dll, "DllGetClassObject"));
    CHECK(get_class_object != nullptr);
    if (!get_class_object) return 1;

    IClassFactory* factory = nullptr;
    CHECK(SUCCEEDED(get_class_object(kDriverClsid, IID_IClassFactory,
                                     reinterpret_cast<void**>(&factory))));
    CHECK(factory != nullptr);
    if (!factory) return 1;

    void* raw = nullptr;
    CHECK(SUCCEEDED(factory->CreateInstance(nullptr, kDriverClsid, &raw)));
    auto* asio = static_cast<IASIO*>(raw);
    CHECK(asio != nullptr);
    if (!asio) return 1;

    CHECK(asio->init(nullptr) == ASIOTrue);

    long inputs = 0, outputs = 0;
    CHECK(asio->getChannels(&inputs, &outputs) == ASE_OK);
    CHECK(inputs == kChannels);
    CHECK(outputs == kChannels);

    ASIOBufferInfo infos[4]{};
    for (long ch = 0; ch < kChannels; ++ch) {
        infos[ch].isInput = ASIOFalse;
        infos[ch].channelNum = ch;
    }
    for (long ch = 0; ch < kChannels; ++ch) {
        infos[kChannels + ch].isInput = ASIOTrue;
        infos[kChannels + ch].channelNum = ch;
    }

    ASIOCallbacks callbacks{};
    callbacks.bufferSwitch = on_buffer_switch;
    callbacks.sampleRateDidChange = nullptr;
    callbacks.asioMessage = on_asio_message;
    callbacks.bufferSwitchTimeInfo = on_buffer_switch_time;

    CHECK(asio->createBuffers(infos, 2 * kChannels, kFrames, &callbacks) == ASE_OK);
    for (long ch = 0; ch < 2 * kChannels; ++ch) {
        CHECK(infos[ch].buffers[0] != nullptr);
        CHECK(infos[ch].buffers[1] != nullptr);
    }

    // Pre-fill host output with a ramp the daemon should receive.
    for (long ch = 0; ch < kChannels; ++ch) {
        auto* b0 = static_cast<int32_t*>(infos[ch].buffers[0]);
        auto* b1 = static_cast<int32_t*>(infos[ch].buffers[1]);
        for (long f = 0; f < kFrames; ++f) {
            b0[f] = 1 << 20;
            b1[f] = 1 << 20;
        }
    }

    CHECK(asio->start() == ASE_OK);
    // Double start() must be a safe no-op.
    CHECK(asio->start() == ASE_OK);
    for (int i = 0; i < 100 && g_switches.load() < 4; ++i)
        std::this_thread::sleep_for(std::chrono::milliseconds(10));
    CHECK(g_switches.load() >= 4);

    // Driver -> daemon direction.
    std::vector<float> pulled(static_cast<size_t>(kChannels) * kFrames, 0.0f);
    uint32_t got = 0;
    for (int i = 0; i < 50 && got == 0; ++i) {
        got = daemon.read_tx(pulled.data(), kFrames);
        if (got == 0) std::this_thread::sleep_for(std::chrono::milliseconds(5));
    }
    CHECK(got > 0);
    CHECK(pulled[0] > 0.0f);

    // Daemon -> driver direction: keep feeding RX like the real daemon does.
    g_input_buf0 = static_cast<const int32_t*>(infos[kChannels].buffers[0]);
    g_input_buf1 = static_cast<const int32_t*>(infos[kChannels].buffers[1]);
    std::vector<float> outgoing(static_cast<size_t>(kChannels) * kFrames, 0.25f);
    for (int i = 0; i < 100 && g_host_input.empty(); ++i) {
        daemon.write_rx(outgoing.data(), kFrames);
        std::this_thread::sleep_for(std::chrono::milliseconds(5));
    }
    g_input_buf0 = nullptr;
    g_input_buf1 = nullptr;

    CHECK(!g_host_input.empty());
    if (!g_host_input.empty()) {
        bool any_non_zero = false;
        for (int32_t v : g_host_input) any_non_zero = any_non_zero || v != 0;
        CHECK(any_non_zero);
    }

    // disposeBuffers() while running must stop the timer safely before tearing down callbacks.
    CHECK(asio->disposeBuffers() == ASE_OK);
    CHECK(asio->stop() == ASE_OK);

    // Restarting daemon with updated channel counts must be reflected on getChannels().
    CHECK(daemon.create(48000, 4, 4, 4));
    long new_in = 0, new_out = 0;
    CHECK(asio->getChannels(&new_in, &new_out) == ASE_OK);
    CHECK(new_in == 4 && new_out == 4);
    asio->Release();
    factory->Release();
    ::FreeLibrary(dll);
    daemon.detach();

    if (g_failures == 0) std::printf("test_asio_driver: all checks passed\n");
    return g_failures == 0 ? 0 : 1;
}

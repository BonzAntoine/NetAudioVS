// NetAudioVS ASIO driver (Windows, user-space COM DLL).
//
// Bridges a DAW to the NetAudioVS daemon through the shared-memory ring buffer:
//   host output buffers -> ShmBridge TX ring -> daemon -> AES67 network
//   AES67 network -> daemon -> ShmBridge RX ring -> host input buffers
//
// Only the ASIO SDK headers (asio.h / iasiodrv.h) are used; the SDK sources are
// not redistributed here. See docs/PLATFORM_WINDOWS.md for the SDK path setup.
#include "dvs/shm_bridge.hpp"

#include <windows.h>
#include <mmsystem.h>
#include <objbase.h>

#include "asiosys.h"
#include "asio.h"
#include "iasiodrv.h"

#include <atomic>
#include <chrono>
#include <cmath>
#include <cstdio>
#include <cstring>
#include <string>
#include <thread>
#include <vector>


namespace {

// {6F2A9C41-3D5B-4E7A-8C19-2B4E6D8A0F31}
constexpr CLSID kClsidAsioDriver = {
    0x6f2a9c41, 0x3d5b, 0x4e7a, {0x8c, 0x19, 0x2b, 0x4e, 0x6d, 0x8a, 0x0f, 0x31}};
// The ASIO SDK ships no IID for IASIO; hosts look the driver up by this GUID
// through HKLM\SOFTWARE\ASIO\<name>\CLSID.
constexpr CLSID kIidAsioDriver = {
    0x6f2a9c41, 0x3d5b, 0x4e7a, {0x8c, 0x19, 0x2b, 0x4e, 0x6d, 0x8a, 0x0f, 0x31}};
constexpr char kDriverName[] = "NetAudioVS ASIO";
HINSTANCE g_module = nullptr;


constexpr long kDefaultChannels = 16;
constexpr long kMinBufferSize = 64;
constexpr long kMaxBufferSize = 4096;
constexpr long kPreferredBufferSize = 512;

inline float int32_to_float(int32_t v) {
    return static_cast<float>(static_cast<double>(v) / 2147483648.0);
}

inline int32_t float_to_int32(float v) {
    if (v > 1.0f) v = 1.0f;
    if (v < -1.0f) v = -1.0f;
    return static_cast<int32_t>(std::llround(static_cast<double>(v) * 2147483647.0));
}

class NetAudioVSAsioDriver : public IASIO {
public:
    NetAudioVSAsioDriver() = default;
    ~NetAudioVSAsioDriver() { disposeBuffers(); }

    HRESULT STDMETHODCALLTYPE QueryInterface(REFIID riid, void** ppv) override {
        if (!ppv) return E_POINTER;
        if (riid == IID_IUnknown || riid == kIidAsioDriver) {
            *ppv = static_cast<IASIO*>(this);
            AddRef();
            return S_OK;
        }
        *ppv = nullptr;
        return E_NOINTERFACE;
    }
    ULONG STDMETHODCALLTYPE AddRef() override { return ++ref_count_; }
    ULONG STDMETHODCALLTYPE Release() override {
        const ULONG count = --ref_count_;
        if (count == 0) delete this;
        return count;
    }

    ASIOBool init(void* sys_ref) override;
    void getDriverName(char* name) override;
    long getDriverVersion() override;
    void getErrorMessage(char* string) override;
    ASIOError start() override;
    ASIOError stop() override;
    ASIOError getChannels(long* num_input_channels, long* num_output_channels) override;
    ASIOError getLatencies(long* input_latency, long* output_latency) override;
    ASIOError getBufferSize(long* min_size, long* max_size, long* preferred_size,
                            long* granularity) override;
    ASIOError canSampleRate(ASIOSampleRate sample_rate) override;
    ASIOError getSampleRate(ASIOSampleRate* sample_rate) override;
    ASIOError setSampleRate(ASIOSampleRate sample_rate) override;
    ASIOError getClockSources(ASIOClockSource* clocks, long* num_sources) override;
    ASIOError setClockSource(long reference) override;
    ASIOError getSamplePosition(ASIOSamples* s_pos, ASIOTimeStamp* t_stamp) override;
    ASIOError getChannelInfo(ASIOChannelInfo* info) override;
    ASIOError createBuffers(ASIOBufferInfo* buffer_infos, long num_channels, long buffer_size,
                            ASIOCallbacks* callbacks) override;
    ASIOError disposeBuffers() override;
    ASIOError controlPanel() override;
    ASIOError future(long selector, void* opt) override;
    ASIOError outputReady() override;

private:
    void timer_loop();
    void handle_buffer_switch(long index);
    void connect_shm(bool refresh = false);

    ULONG ref_count_ = 1;
    std::string error_message_ = "NetAudioVS ASIO: not initialised";
    std::string driver_name_ = kDriverName;

    dvs::ShmBridge shm_;
    bool shm_connected_ = false;
    uint64_t shm_session_id_ = 0;

    long input_channels_ = kDefaultChannels;
    long output_channels_ = kDefaultChannels;
    long buffer_size_ = kPreferredBufferSize;
    double sample_rate_ = 48000.0;

    ASIOCallbacks* callbacks_ = nullptr;
    bool time_info_mode_ = false;
    bool started_ = false;
    std::atomic<long> toggle_{0};
    std::atomic<long long> sample_position_{0};
    ASIOTime asio_time_{};

    // Double-buffered storage: [channel][buffer][frame].
    std::vector<int32_t> input_buffers_;
    std::vector<int32_t> output_buffers_;
    std::vector<float> interleaved_scratch_;

    std::thread timer_thread_;
    std::atomic<bool> timer_stop_{false};
};

// -------------------------------------------------------------- ClassFactory --

class ClassFactory : public IClassFactory {
public:
    HRESULT STDMETHODCALLTYPE QueryInterface(REFIID riid, void** ppv) override {
        if (!ppv) return E_POINTER;
        if (riid == IID_IUnknown || riid == IID_IClassFactory) {
            *ppv = static_cast<IClassFactory*>(this);
            AddRef();
            return S_OK;
        }
        *ppv = nullptr;
        return E_NOINTERFACE;
    }
    ULONG STDMETHODCALLTYPE AddRef() override { return ++ref_count_; }
    ULONG STDMETHODCALLTYPE Release() override {
        const ULONG count = --ref_count_;
        if (count == 0) delete this;
        return count;
    }
    HRESULT STDMETHODCALLTYPE CreateInstance(LPUNKNOWN outer, REFIID riid, void** pv) override {
        if (outer) return CLASS_E_NOAGGREGATION;
        if (!pv) return E_POINTER;
        auto* driver = new NetAudioVSAsioDriver();
        const HRESULT hr = driver->QueryInterface(riid, pv);
        driver->Release();
        return hr;
    }
    HRESULT STDMETHODCALLTYPE LockServer(BOOL) override { return S_OK; }

private:
    ULONG ref_count_ = 1;
};

// ------------------------------------------------------------------ Driver --

void NetAudioVSAsioDriver::connect_shm(bool refresh) {
    if (shm_connected_ && !refresh && shm_.session_id() == shm_session_id_) return;
    if (!shm_.attach()) {
        shm_connected_ = false;
        shm_session_id_ = 0;
        return;
    }
    shm_connected_ = true;
    shm_session_id_ = shm_.session_id();
    if (shm_.tx_channels() > 0) output_channels_ = shm_.tx_channels();
    if (shm_.rx_channels() > 0) input_channels_ = shm_.rx_channels();
}

ASIOBool NetAudioVSAsioDriver::init(void*) {
    connect_shm(true);
    if (!shm_connected_) {
        error_message_ = "NetAudioVS daemon not running (shared memory not available)";
        return ASIOFalse;
    }
    error_message_ = "NetAudioVS ASIO: ok";
    return ASIOTrue;
}

void NetAudioVSAsioDriver::getDriverName(char* name) {
    std::snprintf(name, 32, "%s", driver_name_.c_str());
}
long NetAudioVSAsioDriver::getDriverVersion() { return 0x00010000L; }
void NetAudioVSAsioDriver::getErrorMessage(char* string) {
    std::snprintf(string, 124, "%s", error_message_.c_str());
}

ASIOError NetAudioVSAsioDriver::start() {
    if (!callbacks_) return ASE_NotPresent;
    if (started_) return ASE_OK;
    if (timer_thread_.joinable()) timer_thread_.join();
    connect_shm(!shm_connected_ || shm_.session_id() != shm_session_id_);
    sample_position_.store(0);
    toggle_.store(0);
    timer_stop_.store(false);
    started_ = true;
    timer_thread_ = std::thread(&NetAudioVSAsioDriver::timer_loop, this);
    return ASE_OK;
}

ASIOError NetAudioVSAsioDriver::stop() {
    started_ = false;
    timer_stop_.store(true);
    if (timer_thread_.joinable()) timer_thread_.join();
    return ASE_OK;
}

ASIOError NetAudioVSAsioDriver::getChannels(long* in, long* out) {
    if (!in || !out) return ASE_InvalidParameter;
    if (!started_) connect_shm(true);
    *in = input_channels_;
    *out = output_channels_;
    return ASE_OK;
}
ASIOError NetAudioVSAsioDriver::getLatencies(long* in, long* out) {
    if (!in || !out) return ASE_InvalidParameter;
    *in = *out = buffer_size_;
    return ASE_OK;
}
ASIOError NetAudioVSAsioDriver::getBufferSize(long* min, long* max, long* preferred, long* granularity) {
    if (!min || !max || !preferred || !granularity) return ASE_InvalidParameter;
    *min = kMinBufferSize;
    *max = kMaxBufferSize;
    *preferred = kPreferredBufferSize;
    *granularity = 0;
    return ASE_OK;
}
ASIOError NetAudioVSAsioDriver::canSampleRate(ASIOSampleRate rate) {
    // AES67 interoperability with Dante runs at 48 kHz (see README protocol scope).
    return rate == 48000.0 ? ASE_OK : ASE_NoClock;
}
ASIOError NetAudioVSAsioDriver::getSampleRate(ASIOSampleRate* rate) {
    if (!rate) return ASE_InvalidParameter;
    *rate = sample_rate_;
    return ASE_OK;
}
ASIOError NetAudioVSAsioDriver::setSampleRate(ASIOSampleRate rate) {
    if (canSampleRate(rate) != ASE_OK) return ASE_NoClock;
    if (sample_rate_ != rate) {
        sample_rate_ = rate;
        if (callbacks_ && callbacks_->sampleRateDidChange) callbacks_->sampleRateDidChange(rate);
    }
    return ASE_OK;
}
ASIOError NetAudioVSAsioDriver::getClockSources(ASIOClockSource* clocks, long* count) {
    if (!clocks || !count) return ASE_InvalidParameter;
    clocks[0].index = 0;
    clocks[0].associatedChannel = -1;
    clocks[0].associatedGroup = -1;
    clocks[0].isCurrentSource = ASIOTrue;
    std::snprintf(clocks[0].name, sizeof(clocks[0].name), "NetAudioVS (PTP)");
    *count = 1;
    return ASE_OK;
}
ASIOError NetAudioVSAsioDriver::setClockSource(long ref) { return ref == 0 ? ASE_OK : ASE_NotPresent; }
ASIOError NetAudioVSAsioDriver::getSamplePosition(ASIOSamples* pos, ASIOTimeStamp* stamp) {
    if (!pos || !stamp) return ASE_InvalidParameter;
    const long long n = sample_position_.load();
    pos->hi = static_cast<unsigned long>(n >> 32);
    pos->lo = static_cast<unsigned long>(n & 0xffffffffLL);
    const unsigned long long ns = GetTickCount64() * 1000000ULL;
    stamp->hi = static_cast<unsigned long>(ns >> 32);
    stamp->lo = static_cast<unsigned long>(ns & 0xffffffffULL);
    return ASE_OK;
}
ASIOError NetAudioVSAsioDriver::getChannelInfo(ASIOChannelInfo* info) {
    if (!info) return ASE_InvalidParameter;
    const long limit = info->isInput ? input_channels_ : output_channels_;
    if (info->channel < 0 || info->channel >= limit) return ASE_InvalidParameter;
    info->type = ASIOSTInt32LSB;
    info->channelGroup = 0;
    info->isActive = ASIOTrue;
    std::snprintf(info->name, sizeof(info->name), "%s %ld", info->isInput ? "In" : "Out", info->channel + 1);
    return ASE_OK;
}


ASIOError NetAudioVSAsioDriver::createBuffers(ASIOBufferInfo* infos, long count, long frames,
                                            ASIOCallbacks* callbacks) {
    if (!infos || !callbacks || count <= 0 || frames < kMinBufferSize || frames > kMaxBufferSize)
        return ASE_InvalidParameter;
    disposeBuffers();
    connect_shm(true);

    for (long i = 0; i < count; ++i) {
        const long ch = infos[i].channelNum;
        const long limit = infos[i].isInput ? input_channels_ : output_channels_;
        if (ch < 0 || ch >= limit) return ASE_InvalidParameter;
    }

    buffer_size_ = frames;
    callbacks_ = callbacks;
    time_info_mode_ = false;
    input_buffers_.assign(static_cast<size_t>(input_channels_) * 2 * frames, 0);
    output_buffers_.assign(static_cast<size_t>(output_channels_) * 2 * frames, 0);
    interleaved_scratch_.assign(
        static_cast<size_t>(std::max(input_channels_, output_channels_)) * frames, 0.0f);

    for (long i = 0; i < count; ++i) {
        const long ch = infos[i].channelNum;
        if (infos[i].isInput) {
            infos[i].buffers[0] = &input_buffers_[(static_cast<size_t>(ch) * 2) * frames];
            infos[i].buffers[1] = &input_buffers_[(static_cast<size_t>(ch) * 2 + 1) * frames];
        } else {
            infos[i].buffers[0] = &output_buffers_[(static_cast<size_t>(ch) * 2) * frames];
            infos[i].buffers[1] = &output_buffers_[(static_cast<size_t>(ch) * 2 + 1) * frames];
        }
    }
    std::memset(&asio_time_, 0, sizeof(asio_time_));
    asio_time_.timeInfo.sampleRate = sample_rate_;
    if (callbacks_->asioMessage &&
        callbacks_->asioMessage(kAsioSupportsTimeInfo, 0, nullptr, nullptr) == 1)
        time_info_mode_ = true;
    return ASE_OK;
}

ASIOError NetAudioVSAsioDriver::disposeBuffers() {
    stop();
    callbacks_ = nullptr;
    shm_.detach();
    shm_connected_ = false;
    shm_session_id_ = 0;
    input_buffers_.clear();
    output_buffers_.clear();
    interleaved_scratch_.clear();
    return ASE_OK;
}
ASIOError NetAudioVSAsioDriver::controlPanel() { return ASE_OK; }
ASIOError NetAudioVSAsioDriver::future(long selector, void*) {
    return (selector == kAsioCanTimeInfo || selector == kAsioEnableTimeCodeRead ||
            selector == kAsioDisableTimeCodeRead) ? ASE_SUCCESS : ASE_NotPresent;
}
ASIOError NetAudioVSAsioDriver::outputReady() { return ASE_OK; }

void NetAudioVSAsioDriver::timer_loop() {
    ::timeBeginPeriod(1);
    ::SetThreadPriority(::GetCurrentThread(), THREAD_PRIORITY_TIME_CRITICAL);
#ifndef CREATE_WAITABLE_TIMER_HIGH_RESOLUTION
  #define CREATE_WAITABLE_TIMER_HIGH_RESOLUTION 0x00000002
#endif
    HANDLE hi_res_timer = ::CreateWaitableTimerExW(
        nullptr, nullptr, CREATE_WAITABLE_TIMER_HIGH_RESOLUTION, TIMER_ALL_ACCESS);

    const auto period = std::chrono::microseconds(
        static_cast<long long>(buffer_size_ * 1000000.0 / sample_rate_));
    auto next = std::chrono::steady_clock::now();
    while (!timer_stop_.load()) {
        next += period;
        if (hi_res_timer != nullptr) {
            const auto now = std::chrono::steady_clock::now();
            if (next > now) {
                const auto wait_ns =
                    std::chrono::duration_cast<std::chrono::nanoseconds>(next - now).count();
                if (wait_ns > 100) {
                    LARGE_INTEGER due{};
                    due.QuadPart = -(wait_ns / 100);
                    if (::SetWaitableTimer(hi_res_timer, &due, 0, nullptr, nullptr, FALSE)) {
                        ::WaitForSingleObject(hi_res_timer, 100);
                    }
                }
            }
        } else {
            std::this_thread::sleep_until(next);
        }
        if (timer_stop_.load()) break;
        handle_buffer_switch(toggle_.load());
        if (std::chrono::steady_clock::now() > next + std::chrono::milliseconds(10)) {
            next = std::chrono::steady_clock::now();
        }
    }
    if (hi_res_timer != nullptr) ::CloseHandle(hi_res_timer);
    ::timeEndPeriod(1);
}


void NetAudioVSAsioDriver::handle_buffer_switch(long) {
    if (!callbacks_) return;
    // ASIO: bufferSwitch(index) tells the host to read input[index] and fill
    // output[index]. So consume the output the host filled for `index`, fill
    // input for the buffer we are about to announce, then announce it.
    const long frames = buffer_size_;
    const long filled = toggle_.load() & 1;  // host just filled this output buffer
    const long announce = 1 - filled;

    if (shm_connected_ && output_channels_ > 0) {
        for (long ch = 0; ch < output_channels_; ++ch) {
            const int32_t* src = &output_buffers_[(static_cast<size_t>(ch) * 2 + filled) * frames];
            for (long f = 0; f < frames; ++f)
                interleaved_scratch_[static_cast<size_t>(f) * output_channels_ + ch] =
                    int32_to_float(src[f]);
        }
        shm_.write_tx(interleaved_scratch_.data(), static_cast<uint32_t>(frames));
        shm_.note_driver_heartbeat();
    }

    if (shm_connected_ && input_channels_ > 0) {
        const size_t total = static_cast<size_t>(input_channels_) * frames;
        if (interleaved_scratch_.size() < total) interleaved_scratch_.resize(total);
        const uint32_t got = shm_.read_rx(interleaved_scratch_.data(), static_cast<uint32_t>(frames));
        for (long ch = 0; ch < input_channels_; ++ch) {
            int32_t* dst = &input_buffers_[(static_cast<size_t>(ch) * 2 + announce) * frames];
            for (long f = 0; f < frames; ++f) {
                // read_rx zero-fills the starved tail; keep whatever arrived.
                const float value = interleaved_scratch_[static_cast<size_t>(f) * input_channels_ + ch];
                dst[f] = float_to_int32(value);
            }
        }
        (void)got;
    } else {
        for (auto& sample : input_buffers_) sample = 0;
    }

    sample_position_.fetch_add(frames);
    toggle_.store(announce);
    if (time_info_mode_) {
        const long long position = sample_position_.load();
        asio_time_.timeInfo.samplePosition.hi = static_cast<unsigned long>(position >> 32);
        asio_time_.timeInfo.samplePosition.lo = static_cast<unsigned long>(position & 0xffffffffLL);
        asio_time_.timeInfo.sampleRate = sample_rate_;
        const unsigned long long ns = GetTickCount64() * 1000000ULL;
        asio_time_.timeInfo.systemTime.hi = static_cast<unsigned long>(ns >> 32);
        asio_time_.timeInfo.systemTime.lo = static_cast<unsigned long>(ns & 0xffffffffULL);
        asio_time_.timeInfo.flags = kSystemTimeValid | kSamplePositionValid | kSampleRateValid;
        callbacks_->bufferSwitchTimeInfo(&asio_time_, announce, ASIOFalse);
    } else {
        callbacks_->bufferSwitch(announce, ASIOFalse);
    }
}

} // namespace

// ------------------------------------------------------------------ Exports --

// Exports are listed in NetAudioVSAsio.def; definitions must match the SDK/COM
// declarations exactly to avoid a linkage clash with <objbase.h>.
STDAPI DllGetClassObject(REFCLSID clsid, REFIID riid, LPVOID* pv) {
    if (!pv) return E_POINTER;
    *pv = nullptr;
    if (clsid != kClsidAsioDriver) return CLASS_E_CLASSNOTAVAILABLE;
    if (riid != IID_IUnknown && riid != IID_IClassFactory) return E_NOINTERFACE;
    *pv = static_cast<IClassFactory*>(new ClassFactory());
    return S_OK;
}

STDAPI DllCanUnloadNow() { return S_OK; }

namespace {

bool write_reg(HKEY root, const wchar_t* path) {
    HKEY key = nullptr;
    if (RegCreateKeyExW(root, path, 0, nullptr, 0, KEY_WRITE, nullptr, &key, nullptr) !=
        ERROR_SUCCESS)
        return false;
    RegCloseKey(key);
    return true;
}

void set_reg_sz(HKEY root, const wchar_t* path, const wchar_t* name, const wchar_t* value) {
    HKEY key = nullptr;
    if (RegCreateKeyExW(root, path, 0, nullptr, 0, KEY_WRITE, nullptr, &key, nullptr) !=
        ERROR_SUCCESS)
        return;
    const DWORD bytes = static_cast<DWORD>((wcslen(value) + 1) * sizeof(wchar_t));
    RegSetValueExW(key, name, 0, REG_SZ, reinterpret_cast<const BYTE*>(value), bytes);
    RegCloseKey(key);
}

} // namespace

extern "C" __declspec(dllexport) HRESULT __stdcall DllRegisterServer() {
    wchar_t module[MAX_PATH]{};
    if (!GetModuleFileNameW(g_module, module, MAX_PATH)) return E_FAIL;

    const wchar_t* clsid_path = L"CLSID\\{6F2A9C41-3D5B-4E7A-8C19-2B4E6D8A0F31}";
    const wchar_t* inproc_path =
        L"CLSID\\{6F2A9C41-3D5B-4E7A-8C19-2B4E6D8A0F31}\\InProcServer32";
    if (!write_reg(HKEY_CLASSES_ROOT, clsid_path)) return E_FAIL;
    set_reg_sz(HKEY_CLASSES_ROOT, clsid_path, nullptr, L"NetAudioVS ASIO Driver");
    if (!write_reg(HKEY_CLASSES_ROOT, inproc_path)) return E_FAIL;
    set_reg_sz(HKEY_CLASSES_ROOT, inproc_path, nullptr, module);
    set_reg_sz(HKEY_CLASSES_ROOT, inproc_path, L"ThreadingModel", L"Apartment");

    if (!write_reg(HKEY_LOCAL_MACHINE, L"SOFTWARE\\ASIO\\NetAudioVS ASIO")) return E_FAIL;
    set_reg_sz(HKEY_LOCAL_MACHINE, L"SOFTWARE\\ASIO\\NetAudioVS ASIO", L"CLSID",
               L"{6F2A9C41-3D5B-4E7A-8C19-2B4E6D8A0F31}");
    set_reg_sz(HKEY_LOCAL_MACHINE, L"SOFTWARE\\ASIO\\NetAudioVS ASIO", L"Description",
               L"NetAudioVS ASIO Driver");
    return S_OK;
}

extern "C" __declspec(dllexport) HRESULT __stdcall DllUnregisterServer() {
    RegDeleteTreeW(HKEY_LOCAL_MACHINE, L"SOFTWARE\\ASIO\\NetAudioVS ASIO");
    RegDeleteTreeW(HKEY_CLASSES_ROOT,
                   L"CLSID\\{6F2A9C41-3D5B-4E7A-8C19-2B4E6D8A0F31}");
    return S_OK;
}

extern "C" BOOL WINAPI DllMain(HINSTANCE instance, DWORD reason, LPVOID) {
    if (reason == DLL_PROCESS_ATTACH) {
        g_module = instance;
        DisableThreadLibraryCalls(instance);
    }
    return TRUE;
}

#include "dvs/wasapi_bridge.hpp"

#include <algorithm>
#include <atomic>
#include <cmath>
#include <cstring>
#include <mutex>
#include <thread>

#ifdef _WIN32
  #ifndef WIN32_LEAN_AND_MEAN
    #define WIN32_LEAN_AND_MEAN
  #endif
  #ifndef NOMINMAX
    #define NOMINMAX
  #endif
  #include <windows.h>
  #include <objbase.h>
  #include <mmdeviceapi.h>
  #include <audioclient.h>
  #include <avrt.h>
  #include <ksmedia.h>
#endif

namespace dvs {

#ifdef _WIN32

namespace {

// Standard Windows property key for endpoint friendly name ({a45c254e-df1c-4efd-8020-67d146a850e0}, 14).
const PROPERTYKEY kPkeyDeviceFriendlyName = {
    {0xa45c254e, 0xdf1c, 0x4efd, {0x80, 0x20, 0x67, 0xd1, 0x46, 0xa8, 0x50, 0xe0}},
    14
};

const CLSID kClsidMMDeviceEnumerator = {
    0xbcde0395, 0xe52f, 0x467c, {0x8e, 0x3d, 0xc4, 0x57, 0x92, 0x91, 0x69, 0x2e}
};
const IID kIidIMMDeviceEnumerator = {
    0xa95664d2, 0x9614, 0x4f35, {0xa7, 0x46, 0xde, 0x8d, 0xb6, 0x36, 0x17, 0xe6}
};
const IID kIidIAudioClient = {
    0x1cb9ad4c, 0xdbfa, 0x4c32, {0xb1, 0x78, 0xc2, 0xf5, 0x68, 0xa7, 0x03, 0xb2}
};
const IID kIidIAudioCaptureClient = {
    0xc8adbd64, 0xe71e, 0x48a0, {0xa4, 0xde, 0x18, 0x5c, 0x39, 0x5c, 0xd3, 0x17}
};
const IID kIidIAudioRenderClient = {
    0xf294acfc, 0x3146, 0x4483, {0xa7, 0xbf, 0xad, 0xdc, 0xa7, 0xc2, 0x60, 0xe2}
};

#ifndef AUDCLNT_STREAMFLAGS_AUTOCONVERTPCM
  #define AUDCLNT_STREAMFLAGS_AUTOCONVERTPCM 0x80000000
#endif
#ifndef AUDCLNT_STREAMFLAGS_SRC_DEFAULT_QUALITY
  #define AUDCLNT_STREAMFLAGS_SRC_DEFAULT_QUALITY 0x08000000
#endif

std::string narrow_utf8(const wchar_t* ws) {
    if (!ws || !ws[0]) return {};
    int n = WideCharToMultiByte(CP_UTF8, 0, ws, -1, nullptr, 0, nullptr, nullptr);
    if (n <= 1) return {};
    std::string out(static_cast<size_t>(n), '\0');
    WideCharToMultiByte(CP_UTF8, 0, ws, -1, &out[0], n, nullptr, nullptr);
    out.resize(static_cast<size_t>(n - 1));
    return out;
}

std::string tolower_ascii(std::string s) {
    for (char& c : s) {
        if (c >= 'A' && c <= 'Z') c = static_cast<char>(c - 'A' + 'a');
    }
    return s;
}

struct ComScope {
    bool did_init = false;
    explicit ComScope(DWORD coinit = COINIT_MULTITHREADED) {
        HRESULT hr = CoInitializeEx(nullptr, coinit);
        did_init = (hr == S_OK || hr == S_FALSE);
    }
    ~ComScope() {
        if (did_init) CoUninitialize();
    }
};

std::string get_device_name(IMMDevice* dev) {
    IPropertyStore* props = nullptr;
    if (FAILED(dev->OpenPropertyStore(STGM_READ, &props)) || !props) return {};
    PROPVARIANT pv;
    PropVariantInit(&pv);
    std::string name;
    if (SUCCEEDED(props->GetValue(kPkeyDeviceFriendlyName, &pv)) && pv.vt == VT_LPWSTR && pv.pwszVal) {
        name = narrow_utf8(pv.pwszVal);
    }
    PropVariantClear(&pv);
    props->Release();
    return name;
}

std::string get_device_id(IMMDevice* dev) {
    LPWSTR wid = nullptr;
    if (FAILED(dev->GetId(&wid)) || !wid) return {};
    std::string id = narrow_utf8(wid);
    CoTaskMemFree(wid);
    return id;
}

void query_mix_format(IMMDevice* dev, uint32_t& sr, uint16_t& ch) {
    IAudioClient* ac = nullptr;
    if (FAILED(dev->Activate(kIidIAudioClient, CLSCTX_ALL, nullptr, reinterpret_cast<void**>(&ac))) || !ac) {
        return;
    }
    WAVEFORMATEX* wfx = nullptr;
    if (SUCCEEDED(ac->GetMixFormat(&wfx)) && wfx) {
        sr = wfx->nSamplesPerSec;
        ch = wfx->nChannels;
        CoTaskMemFree(wfx);
    }
    ac->Release();
}

IMMDevice* find_device(IMMDeviceEnumerator* enumerator, EDataFlow flow, const std::string& spec) {
    if (spec.empty()) return nullptr;
    const std::string low = tolower_ascii(spec);
    if (low == "default" || low == "default-in" || low == "default-out" || low == "default-loopback") {
        IMMDevice* defDev = nullptr;
        if (SUCCEEDED(enumerator->GetDefaultAudioEndpoint(flow, eConsole, &defDev))) {
            return defDev;
        }
        return nullptr;
    }

    IMMDeviceCollection* col = nullptr;
    if (FAILED(enumerator->EnumAudioEndpoints(flow, DEVICE_STATE_ACTIVE, &col)) || !col) {
        return nullptr;
    }
    UINT count = 0;
    col->GetCount(&count);
    IMMDevice* matched = nullptr;
    for (UINT i = 0; i < count; ++i) {
        IMMDevice* dev = nullptr;
        if (FAILED(col->Item(i, &dev)) || !dev) continue;
        const std::string id = tolower_ascii(get_device_id(dev));
        const std::string name = tolower_ascii(get_device_name(dev));
        if (id == low || name == low || name.find(low) != std::string::npos) {
            matched = dev;
            break;
        }
        dev->Release();
    }
    col->Release();
    return matched;
}

inline uint32_t calc_rx_prime_frames(uint32_t sample_rate, uint32_t latency_ms) {
    // Shared-mode Windows engines (e.g. Realtek 10 ms = 480 frames/quantum) consume full
    // periods at once; priming 15 ms+ ensures WASAPI padding rises well above one period.
    const uint32_t target = (sample_rate * std::max<uint32_t>(latency_ms, 4)) / 1000;
    return std::max<uint32_t>(sample_rate / 67, target + sample_rate / 100);
}

struct FloatRing {
    std::mutex mu;
    std::vector<float> buf;
    uint16_t channels = 2;
    uint32_t capacity = 0;
    uint32_t prime_frames = 0;
    bool primed = true;
    uint32_t fade_rem = 0;
    uint64_t write_pos = 0;
    uint64_t read_pos = 0;

    void init(uint32_t capFrames, uint16_t ch, uint32_t primeFrames = 0) {
        std::lock_guard<std::mutex> lk(mu);
        channels = ch;
        capacity = capFrames;
        prime_frames = primeFrames;
        primed = (primeFrames == 0);
        fade_rem = 0;
        buf.assign(static_cast<size_t>(capFrames) * ch, 0.0f);
        write_pos = 0;
        read_pos = 0;
    }

    void push(const float* src, uint32_t frames, uint16_t srcChannels) {
        if (!src || frames == 0 || capacity == 0 || channels == 0) return;
        std::lock_guard<std::mutex> lk(mu);
        if (frames > capacity) frames = capacity;
        const uint64_t buffered = write_pos - read_pos;
        if (buffered + frames > capacity) {
            read_pos += (buffered + frames - capacity);
        }
        const uint16_t copyCh = std::min(channels, srcChannels);
        for (uint32_t f = 0; f < frames; ++f) {
            float* dst = &buf[static_cast<size_t>(write_pos % capacity) * channels];
            std::fill_n(dst, channels, 0.0f);
            for (uint16_t c = 0; c < copyCh; ++c) {
                dst[c] = src[static_cast<size_t>(f) * srcChannels + c];
            }
            ++write_pos;
        }
        if (!primed && (write_pos - read_pos) >= prime_frames) {
            primed = true;
        }
    }

    uint32_t pull(float* dst, uint32_t frames, uint16_t dstChannels) {
        if (!dst || frames == 0 || dstChannels == 0) return 0;
        std::lock_guard<std::mutex> lk(mu);
        if (!primed) {
            std::fill_n(dst, static_cast<size_t>(frames) * dstChannels, 0.0f);
            return 0;
        }
        const uint64_t buffered = write_pos - read_pos;
        const uint32_t avail = static_cast<uint32_t>(std::min<uint64_t>(buffered, frames));
        const uint16_t copyCh = std::min(channels, dstChannels);
        for (uint32_t f = 0; f < avail; ++f) {
            const float* src = &buf[static_cast<size_t>(read_pos % capacity) * channels];
            float* out = dst + static_cast<size_t>(f) * dstChannels;
            std::fill_n(out, dstChannels, 0.0f);
            for (uint16_t c = 0; c < copyCh; ++c) {
                out[c] = src[c];
            }
            ++read_pos;
        }
        if (avail < frames) {
            std::fill_n(dst + static_cast<size_t>(avail) * dstChannels,
                        static_cast<size_t>(frames - avail) * dstChannels, 0.0f);
            if (avail == 0 && prime_frames > 0) primed = false;
        }
        return avail;
    }

    uint32_t pull_available(float* dst, uint32_t maxFrames, uint16_t dstChannels) {
        if (!dst || maxFrames == 0 || dstChannels == 0) return 0;
        std::lock_guard<std::mutex> lk(mu);
        if (!primed) return 0;
        const uint64_t buffered = write_pos - read_pos;
        if (buffered == 0) {
            return 0;
        }
        const uint32_t take = static_cast<uint32_t>(std::min<uint64_t>(buffered, maxFrames));
        const uint16_t copyCh = std::min(channels, dstChannels);
        for (uint32_t f = 0; f < take; ++f) {
            const float* src = &buf[static_cast<size_t>(read_pos % capacity) * channels];
            float* out = dst + static_cast<size_t>(f) * dstChannels;
            std::fill_n(out, dstChannels, 0.0f);
            float gain = 1.0f;
            if (fade_rem > 0) {
                constexpr uint32_t kFadeLen = 32;
                const uint32_t done = (kFadeLen >= fade_rem) ? (kFadeLen - fade_rem) : 0;
                gain = (static_cast<float>(done) + 0.5f) / static_cast<float>(kFadeLen);
                --fade_rem;
            }
            for (uint16_t c = 0; c < copyCh; ++c) {
                out[c] = src[c] * gain;
            }
            ++read_pos;
        }
        return take;
    }

    void reset_prime() {
        std::lock_guard<std::mutex> lk(mu);
        if (prime_frames > 0) {
            primed = false;
            fade_rem = 32;
        }
    }
};

enum class SampleKind { Float32, Int16, Int24In32, Int32 };

SampleKind classify_format(const WAVEFORMATEX* wfx) {
    if (wfx->wFormatTag == WAVE_FORMAT_IEEE_FLOAT) return SampleKind::Float32;
    if (wfx->wFormatTag == WAVE_FORMAT_EXTENSIBLE &&
        wfx->cbSize >= (sizeof(WAVEFORMATEXTENSIBLE) - sizeof(WAVEFORMATEX))) {
        const auto* ext = reinterpret_cast<const WAVEFORMATEXTENSIBLE*>(wfx);
        if (IsEqualGUID(ext->SubFormat, KSDATAFORMAT_SUBTYPE_IEEE_FLOAT)) return SampleKind::Float32;
        if (wfx->wBitsPerSample == 32 && ext->Samples.wValidBitsPerSample == 24) return SampleKind::Int24In32;
    }
    if (wfx->wBitsPerSample == 16) return SampleKind::Int16;
    return SampleKind::Int32;
}

void unpack_to_float(const BYTE* src, SampleKind kind, uint32_t samples, float* dst) {
    if (kind == SampleKind::Float32) {
        std::memcpy(dst, src, static_cast<size_t>(samples) * sizeof(float));
    } else if (kind == SampleKind::Int16) {
        const auto* p = reinterpret_cast<const int16_t*>(src);
        for (uint32_t i = 0; i < samples; ++i) dst[i] = static_cast<float>(p[i]) / 32768.0f;
    } else {
        const auto* p = reinterpret_cast<const int32_t*>(src);
        for (uint32_t i = 0; i < samples; ++i) dst[i] = static_cast<float>(static_cast<double>(p[i]) / 2147483648.0);
    }
}

void pack_from_float(const float* src, SampleKind kind, uint32_t samples, BYTE* dst) {
    if (kind == SampleKind::Float32) {
        auto* p = reinterpret_cast<float*>(dst);
        for (uint32_t i = 0; i < samples; ++i) {
            p[i] = std::clamp(src[i], -1.0f, 1.0f);
        }
    } else if (kind == SampleKind::Int16) {
        auto* p = reinterpret_cast<int16_t*>(dst);
        for (uint32_t i = 0; i < samples; ++i) {
            float v = std::clamp(src[i], -1.0f, 1.0f);
            p[i] = static_cast<int16_t>(std::llround(v * 32767.0));
        }
    } else {
        auto* p = reinterpret_cast<int32_t*>(dst);
        for (uint32_t i = 0; i < samples; ++i) {
            float v = std::clamp(src[i], -1.0f, 1.0f);
            int32_t q = static_cast<int32_t>(std::llround(static_cast<double>(v) * 2147483647.0));
            if (kind == SampleKind::Int24In32) q &= static_cast<int32_t>(0xFFFFFF00U);
            p[i] = q;
        }
    }
}

WAVEFORMATEXTENSIBLE make_float32_format(uint32_t sr, uint16_t ch) {
    WAVEFORMATEXTENSIBLE wf{};
    wf.Format.wFormatTag = WAVE_FORMAT_EXTENSIBLE;
    wf.Format.nChannels = ch;
    wf.Format.nSamplesPerSec = sr;
    wf.Format.wBitsPerSample = 32;
    wf.Format.nBlockAlign = static_cast<WORD>(ch * 4);
    wf.Format.nAvgBytesPerSec = sr * wf.Format.nBlockAlign;
    wf.Format.cbSize = sizeof(WAVEFORMATEXTENSIBLE) - sizeof(WAVEFORMATEX);
    wf.Samples.wValidBitsPerSample = 32;
    wf.dwChannelMask = (ch == 1) ? SPEAKER_FRONT_CENTER : ((ch == 2) ? (SPEAKER_FRONT_LEFT | SPEAKER_FRONT_RIGHT) : 0);
    wf.SubFormat = KSDATAFORMAT_SUBTYPE_IEEE_FLOAT;
    return wf;
}

} // namespace

struct WasapiBridge::Impl {
    WasapiConfig cfg;
    std::atomic<bool> running{false};
    bool has_in = false;
    bool has_out = false;
    bool in_is_netaudiovs = false;
    bool out_is_netaudiovs = false;
    bool loopback_feedback_prevented = false;
    bool self_input_prevented = false;
    std::string in_device_id;
    std::string in_device_name;
    std::string out_device_id;
    std::string out_device_name;

    FloatRing tx_ring;
    FloatRing rx_ring;
    std::thread in_thread;
    std::thread out_thread;

    void input_loop() {
        ComScope com;
        DWORD taskIdx = 0;
        HANDLE avrt = AvSetMmThreadCharacteristicsW(L"Pro Audio", &taskIdx);

        IMMDeviceEnumerator* en = nullptr;
        IMMDevice* dev = nullptr;
        IAudioClient* ac = nullptr;
        IAudioCaptureClient* cap = nullptr;

        auto cleanup = [&]() {
            if (ac) ac->Stop();
            if (cap) cap->Release();
            if (ac) ac->Release();
            if (dev) dev->Release();
            if (en) en->Release();
            if (avrt) AvRevertMmThreadCharacteristics(avrt);
        };

        if (FAILED(CoCreateInstance(kClsidMMDeviceEnumerator, nullptr, CLSCTX_ALL,
                                    kIidIMMDeviceEnumerator, reinterpret_cast<void**>(&en))) || !en) {
            cleanup(); return;
        }
        dev = find_device(en, cfg.in_loopback ? eRender : eCapture, in_device_id);
        if (!dev || FAILED(dev->Activate(kIidIAudioClient, CLSCTX_ALL, nullptr, reinterpret_cast<void**>(&ac))) || !ac) {
            cleanup(); return;
        }

        WAVEFORMATEX* mixFmt = nullptr;
        ac->GetMixFormat(&mixFmt);
        WAVEFORMATEXTENSIBLE targetFmt = make_float32_format(
            cfg.sample_rate, mixFmt ? mixFmt->nChannels : static_cast<uint16_t>(2));

        DWORD flags = cfg.in_loopback ? AUDCLNT_STREAMFLAGS_LOOPBACK : 0;
        DWORD autoFlags = flags | AUDCLNT_STREAMFLAGS_AUTOCONVERTPCM | AUDCLNT_STREAMFLAGS_SRC_DEFAULT_QUALITY;
        const REFERENCE_TIME dur = static_cast<REFERENCE_TIME>(std::max<uint32_t>(cfg.latency_ms, 10)) * 10000LL;

        bool usingAuto = false;
        HRESULT hr = ac->Initialize(AUDCLNT_SHAREMODE_SHARED, autoFlags, dur, 0, &targetFmt.Format, nullptr);
        if (SUCCEEDED(hr)) {
            usingAuto = true;
        } else if (mixFmt) {
            hr = ac->Initialize(AUDCLNT_SHAREMODE_SHARED, flags, dur, 0, mixFmt, nullptr);
        }

        const WAVEFORMATEX* activeFmt = usingAuto ? &targetFmt.Format : mixFmt;
        if (FAILED(hr) || !activeFmt ||
            FAILED(ac->GetService(kIidIAudioCaptureClient, reinterpret_cast<void**>(&cap))) || !cap) {
            if (mixFmt) CoTaskMemFree(mixFmt);
            cleanup(); return;
        }

        const SampleKind kind = classify_format(activeFmt);
        const uint16_t devCh = activeFmt->nChannels;
        if (FAILED(ac->Start())) {
            if (mixFmt) CoTaskMemFree(mixFmt);
            cleanup(); return;
        }

        std::vector<float> tmp;
        while (running.load()) {
            UINT32 packetFrames = 0;
            if (FAILED(cap->GetNextPacketSize(&packetFrames))) break;
            if (packetFrames == 0) {
                Sleep(1);
                continue;
            }
            while (packetFrames > 0 && running.load()) {
                BYTE* data = nullptr;
                UINT32 frames = 0;
                DWORD bufFlags = 0;
                if (FAILED(cap->GetBuffer(&data, &frames, &bufFlags, nullptr, nullptr))) break;
                if (frames > 0) {
                    const uint32_t totalSamples = frames * devCh;
                    if (tmp.size() < totalSamples) tmp.resize(totalSamples);
                    if ((bufFlags & AUDCLNT_BUFFERFLAGS_SILENT) || !data) {
                        std::fill_n(tmp.data(), totalSamples, 0.0f);
                    } else {
                        unpack_to_float(data, kind, totalSamples, tmp.data());
                    }
                    tx_ring.push(tmp.data(), frames, devCh);
                }
                cap->ReleaseBuffer(frames);
                if (FAILED(cap->GetNextPacketSize(&packetFrames))) break;
            }
        }
        if (mixFmt) CoTaskMemFree(mixFmt);
        cleanup();
    }

    void output_loop() {
        ComScope com;
        DWORD taskIdx = 0;
        HANDLE avrt = AvSetMmThreadCharacteristicsW(L"Pro Audio", &taskIdx);

        IMMDeviceEnumerator* en = nullptr;
        IMMDevice* dev = nullptr;
        IAudioClient* ac = nullptr;
        IAudioRenderClient* ren = nullptr;

        auto cleanup = [&]() {
            if (ac) ac->Stop();
            if (ren) ren->Release();
            if (ac) ac->Release();
            if (dev) dev->Release();
            if (en) en->Release();
            if (avrt) AvRevertMmThreadCharacteristics(avrt);
        };

        if (FAILED(CoCreateInstance(kClsidMMDeviceEnumerator, nullptr, CLSCTX_ALL,
                                    kIidIMMDeviceEnumerator, reinterpret_cast<void**>(&en))) || !en) {
            cleanup(); return;
        }
        dev = find_device(en, eRender, out_device_id);
        if (!dev || FAILED(dev->Activate(kIidIAudioClient, CLSCTX_ALL, nullptr, reinterpret_cast<void**>(&ac))) || !ac) {
            cleanup(); return;
        }

        WAVEFORMATEX* mixFmt = nullptr;
        ac->GetMixFormat(&mixFmt);
        REFERENCE_TIME defPeriod = 0, minPeriod = 0;
        ac->GetDevicePeriod(&defPeriod, &minPeriod);
        if (defPeriod <= 0) defPeriod = 100000LL; // 10 ms fallback
        WAVEFORMATEXTENSIBLE targetFmt = make_float32_format(
            cfg.sample_rate, mixFmt ? mixFmt->nChannels : static_cast<uint16_t>(2));

        const REFERENCE_TIME dur = std::max<REFERENCE_TIME>(
            defPeriod * 4,
            static_cast<REFERENCE_TIME>(std::max<uint32_t>(cfg.latency_ms, 20)) * 20000LL);
        DWORD autoFlags = AUDCLNT_STREAMFLAGS_AUTOCONVERTPCM | AUDCLNT_STREAMFLAGS_SRC_DEFAULT_QUALITY;

        bool usingAuto = false;
        HRESULT hr = ac->Initialize(AUDCLNT_SHAREMODE_SHARED, autoFlags, dur, 0, &targetFmt.Format, nullptr);
        if (SUCCEEDED(hr)) {
            usingAuto = true;
        } else if (mixFmt) {
            hr = ac->Initialize(AUDCLNT_SHAREMODE_SHARED, 0, dur, 0, mixFmt, nullptr);
        }

        const WAVEFORMATEX* activeFmt = usingAuto ? &targetFmt.Format : mixFmt;
        UINT32 bufFrames = 0;
        if (FAILED(hr) || !activeFmt || FAILED(ac->GetBufferSize(&bufFrames)) ||
            FAILED(ac->GetService(kIidIAudioRenderClient, reinterpret_cast<void**>(&ren))) || !ren) {
            if (mixFmt) CoTaskMemFree(mixFmt);
            cleanup(); return;
        }

        const SampleKind kind = classify_format(activeFmt);
        const uint16_t devCh = activeFmt->nChannels;
        if (FAILED(ac->Start())) {
            if (mixFmt) CoTaskMemFree(mixFmt);
            cleanup(); return;
        }

        std::vector<float> tmp(static_cast<size_t>(bufFrames) * devCh, 0.0f);
        const UINT32 periodFrames = std::max<UINT32>(
            cfg.sample_rate / 100,
            static_cast<UINT32>((defPeriod * cfg.sample_rate + 9999999LL) / 10000000LL));
        // Keep lowWater strictly >= 1 full shared-mode WASAPI engine quantum + 2 ms cushion so
        // the audio engine never starves mid-period; steady padding after prime stays ~17-27 ms.
        const UINT32 lowWater = std::min<UINT32>(
            bufFrames / 3,
            periodFrames + std::max<UINT32>(cfg.sample_rate / 500, 96));
        while (running.load()) {
            UINT32 padding = 0;
            if (FAILED(ac->GetCurrentPadding(&padding))) break;
            if (padding >= bufFrames) {
                Sleep(1);
                continue;
            }
            const UINT32 avail = bufFrames - padding;
            const UINT32 got = rx_ring.pull_available(tmp.data(), avail, devCh);
            if (got > 0) {
                BYTE* outBuf = nullptr;
                if (SUCCEEDED(ren->GetBuffer(got, &outBuf)) && outBuf) {
                    pack_from_float(tmp.data(), kind, got * devCh, outBuf);
                    ren->ReleaseBuffer(got, 0);
                }
            } else if (padding < lowWater) {
                rx_ring.reset_prime();
                const UINT32 padSilence = std::min(avail, lowWater - padding);
                BYTE* outBuf = nullptr;
                if (padSilence > 0 && SUCCEEDED(ren->GetBuffer(padSilence, &outBuf)) && outBuf) {
                    ren->ReleaseBuffer(padSilence, AUDCLNT_BUFFERFLAGS_SILENT);
                }
            }
            Sleep(1);
        }
        if (mixFmt) CoTaskMemFree(mixFmt);
        cleanup();
    }
};

std::vector<WasapiDeviceInfo> WasapiBridge::list_devices() {
    std::vector<WasapiDeviceInfo> out;
    ComScope com;
    IMMDeviceEnumerator* en = nullptr;
    if (FAILED(CoCreateInstance(kClsidMMDeviceEnumerator, nullptr, CLSCTX_ALL,
                                kIidIMMDeviceEnumerator, reinterpret_cast<void**>(&en))) || !en) {
        return out;
    }

    auto collect = [&](EDataFlow flow, bool isCapture) {
        std::string defId;
        IMMDevice* defDev = nullptr;
        if (SUCCEEDED(en->GetDefaultAudioEndpoint(flow, eConsole, &defDev)) && defDev) {
            defId = get_device_id(defDev);
            defDev->Release();
        }
        IMMDeviceCollection* col = nullptr;
        if (FAILED(en->EnumAudioEndpoints(flow, DEVICE_STATE_ACTIVE, &col)) || !col) return;
        UINT count = 0;
        col->GetCount(&count);
        for (UINT i = 0; i < count; ++i) {
            IMMDevice* dev = nullptr;
            if (FAILED(col->Item(i, &dev)) || !dev) continue;
            WasapiDeviceInfo info;
            info.id = get_device_id(dev);
            info.name = get_device_name(dev);
            info.is_capture = isCapture;
            info.is_default = (!defId.empty() && info.id == defId);
            query_mix_format(dev, info.sample_rate, info.channels);
            out.push_back(std::move(info));
            dev->Release();
        }
        col->Release();
    };

    collect(eRender, false);
    collect(eCapture, true);
    en->Release();
    return out;
}

WasapiBridge::~WasapiBridge() { stop(); }

bool WasapiBridge::start(const WasapiConfig& config, std::string* error) {
    stop();
    if (config.in_device.empty() && config.out_device.empty()) return true;

    ComScope com;
    IMMDeviceEnumerator* en = nullptr;
    if (FAILED(CoCreateInstance(kClsidMMDeviceEnumerator, nullptr, CLSCTX_ALL,
                                kIidIMMDeviceEnumerator, reinterpret_cast<void**>(&en))) || !en) {
        if (error) *error = "cannot initialize Windows MMDeviceEnumerator";
        return false;
    }

    auto* p = new Impl();
    p->cfg = config;
    const uint32_t capFrames = std::max<uint32_t>(config.sample_rate / 5, 4800); // 200 ms

    if (!config.in_device.empty()) {
        IMMDevice* dev = find_device(en, config.in_loopback ? eRender : eCapture, config.in_device);
        if (!dev) {
            en->Release();
            delete p;
            if (error) *error = "WASAPI input device not found: " + config.in_device;
            return false;
        }
        p->in_device_id = get_device_id(dev);
        p->in_device_name = get_device_name(dev);
        const std::string lowName = tolower_ascii(p->in_device_name);
        p->in_is_netaudiovs = (lowName.find("netaudiovs") != std::string::npos ||
                               lowName.find("opendvs") != std::string::npos);
        dev->Release();
        if (!config.in_loopback && p->in_is_netaudiovs) {
            // Capturing NetAudioVS WDM Line input via WASAPI In feeds AES67 RX right back into TX.
            p->in_device_id.clear();
            p->has_in = false;
            p->self_input_prevented = true;
        } else {
            p->has_in = true;
            // Shared-mode WASAPI delivers ~10 ms (480 frame) quanta; prime past 1 quantum so 1 ms
            // AES67 TX ticks always have cushion and never hit empty at the 10 ms boundary.
            p->tx_ring.init(capFrames, config.tx_channels, config.sample_rate / 100 + 1);
        }
    }

    if (!config.out_device.empty()) {
        IMMDevice* dev = find_device(en, eRender, config.out_device);
        if (!dev) {
            en->Release();
            delete p;
            if (error) *error = "WASAPI output device not found: " + config.out_device;
            return false;
        }
        p->out_device_id = get_device_id(dev);
        p->out_device_name = get_device_name(dev);
        const std::string lowOutName = tolower_ascii(p->out_device_name);
        p->out_is_netaudiovs = (lowOutName.find("netaudiovs") != std::string::npos ||
                                lowOutName.find("opendvs") != std::string::npos);
        dev->Release();
        if (p->out_is_netaudiovs ||
            (config.in_loopback && p->has_in && !p->in_device_id.empty() && p->in_device_id == p->out_device_id)) {
            // Routing AES67 RX into NetAudioVS WDM Speakers or into the Loopback capture device creates a feedback loop.
            p->out_device_id.clear();
            p->has_out = false;
            p->loopback_feedback_prevented = true;
        } else {
            p->has_out = true;
            // Prime rx_ring to match the configured latency; output_loop() sets lowWater higher
            // than rxPrime so WASAPI never drains dry during a re-prime.
            const uint32_t rxCap = std::max<uint32_t>(config.sample_rate / 10, 2400); // 100 ms
            const uint32_t rxPrime = calc_rx_prime_frames(config.sample_rate, config.latency_ms);
            p->rx_ring.init(rxCap, config.rx_channels, rxPrime);
        }
    }
    en->Release();

    p->running.store(true);
    if (p->has_in) p->in_thread = std::thread(&Impl::input_loop, p);
    if (p->has_out) p->out_thread = std::thread(&Impl::output_loop, p);
    impl_ = p;
    return true;
}

void WasapiBridge::stop() {
    if (!impl_) return;
    impl_->running.store(false);
    if (impl_->in_thread.joinable()) impl_->in_thread.join();
    if (impl_->out_thread.joinable()) impl_->out_thread.join();
    delete impl_;
    impl_ = nullptr;
}

bool WasapiBridge::is_active() const { return impl_ != nullptr && impl_->running.load(); }
bool WasapiBridge::has_input() const { return impl_ != nullptr && impl_->has_in; }
bool WasapiBridge::has_output() const { return impl_ != nullptr && impl_->has_out; }
bool WasapiBridge::in_is_netaudiovs() const { return impl_ != nullptr && impl_->in_is_netaudiovs; }
bool WasapiBridge::out_is_netaudiovs() const { return impl_ != nullptr && impl_->out_is_netaudiovs; }
bool WasapiBridge::feedback_prevented() const { return impl_ != nullptr && impl_->loopback_feedback_prevented; }
bool WasapiBridge::self_input_prevented() const { return impl_ != nullptr && impl_->self_input_prevented; }
std::string WasapiBridge::resolved_in_id() const { return impl_ ? impl_->in_device_id : std::string{}; }
std::string WasapiBridge::resolved_out_id() const { return impl_ ? impl_->out_device_id : std::string{}; }

uint32_t WasapiBridge::read_tx(float* out_interleaved, uint32_t frames) {
    if (!impl_ || !impl_->has_in) return 0;
    return impl_->tx_ring.pull(out_interleaved, frames, impl_->cfg.tx_channels);
}

void WasapiBridge::write_rx(const float* in_interleaved, uint32_t frames) {
    if (!impl_ || !impl_->has_out) return;
    impl_->rx_ring.push(in_interleaved, frames, impl_->cfg.rx_channels);
}

#else

WasapiBridge::~WasapiBridge() = default;
std::vector<WasapiDeviceInfo> WasapiBridge::list_devices() { return {}; }
bool WasapiBridge::start(const WasapiConfig&, std::string* error) {
    if (error) *error = "WASAPI is only supported on Windows";
    return false;
}
void WasapiBridge::stop() {}
bool WasapiBridge::is_active() const { return false; }
bool WasapiBridge::has_input() const { return false; }
bool WasapiBridge::has_output() const { return false; }
bool WasapiBridge::in_is_netaudiovs() const { return false; }
bool WasapiBridge::out_is_netaudiovs() const { return false; }
bool WasapiBridge::feedback_prevented() const { return false; }
bool WasapiBridge::self_input_prevented() const { return false; }
std::string WasapiBridge::resolved_in_id() const { return {}; }
std::string WasapiBridge::resolved_out_id() const { return {}; }
uint32_t WasapiBridge::read_tx(float*, uint32_t) { return 0; }
void WasapiBridge::write_rx(const float*, uint32_t) {}

#endif

} // namespace dvs

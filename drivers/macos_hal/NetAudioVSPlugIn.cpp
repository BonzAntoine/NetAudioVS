// CoreAudio AudioServerPlugIn for NetAudioVS.
// The audio callback only copies between shared memory and CoreAudio buffers; all network
// work lives in the netaudiovs daemon (see docs/ARCHITECTURE.md).
#include <CoreAudio/AudioHardware.h>
#include <CoreAudio/AudioServerPlugIn.h>
#include <CoreFoundation/CoreFoundation.h>
#include <mach/mach_time.h>

#include <algorithm>
#include <atomic>
#include <chrono>
#include <cstring>
#include <thread>
#include <vector>

#include "dvs/shm_bridge.hpp"

namespace {

constexpr AudioObjectID kDriverID = 1;
constexpr AudioObjectID kDeviceID = 2;
constexpr AudioObjectID kStreamInID = 3;
constexpr AudioObjectID kStreamOutID = 4;

constexpr UInt32 kDefaultChannels = 16;
constexpr Float64 kSampleRate = 48000.0;
constexpr UInt32 kDefaultBufferFrames = 512;
// coreaudiod caps BufferFrameSizeRange.mMaximum at ~3/8 of ZeroTimeStampPeriod;
// 16384 frames (~341 ms at 48 kHz) keeps the full [32, 4096] range available.
constexpr UInt32 kZeroTimeStampPeriod = 16384;
constexpr UInt32 kMinBufferFrames = 32;
constexpr UInt32 kMaxBufferFrames = 4096;
constexpr UInt64 kConfigActionChannels = 1;

struct State {
    dvs::ShmBridge shm;
    AudioServerPlugInHostRef host = nullptr;
    mach_timebase_info_data_t timebase{1, 1};
    std::atomic<UInt32> ioClients{0};
    std::atomic<UInt32> bufferFrames{kDefaultBufferFrames};
    std::atomic<UInt32> liveInCh{kDefaultChannels};
    std::atomic<UInt32> liveOutCh{kDefaultChannels};
    std::atomic<UInt32> pendingInCh{kDefaultChannels};
    std::atomic<UInt32> pendingOutCh{kDefaultChannels};
    std::atomic<bool> configPending{false};
    std::atomic<UInt32> negotiatedInCh{kDefaultChannels};
    std::atomic<UInt32> negotiatedOutCh{kDefaultChannels};
    std::atomic<uint64_t> attachedSessionId{0};
    std::atomic<bool> rxPrimed{false};
    std::atomic<bool> watchRunning{false};
    std::thread watchThread;
    std::vector<float> rxScratch;
    std::vector<float> txScratch;
    Float64 anchorSample = 0;
    std::atomic<UInt64> anchorHost{0};
    std::atomic<UInt64> seed{1};

    ~State() {
        watchRunning.store(false);
        if (watchThread.joinable()) watchThread.join();
    }
};

State g;

UInt32 output_channels() {
    const UInt32 live = g.liveOutCh.load(std::memory_order_relaxed);
    if (live > 0) return live;
    const UInt32 ch = g.shm.is_open() ? g.shm.tx_channels() : 0;
    return ch ? ch : kDefaultChannels;
}

UInt32 input_channels() {
    const UInt32 live = g.liveInCh.load(std::memory_order_relaxed);
    if (live > 0) return live;
    const UInt32 ch = g.shm.is_open() ? g.shm.rx_channels() : 0;
    return ch ? ch : kDefaultChannels;
}

void watcher_loop() {
    dvs::ShmBridge probe;
    while (g.watchRunning.load()) {
        std::this_thread::sleep_for(std::chrono::milliseconds(400));
        if (!g.watchRunning.load()) break;
        if (g.configPending.load(std::memory_order_relaxed)) continue;

        if (!probe.attach()) continue;
        const UInt32 curOut = probe.tx_channels() ? probe.tx_channels() : kDefaultChannels;
        const UInt32 curIn = probe.rx_channels() ? probe.rx_channels() : kDefaultChannels;
        const uint64_t curSess = probe.session_id();
        probe.detach();

        const UInt32 lastOut = g.liveOutCh.load(std::memory_order_relaxed);
        const UInt32 lastIn = g.liveInCh.load(std::memory_order_relaxed);
        const uint64_t lastSess = g.attachedSessionId.load(std::memory_order_relaxed);
        if (curOut == lastOut && curIn == lastIn && (curSess == 0 || curSess == lastSess)) continue;

        if (g.host != nullptr && g.host->RequestDeviceConfigurationChange != nullptr) {
            g.pendingOutCh.store(curOut, std::memory_order_relaxed);
            g.pendingInCh.store(curIn, std::memory_order_relaxed);
            g.configPending.store(true, std::memory_order_release);
            if (g.host->RequestDeviceConfigurationChange(g.host, kDeviceID, kConfigActionChannels, nullptr) != noErr) {
                g.configPending.store(false, std::memory_order_release);
            }
        }
    }
}

UInt32 channels_for_scope(AudioObjectPropertyScope scope) {
    return scope == kAudioObjectPropertyScopeInput ? input_channels() : output_channels();
}

void fill_asbd(AudioStreamBasicDescription& asbd, UInt32 channels) {
    std::memset(&asbd, 0, sizeof(asbd));
    asbd.mSampleRate = kSampleRate;
    asbd.mFormatID = kAudioFormatLinearPCM;
    asbd.mFormatFlags = kAudioFormatFlagIsFloat | kAudioFormatFlagIsPacked;
    asbd.mBytesPerPacket = channels * sizeof(Float32);
    asbd.mFramesPerPacket = 1;
    asbd.mBytesPerFrame = channels * sizeof(Float32);
    asbd.mChannelsPerFrame = channels;
    asbd.mBitsPerChannel = 32;
}

struct ChannelLayoutStorage {
    AudioChannelLayoutTag mChannelLayoutTag;
    UInt32 mChannelBitmap;
    UInt32 mNumberChannelDescriptions;
    AudioChannelDescription mChannelDescriptions[dvs::kMaxChannels];
};

UInt32 fill_layout(ChannelLayoutStorage& layout, UInt32 channels) {
    const UInt32 n = std::min<UInt32>(channels, dvs::kMaxChannels);
    std::memset(&layout, 0, sizeof(layout));
    layout.mChannelLayoutTag = kAudioChannelLayoutTag_UseChannelDescriptions;
    layout.mNumberChannelDescriptions = n;
    for (UInt32 c = 0; c < n; ++c) {
        AudioChannelLabel lbl = kAudioChannelLabel_Discrete_0 + c;
        if (c == 0) lbl = kAudioChannelLabel_Left;
        else if (c == 1) lbl = kAudioChannelLabel_Right;
        layout.mChannelDescriptions[c].mChannelLabel = lbl;
    }
    return static_cast<UInt32>(offsetof(ChannelLayoutStorage, mChannelDescriptions) +
                               n * sizeof(AudioChannelDescription));
}

} // namespace

namespace {
struct Desc { UInt32 size = 0; const void* bytes = nullptr; CFTypeRef cf = nullptr; bool ok = false; };
Desc raw(UInt32 n, const void* p) { return {n, p, nullptr, true}; }
Desc string_desc(CFStringRef s) { thread_local CFStringRef value; value = s; return {sizeof(value), &value, s, true}; }
bool device(AudioObjectID id) { return id == kDeviceID; }
bool stream(AudioObjectID id) { return id == kStreamInID || id == kStreamOutID; }

Desc describe(AudioObjectID obj, const AudioObjectPropertyAddress& a) {
    const auto s = a.mSelector;
    const auto scope = a.mScope;
    if (s == kAudioObjectPropertyBaseClass) {
        static const UInt32 v = kAudioObjectClassID; return raw(sizeof(v), &v);
    }
    if (s == kAudioObjectPropertyClass) {
        static const UInt32 plugin = kAudioPlugInClassID, dev = kAudioDeviceClassID, str = kAudioStreamClassID;
        if (obj == kDriverID) return raw(sizeof(plugin), &plugin);
        if (device(obj)) return raw(sizeof(dev), &dev);
        if (stream(obj)) return raw(sizeof(str), &str);
    }
    if (s == kAudioObjectPropertyOwner) {
        static const UInt32 none = kAudioObjectUnknown, owner = kDriverID;
        if (obj == kDriverID) return raw(sizeof(none), &none);
        if (device(obj) || stream(obj)) return raw(sizeof(owner), &owner);
    }
    if (s == kAudioObjectPropertyName || s == kAudioObjectPropertyManufacturer) {
        if (obj == kStreamInID) return string_desc(CFSTR("NetAudioVS Input"));
        if (obj == kStreamOutID) return string_desc(CFSTR("NetAudioVS Output"));
        if (obj == kDriverID || device(obj)) return string_desc(CFSTR("NetAudioVS"));
    }
    if (s == kAudioObjectPropertyOwnedObjects) {
        static const AudioObjectID children[] = {kStreamInID, kStreamOutID};
        static const AudioObjectID dev[] = {kDeviceID};
        if (obj == kDriverID) return raw(sizeof(dev), dev);
        if (device(obj)) return raw(sizeof(children), children);
        return raw(0, nullptr);
    }
    if (obj == kDriverID) {
        if (s == kAudioPlugInPropertyDeviceList) {
            static const AudioObjectID dev[] = {kDeviceID}; return raw(sizeof(dev), dev);
        }
        if (s == kAudioObjectPropertyControlList) {
            return raw(0, nullptr);
        }
    }
    if (device(obj)) {
        if (s == kAudioDevicePropertyDeviceUID || s == kAudioDevicePropertyModelUID)
            return string_desc(CFSTR("NetAudioVS:Virtual"));
        if (s == kAudioDevicePropertyTransportType) {
            static const UInt32 v = kAudioDeviceTransportTypeVirtual; return raw(sizeof(v), &v);
        }
        if (s == kAudioDevicePropertyDeviceIsAlive ||
            s == kAudioDevicePropertyDeviceCanBeDefaultDevice ||
            s == kAudioDevicePropertyDeviceCanBeDefaultSystemDevice) {
            static const UInt32 yes = 1; return raw(sizeof(yes), &yes);
        }
        if (s == kAudioDevicePropertyIsHidden) {
            static const UInt32 no = 0; return raw(sizeof(no), &no);
        }
        if (s == kAudioDevicePropertyPreferredChannelsForStereo) {
            static const UInt32 ch[2] = {1, 2}; return raw(sizeof(ch), ch);
        }
        if (s == kAudioObjectPropertyControlList) {
            return raw(0, nullptr);
        }
        if (s == kAudioDevicePropertyDeviceIsRunning) {
            static UInt32 v; v = g.ioClients.load() ? 1 : 0; return raw(sizeof(v), &v);
        }
        if (s == kAudioDevicePropertyClockDomain) {
            static const UInt32 v = 0; return raw(sizeof(v), &v);
        }
        if (s == kAudioDevicePropertyLatency || s == kAudioDevicePropertySafetyOffset) {
            static const UInt32 v = 192; return raw(sizeof(v), &v);
        }
        if (s == kAudioDevicePropertyZeroTimeStampPeriod) {
            static const UInt32 v = kZeroTimeStampPeriod; return raw(sizeof(v), &v);
        }
        if (s == kAudioDevicePropertyBufferFrameSize) {
            static UInt32 v; v = g.bufferFrames.load(); return raw(sizeof(v), &v);
        }
        if (s == kAudioDevicePropertyBufferFrameSizeRange) {
            static const AudioValueRange r{kMinBufferFrames, kMaxBufferFrames}; return raw(sizeof(r), &r);
        }
        if (s == kAudioDevicePropertyNominalSampleRate) {
            static const Float64 v = kSampleRate; return raw(sizeof(v), &v);
        }
        if (s == kAudioDevicePropertyAvailableNominalSampleRates) {
            static const AudioValueRange r[] = {{kSampleRate, kSampleRate}}; return raw(sizeof(r), r);
        }
        if (s == kAudioDevicePropertyStreams) {
            static const AudioObjectID in = kStreamInID, out = kStreamOutID;
            if (scope == kAudioObjectPropertyScopeInput) return raw(sizeof(in), &in);
            if (scope == kAudioObjectPropertyScopeOutput) return raw(sizeof(out), &out);
            static const AudioObjectID both[] = {kStreamInID, kStreamOutID}; return raw(sizeof(both), both);
        }
    }

    if (device(obj)) {
        if (s == kAudioDevicePropertyStreamConfiguration) {
            static AudioBufferList list;
            const UInt32 ch = channels_for_scope(scope);
            if (g.ioClients.load(std::memory_order_relaxed) == 0) {
                if (scope == kAudioObjectPropertyScopeInput) g.negotiatedInCh.store(ch, std::memory_order_relaxed);
                else if (scope == kAudioObjectPropertyScopeOutput) g.negotiatedOutCh.store(ch, std::memory_order_relaxed);
            }
            list.mNumberBuffers = 1; list.mBuffers[0].mNumberChannels = ch;
            list.mBuffers[0].mDataByteSize = ch * sizeof(Float32) * g.bufferFrames.load();
            list.mBuffers[0].mData = nullptr; return raw(sizeof(list), &list);
        }
        if (s == kAudioDevicePropertyPreferredChannelLayout) {
            static ChannelLayoutStorage layout;
            const UInt32 ch = channels_for_scope(scope);
            const UInt32 bytes = fill_layout(layout, ch);
            return raw(bytes, &layout);
        }
    }
    if (stream(obj)) {
        const bool in = obj == kStreamInID;
        if (s == kAudioStreamPropertyDirection) {
            static const UInt32 input = 1, output = 0; return raw(sizeof(UInt32), in ? &input : &output);
        }
        if (s == kAudioStreamPropertyTerminalType) {
            static const UInt32 v = kAudioStreamTerminalTypeLine; return raw(sizeof(v), &v);
        }
        if (s == kAudioStreamPropertyStartingChannel) {
            static const UInt32 v = 1; return raw(sizeof(v), &v);
        }
        if (s == kAudioStreamPropertyLatency) {
            static const UInt32 v = 0; return raw(sizeof(v), &v);
        }
        if (s == kAudioStreamPropertyVirtualFormat || s == kAudioStreamPropertyPhysicalFormat) {
            const UInt32 ch = in ? input_channels() : output_channels();
            if (g.ioClients.load(std::memory_order_relaxed) == 0) {
                if (in) g.negotiatedInCh.store(ch, std::memory_order_relaxed);
                else g.negotiatedOutCh.store(ch, std::memory_order_relaxed);
            }
            static AudioStreamBasicDescription f; fill_asbd(f, ch);
            return raw(sizeof(f), &f);
        }
        if (s == kAudioStreamPropertyAvailableVirtualFormats || s == kAudioStreamPropertyAvailablePhysicalFormats) {
            static AudioStreamRangedDescription f;
            fill_asbd(f.mFormat, in ? input_channels() : output_channels());
            f.mSampleRateRange = {kSampleRate, kSampleRate}; return raw(sizeof(f), &f);
        }
    }
    return {};
}
} // namespace


namespace {

AudioServerPlugInDriverInterface* gInterface = nullptr;

OSStatus STDMETHODCALLTYPE QueryInterfaceImpl(void*, REFIID uuid, LPVOID* out);
ULONG STDMETHODCALLTYPE AddRefImpl(void*);
ULONG STDMETHODCALLTYPE ReleaseImpl(void*);
OSStatus STDMETHODCALLTYPE InitializeImpl(AudioServerPlugInDriverRef, AudioServerPlugInHostRef);
OSStatus STDMETHODCALLTYPE CreateDeviceImpl(AudioServerPlugInDriverRef, CFDictionaryRef,
                                            const AudioServerPlugInClientInfo*, AudioObjectID*);
OSStatus STDMETHODCALLTYPE DestroyDeviceImpl(AudioServerPlugInDriverRef, AudioObjectID);
OSStatus STDMETHODCALLTYPE AddDeviceClientImpl(AudioServerPlugInDriverRef, AudioObjectID,
                                               const AudioServerPlugInClientInfo*);
OSStatus STDMETHODCALLTYPE RemoveDeviceClientImpl(AudioServerPlugInDriverRef, AudioObjectID,
                                                  const AudioServerPlugInClientInfo*);
OSStatus STDMETHODCALLTYPE PerformDeviceConfigurationChangeImpl(AudioServerPlugInDriverRef,
                                                                AudioObjectID, UInt64, void*);
OSStatus STDMETHODCALLTYPE AbortDeviceConfigurationChangeImpl(AudioServerPlugInDriverRef,
                                                              AudioObjectID, UInt64, void*);
Boolean STDMETHODCALLTYPE HasPropertyImpl(AudioServerPlugInDriverRef, AudioObjectID, pid_t,
                                          const AudioObjectPropertyAddress*);
OSStatus STDMETHODCALLTYPE IsPropertySettableImpl(AudioServerPlugInDriverRef, AudioObjectID, pid_t,
                                                  const AudioObjectPropertyAddress*, Boolean*);
OSStatus STDMETHODCALLTYPE GetPropertyDataSizeImpl(AudioServerPlugInDriverRef, AudioObjectID, pid_t,
                                                   const AudioObjectPropertyAddress*, UInt32,
                                                   const void*, UInt32*);
OSStatus STDMETHODCALLTYPE GetPropertyDataImpl(AudioServerPlugInDriverRef, AudioObjectID, pid_t,
                                               const AudioObjectPropertyAddress*, UInt32, const void*,
                                               UInt32, UInt32*, void*);
OSStatus STDMETHODCALLTYPE SetPropertyDataImpl(AudioServerPlugInDriverRef, AudioObjectID, pid_t,
                                               const AudioObjectPropertyAddress*, UInt32, const void*,
                                               UInt32, const void*);
OSStatus STDMETHODCALLTYPE StartIOImpl(AudioServerPlugInDriverRef, AudioObjectID, UInt32);
OSStatus STDMETHODCALLTYPE StopIOImpl(AudioServerPlugInDriverRef, AudioObjectID, UInt32);
OSStatus STDMETHODCALLTYPE GetZeroTimeStampImpl(AudioServerPlugInDriverRef, AudioObjectID, UInt32,
                                                Float64*, UInt64*, UInt64*);
OSStatus STDMETHODCALLTYPE WillDoIOOperationImpl(AudioServerPlugInDriverRef, AudioObjectID, UInt32, UInt32,
                                                 Boolean*, Boolean*);
OSStatus STDMETHODCALLTYPE BeginIOOperationImpl(AudioServerPlugInDriverRef, AudioObjectID, UInt32,
                                                UInt32, UInt32,
                                                const AudioServerPlugInIOCycleInfo*);
OSStatus STDMETHODCALLTYPE DoIOOperationImpl(AudioServerPlugInDriverRef, AudioObjectID,
                                             AudioObjectID, UInt32, UInt32, UInt32,
                                             const AudioServerPlugInIOCycleInfo*, void*, void*);
OSStatus STDMETHODCALLTYPE EndIOOperationImpl(AudioServerPlugInDriverRef, AudioObjectID, UInt32,
                                              UInt32, UInt32,
                                              const AudioServerPlugInIOCycleInfo*);

AudioServerPlugInDriverInterface gDriverInterface = {
    nullptr,
    QueryInterfaceImpl,
    AddRefImpl,
    ReleaseImpl,
    InitializeImpl,
    CreateDeviceImpl,
    DestroyDeviceImpl,
    AddDeviceClientImpl,
    RemoveDeviceClientImpl,
    PerformDeviceConfigurationChangeImpl,
    AbortDeviceConfigurationChangeImpl,
    HasPropertyImpl,
    IsPropertySettableImpl,
    GetPropertyDataSizeImpl,
    GetPropertyDataImpl,
    SetPropertyDataImpl,
    StartIOImpl,
    StopIOImpl,
    GetZeroTimeStampImpl,
    WillDoIOOperationImpl,
    BeginIOOperationImpl,
    DoIOOperationImpl,
    EndIOOperationImpl,
};

} // namespace

extern "C" void* NetAudioVS_Create(CFAllocatorRef, CFUUIDRef requested_type) {
    // coreaudiod asks for the driver *interface* UUID, not the plug-in type UUID. Accept
    // either (and anything else) so the factory never hands the host a NULL driver ref.
    (void)requested_type;
    gInterface = &gDriverInterface;
    return &gInterface;
}


namespace {

OSStatus STDMETHODCALLTYPE QueryInterfaceImpl(void*, REFIID uuid, LPVOID* out) {
    if (out == nullptr) return E_POINTER;
    // AudioServerPlugInDriverRef is a double pointer (AudioServerPlugInDriverInterface**),
    // i.e. &gInterface — NOT &gDriverInterface (whose first field _reserved is nullptr).
    (void)uuid;
    gInterface = &gDriverInterface;
    *out = &gInterface;
    return S_OK;
}

ULONG STDMETHODCALLTYPE AddRefImpl(void*) { return 1; }
ULONG STDMETHODCALLTYPE ReleaseImpl(void*) { return 1; }

OSStatus STDMETHODCALLTYPE InitializeImpl(AudioServerPlugInDriverRef, AudioServerPlugInHostRef host) {
    g.host = host;
    mach_timebase_info(&g.timebase);
    if (g.timebase.denom == 0) g.timebase = {1, 1};
    g.rxScratch.assign(static_cast<size_t>(kMaxBufferFrames) * dvs::kMaxChannels, 0.0f);
    g.txScratch.assign(static_cast<size_t>(kMaxBufferFrames) * dvs::kMaxChannels, 0.0f);
    // The daemon may not be running yet; attach() failing just means silence until it is.
    g.shm.attach();
    g.attachedSessionId.store(g.shm.session_id(), std::memory_order_relaxed);
    const UInt32 inCh = (g.shm.is_open() && g.shm.rx_channels()) ? g.shm.rx_channels() : kDefaultChannels;
    const UInt32 outCh = (g.shm.is_open() && g.shm.tx_channels()) ? g.shm.tx_channels() : kDefaultChannels;
    g.liveInCh.store(inCh, std::memory_order_relaxed);
    g.liveOutCh.store(outCh, std::memory_order_relaxed);
    g.pendingInCh.store(inCh, std::memory_order_relaxed);
    g.pendingOutCh.store(outCh, std::memory_order_relaxed);
    g.negotiatedInCh.store(inCh, std::memory_order_relaxed);
    g.negotiatedOutCh.store(outCh, std::memory_order_relaxed);
    if (!g.watchRunning.exchange(true)) {
        g.watchThread = std::thread(watcher_loop);
    }
    return noErr;
}

OSStatus STDMETHODCALLTYPE CreateDeviceImpl(AudioServerPlugInDriverRef, CFDictionaryRef,
                                            const AudioServerPlugInClientInfo*, AudioObjectID*) {
    return kAudioHardwareIllegalOperationError;
}

OSStatus STDMETHODCALLTYPE DestroyDeviceImpl(AudioServerPlugInDriverRef, AudioObjectID) {
    return kAudioHardwareIllegalOperationError;
}

OSStatus STDMETHODCALLTYPE AddDeviceClientImpl(AudioServerPlugInDriverRef, AudioObjectID,
                                               const AudioServerPlugInClientInfo*) { return noErr; }
OSStatus STDMETHODCALLTYPE RemoveDeviceClientImpl(AudioServerPlugInDriverRef, AudioObjectID,
                                                  const AudioServerPlugInClientInfo*) { return noErr; }
OSStatus STDMETHODCALLTYPE PerformDeviceConfigurationChangeImpl(AudioServerPlugInDriverRef,
        AudioObjectID device, UInt64 action, void*) {
    if (device == kDeviceID && action == kConfigActionChannels) {
        const UInt32 inCh = g.pendingInCh.load(std::memory_order_relaxed);
        const UInt32 outCh = g.pendingOutCh.load(std::memory_order_relaxed);
        g.liveInCh.store(inCh, std::memory_order_relaxed);
        g.liveOutCh.store(outCh, std::memory_order_relaxed);
        g.negotiatedInCh.store(inCh, std::memory_order_relaxed);
        g.negotiatedOutCh.store(outCh, std::memory_order_relaxed);
        g.shm.attach();
        g.attachedSessionId.store(g.shm.session_id(), std::memory_order_relaxed);
        g.rxPrimed.store(false, std::memory_order_relaxed);
    }
    g.configPending.store(false, std::memory_order_release);
    return noErr;
}
OSStatus STDMETHODCALLTYPE AbortDeviceConfigurationChangeImpl(AudioServerPlugInDriverRef,
        AudioObjectID, UInt64, void*) {
    g.configPending.store(false, std::memory_order_release);
    return noErr;
}

Boolean STDMETHODCALLTYPE HasPropertyImpl(AudioServerPlugInDriverRef, AudioObjectID object,
                                          pid_t, const AudioObjectPropertyAddress* address) {
    if (address == nullptr) return false;
    if (object == kDriverID && address->mSelector == kAudioPlugInPropertyTranslateUIDToDevice) return true;
    return describe(object, *address).ok;
}

OSStatus STDMETHODCALLTYPE IsPropertySettableImpl(AudioServerPlugInDriverRef, AudioObjectID object,
                                                  pid_t, const AudioObjectPropertyAddress* address,
                                                  Boolean* out) {
    if (address == nullptr || out == nullptr) return kAudioHardwareIllegalOperationError;
    *out = object == kDeviceID &&
        (address->mSelector == kAudioDevicePropertyNominalSampleRate ||
         address->mSelector == kAudioDevicePropertyBufferFrameSize);
    return noErr;
}

OSStatus STDMETHODCALLTYPE GetPropertyDataSizeImpl(AudioServerPlugInDriverRef, AudioObjectID object,
                                                   pid_t, const AudioObjectPropertyAddress* address,
                                                   UInt32, const void*, UInt32* out_size) {
    if (address == nullptr || out_size == nullptr) return kAudioHardwareIllegalOperationError;
    if (object == kDriverID && address->mSelector == kAudioPlugInPropertyTranslateUIDToDevice) {
        *out_size = sizeof(AudioObjectID);
        return noErr;
    }
    const Desc d = describe(object, *address);
    if (!d.ok) return kAudioHardwareUnknownPropertyError;
    *out_size = d.size;
    return noErr;
}

OSStatus STDMETHODCALLTYPE GetPropertyDataImpl(AudioServerPlugInDriverRef, AudioObjectID object,
                                               pid_t, const AudioObjectPropertyAddress* address,
                                               UInt32 in_qualifier_size, const void* in_qualifier_data,
                                               UInt32 size, UInt32* out_size,
                                               void* out_data) {
    if (address == nullptr || out_data == nullptr) return kAudioHardwareIllegalOperationError;
    if (object == kDriverID && address->mSelector == kAudioPlugInPropertyTranslateUIDToDevice) {
        if (size < sizeof(AudioObjectID)) return kAudioHardwareBadPropertySizeError;
        AudioObjectID result = kAudioObjectUnknown;
        if (in_qualifier_size == sizeof(CFStringRef) && in_qualifier_data != nullptr) {
            CFStringRef uid = nullptr;
            std::memcpy(&uid, in_qualifier_data, sizeof(uid));
            if (uid != nullptr && CFStringCompare(uid, CFSTR("NetAudioVS:Virtual"), 0) == kCFCompareEqualTo) {
                result = kDeviceID;
            }
        }
        std::memcpy(out_data, &result, sizeof(result));
        if (out_size != nullptr) *out_size = sizeof(result);
        return noErr;
    }
    const Desc d = describe(object, *address);
    if (!d.ok) return kAudioHardwareUnknownPropertyError;
    if (size < d.size) return kAudioHardwareBadPropertySizeError;
    if (d.size > 0 && d.bytes != nullptr) std::memcpy(out_data, d.bytes, d.size);
    if (d.cf != nullptr) CFRetain(d.cf);
    if (out_size != nullptr) *out_size = d.size;
    return noErr;
}

OSStatus STDMETHODCALLTYPE SetPropertyDataImpl(AudioServerPlugInDriverRef, AudioObjectID object,
                                               pid_t, const AudioObjectPropertyAddress* address,
                                               UInt32, const void*, UInt32 size, const void* data) {
    if (address == nullptr || data == nullptr) return kAudioHardwareIllegalOperationError;
    if (object != kDeviceID) return kAudioHardwareUnknownPropertyError;
    if (address->mSelector == kAudioDevicePropertyNominalSampleRate) {
        if (size < sizeof(Float64)) return kAudioHardwareBadPropertySizeError;
        Float64 rate = 0;
        std::memcpy(&rate, data, sizeof(rate));
        // AES67/Dante interop is fixed at 48 kHz (see docs/PROTOCOL_AES67.md).
        return rate == kSampleRate ? noErr : kAudioDeviceUnsupportedFormatError;
    }
    if (address->mSelector == kAudioDevicePropertyBufferFrameSize) {
        if (size < sizeof(UInt32)) return kAudioHardwareBadPropertySizeError;
        UInt32 frames = 0;
        std::memcpy(&frames, data, sizeof(frames));
        if (frames < kMinBufferFrames || frames > kMaxBufferFrames) return kAudioHardwareBadPropertySizeError;
        g.bufferFrames.store(frames);
        return noErr;
    }
    return kAudioHardwareUnknownPropertyError;
}


OSStatus STDMETHODCALLTYPE StartIOImpl(AudioServerPlugInDriverRef, AudioObjectID, UInt32) {
    if (g.ioClients.fetch_add(1) == 0) {
        // Re-attach on IO start so restarting the daemon never leaves us on an unlinked mmap.
        g.shm.attach();
        g.attachedSessionId.store(g.shm.session_id(), std::memory_order_relaxed);
        g.rxPrimed.store(false, std::memory_order_relaxed);
        g.anchorSample = 0;
        g.anchorHost.store(mach_absolute_time(), std::memory_order_release);
        g.seed.fetch_add(1, std::memory_order_release);
    }
    return noErr;
}

OSStatus STDMETHODCALLTYPE StopIOImpl(AudioServerPlugInDriverRef, AudioObjectID, UInt32) {
    UInt32 count = g.ioClients.load();
    while (count > 0 && !g.ioClients.compare_exchange_weak(count, count - 1)) {}
    return noErr;
}

OSStatus STDMETHODCALLTYPE GetZeroTimeStampImpl(AudioServerPlugInDriverRef, AudioObjectID, UInt32,
                                                Float64* sample_time, UInt64* host_time, UInt64* seed) {
    if (!sample_time || !host_time || !seed) return kAudioHardwareIllegalOperationError;
    const UInt64 now = mach_absolute_time();
    const UInt64 anchor = g.anchorHost.load(std::memory_order_acquire);
    const UInt64 elapsed = (now >= anchor) ? (now - anchor) : 0;
    const long double ns = static_cast<long double>(elapsed) * g.timebase.numer / g.timebase.denom;
    const Float64 frames = static_cast<Float64>(ns * kSampleRate / 1.0e9L);
    const UInt64 periods = static_cast<UInt64>(frames / kZeroTimeStampPeriod);
    *sample_time = g.anchorSample + periods * kZeroTimeStampPeriod;
    const long double period_ns = static_cast<long double>(periods * kZeroTimeStampPeriod) * 1.0e9L / kSampleRate;
    *host_time = anchor + static_cast<UInt64>(period_ns * g.timebase.denom / g.timebase.numer);
    *seed = g.seed.load(std::memory_order_acquire);
    return noErr;
}

OSStatus STDMETHODCALLTYPE WillDoIOOperationImpl(AudioServerPlugInDriverRef, AudioObjectID,
                                                 UInt32 /*client_id*/, UInt32 operation,
                                                 Boolean* will_do, Boolean* in_place) {
    if (!will_do || !in_place) return kAudioHardwareIllegalOperationError;
    *will_do = operation == kAudioServerPlugInIOOperationReadInput ||
               operation == kAudioServerPlugInIOOperationWriteMix;
    *in_place = true;
    return noErr;
}

OSStatus STDMETHODCALLTYPE BeginIOOperationImpl(AudioServerPlugInDriverRef, AudioObjectID, UInt32,
                                                UInt32, UInt32,
                                                const AudioServerPlugInIOCycleInfo*) { return noErr; }

OSStatus STDMETHODCALLTYPE DoIOOperationImpl(AudioServerPlugInDriverRef, AudioObjectID,
                                             AudioObjectID stream_id, UInt32 /*client_id*/,
                                             UInt32 operation, UInt32 frames,
                                             const AudioServerPlugInIOCycleInfo*,
                                             void* main_buffer, void*) {
    if (main_buffer == nullptr || frames == 0) return noErr;
    const bool input = operation == kAudioServerPlugInIOOperationReadInput;
    const bool output = operation == kAudioServerPlugInIOOperationWriteMix;
    if (!input && !output) return noErr;

    const UInt32 hostCh = input
        ? g.negotiatedInCh.load(std::memory_order_relaxed)
        : g.negotiatedOutCh.load(std::memory_order_relaxed);
    const UInt32 channels = hostCh ? hostCh : (input ? input_channels() : output_channels());
    const size_t samples = static_cast<size_t>(frames) * channels;
    if (input) {
        if (stream_id != kStreamInID) { std::memset(main_buffer, 0, samples * sizeof(Float32)); return noErr; }
        if (!g.shm.is_open()) g.shm.attach();
        if (g.shm.is_open()) {
            const UInt32 safeFrames = std::min<UInt32>(frames, kMaxBufferFrames);
            const UInt32 primeFrames = std::min<UInt32>(
                4800,
                safeFrames + std::max<UInt32>(safeFrames / 2, 528));
            const UInt32 buffered = g.shm.rx_buffered_frames();
            bool primed = g.rxPrimed.load(std::memory_order_relaxed);
            if (!primed && buffered >= primeFrames) {
                primed = true;
                g.rxPrimed.store(true, std::memory_order_relaxed);
            } else if (primed && buffered == 0) {
                primed = false;
                g.rxPrimed.store(false, std::memory_order_relaxed);
            }
            const UInt32 shmCh = g.shm.rx_channels();
            if (!primed) {
                std::memset(main_buffer, 0, samples * sizeof(Float32));
            } else if (shmCh == channels) {
                g.shm.read_rx(static_cast<float*>(main_buffer), frames);
            } else if (shmCh > 0 && shmCh <= dvs::kMaxChannels && !g.rxScratch.empty()) {
                g.shm.read_rx(g.rxScratch.data(), safeFrames);
                auto* out = static_cast<float*>(main_buffer);
                std::memset(out, 0, samples * sizeof(Float32));
                const UInt32 copyCh = std::min(shmCh, channels);
                for (UInt32 f = 0; f < safeFrames; ++f) {
                    for (UInt32 c = 0; c < copyCh; ++c) {
                        out[static_cast<size_t>(f) * channels + c] =
                            g.rxScratch[static_cast<size_t>(f) * shmCh + c];
                    }
                }
            } else {
                std::memset(main_buffer, 0, samples * sizeof(Float32));
            }
            g.shm.note_driver_heartbeat();
        } else {
            g.rxPrimed.store(false, std::memory_order_relaxed);
            std::memset(main_buffer, 0, samples * sizeof(Float32));
        }
    } else {
        if (stream_id != kStreamOutID) return noErr;
        if (!g.shm.is_open()) g.shm.attach();
        if (g.shm.is_open()) {
            const UInt32 shmCh = g.shm.tx_channels();
            if (shmCh == channels) {
                g.shm.write_tx(static_cast<const float*>(main_buffer), frames);
            } else if (shmCh > 0 && shmCh <= dvs::kMaxChannels && !g.txScratch.empty()) {
                const UInt32 safeFrames = std::min<UInt32>(frames, kMaxBufferFrames);
                const auto* in = static_cast<const float*>(main_buffer);
                std::fill_n(g.txScratch.data(), static_cast<size_t>(safeFrames) * shmCh, 0.0f);
                const UInt32 copyCh = std::min(shmCh, channels);
                for (UInt32 f = 0; f < safeFrames; ++f) {
                    for (UInt32 c = 0; c < copyCh; ++c) {
                        g.txScratch[static_cast<size_t>(f) * shmCh + c] =
                            in[static_cast<size_t>(f) * channels + c];
                    }
                }
                g.shm.write_tx(g.txScratch.data(), safeFrames);
            }
            g.shm.note_driver_heartbeat();
        }
    }
    return noErr;
}

OSStatus STDMETHODCALLTYPE EndIOOperationImpl(AudioServerPlugInDriverRef, AudioObjectID, UInt32,
                                              UInt32, UInt32,
                                              const AudioServerPlugInIOCycleInfo*) { return noErr; }

} // namespace

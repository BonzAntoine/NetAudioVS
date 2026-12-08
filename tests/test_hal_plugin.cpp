// Loads the built NetAudioVS.driver in-process and exercises the AudioServerPlugIn interface.
// This validates the plug-in without installing it into /Library/Audio/Plug-Ins/HAL
// (installing + `killall coreaudiod` needs sudo, so it stays a manual step).
#include <CoreAudio/AudioHardware.h>
#include <CoreAudio/AudioServerPlugIn.h>
#include <CoreFoundation/CoreFoundation.h>
#include <dlfcn.h>

#include <cmath>
#include <cstdio>
#include <cstdlib>
#include <cstring>
#include <vector>

#include "dvs/shm_bridge.hpp"

namespace {

int g_failures = 0;
AudioServerPlugInDriverInterface** g_ref = nullptr;

#define CHECK(cond)                                                             \
    do {                                                                        \
        if (!(cond)) {                                                          \
            std::fprintf(stderr, "FAIL %s:%d  %s\n", __FILE__, __LINE__, #cond); \
            ++g_failures;                                                       \
        }                                                                       \
    } while (0)

constexpr AudioObjectID kDeviceID = 2;
constexpr AudioObjectID kStreamInID = 3;
constexpr AudioObjectID kStreamOutID = 4;

AudioObjectPropertyAddress addr(AudioObjectPropertySelector sel,
                                AudioObjectPropertyScope scope = kAudioObjectPropertyScopeGlobal) {
    return AudioObjectPropertyAddress{sel, scope, kAudioObjectPropertyElementMain};
}

bool has(AudioServerPlugInDriverInterface* iface, AudioObjectID object,
         const AudioObjectPropertyAddress& a) {
    return iface->HasProperty(g_ref, object, 0, &a) != 0;
}

UInt32 size_of(AudioServerPlugInDriverInterface* iface, AudioObjectID object,
               const AudioObjectPropertyAddress& a) {
    UInt32 size = 0;
    if (iface->GetPropertyDataSize(g_ref, object, 0, &a, 0, nullptr, &size) != noErr) return 0;
    return size;
}

template <typename T>
bool get(AudioServerPlugInDriverInterface* iface, AudioObjectID object,
         const AudioObjectPropertyAddress& a, T* out) {
    UInt32 used = 0;
    return iface->GetPropertyData(g_ref, object, 0, &a, 0, nullptr, sizeof(T), &used, out) == noErr &&
           used == sizeof(T);
}

} // namespace

int main(int argc, char** argv) {
    if (argc < 2) {
        std::fprintf(stderr, "usage: test_hal_plugin <path to NetAudioVS bundle binary>\n");
        return 2;
    }

    // Isolate test shared memory from any live netaudiovs daemon.
    ::setenv("NETAUDIOVS_SHM_NAME", "NetAudioVSShmTestHal", 1);

    // Stand in for the daemon: publish the SHM segment the driver attaches to.
    dvs::ShmBridge daemon;
    if (!daemon.create(48000, 8, 4, 4)) {
        std::fprintf(stderr, "FAIL cannot create shared memory segment\n");
        return 1;
    }

    void* module = dlopen(argv[1], RTLD_NOW);
    if (module == nullptr) {
        std::fprintf(stderr, "FAIL dlopen: %s\n", dlerror());
        return 1;
    }

    using CreateFn = void* (*)(CFAllocatorRef, CFUUIDRef);
    auto create = reinterpret_cast<CreateFn>(dlsym(module, "NetAudioVS_Create"));
    CHECK(create != nullptr);
    if (create == nullptr) return 1;

    // The factory must never hand back NULL: coreaudiod asks for the driver interface
    // UUID, not the plug-in type UUID.
    CFUUIDRef type_uuid = kAudioServerPlugInTypeUUID;
    CHECK(create(kCFAllocatorDefault, type_uuid) != nullptr);
    CFUUIDRef iface_uuid = CFUUIDCreateFromString(
        kCFAllocatorDefault, CFSTR("EEA5773D-CC43-49F1-8E00-8F96E7D23B17"));
    CHECK(create(kCFAllocatorDefault, iface_uuid) != nullptr);
    if (iface_uuid) CFRelease(iface_uuid);

    auto** ref = reinterpret_cast<AudioServerPlugInDriverInterface**>(
        create(kCFAllocatorDefault, kAudioServerPlugInTypeUUID));
    CHECK(ref != nullptr);
    if (ref == nullptr) return 1;
    g_ref = ref;
    AudioServerPlugInDriverInterface* iface = *ref;
    CHECK(iface != nullptr);
    // The host passes UUIDs we may not expect; QueryInterface must hand back a valid
    // AudioServerPlugInDriverRef (double pointer), never a raw vtable pointer or NULL.
    CFUUIDRef random_uuid = CFUUIDCreateFromString(
        kCFAllocatorDefault, CFSTR("11111111-2222-3333-4444-555555555555"));
    void* out = nullptr;
    CHECK(iface->QueryInterface(ref, CFUUIDGetUUIDBytes(random_uuid), &out) == S_OK);
    CHECK(out == static_cast<void*>(ref));
    if (random_uuid) CFRelease(random_uuid);

    auto** queried_ref = reinterpret_cast<AudioServerPlugInDriverInterface**>(out);
    CHECK(queried_ref != nullptr && *queried_ref == iface);
    static AudioServerPlugInHostInterface host_iface{};
    host_iface.PropertiesChanged = [](AudioServerPlugInHostRef, AudioObjectID, UInt32,
                                      const AudioObjectPropertyAddress*) -> OSStatus { return noErr; };
    CHECK((*queried_ref)->Initialize(queried_ref, &host_iface) == noErr);

    // --- Device object -----------------------------------------------------------------
    CFStringRef name = nullptr;
    CHECK(get(iface, kDeviceID, addr(kAudioObjectPropertyName), &name));
    CHECK(name != nullptr);
    if (name) {
        CHECK(CFStringCompare(name, CFSTR("NetAudioVS"), 0) == kCFCompareEqualTo);
        CFRelease(name);
    }

    CFStringRef uid = nullptr;
    CHECK(get(iface, kDeviceID, addr(kAudioDevicePropertyDeviceUID), &uid));
    if (uid) {
        CHECK(CFStringCompare(uid, CFSTR("NetAudioVS:Virtual"), 0) == kCFCompareEqualTo);
        CFRelease(uid);
    }

    Float64 rate = 0;
    CHECK(get(iface, kDeviceID, addr(kAudioDevicePropertyNominalSampleRate), &rate));
    CHECK(rate == 48000.0);

    // Channel counts come from the shared memory header (8 out / 4 in).
    AudioBufferList out_config{};
    UInt32 used = 0;
    auto out_cfg_addr = addr(kAudioDevicePropertyStreamConfiguration, kAudioObjectPropertyScopeOutput);
    CHECK(iface->GetPropertyData(g_ref, kDeviceID, 0, &out_cfg_addr, 0, nullptr,
                                 sizeof(out_config), &used, &out_config) == noErr);
    CHECK(out_config.mNumberBuffers == 1);
    CHECK(out_config.mBuffers[0].mNumberChannels == 8);

    AudioBufferList in_config{};
    auto in_cfg_addr = addr(kAudioDevicePropertyStreamConfiguration, kAudioObjectPropertyScopeInput);
    CHECK(iface->GetPropertyData(g_ref, kDeviceID, 0, &in_cfg_addr, 0, nullptr,
                                 sizeof(in_config), &used, &in_config) == noErr);
    CHECK(in_config.mBuffers[0].mNumberChannels == 4);


    // Streams
    AudioObjectID out_stream = 0;
    CHECK(get(iface, kDeviceID, addr(kAudioDevicePropertyStreams, kAudioObjectPropertyScopeOutput), &out_stream));
    CHECK(out_stream == kStreamOutID);
    AudioObjectID in_stream = 0;
    CHECK(get(iface, kDeviceID, addr(kAudioDevicePropertyStreams, kAudioObjectPropertyScopeInput), &in_stream));
    CHECK(in_stream == kStreamInID);

    UInt32 direction = 99;
    CHECK(get(iface, kStreamOutID, addr(kAudioStreamPropertyDirection), &direction));
    CHECK(direction == 0); // output
    CHECK(get(iface, kStreamInID, addr(kAudioStreamPropertyDirection), &direction));
    CHECK(direction == 1); // input

    AudioStreamBasicDescription asbd{};
    CHECK(get(iface, kStreamOutID, addr(kAudioStreamPropertyVirtualFormat), &asbd));
    CHECK(asbd.mSampleRate == 48000.0);
    CHECK(asbd.mChannelsPerFrame == 8);
    CHECK(asbd.mBitsPerChannel == 32);
    CHECK((asbd.mFormatFlags & kAudioFormatFlagIsFloat) != 0);

    // Sample rate is fixed at 48 kHz for AES67/Dante interop.
    Float64 wrong = 44100.0;
    auto rate_addr = addr(kAudioDevicePropertyNominalSampleRate);
    CHECK(iface->SetPropertyData(g_ref, kDeviceID, 0, &rate_addr, 0, nullptr,
                                 sizeof(wrong), &wrong) != noErr);
    Float64 right = 48000.0;
    CHECK(iface->SetPropertyData(g_ref, kDeviceID, 0, &rate_addr, 0, nullptr,
                                 sizeof(right), &right) == noErr);

    // --- Audio path --------------------------------------------------------------------
    CHECK(iface->StartIO(ref, kDeviceID, 1) == noErr);

    Float64 sample_time = 0;
    UInt64 host_time = 0, seed = 0;
    CHECK(iface->GetZeroTimeStamp(ref, kDeviceID, 1, &sample_time, &host_time, &seed) == noErr);
    CHECK(seed > 0);

    Boolean will_do = 0, in_place = 0;
    CHECK(iface->WillDoIOOperation(ref, kDeviceID, 1, kAudioServerPlugInIOOperationWriteMix,
                                   &will_do, &in_place) == noErr);
    CHECK(will_do != 0);

    AudioServerPlugInIOCycleInfo cycle{};
    const UInt32 frames = 48;
    std::vector<float> play(static_cast<size_t>(frames) * 8, 0.5f);
    CHECK(iface->DoIOOperation(ref, kDeviceID, kStreamOutID, 1,
                              kAudioServerPlugInIOOperationWriteMix, frames, &cycle,
                              play.data(), play.data()) == noErr);
    // Driver wrote the DAW audio into the TX ring that the daemon reads.
    std::vector<float> captured(static_cast<size_t>(frames) * 8, 0.0f);
    CHECK(daemon.read_tx(captured.data(), frames) == frames);
    CHECK(std::fabs(captured[0] - 0.5f) < 1e-6f);
    CHECK(std::fabs(captured.back() - 0.5f) < 1e-6f);

    // RX path primes until 576 frames are buffered; below prime threshold it outputs silence.
    std::vector<float> network(static_cast<size_t>(frames) * 4, 0.75f);
    daemon.write_rx(network.data(), frames);
    std::vector<float> record(static_cast<size_t>(frames) * 4, 0.0f);
    CHECK(iface->DoIOOperation(ref, kDeviceID, kStreamInID, 1,
                              kAudioServerPlugInIOOperationReadInput, frames, &cycle,
                              record.data(), record.data()) == noErr);
    CHECK(std::fabs(record[0]) < 1e-6f);

    for (int i = 0; i < 11; ++i) daemon.write_rx(network.data(), frames);
    CHECK(iface->DoIOOperation(ref, kDeviceID, kStreamInID, 1,
                              kAudioServerPlugInIOOperationReadInput, frames, &cycle,
                              record.data(), record.data()) == noErr);
    CHECK(std::fabs(record[0] - 0.75f) < 1e-6f);
    CHECK(std::fabs(record.back() - 0.75f) < 1e-6f);

    CHECK(iface->StopIO(ref, kDeviceID, 1) == noErr);

    daemon.detach();
    dlclose(module);

    if (g_failures != 0) {
        std::fprintf(stderr, "test_hal_plugin: %d check(s) failed\n", g_failures);
        return 1;
    }
    std::printf("test_hal_plugin: plug-in interface and audio path OK\n");
    return 0;
}


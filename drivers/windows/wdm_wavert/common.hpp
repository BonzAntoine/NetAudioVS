#pragma once

#define _NEW_DELETE_OPERATORS_
#include <ntddk.h>
#include <wdm.h>
#include <wdmsec.h>
#include <portcls.h>
#include <stdunk.h>
#include <ks.h>
#include <ksmedia.h>

#include "dvs/wdm_ioctl.hpp"

#define NETAUDIOVS_POOL_TAG 'SNVA'
#define NETAUDIOVS_RING_CAPACITY_FRAMES 9600U // 200 ms @ 48 kHz

// Non-inline kernel new/delete operators (avoids C4595 and deprecated ExAllocatePoolWithTag).
// Note: stdunk.lib already defines operator delete(void*).
void* __cdecl operator new(size_t size, POOL_TYPE poolType, ULONG tag);
void __cdecl operator delete(void* ptr, size_t size) noexcept;
void __cdecl operator delete(void* ptr, ULONG tag) noexcept;

struct WdmAudioRing {
    KSPIN_LOCK lock;
    INT32* samples; // NonPagedPool: capacity_frames * NETAUDIOVS_WDM_MAX_CHANNELS
    ULONG capacity_frames;
    ULONG active_channels;
    ULONG prime_frames;
    BOOLEAN primed;
    ULONGLONG write_pos;
    ULONGLONG read_pos;
    ULONGLONG overruns;
    ULONGLONG underruns;

    NTSTATUS Initialize(ULONG capacity, ULONG primeFrames = 0);
    void Reset();
    void Destroy();
    ULONG AvailableFrames() const;
    ULONG FreeFrames() const;

    // Pushes `frames` interleaved int32 Q31 samples (`channels` per frame) into ring.
    // Overwrites oldest frames on overflow so real-time audio never blocks.
    void PushFrames(const INT32* src, ULONG frames, USHORT channels);

    // Pulls up to `frames` interleaved int32 Q31 samples (`channels` per frame).
    // Zero-fills remainder if underrun. Returns frames actually read.
    ULONG PullFrames(INT32* dst, ULONG frames, USHORT channels);
};

inline constexpr ULONG kWdmPairCount = NETAUDIOVS_WDM_MAX_CHANNELS / 2;

struct NetAudioVSDriverState {
    WdmAudioRing tx_rings[kWdmPairCount]; // 2ch each: Windows Render -> Daemon AES67 TX
    WdmAudioRing rx_rings[kWdmPairCount]; // 2ch each: Daemon AES67 RX -> Windows Capture
    volatile LONG pair_render_active[kWdmPairCount];
    volatile LONG pair_capture_active[kWdmPairCount];
    volatile LONG render_active;
    volatile LONG capture_active;
    volatile ULONG sample_rate;
    volatile LONG tx_channels;
    volatile LONG rx_channels;
    INT32* exchange_scratch; // NonPagedPoolNx: NETAUDIOVS_WDM_MAX_FRAMES * 2
    FAST_MUTEX exchange_mutex;
    PDEVICE_OBJECT control_device;
    PDRIVER_DISPATCH original_create;
    PDRIVER_DISPATCH original_close;
    PDRIVER_DISPATCH original_cleanup;
    PDRIVER_DISPATCH original_ioctl;
    PDRIVER_UNLOAD original_unload;
};

extern NetAudioVSDriverState g_NetAudioVSState;

NTSTATUS CreateMiniportWaveRT(
    _Out_ PUNKNOWN* Unknown,
    _In_  REFCLSID  ClassId,
    _In_opt_ PUNKNOWN UnknownOuter,
    _In_  POOL_TYPE PoolType,
    _In_  ULONG     PairIndex
);

NTSTATUS CreateMiniportTopology(
    _Out_ PUNKNOWN* Unknown,
    _In_  REFCLSID  ClassId,
    _In_opt_ PUNKNOWN UnknownOuter,
    _In_  POOL_TYPE PoolType,
    _In_  ULONG     PairIndex
);

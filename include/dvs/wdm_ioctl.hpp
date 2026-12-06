#pragma once

// Shared kernel/user-mode IOCTL contract for the OpenDVS WDM WaveRT driver.
// Uses integer Q31 PCM samples across the boundary so the kernel driver never
// touches floating-point / SSE registers.

#ifdef _KERNEL_MODE
  #include <ntddk.h>
  #include <devioctl.h>
#else
  #ifndef WIN32_LEAN_AND_MEAN
    #define WIN32_LEAN_AND_MEAN
  #endif
  #include <windows.h>
  #include <winioctl.h>
  #include <cstdint>
#endif

#define OPENDVS_WDM_DEVICE_NAME   L"\\Device\\OpenDVSWaveRT"
#define OPENDVS_WDM_SYMLINK_NAME  L"\\DosDevices\\OpenDVSWaveRT"
#define OPENDVS_WDM_USER_PATH     "\\\\.\\OpenDVSWaveRT"

#define OPENDVS_WDM_IOCTL_VERSION 1U
#define OPENDVS_WDM_MAX_CHANNELS  16U
#define OPENDVS_WDM_MAX_FRAMES    512U

#define FILE_DEVICE_OPENDVS 0x8000U

#define IOCTL_OPENDVS_GET_STATUS \
    CTL_CODE(FILE_DEVICE_OPENDVS, 0x800, METHOD_BUFFERED, FILE_ANY_ACCESS)

#define IOCTL_OPENDVS_EXCHANGE_AUDIO \
    CTL_CODE(FILE_DEVICE_OPENDVS, 0x801, METHOD_BUFFERED, FILE_ANY_ACCESS)

#pragma pack(push, 8)

typedef struct _OpenDvsWdmStatus {
    unsigned int version;
    unsigned int sample_rate;
    unsigned short tx_channels;
    unsigned short rx_channels;
    unsigned int render_active;
    unsigned int capture_active;
    unsigned int tx_frames_avail;
    unsigned int rx_frames_free;
    unsigned long long tx_overruns;
    unsigned long long rx_underruns;
} OpenDvsWdmStatus;

typedef struct _OpenDvsWdmExchangeRequest {
    unsigned int version;
    unsigned int rx_frames;      // Frames from AES67 RX -> WDM Capture
    unsigned short rx_channels;  // Channels per frame in rx_samples
    unsigned short max_tx_frames;// Max frames daemon wants from WDM Render
    // Followed immediately by `rx_frames * rx_channels` int32_t Q31 samples.
} OpenDvsWdmExchangeRequest;

typedef struct _OpenDvsWdmExchangeReply {
    OpenDvsWdmStatus status;
    unsigned int tx_frames;      // Frames returned from WDM Render -> AES67 TX
    unsigned short tx_channels;  // Channels per frame in tx_samples
    unsigned short reserved;
    // Followed immediately by `tx_frames * tx_channels` int32_t Q31 samples.
} OpenDvsWdmExchangeReply;

#pragma pack(pop)

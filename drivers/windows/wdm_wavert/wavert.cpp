#include "common.hpp"

namespace {

enum WavePin {
    PIN_WAVE_RENDER_SINK = 0,
    PIN_WAVE_RENDER_BRIDGE = 1,
    PIN_WAVE_CAPTURE_BRIDGE = 2,
    PIN_WAVE_CAPTURE_SOURCE = 3
};

constexpr ULONG kDefaultSampleRate = 48000;
constexpr ULONG kMaxChannels = 2; // Each WaveRT subdevice is a dedicated stereo pair (Ch 1-2 .. Ch 15-16)

// Discrete 32-bit and 16-bit PCM ranges at 48 kHz (Windows Audio Engine shared-mode
// requires 16-bit or 32-bit containers; 24-bit packed is not supported as mix format).
static KSDATARANGE_AUDIO g_WaveStreamRanges[] = {
    {
        {
            sizeof(KSDATARANGE_AUDIO),
            0,
            0,
            0,
            STATICGUIDOF(KSDATAFORMAT_TYPE_AUDIO),
            STATICGUIDOF(KSDATAFORMAT_SUBTYPE_PCM),
            STATICGUIDOF(KSDATAFORMAT_SPECIFIER_WAVEFORMATEX)
        },
        kMaxChannels,
        32,
        32,
        kDefaultSampleRate,
        kDefaultSampleRate
    },
    {
        {
            sizeof(KSDATARANGE_AUDIO),
            0,
            0,
            0,
            STATICGUIDOF(KSDATAFORMAT_TYPE_AUDIO),
            STATICGUIDOF(KSDATAFORMAT_SUBTYPE_PCM),
            STATICGUIDOF(KSDATAFORMAT_SPECIFIER_WAVEFORMATEX)
        },
        kMaxChannels,
        16,
        16,
        kDefaultSampleRate,
        kDefaultSampleRate
    }
};

static PKSDATARANGE g_WaveStreamRangePtrs[] = {
    &g_WaveStreamRanges[0].DataRange,
    &g_WaveStreamRanges[1].DataRange
};

static KSDATARANGE g_WaveBridgeRange = {
    sizeof(KSDATARANGE),
    0,
    0,
    0,
    STATICGUIDOF(KSDATAFORMAT_TYPE_AUDIO),
    STATICGUIDOF(KSDATAFORMAT_SUBTYPE_ANALOG),
    STATICGUIDOF(KSDATAFORMAT_SPECIFIER_NONE)
};

static PKSDATARANGE g_WaveBridgeRangePtrs[] = {
    &g_WaveBridgeRange
};

static PCPIN_DESCRIPTOR g_WavePins[] = {
    // 0: Wave Render Sink (System -> NetAudioVS Playback)
    {
        4, 4, 0, nullptr,
        {
            0, nullptr, 0, nullptr,
            SIZEOF_ARRAY(g_WaveStreamRangePtrs), g_WaveStreamRangePtrs,
            KSPIN_DATAFLOW_IN,
            KSPIN_COMMUNICATION_SINK,
            &KSCATEGORY_AUDIO,
            nullptr,
            0
        }
    },
    // 1: Wave Render Bridge (-> Topology)
    {
        0, 0, 0, nullptr,
        {
            0, nullptr, 0, nullptr,
            SIZEOF_ARRAY(g_WaveBridgeRangePtrs), g_WaveBridgeRangePtrs,
            KSPIN_DATAFLOW_OUT,
            KSPIN_COMMUNICATION_NONE,
            &KSCATEGORY_AUDIO,
            nullptr,
            0
        }
    },
    // 2: Wave Capture Bridge (Topology ->)
    {
        0, 0, 0, nullptr,
        {
            0, nullptr, 0, nullptr,
            SIZEOF_ARRAY(g_WaveBridgeRangePtrs), g_WaveBridgeRangePtrs,
            KSPIN_DATAFLOW_IN,
            KSPIN_COMMUNICATION_NONE,
            &KSCATEGORY_AUDIO,
            nullptr,
            0
        }
    },
    // 3: Wave Capture Source (NetAudioVS Capture -> System)
    {
        4, 4, 0, nullptr,
        {
            0, nullptr, 0, nullptr,
            SIZEOF_ARRAY(g_WaveStreamRangePtrs), g_WaveStreamRangePtrs,
            KSPIN_DATAFLOW_OUT,
            KSPIN_COMMUNICATION_SINK,
            &KSCATEGORY_AUDIO,
            nullptr,
            0
        }
    }
};

static PCCONNECTION_DESCRIPTOR g_WaveConnections[] = {
    { PCFILTER_NODE, PIN_WAVE_RENDER_SINK,    PCFILTER_NODE, PIN_WAVE_RENDER_BRIDGE },
    { PCFILTER_NODE, PIN_WAVE_CAPTURE_BRIDGE, PCFILTER_NODE, PIN_WAVE_CAPTURE_SOURCE }
};

static GUID g_WaveCategories[] = {
    STATICGUIDOF(KSCATEGORY_AUDIO),
    STATICGUIDOF(KSCATEGORY_REALTIME),
    STATICGUIDOF(KSCATEGORY_RENDER),
    STATICGUIDOF(KSCATEGORY_CAPTURE)
};

static PCFILTER_DESCRIPTOR g_WaveFilterDescriptor = {
    0,
    nullptr,
    sizeof(PCPIN_DESCRIPTOR),
    SIZEOF_ARRAY(g_WavePins),
    g_WavePins,
    sizeof(PCNODE_DESCRIPTOR),
    0,
    nullptr,
    SIZEOF_ARRAY(g_WaveConnections),
    g_WaveConnections,
    SIZEOF_ARRAY(g_WaveCategories),
    g_WaveCategories
};

static DWORD DefaultChannelMask(USHORT channels) {
    switch (channels) {
    case 1: return KSAUDIO_SPEAKER_MONO;
    case 2: return KSAUDIO_SPEAKER_STEREO;
    case 4: return KSAUDIO_SPEAKER_QUAD;
    case 6: return KSAUDIO_SPEAKER_5POINT1_SURROUND;
    case 8: return KSAUDIO_SPEAKER_7POINT1_SURROUND;
    default: return 0; // Multi-channel discrete
    }
}

static bool ParseWaveFormat(
    _In_  PKSDATAFORMAT DataFormat,
    _Out_ USHORT* Channels,
    _Out_ ULONG*  SampleRate,
    _Out_ USHORT* BitsPerSample,
    _Out_ USHORT* ValidBitsPerSample,
    _Out_ ULONG*  BlockAlign
) {
    if (!DataFormat || DataFormat->FormatSize < sizeof(KSDATAFORMAT)) return false;
    if (!IsEqualGUIDAligned(DataFormat->MajorFormat, KSDATAFORMAT_TYPE_AUDIO)) return false;

    const WAVEFORMATEX* wfx = nullptr;
    if (IsEqualGUIDAligned(DataFormat->Specifier, KSDATAFORMAT_SPECIFIER_WAVEFORMATEX) &&
        DataFormat->FormatSize >= sizeof(KSDATAFORMAT_WAVEFORMATEX)) {
        wfx = &reinterpret_cast<const KSDATAFORMAT_WAVEFORMATEX*>(DataFormat)->WaveFormatEx;
    } else if (IsEqualGUIDAligned(DataFormat->Specifier, KSDATAFORMAT_SPECIFIER_DSOUND) &&
               DataFormat->FormatSize >= sizeof(KSDATAFORMAT_DSOUND)) {
        wfx = &reinterpret_cast<const KSDATAFORMAT_DSOUND*>(DataFormat)->BufferDesc.WaveFormatEx;
    } else {
        return false;
    }

    USHORT validBits = wfx->wBitsPerSample;
    if (wfx->wFormatTag == WAVE_FORMAT_EXTENSIBLE &&
        wfx->cbSize >= (sizeof(WAVEFORMATEXTENSIBLE) - sizeof(WAVEFORMATEX))) {
        const auto* wfext = reinterpret_cast<const WAVEFORMATEXTENSIBLE*>(wfx);
        if (!IsEqualGUIDAligned(wfext->SubFormat, KSDATAFORMAT_SUBTYPE_PCM)) return false;
        validBits = wfext->Samples.wValidBitsPerSample;
        if (validBits == 0) validBits = wfx->wBitsPerSample;
    } else if (wfx->wFormatTag != WAVE_FORMAT_PCM) {
        return false;
    }

    if (wfx->nChannels == 0 || wfx->nChannels > kMaxChannels) return false;
    if (wfx->nSamplesPerSec != kDefaultSampleRate) return false;
    if (wfx->wBitsPerSample != 16 && wfx->wBitsPerSample != 24 && wfx->wBitsPerSample != 32) return false;
    if (wfx->nBlockAlign != (wfx->nChannels * (wfx->wBitsPerSample / 8))) return false;

    *Channels = wfx->nChannels;
    *SampleRate = wfx->nSamplesPerSec;
    *BitsPerSample = wfx->wBitsPerSample;
    *ValidBitsPerSample = validBits;
    *BlockAlign = wfx->nBlockAlign;
    return true;
}

class CNetAudioVSWaveRT;

class CNetAudioVSWaveRTStream : public IMiniportWaveRTStreamNotification, public CUnknown {
public:
    DECLARE_STD_UNKNOWN();
    CNetAudioVSWaveRTStream(PUNKNOWN UnknownOuter);
    ~CNetAudioVSWaveRTStream() override;

    NTSTATUS Init(
        _In_ CNetAudioVSWaveRT* Miniport,
        _In_ PPORTWAVERTSTREAM PortStream,
        _In_ BOOLEAN Capture,
        _In_ PKSDATAFORMAT DataFormat
    );

    IMP_IMiniportWaveRTStream;
    IMP_IMiniportWaveRTStreamNotification;

private:
    static KDEFERRED_ROUTINE TimerDpcRoutine;
    static EXT_CALLBACK ExtTimerCallback;
    void ProcessTick();
    void TransferRenderFrames(ULONG frames);
    void TransferCaptureFrames(ULONG frames);
    void SignalNotifications(ULONG prevOffset, ULONG newOffset);

    CNetAudioVSWaveRT* miniport_ = nullptr;
    PPORTWAVERTSTREAM port_stream_ = nullptr;
    ULONG pair_index_ = 0;
    BOOLEAN capture_ = FALSE;
    KSSTATE state_ = KSSTATE_STOP;

    USHORT channels_ = 2;
    ULONG sample_rate_ = kDefaultSampleRate;
    USHORT bits_per_sample_ = 24;
    USHORT valid_bits_ = 24;
    ULONG block_align_ = 6;

    PMDL mdl_ = nullptr;
    PUCHAR buffer_ = nullptr;
    ULONG buffer_bytes_ = 0;
    ULONG buffer_frames_ = 0;
    ULONG notification_count_ = 0;

    KSPIN_LOCK state_lock_{};
    KTIMER timer_{};
    KDPC dpc_{};
    PEX_TIMER ex_timer_ = nullptr;
    bool timer_initialized_ = false;
    bool timer_running_ = false;

    LARGE_INTEGER qpc_freq_{};
    LARGE_INTEGER start_qpc_{};
    ULONGLONG total_frames_ = 0;
    ULONG dma_offset_bytes_ = 0;
    ULONG bytes_since_notify_ = 0;

    static constexpr ULONG kMaxNotifyEvents = 8;
    PKEVENT notify_events_[kMaxNotifyEvents]{};
    INT32 scratch_frames_[512 * NETAUDIOVS_WDM_MAX_CHANNELS]{};
};

class CNetAudioVSWaveRT : public IMiniportWaveRT, public CUnknown {
public:
    DECLARE_STD_UNKNOWN();
    CNetAudioVSWaveRT(PUNKNOWN UnknownOuter, ULONG PairIndex = 0)
        : CUnknown(UnknownOuter), pair_index_(PairIndex < kWdmPairCount ? PairIndex : 0) {}
    ~CNetAudioVSWaveRT() override = default;

    ULONG PairIndex() const { return pair_index_; }
    IMP_IMiniportWaveRT;

private:
    PPORTWAVERT port_ = nullptr;
    ULONG pair_index_ = 0;
};

// ------------------------------------------------ CNetAudioVSWaveRTStream --

CNetAudioVSWaveRTStream::CNetAudioVSWaveRTStream(PUNKNOWN UnknownOuter)
    : CUnknown(UnknownOuter) {
    KeInitializeSpinLock(&state_lock_);
    ex_timer_ = ExAllocateTimer(&CNetAudioVSWaveRTStream::ExtTimerCallback, this, EX_TIMER_HIGH_RESOLUTION);
    KeInitializeTimer(&timer_);
    KeInitializeDpc(&dpc_, &CNetAudioVSWaveRTStream::TimerDpcRoutine, this);
    timer_initialized_ = true;
}

CNetAudioVSWaveRTStream::~CNetAudioVSWaveRTStream() {
    if (ex_timer_) {
        ExDeleteTimer(ex_timer_, TRUE, TRUE, nullptr);
        ex_timer_ = nullptr;
        timer_running_ = false;
    } else if (timer_initialized_ && timer_running_) {
        KeCancelTimer(&timer_);
        KeFlushQueuedDpcs();
        timer_running_ = false;
    }
    if (state_ == KSSTATE_RUN) {
        if (capture_) {
            InterlockedDecrement(&g_NetAudioVSState.capture_active);
            InterlockedDecrement(&g_NetAudioVSState.pair_capture_active[pair_index_]);
        } else {
            InterlockedDecrement(&g_NetAudioVSState.render_active);
            InterlockedDecrement(&g_NetAudioVSState.pair_render_active[pair_index_]);
        }
    }
    if (buffer_ && mdl_) {
        port_stream_->UnmapAllocatedPages(buffer_, mdl_);
        buffer_ = nullptr;
    }
    if (mdl_) {
        port_stream_->FreePagesFromMdl(mdl_);
        mdl_ = nullptr;
    }
    if (port_stream_) {
        port_stream_->Release();
        port_stream_ = nullptr;
    }
    if (miniport_) {
        miniport_->Release();
        miniport_ = nullptr;
    }
}

STDMETHODIMP_(NTSTATUS) CNetAudioVSWaveRTStream::NonDelegatingQueryInterface(
    _In_ REFIID riid,
    _COM_Outptr_ PVOID* ppvObject
) {
    if (!ppvObject) return STATUS_INVALID_PARAMETER;
    if (IsEqualGUIDAligned(riid, IID_IUnknown)) {
        *ppvObject = PVOID(PUNKNOWN(PMINIPORTWAVERTSTREAMNOTIFICATION(this)));
    } else if (IsEqualGUIDAligned(riid, IID_IMiniportWaveRTStream)) {
        *ppvObject = PVOID(PMINIPORTWAVERTSTREAM(this));
    } else if (IsEqualGUIDAligned(riid, IID_IMiniportWaveRTStreamNotification)) {
        *ppvObject = PVOID(PMINIPORTWAVERTSTREAMNOTIFICATION(this));
    } else {
        *ppvObject = nullptr;
        return STATUS_INVALID_PARAMETER;
    }
    PUNKNOWN(*ppvObject)->AddRef();
    return STATUS_SUCCESS;
}

NTSTATUS CNetAudioVSWaveRTStream::Init(
    _In_ CNetAudioVSWaveRT* Miniport,
    _In_ PPORTWAVERTSTREAM PortStream,
    _In_ BOOLEAN Capture,
    _In_ PKSDATAFORMAT DataFormat
) {
    if (!Miniport || !PortStream || !DataFormat) return STATUS_INVALID_PARAMETER;
    NTSTATUS status = SetFormat(DataFormat);
    if (!NT_SUCCESS(status)) return status;

    miniport_ = Miniport;
    miniport_->AddRef();
    pair_index_ = Miniport->PairIndex();
    port_stream_ = PortStream;
    port_stream_->AddRef();
    capture_ = Capture;

    if (capture_) {
        InterlockedExchange(&g_NetAudioVSState.rx_channels, channels_);
    } else {
        InterlockedExchange(&g_NetAudioVSState.tx_channels, channels_);
    }
    InterlockedExchange(reinterpret_cast<volatile LONG*>(&g_NetAudioVSState.sample_rate),
                        static_cast<LONG>(sample_rate_));
    return STATUS_SUCCESS;
}

STDMETHODIMP_(NTSTATUS) CNetAudioVSWaveRTStream::SetFormat(_In_ PKSDATAFORMAT DataFormat) {
    USHORT ch = 0, bps = 0, vbps = 0;
    ULONG sr = 0, ba = 0;
    if (!ParseWaveFormat(DataFormat, &ch, &sr, &bps, &vbps, &ba)) {
        return STATUS_NO_MATCH;
    }
    KIRQL oldIrql;
    KeAcquireSpinLock(&state_lock_, &oldIrql);
    channels_ = ch;
    sample_rate_ = sr;
    bits_per_sample_ = bps;
    valid_bits_ = vbps;
    block_align_ = ba;
    if (buffer_bytes_ > 0 && block_align_ > 0) {
        buffer_frames_ = buffer_bytes_ / block_align_;
    }
    KeReleaseSpinLock(&state_lock_, oldIrql);
    return STATUS_SUCCESS;
}

STDMETHODIMP_(NTSTATUS) CNetAudioVSWaveRTStream::SetState(_In_ KSSTATE State) {
    KIRQL oldIrql;
    KeAcquireSpinLock(&state_lock_, &oldIrql);
    const KSSTATE prev = state_;
    state_ = State;

    if (State == KSSTATE_RUN && prev != KSSTATE_RUN) {
        start_qpc_ = KeQueryPerformanceCounter(&qpc_freq_);
        total_frames_ = 0;
        bytes_since_notify_ = 0;
        if (capture_) {
            InterlockedIncrement(&g_NetAudioVSState.capture_active);
            if (InterlockedIncrement(&g_NetAudioVSState.pair_capture_active[pair_index_]) == 1) {
                g_NetAudioVSState.rx_rings[pair_index_].Reset();
            }
            InterlockedExchange(&g_NetAudioVSState.rx_channels, channels_);
        } else {
            InterlockedIncrement(&g_NetAudioVSState.render_active);
            if (InterlockedIncrement(&g_NetAudioVSState.pair_render_active[pair_index_]) == 1) {
                g_NetAudioVSState.tx_rings[pair_index_].Reset();
            }
            InterlockedExchange(&g_NetAudioVSState.tx_channels, channels_);
        }
        timer_running_ = true;
        if (ex_timer_) {
            ExSetTimer(ex_timer_, -10000LL, 10000LL, nullptr); // 1 ms high-res relative
        } else {
            LARGE_INTEGER due;
            due.QuadPart = -10000LL; // 1 ms relative
            KeSetTimerEx(&timer_, due, 1, &dpc_);
        }
    } else if (State != KSSTATE_RUN && prev == KSSTATE_RUN) {
        if (timer_running_) {
            if (ex_timer_) {
                ExCancelTimer(ex_timer_, nullptr);
            } else {
                KeCancelTimer(&timer_);
            }
            timer_running_ = false;
        }
        if (capture_) {
            InterlockedDecrement(&g_NetAudioVSState.capture_active);
            InterlockedDecrement(&g_NetAudioVSState.pair_capture_active[pair_index_]);
        } else {
            InterlockedDecrement(&g_NetAudioVSState.render_active);
            InterlockedDecrement(&g_NetAudioVSState.pair_render_active[pair_index_]);
        }
    }

    if (State == KSSTATE_STOP) {
        dma_offset_bytes_ = 0;
        total_frames_ = 0;
        bytes_since_notify_ = 0;
        if (buffer_ && buffer_bytes_ > 0) {
            RtlZeroMemory(buffer_, buffer_bytes_);
        }
    }
    KeReleaseSpinLock(&state_lock_, oldIrql);
    return STATUS_SUCCESS;
}

STDMETHODIMP_(NTSTATUS) CNetAudioVSWaveRTStream::GetPosition(_Out_ PKSAUDIO_POSITION Position) {
    if (!Position) return STATUS_INVALID_PARAMETER;
    KIRQL oldIrql;
    KeAcquireSpinLock(&state_lock_, &oldIrql);
    if (buffer_bytes_ == 0 || block_align_ == 0) {
        Position->PlayOffset = 0;
        Position->WriteOffset = 0;
    } else {
        const ULONG offset = dma_offset_bytes_ % buffer_bytes_;
        Position->PlayOffset = offset;
        // Report 1 ms lookahead for WriteOffset on render; equal offset on capture.
        if (capture_) {
            Position->WriteOffset = offset;
        } else {
            const ULONG oneMsBytes = (sample_rate_ / 1000) * block_align_;
            Position->WriteOffset = (offset + oneMsBytes) % buffer_bytes_;
        }
    }
    KeReleaseSpinLock(&state_lock_, oldIrql);
    return STATUS_SUCCESS;
}

STDMETHODIMP_(NTSTATUS) CNetAudioVSWaveRTStream::AllocateAudioBuffer(
    _In_  ULONG RequestedSize,
    _Out_ PMDL* AudioBufferMdl,
    _Out_ ULONG* ActualSize,
    _Out_ ULONG* OffsetFromFirstPage,
    _Out_ MEMORY_CACHING_TYPE* CacheType
) {
    return AllocateBufferWithNotification(0, RequestedSize, AudioBufferMdl,
                                          ActualSize, OffsetFromFirstPage, CacheType);
}

STDMETHODIMP_(VOID) CNetAudioVSWaveRTStream::FreeAudioBuffer(
    _In_opt_ PMDL AudioBufferMdl,
    _In_     ULONG BufferSize
) {
    FreeBufferWithNotification(AudioBufferMdl, BufferSize);
}

STDMETHODIMP_(NTSTATUS) CNetAudioVSWaveRTStream::AllocateBufferWithNotification(
    _In_  ULONG NotificationCount,
    _In_  ULONG RequestedSize,
    _Out_ PMDL* AudioBufferMdl,
    _Out_ ULONG* ActualSize,
    _Out_ ULONG* OffsetFromFirstPage,
    _Out_ MEMORY_CACHING_TYPE* CacheType
) {
    if (!AudioBufferMdl || !ActualSize || !OffsetFromFirstPage || !CacheType) {
        return STATUS_INVALID_PARAMETER;
    }
    if (RequestedSize == 0 || block_align_ == 0) return STATUS_INVALID_PARAMETER;

    ULONG step = block_align_;
    if (NotificationCount > 0) {
        const ULONG notifyAlign = block_align_ * NotificationCount;
        if (RequestedSize >= notifyAlign) {
            step = notifyAlign;
        }
    }
    ULONG aligned = RequestedSize - (RequestedSize % step);
    if (aligned == 0) aligned = block_align_;

    PHYSICAL_ADDRESS highAddr;
    highAddr.QuadPart = 0xFFFFFFFFFFFFFFFFULL;
    PMDL mdl = port_stream_->AllocatePagesForMdl(highAddr, aligned);
    if (!mdl) return STATUS_INSUFFICIENT_RESOURCES;

    PVOID mapped = port_stream_->MapAllocatedPages(mdl, MmCached);
    if (!mapped) {
        port_stream_->FreePagesFromMdl(mdl);
        return STATUS_INSUFFICIENT_RESOURCES;
    }
    RtlZeroMemory(mapped, aligned);

    mdl_ = mdl;
    buffer_ = static_cast<PUCHAR>(mapped);
    buffer_bytes_ = aligned;
    buffer_frames_ = aligned / block_align_;
    notification_count_ = NotificationCount;

    *AudioBufferMdl = mdl;
    *ActualSize = aligned;
    *OffsetFromFirstPage = 0;
    *CacheType = MmCached;
    return STATUS_SUCCESS;
}

STDMETHODIMP_(VOID) CNetAudioVSWaveRTStream::FreeBufferWithNotification(
    _In_ PMDL AudioBufferMdl,
    _In_ ULONG BufferSize
) {
    UNREFERENCED_PARAMETER(BufferSize);
    if (buffer_ && mdl_) {
        port_stream_->UnmapAllocatedPages(buffer_, mdl_);
        buffer_ = nullptr;
    }
    if (AudioBufferMdl) {
        port_stream_->FreePagesFromMdl(AudioBufferMdl);
        if (AudioBufferMdl == mdl_) mdl_ = nullptr;
    }
    buffer_bytes_ = 0;
    buffer_frames_ = 0;
}

STDMETHODIMP_(NTSTATUS) CNetAudioVSWaveRTStream::RegisterNotificationEvent(_In_ PKEVENT NotificationEvent) {
    if (!NotificationEvent) return STATUS_INVALID_PARAMETER;
    KIRQL oldIrql;
    KeAcquireSpinLock(&state_lock_, &oldIrql);
    NTSTATUS status = STATUS_INSUFFICIENT_RESOURCES;
    for (ULONG i = 0; i < kMaxNotifyEvents; ++i) {
        if (notify_events_[i] == nullptr) {
            notify_events_[i] = NotificationEvent;
            status = STATUS_SUCCESS;
            break;
        }
    }
    KeReleaseSpinLock(&state_lock_, oldIrql);
    return status;
}

STDMETHODIMP_(NTSTATUS) CNetAudioVSWaveRTStream::UnregisterNotificationEvent(_In_ PKEVENT NotificationEvent) {
    if (!NotificationEvent) return STATUS_INVALID_PARAMETER;
    KIRQL oldIrql;
    KeAcquireSpinLock(&state_lock_, &oldIrql);
    NTSTATUS status = STATUS_NOT_FOUND;
    for (ULONG i = 0; i < kMaxNotifyEvents; ++i) {
        if (notify_events_[i] == NotificationEvent) {
            notify_events_[i] = nullptr;
            status = STATUS_SUCCESS;
            break;
        }
    }
    KeReleaseSpinLock(&state_lock_, oldIrql);
    return status;
}

STDMETHODIMP_(VOID) CNetAudioVSWaveRTStream::GetHWLatency(_Out_ KSRTAUDIO_HWLATENCY* hwLatency) {
    if (!hwLatency) return;
    hwLatency->FifoSize = 0;
    hwLatency->ChipsetDelay = 0;
    hwLatency->CodecDelay = (sample_rate_ / 1000) * block_align_; // 1 ms pacing
}

STDMETHODIMP_(NTSTATUS) CNetAudioVSWaveRTStream::GetPositionRegister(_Out_ KSRTAUDIO_HWREGISTER* Register) {
    UNREFERENCED_PARAMETER(Register);
    return STATUS_NOT_SUPPORTED;
}

STDMETHODIMP_(NTSTATUS) CNetAudioVSWaveRTStream::GetClockRegister(_Out_ KSRTAUDIO_HWREGISTER* Register) {
    UNREFERENCED_PARAMETER(Register);
    return STATUS_NOT_SUPPORTED;
}

void CNetAudioVSWaveRTStream::TimerDpcRoutine(
    _In_ PKDPC Dpc,
    _In_opt_ PVOID DeferredContext,
    _In_opt_ PVOID SystemArgument1,
    _In_opt_ PVOID SystemArgument2
) {
    UNREFERENCED_PARAMETER(Dpc);
    UNREFERENCED_PARAMETER(SystemArgument1);
    UNREFERENCED_PARAMETER(SystemArgument2);
    auto* self = static_cast<CNetAudioVSWaveRTStream*>(DeferredContext);
    if (self) self->ProcessTick();
}

void CNetAudioVSWaveRTStream::ExtTimerCallback(
    _In_ PEX_TIMER Timer,
    _In_opt_ PVOID Context
) {
    UNREFERENCED_PARAMETER(Timer);
    auto* self = static_cast<CNetAudioVSWaveRTStream*>(Context);
    if (self) self->ProcessTick();
}

void CNetAudioVSWaveRTStream::ProcessTick() {
    KIRQL oldIrql;
    KeAcquireSpinLock(&state_lock_, &oldIrql);
    if (state_ != KSSTATE_RUN || !buffer_ || buffer_bytes_ == 0 || block_align_ == 0 || qpc_freq_.QuadPart == 0) {
        KeReleaseSpinLock(&state_lock_, oldIrql);
        return;
    }

    const LARGE_INTEGER now = KeQueryPerformanceCounter(nullptr);
    const ULONGLONG deltaQpc = static_cast<ULONGLONG>(now.QuadPart - start_qpc_.QuadPart);
    const ULONGLONG targetFrames = (deltaQpc * sample_rate_) / static_cast<ULONGLONG>(qpc_freq_.QuadPart);
    if (targetFrames <= total_frames_) {
        KeReleaseSpinLock(&state_lock_, oldIrql);
        return;
    }

    const ULONGLONG gap = targetFrames - total_frames_;
    if (gap > static_cast<ULONGLONG>(NETAUDIOVS_RING_CAPACITY_FRAMES)) {
        // Long sleep/stall: resync timeline without bursting stale frames.
        total_frames_ = targetFrames;
        KeReleaseSpinLock(&state_lock_, oldIrql);
        return;
    }

    ULONG remaining = static_cast<ULONG>(gap);
    total_frames_ = targetFrames;
    const ULONG prevOffset = dma_offset_bytes_;
    while (remaining > 0) {
        const ULONG chunk = (remaining > 512U) ? 512U : remaining;
        if (capture_) {
            TransferCaptureFrames(chunk);
        } else {
            TransferRenderFrames(chunk);
        }
        remaining -= chunk;
    }
    const ULONG newOffset = dma_offset_bytes_;
    SignalNotifications(prevOffset, newOffset);

    KeReleaseSpinLock(&state_lock_, oldIrql);
}

void CNetAudioVSWaveRTStream::TransferRenderFrames(ULONG frames) {
    const USHORT ch = channels_;
    ULONG offset = dma_offset_bytes_;
    for (ULONG f = 0; f < frames; ++f) {
        for (USHORT c = 0; c < ch; ++c) {
            INT32 q31 = 0;
            const PUCHAR p = buffer_ + offset + (c * (bits_per_sample_ / 8));
            if (bits_per_sample_ == 16) {
                const INT16 s16 = *reinterpret_cast<const INT16*>(p);
                q31 = static_cast<INT32>(s16) << 16;
            } else if (bits_per_sample_ == 24) {
                INT32 v = (static_cast<INT32>(p[0])) |
                          (static_cast<INT32>(p[1]) << 8) |
                          (static_cast<INT32>(static_cast<CHAR>(p[2])) << 16);
                q31 = v << 8;
            } else { // 32-bit
                q31 = *reinterpret_cast<const INT32*>(p);
            }
            scratch_frames_[f * ch + c] = q31;
        }
        offset += block_align_;
        if (offset >= buffer_bytes_) offset = 0;
    }
    dma_offset_bytes_ = offset;
    g_NetAudioVSState.tx_rings[pair_index_].PushFrames(scratch_frames_, frames, ch);
}

void CNetAudioVSWaveRTStream::TransferCaptureFrames(ULONG frames) {
    const USHORT ch = channels_;
    g_NetAudioVSState.rx_rings[pair_index_].PullFrames(scratch_frames_, frames, ch);
    ULONG offset = dma_offset_bytes_;
    for (ULONG f = 0; f < frames; ++f) {
        for (USHORT c = 0; c < ch; ++c) {
            const INT32 q31 = scratch_frames_[f * ch + c];
            const PUCHAR p = buffer_ + offset + (c * (bits_per_sample_ / 8));
            if (bits_per_sample_ == 16) {
                *reinterpret_cast<INT16*>(p) = static_cast<INT16>(q31 >> 16);
            } else if (bits_per_sample_ == 24) {
                const INT32 s24 = q31 >> 8;
                p[0] = static_cast<UCHAR>(s24 & 0xFF);
                p[1] = static_cast<UCHAR>((s24 >> 8) & 0xFF);
                p[2] = static_cast<UCHAR>((s24 >> 16) & 0xFF);
            } else {
                *reinterpret_cast<INT32*>(p) = q31;
            }
        }
        offset += block_align_;
        if (offset >= buffer_bytes_) offset = 0;
    }
    dma_offset_bytes_ = offset;
}

void CNetAudioVSWaveRTStream::SignalNotifications(ULONG prevOffset, ULONG newOffset) {
    if (notification_count_ == 0 || buffer_bytes_ == 0) return;
    const ULONG periodBytes = buffer_bytes_ / notification_count_;
    if (periodBytes == 0) return;

    const ULONG delta = (newOffset >= prevOffset)
                            ? (newOffset - prevOffset)
                            : (buffer_bytes_ - prevOffset + newOffset);
    bytes_since_notify_ += delta;
    if (bytes_since_notify_ >= periodBytes) {
        bytes_since_notify_ %= periodBytes;
        for (ULONG i = 0; i < kMaxNotifyEvents; ++i) {
            if (notify_events_[i]) {
                KeSetEvent(notify_events_[i], 0, FALSE);
            }
        }
    }
}

// ------------------------------------------------------ CNetAudioVSWaveRT --

STDMETHODIMP_(NTSTATUS) CNetAudioVSWaveRT::NonDelegatingQueryInterface(
    _In_ REFIID riid,
    _COM_Outptr_ PVOID* ppvObject
) {
    if (!ppvObject) return STATUS_INVALID_PARAMETER;
    if (IsEqualGUIDAligned(riid, IID_IUnknown)) {
        *ppvObject = PVOID(PUNKNOWN(PMINIPORTWAVERT(this)));
    } else if (IsEqualGUIDAligned(riid, IID_IMiniport)) {
        *ppvObject = PVOID(PMINIPORT(PMINIPORTWAVERT(this)));
    } else if (IsEqualGUIDAligned(riid, IID_IMiniportWaveRT)) {
        *ppvObject = PVOID(PMINIPORTWAVERT(this));
    } else {
        *ppvObject = nullptr;
        return STATUS_INVALID_PARAMETER;
    }
    PUNKNOWN(*ppvObject)->AddRef();
    return STATUS_SUCCESS;
}

STDMETHODIMP_(NTSTATUS) CNetAudioVSWaveRT::Init(
    _In_ PUNKNOWN UnknownAdapter,
    _In_ PRESOURCELIST ResourceList,
    _In_ PPORTWAVERT Port
) {
    UNREFERENCED_PARAMETER(UnknownAdapter);
    UNREFERENCED_PARAMETER(ResourceList);
    if (!Port) return STATUS_INVALID_PARAMETER;
    port_ = Port;
    return STATUS_SUCCESS;
}

STDMETHODIMP_(NTSTATUS) CNetAudioVSWaveRT::GetDescription(
    _Out_ PPCFILTER_DESCRIPTOR* Description
) {
    if (!Description) return STATUS_INVALID_PARAMETER;
    *Description = &g_WaveFilterDescriptor;
    return STATUS_SUCCESS;
}

STDMETHODIMP_(NTSTATUS) CNetAudioVSWaveRT::DataRangeIntersection(
    _In_ ULONG PinId,
    _In_ PKSDATARANGE ClientDataRange,
    _In_ PKSDATARANGE MyDataRange,
    _In_ ULONG OutputBufferLength,
    _Out_writes_bytes_to_opt_(OutputBufferLength, *ResultantFormatLength) PVOID ResultantFormat,
    _Out_ PULONG ResultantFormatLength
) {
    UNREFERENCED_PARAMETER(PinId);
    if (!ClientDataRange || !MyDataRange || !ResultantFormatLength) return STATUS_INVALID_PARAMETER;
    if (MyDataRange->FormatSize < sizeof(KSDATARANGE_AUDIO) ||
        ClientDataRange->FormatSize < sizeof(KSDATARANGE)) {
        return STATUS_NO_MATCH;
    }

    const auto* myAudio = reinterpret_cast<const KSDATARANGE_AUDIO*>(MyDataRange);

    if (!IsEqualGUIDAligned(ClientDataRange->MajorFormat, KSDATAFORMAT_TYPE_AUDIO) &&
        !IsEqualGUIDAligned(ClientDataRange->MajorFormat, KSDATAFORMAT_TYPE_WILDCARD)) {
        return STATUS_NO_MATCH;
    }
    if (!IsEqualGUIDAligned(ClientDataRange->SubFormat, KSDATAFORMAT_SUBTYPE_PCM) &&
        !IsEqualGUIDAligned(ClientDataRange->SubFormat, KSDATAFORMAT_SUBTYPE_WILDCARD)) {
        return STATUS_NO_MATCH;
    }
    if (!IsEqualGUIDAligned(ClientDataRange->Specifier, KSDATAFORMAT_SPECIFIER_WAVEFORMATEX) &&
        !IsEqualGUIDAligned(ClientDataRange->Specifier, KSDATAFORMAT_SPECIFIER_WILDCARD)) {
        return STATUS_NO_MATCH;
    }

    ULONG sr = myAudio->MaximumSampleFrequency;
    ULONG bits = myAudio->MaximumBitsPerSample; // 32 or 16
    ULONG channels = 2;

    if (ClientDataRange->FormatSize >= sizeof(KSDATARANGE_AUDIO)) {
        const auto* clientAudio = reinterpret_cast<const KSDATARANGE_AUDIO*>(ClientDataRange);
        const ULONG minSr = max(clientAudio->MinimumSampleFrequency, myAudio->MinimumSampleFrequency);
        const ULONG maxSr = min(clientAudio->MaximumSampleFrequency, myAudio->MaximumSampleFrequency);
        if (minSr > maxSr) return STATUS_NO_MATCH;
        sr = maxSr;

        const ULONG minBits = max(clientAudio->MinimumBitsPerSample, myAudio->MinimumBitsPerSample);
        const ULONG maxBits = min(clientAudio->MaximumBitsPerSample, myAudio->MaximumBitsPerSample);
        if (minBits > maxBits) return STATUS_NO_MATCH;
        bits = maxBits;

        channels = min(clientAudio->MaximumChannels, myAudio->MaximumChannels);
        if (channels == 0) return STATUS_NO_MATCH;
        if (channels > kMaxChannels) channels = kMaxChannels;
        if (channels > 2 && clientAudio->MaximumChannels >= kMaxChannels) {
            // Prefer stereo for wildcard queries so Windows mixer defaults cleanly.
            channels = 2;
        }
    }

    const ULONG needed = sizeof(KSDATAFORMAT_WAVEFORMATEXTENSIBLE);
    *ResultantFormatLength = needed;
    if (OutputBufferLength == 0) return STATUS_BUFFER_OVERFLOW;
    if (OutputBufferLength < needed || !ResultantFormat) return STATUS_BUFFER_TOO_SMALL;

    auto* fmt = static_cast<KSDATAFORMAT_WAVEFORMATEXTENSIBLE*>(ResultantFormat);
    RtlZeroMemory(fmt, needed);
    fmt->DataFormat.FormatSize = needed;
    fmt->DataFormat.MajorFormat = KSDATAFORMAT_TYPE_AUDIO;
    fmt->DataFormat.SubFormat = KSDATAFORMAT_SUBTYPE_PCM;
    fmt->DataFormat.Specifier = KSDATAFORMAT_SPECIFIER_WAVEFORMATEX;
    fmt->WaveFormatExt.Format.wFormatTag = WAVE_FORMAT_EXTENSIBLE;
    fmt->WaveFormatExt.Format.nChannels = static_cast<WORD>(channels);
    fmt->WaveFormatExt.Format.nSamplesPerSec = sr;
    fmt->WaveFormatExt.Format.wBitsPerSample = static_cast<WORD>(bits);
    fmt->WaveFormatExt.Format.nBlockAlign = static_cast<WORD>(channels * (bits / 8));
    fmt->WaveFormatExt.Format.nAvgBytesPerSec = sr * fmt->WaveFormatExt.Format.nBlockAlign;
    fmt->WaveFormatExt.Format.cbSize = sizeof(WAVEFORMATEXTENSIBLE) - sizeof(WAVEFORMATEX);
    fmt->WaveFormatExt.Samples.wValidBitsPerSample = static_cast<WORD>(bits);
    fmt->WaveFormatExt.dwChannelMask = DefaultChannelMask(static_cast<USHORT>(channels));
    fmt->WaveFormatExt.SubFormat = KSDATAFORMAT_SUBTYPE_PCM;
    return STATUS_SUCCESS;
}

STDMETHODIMP_(NTSTATUS) CNetAudioVSWaveRT::NewStream(
    _Out_ PMINIPORTWAVERTSTREAM* Stream,
    _In_  PPORTWAVERTSTREAM      PortStream,
    _In_  ULONG                  Pin,
    _In_  BOOLEAN                Capture,
    _In_  PKSDATAFORMAT          DataFormat
) {
    UNREFERENCED_PARAMETER(Pin);
    if (!Stream || !PortStream || !DataFormat) return STATUS_INVALID_PARAMETER;

    auto* obj = new(NonPagedPoolNx, NETAUDIOVS_POOL_TAG) CNetAudioVSWaveRTStream(nullptr);
    if (!obj) return STATUS_INSUFFICIENT_RESOURCES;

    const NTSTATUS status = obj->Init(this, PortStream, Capture, DataFormat);
    if (!NT_SUCCESS(status)) {
        obj->NonDelegatingRelease();
        return status;
    }

    *Stream = PMINIPORTWAVERTSTREAM(obj);
    (*Stream)->AddRef();
    return STATUS_SUCCESS;
}

STDMETHODIMP_(NTSTATUS) CNetAudioVSWaveRT::GetDeviceDescription(
    _Out_ PDEVICE_DESCRIPTION DeviceDescription
) {
    if (!DeviceDescription) return STATUS_INVALID_PARAMETER;
    RtlZeroMemory(DeviceDescription, sizeof(DEVICE_DESCRIPTION));
    DeviceDescription->Version = DEVICE_DESCRIPTION_VERSION;
    DeviceDescription->Master = TRUE;
    DeviceDescription->ScatterGather = TRUE;
    DeviceDescription->Dma32BitAddresses = TRUE;
    DeviceDescription->Dma64BitAddresses = TRUE;
    DeviceDescription->MaximumLength = 0x10000;
    return STATUS_SUCCESS;
}

} // namespace

NTSTATUS CreateMiniportWaveRT(
    _Out_ PUNKNOWN* Unknown,
    _In_  REFCLSID  ClassId,
    _In_opt_ PUNKNOWN UnknownOuter,
    _In_  POOL_TYPE PoolType,
    _In_  ULONG     PairIndex
) {
    UNREFERENCED_PARAMETER(ClassId);
    if (!Unknown) return STATUS_INVALID_PARAMETER;
    auto* obj = new(PoolType, NETAUDIOVS_POOL_TAG) CNetAudioVSWaveRT(UnknownOuter, PairIndex);
    if (!obj) {
        *Unknown = nullptr;
        return STATUS_INSUFFICIENT_RESOURCES;
    }
    *Unknown = PUNKNOWN(PMINIPORTWAVERT(obj));
    (*Unknown)->AddRef();
    return STATUS_SUCCESS;
}

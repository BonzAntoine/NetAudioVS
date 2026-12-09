#include <initguid.h>
#include "common.hpp"

// {B8A3F512-9C4E-4D17-A2F1-6E8B3D0A4C90}
static const GUID GUID_DEVCLASS_NETAUDIOVS_CONTROL = {
    0xB8A3F512, 0x9C4E, 0x4D17, {0xA2, 0xF1, 0x6E, 0x8B, 0x3D, 0x0A, 0x4C, 0x90}
};

NetAudioVSDriverState g_NetAudioVSState{};

void* __cdecl operator new(size_t size, POOL_TYPE poolType, ULONG tag) {
    POOL_FLAGS flags = POOL_FLAG_NON_PAGED;
    if (poolType == PagedPool) {
        flags = POOL_FLAG_PAGED;
    }
    void* ptr = ExAllocatePool2(flags, size, tag);
    return ptr;
}

void __cdecl operator delete(void* ptr, size_t size) noexcept {
    UNREFERENCED_PARAMETER(size);
    if (ptr) ExFreePoolWithTag(ptr, NETAUDIOVS_POOL_TAG);
}

void __cdecl operator delete(void* ptr, ULONG tag) noexcept {
    if (ptr) ExFreePoolWithTag(ptr, tag);
}

// ------------------------------------------------------------ WdmAudioRing --

NTSTATUS WdmAudioRing::Initialize(ULONG capacity, ULONG primeFrames) {
    KeInitializeSpinLock(&lock);
    capacity_frames = capacity;
    active_channels = 2;
    prime_frames = primeFrames;
    primed = (primeFrames == 0) ? TRUE : FALSE;
    write_pos = 0;
    read_pos = 0;
    overruns = 0;
    underruns = 0;
    const SIZE_T bytes = static_cast<SIZE_T>(capacity) * NETAUDIOVS_WDM_MAX_CHANNELS * sizeof(INT32);
    samples = static_cast<INT32*>(ExAllocatePool2(POOL_FLAG_NON_PAGED, bytes, NETAUDIOVS_POOL_TAG));
    return samples ? STATUS_SUCCESS : STATUS_INSUFFICIENT_RESOURCES;
}

void WdmAudioRing::Reset() {
    KIRQL oldIrql;
    KeAcquireSpinLock(&lock, &oldIrql);
    write_pos = 0;
    read_pos = 0;
    primed = (prime_frames == 0) ? TRUE : FALSE;
    KeReleaseSpinLock(&lock, oldIrql);
}

void WdmAudioRing::Destroy() {
    if (samples) {
        ExFreePoolWithTag(samples, NETAUDIOVS_POOL_TAG);
        samples = nullptr;
    }
    capacity_frames = 0;
}

ULONG WdmAudioRing::AvailableFrames() const {
    return (write_pos >= read_pos) ? static_cast<ULONG>(write_pos - read_pos) : 0;
}

ULONG WdmAudioRing::FreeFrames() const {
    const ULONG avail = AvailableFrames();
    return (capacity_frames > avail) ? (capacity_frames - avail) : 0;
}

void WdmAudioRing::PushFrames(const INT32* src, ULONG frames, USHORT channels) {
    if (!samples || !src || frames == 0 || channels == 0) return;
    if (channels > NETAUDIOVS_WDM_MAX_CHANNELS) channels = NETAUDIOVS_WDM_MAX_CHANNELS;
    if (frames > capacity_frames) frames = capacity_frames;

    KIRQL oldIrql;
    KeAcquireSpinLock(&lock, &oldIrql);
    active_channels = channels;
    const ULONGLONG buffered = (write_pos >= read_pos) ? (write_pos - read_pos) : 0;
    if (buffered + frames > capacity_frames) {
        const ULONGLONG drop = buffered + frames - capacity_frames;
        read_pos += drop;
        overruns += drop;
    }
    for (ULONG f = 0; f < frames; ++f) {
        const SIZE_T dstBase = static_cast<SIZE_T>(write_pos % capacity_frames) * NETAUDIOVS_WDM_MAX_CHANNELS;
        RtlZeroMemory(&samples[dstBase], NETAUDIOVS_WDM_MAX_CHANNELS * sizeof(INT32));
        for (USHORT c = 0; c < channels; ++c) {
            samples[dstBase + c] = src[static_cast<SIZE_T>(f) * channels + c];
        }
        ++write_pos;
    }
    if (!primed && AvailableFrames() >= prime_frames) {
        primed = TRUE;
    }
    KeReleaseSpinLock(&lock, oldIrql);
}

ULONG WdmAudioRing::PullFrames(INT32* dst, ULONG frames, USHORT channels) {
    if (!dst || frames == 0 || channels == 0) return 0;
    if (channels > NETAUDIOVS_WDM_MAX_CHANNELS) channels = NETAUDIOVS_WDM_MAX_CHANNELS;

    if (!samples) {
        RtlZeroMemory(dst, static_cast<SIZE_T>(frames) * channels * sizeof(INT32));
        return 0;
    }

    KIRQL oldIrql;
    KeAcquireSpinLock(&lock, &oldIrql);
    if (!primed) {
        KeReleaseSpinLock(&lock, oldIrql);
        RtlZeroMemory(dst, static_cast<SIZE_T>(frames) * channels * sizeof(INT32));
        return 0;
    }
    const ULONGLONG buffered = (write_pos >= read_pos) ? (write_pos - read_pos) : 0;
    const ULONG avail = static_cast<ULONG>((buffered < frames) ? buffered : frames);
    for (ULONG f = 0; f < avail; ++f) {
        const SIZE_T srcBase = static_cast<SIZE_T>(read_pos % capacity_frames) * NETAUDIOVS_WDM_MAX_CHANNELS;
        for (USHORT c = 0; c < channels; ++c) {
            dst[static_cast<SIZE_T>(f) * channels + c] = samples[srcBase + c];
        }
        ++read_pos;
    }
    if (avail < frames) {
        RtlZeroMemory(dst + static_cast<SIZE_T>(avail) * channels,
                      static_cast<SIZE_T>(frames - avail) * channels * sizeof(INT32));
        underruns += (frames - avail);
        if (avail == 0 && prime_frames > 0) {
            primed = FALSE;
        }
    }
    KeReleaseSpinLock(&lock, oldIrql);
    return avail;
}

// -------------------------------------------------- Control Device / IOCTL --

namespace {

void FillStatus(_Out_ NetAudioVSWdmStatus* status) {
    RtlZeroMemory(status, sizeof(NetAudioVSWdmStatus));
    status->version = NETAUDIOVS_WDM_IOCTL_VERSION;
    status->sample_rate = static_cast<unsigned int>(g_NetAudioVSState.sample_rate);
    status->render_active = (g_NetAudioVSState.render_active > 0) ? 1U : 0U;
    status->capture_active = (g_NetAudioVSState.capture_active > 0) ? 1U : 0U;

    USHORT maxTxCh = 2;
    USHORT maxRxCh = 2;
    ULONG maxTxAvail = 0;
    ULONGLONG sumTxOverruns = 0;
    ULONG minRxFree = NETAUDIOVS_RING_CAPACITY_FRAMES;
    ULONGLONG sumRxUnderruns = 0;
    bool anyRxActive = false;

    KIRQL oldIrql;
    for (ULONG p = 0; p < kWdmPairCount; ++p) {
        if (g_NetAudioVSState.pair_render_active[p] > 0) {
            const USHORT endCh = static_cast<USHORT>((p + 1) * 2);
            if (endCh > maxTxCh) maxTxCh = endCh;
        }
        if (g_NetAudioVSState.pair_capture_active[p] > 0) {
            const USHORT endCh = static_cast<USHORT>((p + 1) * 2);
            if (endCh > maxRxCh) maxRxCh = endCh;
            anyRxActive = true;
        }

        KeAcquireSpinLock(&g_NetAudioVSState.tx_rings[p].lock, &oldIrql);
        const ULONG avail = g_NetAudioVSState.tx_rings[p].AvailableFrames();
        if (avail > maxTxAvail) maxTxAvail = avail;
        sumTxOverruns += g_NetAudioVSState.tx_rings[p].overruns;
        KeReleaseSpinLock(&g_NetAudioVSState.tx_rings[p].lock, oldIrql);

        KeAcquireSpinLock(&g_NetAudioVSState.rx_rings[p].lock, &oldIrql);
        const ULONG freeF = g_NetAudioVSState.rx_rings[p].FreeFrames();
        if (g_NetAudioVSState.pair_capture_active[p] > 0 && freeF < minRxFree) {
            minRxFree = freeF;
        }
        sumRxUnderruns += g_NetAudioVSState.rx_rings[p].underruns;
        KeReleaseSpinLock(&g_NetAudioVSState.rx_rings[p].lock, oldIrql);
    }

    status->tx_channels = maxTxCh;
    status->rx_channels = maxRxCh;
    status->tx_frames_avail = maxTxAvail;
    status->tx_overruns = sumTxOverruns;
    status->rx_frames_free = anyRxActive ? minRxFree : NETAUDIOVS_RING_CAPACITY_FRAMES;
    status->rx_underruns = sumRxUnderruns;
}

NTSTATUS HandleControlIoctl(_In_ PIRP Irp) {
    PIO_STACK_LOCATION irpSp = IoGetCurrentIrpStackLocation(Irp);
    const ULONG code = irpSp->Parameters.DeviceIoControl.IoControlCode;
    const ULONG inLen = irpSp->Parameters.DeviceIoControl.InputBufferLength;
    const ULONG outLen = irpSp->Parameters.DeviceIoControl.OutputBufferLength;
    PVOID buf = Irp->AssociatedIrp.SystemBuffer;

    if (code == IOCTL_NETAUDIOVS_GET_STATUS) {
        if (!buf || outLen < sizeof(NetAudioVSWdmStatus)) {
            Irp->IoStatus.Status = STATUS_BUFFER_TOO_SMALL;
            Irp->IoStatus.Information = 0;
            IoCompleteRequest(Irp, IO_NO_INCREMENT);
            return STATUS_BUFFER_TOO_SMALL;
        }
        FillStatus(static_cast<NetAudioVSWdmStatus*>(buf));
        Irp->IoStatus.Status = STATUS_SUCCESS;
        Irp->IoStatus.Information = sizeof(NetAudioVSWdmStatus);
        IoCompleteRequest(Irp, IO_NO_INCREMENT);
        return STATUS_SUCCESS;
    }

    if (code == IOCTL_NETAUDIOVS_EXCHANGE_AUDIO) {
        if (!buf || inLen < sizeof(NetAudioVSWdmExchangeRequest) || outLen < sizeof(NetAudioVSWdmExchangeReply)) {
            Irp->IoStatus.Status = STATUS_BUFFER_TOO_SMALL;
            Irp->IoStatus.Information = 0;
            IoCompleteRequest(Irp, IO_NO_INCREMENT);
            return STATUS_BUFFER_TOO_SMALL;
        }
        NetAudioVSWdmExchangeRequest req = *static_cast<const NetAudioVSWdmExchangeRequest*>(buf);
        if (req.version != NETAUDIOVS_WDM_IOCTL_VERSION ||
            req.rx_frames > NETAUDIOVS_WDM_MAX_FRAMES ||
            req.rx_channels > NETAUDIOVS_WDM_MAX_CHANNELS ||
            req.max_tx_frames > NETAUDIOVS_WDM_MAX_FRAMES) {
            Irp->IoStatus.Status = STATUS_INVALID_PARAMETER;
            Irp->IoStatus.Information = 0;
            IoCompleteRequest(Irp, IO_NO_INCREMENT);
            return STATUS_INVALID_PARAMETER;
        }

        const SIZE_T expectedIn = sizeof(NetAudioVSWdmExchangeRequest) +
            static_cast<SIZE_T>(req.rx_frames) * req.rx_channels * sizeof(INT32);
        if (inLen < expectedIn) {
            Irp->IoStatus.Status = STATUS_BUFFER_TOO_SMALL;
            Irp->IoStatus.Information = 0;
            IoCompleteRequest(Irp, IO_NO_INCREMENT);
            return STATUS_BUFFER_TOO_SMALL;
        }

        ExAcquireFastMutex(&g_NetAudioVSState.exchange_mutex);
        INT32* scratch = g_NetAudioVSState.exchange_scratch;

        if (req.rx_frames > 0 && req.rx_channels > 0 && scratch) {
            const auto* rxIn = reinterpret_cast<const INT32*>(
                static_cast<const UCHAR*>(buf) + sizeof(NetAudioVSWdmExchangeRequest));
            for (ULONG p = 0; p < kWdmPairCount; ++p) {
                const ULONG c0 = p * 2;
                if (c0 >= req.rx_channels) break;
                const ULONG c1 = c0 + 1;
                for (ULONG f = 0; f < req.rx_frames; ++f) {
                    const SIZE_T base = static_cast<SIZE_T>(f) * req.rx_channels;
                    scratch[f * 2 + 0] = rxIn[base + c0];
                    scratch[f * 2 + 1] = (c1 < req.rx_channels) ? rxIn[base + c1] : 0;
                }
                g_NetAudioVSState.rx_rings[p].PushFrames(scratch, req.rx_frames, 2);
            }
        }

        USHORT txCh = 2;
        for (ULONG p = 0; p < kWdmPairCount; ++p) {
            if (g_NetAudioVSState.pair_render_active[p] > 0) {
                const USHORT endCh = static_cast<USHORT>((p + 1) * 2);
                if (endCh > txCh) txCh = endCh;
            }
        }
        if (txCh > NETAUDIOVS_WDM_MAX_CHANNELS) txCh = NETAUDIOVS_WDM_MAX_CHANNELS;

        const ULONG maxOutFrames = static_cast<ULONG>(
            (outLen - sizeof(NetAudioVSWdmExchangeReply)) / (static_cast<SIZE_T>(txCh) * sizeof(INT32)));
        ULONG pullFrames = (req.max_tx_frames < maxOutFrames) ? req.max_tx_frames : maxOutFrames;

        auto* reply = static_cast<NetAudioVSWdmExchangeReply*>(buf);
        auto* txOut = reinterpret_cast<INT32*>(
            static_cast<UCHAR*>(buf) + sizeof(NetAudioVSWdmExchangeReply));
        ULONG gotFrames = 0;
        if (pullFrames > 0 && scratch) {
            RtlZeroMemory(txOut, static_cast<SIZE_T>(pullFrames) * txCh * sizeof(INT32));
            const ULONG activePairs = txCh / 2;
            for (ULONG p = 0; p < activePairs && p < kWdmPairCount; ++p) {
                if (g_NetAudioVSState.pair_render_active[p] <= 0) continue;
                const ULONG got = g_NetAudioVSState.tx_rings[p].PullFrames(scratch, pullFrames, 2);
                if (got > 0) {
                    if (got > gotFrames) gotFrames = got;
                    for (ULONG f = 0; f < got; ++f) {
                        const SIZE_T outBase = static_cast<SIZE_T>(f) * txCh + p * 2;
                        txOut[outBase + 0] = scratch[f * 2 + 0];
                        txOut[outBase + 1] = scratch[f * 2 + 1];
                    }
                }
            }
        }

        ExReleaseFastMutex(&g_NetAudioVSState.exchange_mutex);

        FillStatus(&reply->status);
        reply->tx_frames = gotFrames;
        reply->tx_channels = txCh;
        reply->reserved = 0;

        const SIZE_T bytesOut = sizeof(NetAudioVSWdmExchangeReply) +
            static_cast<SIZE_T>(gotFrames) * txCh * sizeof(INT32);
        Irp->IoStatus.Status = STATUS_SUCCESS;
        Irp->IoStatus.Information = bytesOut;
        IoCompleteRequest(Irp, IO_NO_INCREMENT);
        return STATUS_SUCCESS;
    }

    Irp->IoStatus.Status = STATUS_INVALID_DEVICE_REQUEST;
    Irp->IoStatus.Information = 0;
    IoCompleteRequest(Irp, IO_NO_INCREMENT);
    return STATUS_INVALID_DEVICE_REQUEST;
}

NTSTATUS DispatchCreateCloseCleanup(_In_ PDEVICE_OBJECT DeviceObject, _Inout_ PIRP Irp) {
    if (DeviceObject == g_NetAudioVSState.control_device) {
        Irp->IoStatus.Status = STATUS_SUCCESS;
        Irp->IoStatus.Information = 0;
        IoCompleteRequest(Irp, IO_NO_INCREMENT);
        return STATUS_SUCCESS;
    }
    PIO_STACK_LOCATION sp = IoGetCurrentIrpStackLocation(Irp);
    if (sp->MajorFunction == IRP_MJ_CREATE && g_NetAudioVSState.original_create) {
        return g_NetAudioVSState.original_create(DeviceObject, Irp);
    }
    if (sp->MajorFunction == IRP_MJ_CLOSE && g_NetAudioVSState.original_close) {
        return g_NetAudioVSState.original_close(DeviceObject, Irp);
    }
    if (sp->MajorFunction == IRP_MJ_CLEANUP && g_NetAudioVSState.original_cleanup) {
        return g_NetAudioVSState.original_cleanup(DeviceObject, Irp);
    }
    return PcDispatchIrp(DeviceObject, Irp);
}

NTSTATUS DispatchDeviceControl(_In_ PDEVICE_OBJECT DeviceObject, _Inout_ PIRP Irp) {
    if (DeviceObject == g_NetAudioVSState.control_device) {
        return HandleControlIoctl(Irp);
    }
    if (g_NetAudioVSState.original_ioctl) {
        return g_NetAudioVSState.original_ioctl(DeviceObject, Irp);
    }
    return PcDispatchIrp(DeviceObject, Irp);
}

void CreateControlDevice(_In_ PDRIVER_OBJECT DriverObject) {
    if (g_NetAudioVSState.control_device) return;
    UNICODE_STRING devName = RTL_CONSTANT_STRING(NETAUDIOVS_WDM_DEVICE_NAME);
    UNICODE_STRING symName = RTL_CONSTANT_STRING(NETAUDIOVS_WDM_SYMLINK_NAME);
    PDEVICE_OBJECT ctrl = nullptr;
    NTSTATUS status = IoCreateDeviceSecure(
        DriverObject,
        0,
        &devName,
        FILE_DEVICE_NETAUDIOVS,
        FILE_DEVICE_SECURE_OPEN,
        FALSE,
        &SDDL_DEVOBJ_SYS_ALL_ADM_RWX_WORLD_RW_RES_R,
        &GUID_DEVCLASS_NETAUDIOVS_CONTROL,
        &ctrl);
    if (!NT_SUCCESS(status) || !ctrl) return;

    ctrl->Flags |= DO_BUFFERED_IO;
    status = IoCreateSymbolicLink(&symName, &devName);
    if (!NT_SUCCESS(status)) {
        IoDeleteDevice(ctrl);
        return;
    }
    ctrl->Flags &= ~DO_DEVICE_INITIALIZING;
    g_NetAudioVSState.control_device = ctrl;
}

void DestroyControlDevice() {
    if (!g_NetAudioVSState.control_device) return;
    UNICODE_STRING symName = RTL_CONSTANT_STRING(NETAUDIOVS_WDM_SYMLINK_NAME);
    IoDeleteSymbolicLink(&symName);
    IoDeleteDevice(g_NetAudioVSState.control_device);
    g_NetAudioVSState.control_device = nullptr;
}

NTSTATUS InstallSubdevice(
    _In_  PDEVICE_OBJECT DeviceObject,
    _In_  PIRP Irp,
    _In_  PWSTR Name,
    _In_  REFCLSID PortClassId,
    _In_  PFNCREATEINSTANCE MiniportCreate,
    _Out_ PUNKNOWN* OutPort,
    _Out_ PUNKNOWN* OutMiniport
) {
    *OutPort = nullptr;
    *OutMiniport = nullptr;

    PPORT port = nullptr;
    NTSTATUS status = PcNewPort(&port, PortClassId);
    if (!NT_SUCCESS(status)) return status;

    PUNKNOWN miniport = nullptr;
    status = MiniportCreate(&miniport, PortClassId, nullptr, NonPagedPoolNx);
    if (!NT_SUCCESS(status)) {
        port->Release();
        return status;
    }

    PRESOURCELIST resources = nullptr;
    status = PcNewResourceList(&resources, nullptr, NonPagedPoolNx, nullptr, 0);
    if (!NT_SUCCESS(status)) {
        miniport->Release();
        port->Release();
        return status;
    }

    status = port->Init(DeviceObject, Irp, miniport, nullptr, resources);
    resources->Release();
    if (!NT_SUCCESS(status)) {
        miniport->Release();
        port->Release();
        return status;
    }

    status = PcRegisterSubdevice(DeviceObject, Name, port);
    if (!NT_SUCCESS(status)) {
        miniport->Release();
        port->Release();
        return status;
    }

    *OutPort = port;
    *OutMiniport = miniport;
    return STATUS_SUCCESS;
}

template <ULONG PairIdx>
NTSTATUS CreateMiniportWaveRTPair(
    _Out_ PUNKNOWN* Unknown,
    _In_  REFCLSID  ClassId,
    _In_opt_ PUNKNOWN UnknownOuter,
    _In_  POOL_TYPE PoolType
) {
    return CreateMiniportWaveRT(Unknown, ClassId, UnknownOuter, PoolType, PairIdx);
}

static PFNCREATEINSTANCE g_WavePairCreators[kWdmPairCount] = {
    CreateMiniportWaveRTPair<0>,
    CreateMiniportWaveRTPair<1>,
    CreateMiniportWaveRTPair<2>,
    CreateMiniportWaveRTPair<3>,
    CreateMiniportWaveRTPair<4>,
    CreateMiniportWaveRTPair<5>,
    CreateMiniportWaveRTPair<6>,
    CreateMiniportWaveRTPair<7>
};

template <ULONG PairIdx>
NTSTATUS CreateMiniportTopologyPair(
    _Out_ PUNKNOWN* Unknown,
    _In_  REFCLSID  ClassId,
    _In_opt_ PUNKNOWN UnknownOuter,
    _In_  POOL_TYPE PoolType
) {
    return CreateMiniportTopology(Unknown, ClassId, UnknownOuter, PoolType, PairIdx);
}

static PFNCREATEINSTANCE g_TopoPairCreators[kWdmPairCount] = {
    CreateMiniportTopologyPair<0>,
    CreateMiniportTopologyPair<1>,
    CreateMiniportTopologyPair<2>,
    CreateMiniportTopologyPair<3>,
    CreateMiniportTopologyPair<4>,
    CreateMiniportTopologyPair<5>,
    CreateMiniportTopologyPair<6>,
    CreateMiniportTopologyPair<7>
};

static const wchar_t* const kWaveNames[kWdmPairCount] = {
    L"Wave1", L"Wave2", L"Wave3", L"Wave4", L"Wave5", L"Wave6", L"Wave7", L"Wave8"
};
static const wchar_t* const kTopoNames[kWdmPairCount] = {
    L"Topology1", L"Topology2", L"Topology3", L"Topology4",
    L"Topology5", L"Topology6", L"Topology7", L"Topology8"
};

NTSTATUS StartDevice(
    _In_ PDEVICE_OBJECT DeviceObject,
    _In_ PIRP Irp,
    _In_ PRESOURCELIST ResourceList
) {
    UNREFERENCED_PARAMETER(ResourceList);
    NTSTATUS status = STATUS_SUCCESS;

    for (ULONG p = 0; p < kWdmPairCount; ++p) {
        PWSTR waveName = const_cast<PWSTR>(kWaveNames[p]);
        PWSTR topoName = const_cast<PWSTR>(kTopoNames[p]);

        PUNKNOWN wavePort = nullptr, waveMiniport = nullptr;
        PUNKNOWN topoPort = nullptr, topoMiniport = nullptr;

        status = InstallSubdevice(DeviceObject, Irp, waveName, CLSID_PortWaveRT,
                                  g_WavePairCreators[p], &wavePort, &waveMiniport);
        if (NT_SUCCESS(status)) {
            status = InstallSubdevice(DeviceObject, Irp, topoName, CLSID_PortTopology,
                                      g_TopoPairCreators[p], &topoPort, &topoMiniport);
        }
        if (NT_SUCCESS(status)) {
            // Connect Wave Render Bridge (pin 1) -> Topology Wave Render In (pin 0)
            PcRegisterPhysicalConnection(DeviceObject, wavePort, 1, topoPort, 0);
            // Connect Topology Wave Capture Out (pin 3) -> Wave Capture Bridge (pin 2)
            PcRegisterPhysicalConnection(DeviceObject, topoPort, 3, wavePort, 2);
        }

        if (waveMiniport) waveMiniport->Release();
        if (wavePort) wavePort->Release();
        if (topoMiniport) topoMiniport->Release();
        if (topoPort) topoPort->Release();

        if (!NT_SUCCESS(status)) break;
    }
    return status;
}

NTSTATUS AddDevice(_In_ PDRIVER_OBJECT DriverObject, _In_ PDEVICE_OBJECT PhysicalDeviceObject) {
    CreateControlDevice(DriverObject);
    return PcAddAdapterDevice(DriverObject, PhysicalDeviceObject, StartDevice, kWdmPairCount * 2, 0);
}

void DestroyAllRings() {
    for (ULONG p = 0; p < kWdmPairCount; ++p) {
        g_NetAudioVSState.tx_rings[p].Destroy();
        g_NetAudioVSState.rx_rings[p].Destroy();
    }
    if (g_NetAudioVSState.exchange_scratch) {
        ExFreePoolWithTag(g_NetAudioVSState.exchange_scratch, NETAUDIOVS_POOL_TAG);
        g_NetAudioVSState.exchange_scratch = nullptr;
    }
}

void DriverUnload(_In_ PDRIVER_OBJECT DriverObject) {
    DestroyControlDevice();
    DestroyAllRings();
    if (g_NetAudioVSState.original_unload) {
        g_NetAudioVSState.original_unload(DriverObject);
    }
}

} // namespace

extern "C" NTSTATUS DriverEntry(
    _In_ PDRIVER_OBJECT DriverObject,
    _In_ PUNICODE_STRING RegistryPath
) {
    RtlZeroMemory(&g_NetAudioVSState, sizeof(g_NetAudioVSState));
    g_NetAudioVSState.sample_rate = 48000;
    g_NetAudioVSState.tx_channels = 2;
    g_NetAudioVSState.rx_channels = 2;
    ExInitializeFastMutex(&g_NetAudioVSState.exchange_mutex);

    const SIZE_T scratchBytes = static_cast<SIZE_T>(NETAUDIOVS_WDM_MAX_FRAMES) * 2 * sizeof(INT32);
    g_NetAudioVSState.exchange_scratch = static_cast<INT32*>(
        ExAllocatePool2(POOL_FLAG_NON_PAGED, scratchBytes, NETAUDIOVS_POOL_TAG));
    if (!g_NetAudioVSState.exchange_scratch) return STATUS_INSUFFICIENT_RESOURCES;

    NTSTATUS status = STATUS_SUCCESS;
    for (ULONG p = 0; p < kWdmPairCount; ++p) {
        status = g_NetAudioVSState.tx_rings[p].Initialize(NETAUDIOVS_RING_CAPACITY_FRAMES, 192U);
        if (!NT_SUCCESS(status)) {
            DestroyAllRings();
            return status;
        }
        status = g_NetAudioVSState.rx_rings[p].Initialize(NETAUDIOVS_RING_CAPACITY_FRAMES, 192U);
        if (!NT_SUCCESS(status)) {
            DestroyAllRings();
            return status;
        }
    }

    status = PcInitializeAdapterDriver(DriverObject, RegistryPath, AddDevice);
    if (!NT_SUCCESS(status)) {
        DestroyAllRings();
        return status;
    }

    g_NetAudioVSState.original_create = DriverObject->MajorFunction[IRP_MJ_CREATE];
    g_NetAudioVSState.original_close = DriverObject->MajorFunction[IRP_MJ_CLOSE];
    g_NetAudioVSState.original_cleanup = DriverObject->MajorFunction[IRP_MJ_CLEANUP];
    g_NetAudioVSState.original_ioctl = DriverObject->MajorFunction[IRP_MJ_DEVICE_CONTROL];
    g_NetAudioVSState.original_unload = DriverObject->DriverUnload;

    DriverObject->MajorFunction[IRP_MJ_CREATE] = DispatchCreateCloseCleanup;
    DriverObject->MajorFunction[IRP_MJ_CLOSE] = DispatchCreateCloseCleanup;
    DriverObject->MajorFunction[IRP_MJ_CLEANUP] = DispatchCreateCloseCleanup;
    DriverObject->MajorFunction[IRP_MJ_DEVICE_CONTROL] = DispatchDeviceControl;
    DriverObject->DriverUnload = DriverUnload;
    return STATUS_SUCCESS;
}

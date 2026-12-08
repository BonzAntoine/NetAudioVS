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
    status->tx_channels = static_cast<unsigned short>(g_NetAudioVSState.tx_channels);
    status->rx_channels = static_cast<unsigned short>(g_NetAudioVSState.rx_channels);
    status->render_active = (g_NetAudioVSState.render_active > 0) ? 1U : 0U;
    status->capture_active = (g_NetAudioVSState.capture_active > 0) ? 1U : 0U;

    KIRQL oldIrql;
    KeAcquireSpinLock(&g_NetAudioVSState.tx_ring.lock, &oldIrql);
    status->tx_frames_avail = g_NetAudioVSState.tx_ring.AvailableFrames();
    status->tx_overruns = g_NetAudioVSState.tx_ring.overruns;
    KeReleaseSpinLock(&g_NetAudioVSState.tx_ring.lock, oldIrql);

    KeAcquireSpinLock(&g_NetAudioVSState.rx_ring.lock, &oldIrql);
    status->rx_frames_free = g_NetAudioVSState.rx_ring.FreeFrames();
    status->rx_underruns = g_NetAudioVSState.rx_ring.underruns;
    KeReleaseSpinLock(&g_NetAudioVSState.rx_ring.lock, oldIrql);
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

        if (req.rx_frames > 0 && req.rx_channels > 0) {
            const auto* rxIn = reinterpret_cast<const INT32*>(
                static_cast<const UCHAR*>(buf) + sizeof(NetAudioVSWdmExchangeRequest));
            g_NetAudioVSState.rx_ring.PushFrames(rxIn, req.rx_frames, req.rx_channels);
        }

        USHORT txCh = static_cast<USHORT>(g_NetAudioVSState.tx_channels);
        if (txCh == 0 || txCh > NETAUDIOVS_WDM_MAX_CHANNELS) txCh = 2;

        const ULONG maxOutFrames = static_cast<ULONG>(
            (outLen - sizeof(NetAudioVSWdmExchangeReply)) / (static_cast<SIZE_T>(txCh) * sizeof(INT32)));
        ULONG pullFrames = (req.max_tx_frames < maxOutFrames) ? req.max_tx_frames : maxOutFrames;

        auto* reply = static_cast<NetAudioVSWdmExchangeReply*>(buf);
        auto* txOut = reinterpret_cast<INT32*>(
            static_cast<UCHAR*>(buf) + sizeof(NetAudioVSWdmExchangeReply));
        const ULONG gotFrames = (pullFrames > 0)
            ? g_NetAudioVSState.tx_ring.PullFrames(txOut, pullFrames, txCh)
            : 0;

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

NTSTATUS StartDevice(
    _In_ PDEVICE_OBJECT DeviceObject,
    _In_ PIRP Irp,
    _In_ PRESOURCELIST ResourceList
) {
    UNREFERENCED_PARAMETER(ResourceList);
    PUNKNOWN wavePort = nullptr, waveMiniport = nullptr;
    PUNKNOWN topoPort = nullptr, topoMiniport = nullptr;

    NTSTATUS status = InstallSubdevice(DeviceObject, Irp, L"Wave", CLSID_PortWaveRT,
                                       CreateMiniportWaveRT, &wavePort, &waveMiniport);
    if (NT_SUCCESS(status)) {
        status = InstallSubdevice(DeviceObject, Irp, L"Topology", CLSID_PortTopology,
                                  CreateMiniportTopology, &topoPort, &topoMiniport);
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
    return status;
}

NTSTATUS AddDevice(_In_ PDRIVER_OBJECT DriverObject, _In_ PDEVICE_OBJECT PhysicalDeviceObject) {
    CreateControlDevice(DriverObject);
    return PcAddAdapterDevice(DriverObject, PhysicalDeviceObject, StartDevice, 2, 0);
}

void DriverUnload(_In_ PDRIVER_OBJECT DriverObject) {
    DestroyControlDevice();
    g_NetAudioVSState.tx_ring.Destroy();
    g_NetAudioVSState.rx_ring.Destroy();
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

    NTSTATUS status = g_NetAudioVSState.tx_ring.Initialize(NETAUDIOVS_RING_CAPACITY_FRAMES, 192U);
    if (!NT_SUCCESS(status)) return status;
    status = g_NetAudioVSState.rx_ring.Initialize(NETAUDIOVS_RING_CAPACITY_FRAMES, 192U);
    if (!NT_SUCCESS(status)) {
        g_NetAudioVSState.tx_ring.Destroy();
        return status;
    }

    status = PcInitializeAdapterDriver(DriverObject, RegistryPath, AddDevice);
    if (!NT_SUCCESS(status)) {
        g_NetAudioVSState.tx_ring.Destroy();
        g_NetAudioVSState.rx_ring.Destroy();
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

#include "common.hpp"

namespace {

enum TopologyPin {
    PIN_WAVE_RENDER_IN = 0,
    PIN_SPEAKER_OUT = 1,
    PIN_LINE_IN = 2,
    PIN_WAVE_CAPTURE_OUT = 3
};

static KSDATARANGE g_TopoBridgeRange = {
    sizeof(KSDATARANGE),
    0,
    0,
    0,
    STATICGUIDOF(KSDATAFORMAT_TYPE_AUDIO),
    STATICGUIDOF(KSDATAFORMAT_SUBTYPE_ANALOG),
    STATICGUIDOF(KSDATAFORMAT_SPECIFIER_NONE)
};

static PKSDATARANGE g_TopoBridgeRanges[] = {
    &g_TopoBridgeRange
};

static PCPIN_DESCRIPTOR g_TopoPins[] = {
    // 0: Wave Render -> Topology
    {
        0, 0, 0, nullptr,
        {
            0, nullptr, 0, nullptr,
            SIZEOF_ARRAY(g_TopoBridgeRanges), g_TopoBridgeRanges,
            KSPIN_DATAFLOW_IN,
            KSPIN_COMMUNICATION_NONE,
            &KSCATEGORY_AUDIO,
            nullptr,
            0
        }
    },
    // 1: Speaker Out
    {
        0, 0, 0, nullptr,
        {
            0, nullptr, 0, nullptr,
            SIZEOF_ARRAY(g_TopoBridgeRanges), g_TopoBridgeRanges,
            KSPIN_DATAFLOW_OUT,
            KSPIN_COMMUNICATION_NONE,
            &KSNODETYPE_SPEAKER,
            nullptr,
            0
        }
    },
    // 2: Line/Mic In
    {
        0, 0, 0, nullptr,
        {
            0, nullptr, 0, nullptr,
            SIZEOF_ARRAY(g_TopoBridgeRanges), g_TopoBridgeRanges,
            KSPIN_DATAFLOW_IN,
            KSPIN_COMMUNICATION_NONE,
            &KSNODETYPE_LINE_CONNECTOR,
            nullptr,
            0
        }
    },
    // 3: Topology -> Wave Capture
    {
        0, 0, 0, nullptr,
        {
            0, nullptr, 0, nullptr,
            SIZEOF_ARRAY(g_TopoBridgeRanges), g_TopoBridgeRanges,
            KSPIN_DATAFLOW_OUT,
            KSPIN_COMMUNICATION_NONE,
            &KSCATEGORY_AUDIO,
            nullptr,
            0
        }
    }
};

static PCCONNECTION_DESCRIPTOR g_TopoConnections[] = {
    { PCFILTER_NODE, PIN_WAVE_RENDER_IN, PCFILTER_NODE, PIN_SPEAKER_OUT },
    { PCFILTER_NODE, PIN_LINE_IN,        PCFILTER_NODE, PIN_WAVE_CAPTURE_OUT }
};

static GUID g_TopoCategories[] = {
    STATICGUIDOF(KSCATEGORY_AUDIO),
    STATICGUIDOF(KSCATEGORY_TOPOLOGY)
};

static PCFILTER_DESCRIPTOR g_TopoFilterDescriptor = {
    0,
    nullptr,
    sizeof(PCPIN_DESCRIPTOR),
    SIZEOF_ARRAY(g_TopoPins),
    g_TopoPins,
    sizeof(PCNODE_DESCRIPTOR),
    0,
    nullptr,
    SIZEOF_ARRAY(g_TopoConnections),
    g_TopoConnections,
    SIZEOF_ARRAY(g_TopoCategories),
    g_TopoCategories
};

static const GUID kTxPinNameGuids[kWdmPairCount] = {
    {0xE9A10001, 0x7F4B, 0x4D2A, {0x9B, 0x01, 0x00, 0x00, 0x00, 0x00, 0x00, 0x01}},
    {0xE9A10001, 0x7F4B, 0x4D2A, {0x9B, 0x01, 0x00, 0x00, 0x00, 0x00, 0x00, 0x02}},
    {0xE9A10001, 0x7F4B, 0x4D2A, {0x9B, 0x01, 0x00, 0x00, 0x00, 0x00, 0x00, 0x03}},
    {0xE9A10001, 0x7F4B, 0x4D2A, {0x9B, 0x01, 0x00, 0x00, 0x00, 0x00, 0x00, 0x04}},
    {0xE9A10001, 0x7F4B, 0x4D2A, {0x9B, 0x01, 0x00, 0x00, 0x00, 0x00, 0x00, 0x05}},
    {0xE9A10001, 0x7F4B, 0x4D2A, {0x9B, 0x01, 0x00, 0x00, 0x00, 0x00, 0x00, 0x06}},
    {0xE9A10001, 0x7F4B, 0x4D2A, {0x9B, 0x01, 0x00, 0x00, 0x00, 0x00, 0x00, 0x07}},
    {0xE9A10001, 0x7F4B, 0x4D2A, {0x9B, 0x01, 0x00, 0x00, 0x00, 0x00, 0x00, 0x08}}
};

static const GUID kRxPinNameGuids[kWdmPairCount] = {
    {0xE9A10002, 0x7F4B, 0x4D2A, {0x9B, 0x02, 0x00, 0x00, 0x00, 0x00, 0x00, 0x01}},
    {0xE9A10002, 0x7F4B, 0x4D2A, {0x9B, 0x02, 0x00, 0x00, 0x00, 0x00, 0x00, 0x02}},
    {0xE9A10002, 0x7F4B, 0x4D2A, {0x9B, 0x02, 0x00, 0x00, 0x00, 0x00, 0x00, 0x03}},
    {0xE9A10002, 0x7F4B, 0x4D2A, {0x9B, 0x02, 0x00, 0x00, 0x00, 0x00, 0x00, 0x04}},
    {0xE9A10002, 0x7F4B, 0x4D2A, {0x9B, 0x02, 0x00, 0x00, 0x00, 0x00, 0x00, 0x05}},
    {0xE9A10002, 0x7F4B, 0x4D2A, {0x9B, 0x02, 0x00, 0x00, 0x00, 0x00, 0x00, 0x06}},
    {0xE9A10002, 0x7F4B, 0x4D2A, {0x9B, 0x02, 0x00, 0x00, 0x00, 0x00, 0x00, 0x07}},
    {0xE9A10002, 0x7F4B, 0x4D2A, {0x9B, 0x02, 0x00, 0x00, 0x00, 0x00, 0x00, 0x08}}
};

class CNetAudioVSTopology : public IMiniportTopology, public CUnknown {
public:
    DECLARE_STD_UNKNOWN();
    CNetAudioVSTopology(PUNKNOWN UnknownOuter, ULONG PairIndex = 0)
        : CUnknown(UnknownOuter), pair_index_(PairIndex < kWdmPairCount ? PairIndex : 0) {
        RtlCopyMemory(pins_, g_TopoPins, sizeof(g_TopoPins));
        pins_[PIN_SPEAKER_OUT].KsPinDescriptor.Name = &kTxPinNameGuids[pair_index_];
        pins_[PIN_LINE_IN].KsPinDescriptor.Name = &kRxPinNameGuids[pair_index_];
        filter_desc_ = g_TopoFilterDescriptor;
        filter_desc_.Pins = pins_;
    }
    ~CNetAudioVSTopology() override = default;

    IMP_IMiniportTopology;

private:
    PPORTTOPOLOGY port_ = nullptr;
    ULONG pair_index_ = 0;
    PCPIN_DESCRIPTOR pins_[SIZEOF_ARRAY(g_TopoPins)]{};
    PCFILTER_DESCRIPTOR filter_desc_{};
};

STDMETHODIMP_(NTSTATUS) CNetAudioVSTopology::NonDelegatingQueryInterface(
    _In_ REFIID riid,
    _COM_Outptr_ PVOID* ppvObject
) {
    if (!ppvObject) return STATUS_INVALID_PARAMETER;
    if (IsEqualGUIDAligned(riid, IID_IUnknown)) {
        *ppvObject = PVOID(PUNKNOWN(PMINIPORTTOPOLOGY(this)));
    } else if (IsEqualGUIDAligned(riid, IID_IMiniport)) {
        *ppvObject = PVOID(PMINIPORT(PMINIPORTTOPOLOGY(this)));
    } else if (IsEqualGUIDAligned(riid, IID_IMiniportTopology)) {
        *ppvObject = PVOID(PMINIPORTTOPOLOGY(this));
    } else {
        *ppvObject = nullptr;
        return STATUS_INVALID_PARAMETER;
    }
    PUNKNOWN(*ppvObject)->AddRef();
    return STATUS_SUCCESS;
}

STDMETHODIMP_(NTSTATUS) CNetAudioVSTopology::Init(
    _In_ PUNKNOWN UnknownAdapter,
    _In_ PRESOURCELIST ResourceList,
    _In_ PPORTTOPOLOGY Port
) {
    UNREFERENCED_PARAMETER(UnknownAdapter);
    UNREFERENCED_PARAMETER(ResourceList);
    if (!Port) return STATUS_INVALID_PARAMETER;
    port_ = Port;
    return STATUS_SUCCESS;
}

STDMETHODIMP_(NTSTATUS) CNetAudioVSTopology::GetDescription(
    _Out_ PPCFILTER_DESCRIPTOR* Description
) {
    if (!Description) return STATUS_INVALID_PARAMETER;
    *Description = &filter_desc_;
    return STATUS_SUCCESS;
}

STDMETHODIMP_(NTSTATUS) CNetAudioVSTopology::DataRangeIntersection(
    _In_ ULONG PinId,
    _In_ PKSDATARANGE DataRange,
    _In_ PKSDATARANGE MatchingDataRange,
    _In_ ULONG OutputBufferLength,
    _Out_writes_bytes_to_opt_(OutputBufferLength, *ResultantFormatLength) PVOID ResultantFormat,
    _Out_ PULONG ResultantFormatLength
) {
    UNREFERENCED_PARAMETER(PinId);
    UNREFERENCED_PARAMETER(DataRange);
    UNREFERENCED_PARAMETER(MatchingDataRange);
    UNREFERENCED_PARAMETER(OutputBufferLength);
    UNREFERENCED_PARAMETER(ResultantFormat);
    UNREFERENCED_PARAMETER(ResultantFormatLength);
    return STATUS_NOT_IMPLEMENTED;
}

} // namespace

NTSTATUS CreateMiniportTopology(
    _Out_ PUNKNOWN* Unknown,
    _In_  REFCLSID  ClassId,
    _In_opt_ PUNKNOWN UnknownOuter,
    _In_  POOL_TYPE PoolType,
    _In_  ULONG     PairIndex
) {
    UNREFERENCED_PARAMETER(ClassId);
    if (!Unknown) return STATUS_INVALID_PARAMETER;
    auto* obj = new(PoolType, NETAUDIOVS_POOL_TAG) CNetAudioVSTopology(UnknownOuter, PairIndex);
    if (!obj) {
        *Unknown = nullptr;
        return STATUS_INSUFFICIENT_RESOURCES;
    }
    *Unknown = PUNKNOWN(PMINIPORTTOPOLOGY(obj));
    (*Unknown)->AddRef();
    return STATUS_SUCCESS;
}

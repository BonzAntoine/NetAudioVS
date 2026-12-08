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

class CNetAudioVSTopology : public IMiniportTopology, public CUnknown {
public:
    DECLARE_STD_UNKNOWN();
    DEFINE_STD_CONSTRUCTOR(CNetAudioVSTopology);
    ~CNetAudioVSTopology() override = default;

    IMP_IMiniportTopology;

private:
    PPORTTOPOLOGY port_ = nullptr;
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
    *Description = &g_TopoFilterDescriptor;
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
    _In_  POOL_TYPE PoolType
) {
    UNREFERENCED_PARAMETER(ClassId);
    STD_CREATE_BODY_WITH_TAG_(CNetAudioVSTopology, Unknown, UnknownOuter, PoolType, NETAUDIOVS_POOL_TAG, PMINIPORTTOPOLOGY);
}

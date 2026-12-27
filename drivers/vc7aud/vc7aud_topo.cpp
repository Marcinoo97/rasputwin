/*
 * SPDX-License-Identifier: BSD-2-Clause-Patent
 *
 * Copyright (c) 2026, RasPutWin Project. All rights reserved.
 *
 * PortCls Topology Miniport (TopoHdmi0 / TopoHdmi1)
 * Exposes KSNODETYPE_HDMI_INTERFACE connector pin, dynamic KSPROPSETID_Jack
 * (DESCRIPTION, DESCRIPTION2, SINK_INFO, DESCRIPTION3), KSEVENT_PINCAPS_JACKINFOCHANGE,
 * and KSPROPSETID_Vc7AudDiag telemetry.
 */

#include "vc7aud.h"

static DWORD
Vc7AudEldToChannelMapping(
    _In_ const VC7_HDMI_ELD_INFO *Eld
)
{
    if (!Eld->Connected || !Eld->HasAudio || Eld->MaxLpcmChannels <= 2) {
        return KSAUDIO_SPEAKER_STEREO;
    }
    if (Eld->MaxLpcmChannels >= 8) {
        return KSAUDIO_SPEAKER_7POINT1_SURROUND;
    }
    if (Eld->MaxLpcmChannels >= 6) {
        return KSAUDIO_SPEAKER_5POINT1;
    }
    if (Eld->MaxLpcmChannels >= 4) {
        return KSAUDIO_SPEAKER_QUAD;
    }
    return KSAUDIO_SPEAKER_STEREO;
}

static CMiniportTopology *
Vc7AudTopoFromRequest(
    _In_ PUNKNOWN MajorTarget
)
{
    if (MajorTarget == NULL) {
        return NULL;
    }
    PMINIPORTTOPOLOGY mp = NULL;
    if (!NT_SUCCESS(MajorTarget->QueryInterface(IID_IMiniportTopology, (PVOID *)&mp)) || mp == NULL) {
        return NULL;
    }
    CMiniportTopology *self = static_cast<CMiniportTopology *>(mp);
    mp->Release();
    return self;
}

static NTSTATUS
Vc7AudValidateTopoJackPin(
    _In_ PPCPROPERTY_REQUEST PropertyRequest
)
{
    if (PropertyRequest->InstanceSize >= sizeof(ULONG) && PropertyRequest->Instance != NULL) {
        ULONG pinId = *(const ULONG *)PropertyRequest->Instance;
        if (pinId != VC7AUD_TOPO_PIN_HDMI) {
            return STATUS_INVALID_PARAMETER;
        }
    }
    return STATUS_SUCCESS;
}

static NTSTATUS
Vc7AudTopoPropJackDescription(
    _In_ PPCPROPERTY_REQUEST PropertyRequest
)
{
    CMiniportTopology *self = Vc7AudTopoFromRequest(PropertyRequest->MajorTarget);
    if (self == NULL) {
        return STATUS_INVALID_PARAMETER;
    }

    NTSTATUS status = Vc7AudValidateTopoJackPin(PropertyRequest);
    if (!NT_SUCCESS(status)) {
        return status;
    }

    if ((PropertyRequest->Verb & KSPROPERTY_TYPE_BASICSUPPORT) != 0) {
        if (PropertyRequest->ValueSize == 0) {
            PropertyRequest->ValueSize = sizeof(ULONG);
            return STATUS_BUFFER_OVERFLOW;
        }
        if (PropertyRequest->ValueSize < sizeof(ULONG) || PropertyRequest->Value == NULL) {
            return STATUS_BUFFER_TOO_SMALL;
        }
        *(PULONG)PropertyRequest->Value = KSPROPERTY_TYPE_GET | KSPROPERTY_TYPE_BASICSUPPORT;
        PropertyRequest->ValueSize = sizeof(ULONG);
        return STATUS_SUCCESS;
    }

    if ((PropertyRequest->Verb & KSPROPERTY_TYPE_GET) == 0) {
        return STATUS_INVALID_DEVICE_REQUEST;
    }

    const ULONG reqBytes = sizeof(KSMULTIPLE_ITEM) + sizeof(KSJACK_DESCRIPTION);
    if (PropertyRequest->ValueSize == 0) {
        PropertyRequest->ValueSize = reqBytes;
        return STATUS_BUFFER_OVERFLOW;
    }
    if (PropertyRequest->ValueSize < reqBytes || PropertyRequest->Value == NULL) {
        return STATUS_BUFFER_TOO_SMALL;
    }

    VC7_HDMI_ELD_INFO eld;
    self->GetAdapter()->GetCachedEld(self->GetPortId(), &eld, NULL);

    PKSMULTIPLE_ITEM mi = (PKSMULTIPLE_ITEM)PropertyRequest->Value;
    PKSJACK_DESCRIPTION jd = (PKSJACK_DESCRIPTION)(mi + 1);
    RtlZeroMemory(PropertyRequest->Value, reqBytes);

    mi->Size  = reqBytes;
    mi->Count = 1;

    jd->ChannelMapping = Vc7AudEldToChannelMapping(&eld);
    jd->Color          = 0x00000000UL;
    jd->ConnectionType = eConnTypeOtherDigital;
    jd->GeoLocation    = eGeoLocHDMI;
    jd->GenLocation    = eGenLocPrimaryBox;
    jd->PortConnection = ePortConnJack;
    jd->IsConnected    = (eld.Connected && eld.HasAudio) ? TRUE : FALSE;

    PropertyRequest->ValueSize = reqBytes;
    return STATUS_SUCCESS;
}

static NTSTATUS
Vc7AudTopoPropJackDescription2(
    _In_ PPCPROPERTY_REQUEST PropertyRequest
)
{
    CMiniportTopology *self = Vc7AudTopoFromRequest(PropertyRequest->MajorTarget);
    if (self == NULL) {
        return STATUS_INVALID_PARAMETER;
    }

    NTSTATUS status = Vc7AudValidateTopoJackPin(PropertyRequest);
    if (!NT_SUCCESS(status)) {
        return status;
    }

    if ((PropertyRequest->Verb & KSPROPERTY_TYPE_BASICSUPPORT) != 0) {
        if (PropertyRequest->ValueSize == 0) {
            PropertyRequest->ValueSize = sizeof(ULONG);
            return STATUS_BUFFER_OVERFLOW;
        }
        if (PropertyRequest->ValueSize < sizeof(ULONG) || PropertyRequest->Value == NULL) {
            return STATUS_BUFFER_TOO_SMALL;
        }
        *(PULONG)PropertyRequest->Value = KSPROPERTY_TYPE_GET | KSPROPERTY_TYPE_BASICSUPPORT;
        PropertyRequest->ValueSize = sizeof(ULONG);
        return STATUS_SUCCESS;
    }

    if ((PropertyRequest->Verb & KSPROPERTY_TYPE_GET) == 0) {
        return STATUS_INVALID_DEVICE_REQUEST;
    }

    const ULONG reqBytes = sizeof(KSMULTIPLE_ITEM) + sizeof(KSJACK_DESCRIPTION2);
    if (PropertyRequest->ValueSize == 0) {
        PropertyRequest->ValueSize = reqBytes;
        return STATUS_BUFFER_OVERFLOW;
    }
    if (PropertyRequest->ValueSize < reqBytes || PropertyRequest->Value == NULL) {
        return STATUS_BUFFER_TOO_SMALL;
    }

    PKSMULTIPLE_ITEM mi = (PKSMULTIPLE_ITEM)PropertyRequest->Value;
    PKSJACK_DESCRIPTION2 jd2 = (PKSJACK_DESCRIPTION2)(mi + 1);
    RtlZeroMemory(PropertyRequest->Value, reqBytes);

    mi->Size  = reqBytes;
    mi->Count = 1;

    jd2->DeviceStateInfo  = 0;
    jd2->JackCapabilities = JACKDESC2_PRESENCE_DETECT_CAPABILITY |
                            JACKDESC2_DYNAMIC_FORMAT_CHANGE_CAPABILITY;

    PropertyRequest->ValueSize = reqBytes;
    return STATUS_SUCCESS;
}

static NTSTATUS
Vc7AudTopoPropJackDescription3(
    _In_ PPCPROPERTY_REQUEST PropertyRequest
)
{
    CMiniportTopology *self = Vc7AudTopoFromRequest(PropertyRequest->MajorTarget);
    if (self == NULL) {
        return STATUS_INVALID_PARAMETER;
    }

    NTSTATUS status = Vc7AudValidateTopoJackPin(PropertyRequest);
    if (!NT_SUCCESS(status)) {
        return status;
    }

    if ((PropertyRequest->Verb & KSPROPERTY_TYPE_BASICSUPPORT) != 0) {
        if (PropertyRequest->ValueSize == 0) {
            PropertyRequest->ValueSize = sizeof(ULONG);
            return STATUS_BUFFER_OVERFLOW;
        }
        if (PropertyRequest->ValueSize < sizeof(ULONG) || PropertyRequest->Value == NULL) {
            return STATUS_BUFFER_TOO_SMALL;
        }
        *(PULONG)PropertyRequest->Value = KSPROPERTY_TYPE_GET | KSPROPERTY_TYPE_BASICSUPPORT;
        PropertyRequest->ValueSize = sizeof(ULONG);
        return STATUS_SUCCESS;
    }

    if ((PropertyRequest->Verb & KSPROPERTY_TYPE_GET) == 0) {
        return STATUS_INVALID_DEVICE_REQUEST;
    }

    const ULONG reqBytes = sizeof(KSMULTIPLE_ITEM) + sizeof(KSJACK_DESCRIPTION3);
    if (PropertyRequest->ValueSize == 0) {
        PropertyRequest->ValueSize = reqBytes;
        return STATUS_BUFFER_OVERFLOW;
    }
    if (PropertyRequest->ValueSize < reqBytes || PropertyRequest->Value == NULL) {
        return STATUS_BUFFER_TOO_SMALL;
    }

    /*
     * Keep KSJACK_DESCRIPTION3.ConfigId stable per physical HDMI connector.
     * Mutating ConfigId on HPD/EDID changes triggers AudioEndpointBuilder's
     * retaskable-analog-jack migration path (MarkEndpointMigrationState = 0x20000000),
     * which conflicts with deterministic Class-5 HDMI sink GUID reuse.
     * HDMI jack presence and sink swaps are driven natively via KSJACK_DESCRIPTION
     * (IsConnected) + KSJACK_SINK_INFORMATION (non-zero PortId, MfgId, ProdId).
     */
    PKSMULTIPLE_ITEM mi = (PKSMULTIPLE_ITEM)PropertyRequest->Value;
    PKSJACK_DESCRIPTION3 jd3 = (PKSJACK_DESCRIPTION3)(mi + 1);
    RtlZeroMemory(PropertyRequest->Value, reqBytes);

    mi->Size      = reqBytes;
    mi->Count     = 1;
    jd3->ConfigId = 1UL + self->GetPortId();

    PropertyRequest->ValueSize = reqBytes;
    return STATUS_SUCCESS;
}

static NTSTATUS
Vc7AudTopoPropJackSinkInfo(
    _In_ PPCPROPERTY_REQUEST PropertyRequest
)
{
    CMiniportTopology *self = Vc7AudTopoFromRequest(PropertyRequest->MajorTarget);
    if (self == NULL) {
        return STATUS_INVALID_PARAMETER;
    }

    NTSTATUS status = Vc7AudValidateTopoJackPin(PropertyRequest);
    if (!NT_SUCCESS(status)) {
        return status;
    }

    if ((PropertyRequest->Verb & KSPROPERTY_TYPE_BASICSUPPORT) != 0) {
        if (PropertyRequest->ValueSize == 0) {
            PropertyRequest->ValueSize = sizeof(ULONG);
            return STATUS_BUFFER_OVERFLOW;
        }
        if (PropertyRequest->ValueSize < sizeof(ULONG) || PropertyRequest->Value == NULL) {
            return STATUS_BUFFER_TOO_SMALL;
        }
        *(PULONG)PropertyRequest->Value = KSPROPERTY_TYPE_GET | KSPROPERTY_TYPE_BASICSUPPORT;
        PropertyRequest->ValueSize = sizeof(ULONG);
        return STATUS_SUCCESS;
    }

    if ((PropertyRequest->Verb & KSPROPERTY_TYPE_GET) == 0) {
        return STATUS_INVALID_DEVICE_REQUEST;
    }

    const ULONG reqBytes = sizeof(KSJACK_SINK_INFORMATION);
    if (PropertyRequest->ValueSize == 0) {
        PropertyRequest->ValueSize = reqBytes;
        return STATUS_BUFFER_OVERFLOW;
    }
    if (PropertyRequest->ValueSize < reqBytes || PropertyRequest->Value == NULL) {
        return STATUS_BUFFER_TOO_SMALL;
    }

    VC7_HDMI_ELD_INFO eld;
    self->GetAdapter()->GetCachedEld(self->GetPortId(), &eld, NULL);

    PKSJACK_SINK_INFORMATION sink = (PKSJACK_SINK_INFORMATION)PropertyRequest->Value;
    RtlZeroMemory(sink, sizeof(*sink));

    sink->ConnType        = KSJACK_SINK_CONNECTIONTYPE_HDMI;
    sink->AudioLatency    = 0;
    sink->HDCPCapable     = FALSE;
    sink->AICapable       = FALSE;
    sink->PortId.LowPart  = self->GetPortId() + 1UL; /* Non-zero LUID (1=HDMI0, 2=HDMI1) */
    sink->PortId.HighPart = 0;

    if (eld.Connected && eld.HasAudio) {
        sink->ManufacturerId = eld.ManufacturerId;
        sink->ProductId      = eld.ProductId;
        if (eld.MonitorName[0] != L'\0') {
            ULONG len = 0;
            while (len < (VC7_HDMI_MONITOR_NAME_CHARS - 1) &&
                   len < (MAX_SINK_DESCRIPTION_NAME_LENGTH - 1) &&
                   eld.MonitorName[len] != L'\0') {
                sink->SinkDescription[len] = eld.MonitorName[len];
                len++;
            }
            sink->SinkDescription[len] = L'\0';
            sink->SinkDescriptionLength = (UCHAR)len;
        }
    } else {
        sink->ManufacturerId        = 0U;
        sink->ProductId             = 0U;
        sink->SinkDescription[0]    = L'\0';
        sink->SinkDescriptionLength = 0U;
    }

    PropertyRequest->ValueSize = reqBytes;
    return STATUS_SUCCESS;
}

static NTSTATUS
Vc7AudTopoEventJackInfoChange(
    _In_ PPCEVENT_REQUEST EventRequest
)
{
    CMiniportTopology *self = Vc7AudTopoFromRequest(EventRequest->MajorTarget);
    if (self == NULL) {
        return STATUS_INVALID_PARAMETER;
    }

    switch (EventRequest->Verb) {
    case PCEVENT_VERB_SUPPORT:
        return STATUS_SUCCESS;

    case PCEVENT_VERB_ADD:
        if (self->GetAdapter() != NULL && EventRequest->EventEntry != NULL) {
            return self->GetAdapter()->AddTopoEvent(self->GetPortId(), EventRequest->EventEntry);
        }
        return STATUS_UNSUCCESSFUL;

    case PCEVENT_VERB_REMOVE:
        return STATUS_SUCCESS;

    default:
        return STATUS_INVALID_PARAMETER;
    }
}

static const PCPROPERTY_ITEM g_Vc7TopoFilterProperties[] = {
    {
        &KSPROPSETID_Jack,
        KSPROPERTY_JACK_DESCRIPTION,
        PCPROPERTY_ITEM_FLAG_GET | PCPROPERTY_ITEM_FLAG_BASICSUPPORT,
        Vc7AudTopoPropJackDescription
    },
    {
        &KSPROPSETID_Jack,
        KSPROPERTY_JACK_DESCRIPTION2,
        PCPROPERTY_ITEM_FLAG_GET | PCPROPERTY_ITEM_FLAG_BASICSUPPORT,
        Vc7AudTopoPropJackDescription2
    },
    {
        &KSPROPSETID_Jack,
        KSPROPERTY_JACK_SINK_INFO,
        PCPROPERTY_ITEM_FLAG_GET | PCPROPERTY_ITEM_FLAG_BASICSUPPORT,
        Vc7AudTopoPropJackSinkInfo
    },
    {
        &KSPROPSETID_Jack,
        KSPROPERTY_JACK_DESCRIPTION3,
        PCPROPERTY_ITEM_FLAG_GET | PCPROPERTY_ITEM_FLAG_BASICSUPPORT,
        Vc7AudTopoPropJackDescription3
    },
    {
        &KSPROPSETID_Vc7AudDiag,
        KSPROPERTY_VC7AUD_DIAG_TELEMETRY,
        PCPROPERTY_ITEM_FLAG_GET | PCPROPERTY_ITEM_FLAG_BASICSUPPORT,
        Vc7AudPropertyDiag
    },
    {
        &KSPROPSETID_Vc7AudDiag,
        KSPROPERTY_VC7AUD_DIAG_RESET_STATS,
        PCPROPERTY_ITEM_FLAG_SET | PCPROPERTY_ITEM_FLAG_BASICSUPPORT,
        Vc7AudPropertyDiag
    }
};

static const PCEVENT_ITEM g_Vc7TopoJackEvents[] = {
    {
        &KSEVENTSETID_PinCapsChange,
        KSEVENT_PINCAPS_JACKINFOCHANGE,
        PCEVENT_ITEM_FLAG_ENABLE | PCEVENT_ITEM_FLAG_ONESHOT | PCEVENT_ITEM_FLAG_BASICSUPPORT,
        Vc7AudTopoEventJackInfoChange
    }
};

static DEFINE_PCAUTOMATION_TABLE_PROP_EVENT(
    g_Vc7TopoFilterAutomation,
    g_Vc7TopoFilterProperties,
    g_Vc7TopoJackEvents
);

static DEFINE_PCAUTOMATION_TABLE_PROP_EVENT(
    g_Vc7TopoPinAutomation,
    g_Vc7TopoFilterProperties,
    g_Vc7TopoJackEvents
);

static const KSDATARANGE g_Vc7TopoBridgeRange = {
    sizeof(KSDATARANGE),
    0,
    0,
    0,
    STATICGUIDOF(KSDATAFORMAT_TYPE_AUDIO),
    STATICGUIDOF(KSDATAFORMAT_SUBTYPE_ANALOG),
    STATICGUIDOF(KSDATAFORMAT_SPECIFIER_NONE)
};

static const PKSDATARANGE g_Vc7TopoBridgeRanges[] = {
    (PKSDATARANGE)&g_Vc7TopoBridgeRange
};

static const PCPIN_DESCRIPTOR g_Vc7TopoPins[] = {
    /* Pin 0: Bridge from WaveRT Pin 1 */
    {
        0, 0, 0,
        NULL,
        {
            0, NULL,
            0, NULL,
            SIZEOF_ARRAY(g_Vc7TopoBridgeRanges),
            g_Vc7TopoBridgeRanges,
            KSPIN_DATAFLOW_IN,
            KSPIN_COMMUNICATION_NONE,
            &KSCATEGORY_AUDIO,
            NULL,
            0
        }
    },
    /* Pin 1: Physical HDMI Connector Bridge Pin */
    {
        0, 0, 0,
        &g_Vc7TopoPinAutomation,
        {
            0, NULL,
            0, NULL,
            SIZEOF_ARRAY(g_Vc7TopoBridgeRanges),
            g_Vc7TopoBridgeRanges,
            KSPIN_DATAFLOW_OUT,
            KSPIN_COMMUNICATION_NONE,
            &KSNODETYPE_HDMI_INTERFACE,
            NULL,
            0
        }
    }
};

static const PCCONNECTION_DESCRIPTOR g_Vc7TopoConnections[] = {
    { PCFILTER_NODE, VC7AUD_TOPO_PIN_BRIDGE, PCFILTER_NODE, VC7AUD_TOPO_PIN_HDMI }
};

static const GUID g_Vc7TopoCategories[] = {
    STATICGUIDOF(KSCATEGORY_AUDIO),
    STATICGUIDOF(KSCATEGORY_TOPOLOGY)
};

static const PCFILTER_DESCRIPTOR g_Vc7TopoFilterDescriptor = {
    0,
    &g_Vc7TopoFilterAutomation,
    sizeof(PCPIN_DESCRIPTOR),
    SIZEOF_ARRAY(g_Vc7TopoPins),
    g_Vc7TopoPins,
    sizeof(PCNODE_DESCRIPTOR),
    0,
    NULL,
    SIZEOF_ARRAY(g_Vc7TopoConnections),
    g_Vc7TopoConnections,
    SIZEOF_ARRAY(g_Vc7TopoCategories),
    g_Vc7TopoCategories
};

/* =========================================================================
 * CMiniportTopology Implementation
 * ========================================================================= */

CMiniportTopology::CMiniportTopology(
    _In_ CVc7AudAdapter *Adapter,
    _In_ ULONG PortId
)
    : m_RefCount(1),
      m_Adapter(Adapter),
      m_PortId(PortId)
{
    if (m_Adapter != NULL) {
        m_Adapter->AddRef();
    }
}

CMiniportTopology::~CMiniportTopology()
{
    if (m_Adapter != NULL) {
        m_Adapter->RegisterTopoPortEvents(m_PortId, NULL);
        m_Adapter->Release();
        m_Adapter = NULL;
    }
}

STDMETHODIMP_(NTSTATUS)
CMiniportTopology::QueryInterface(
    _In_ REFIID InterfaceId,
    _COM_Outptr_ PVOID *Interface
)
{
    if (Interface == NULL) {
        return STATUS_INVALID_PARAMETER;
    }

    if (IsEqualGUIDAligned(InterfaceId, IID_IUnknown) ||
        IsEqualGUIDAligned(InterfaceId, IID_IMiniport) ||
        IsEqualGUIDAligned(InterfaceId, IID_IMiniportTopology)) {
        *Interface = static_cast<PMINIPORTTOPOLOGY>(this);
        AddRef();
        return STATUS_SUCCESS;
    }

    *Interface = NULL;
    return STATUS_INVALID_PARAMETER;
}

STDMETHODIMP_(ULONG)
CMiniportTopology::AddRef()
{
    return (ULONG)InterlockedIncrement(&m_RefCount);
}

STDMETHODIMP_(ULONG)
CMiniportTopology::Release()
{
    ULONG count = (ULONG)InterlockedDecrement(&m_RefCount);
    if (count == 0) {
        delete this;
    }
    return count;
}

STDMETHODIMP_(NTSTATUS)
CMiniportTopology::Init(
    _In_ PUNKNOWN UnknownAdapter,
    _In_ PRESOURCELIST ResourceList,
    _In_ PPORTTOPOLOGY Port
)
{
    UNREFERENCED_PARAMETER(UnknownAdapter);
    UNREFERENCED_PARAMETER(ResourceList);

    if (Port == NULL || m_Adapter == NULL) {
        return STATUS_INVALID_PARAMETER;
    }

    /*
     * Do NOT retain a strong m_Port / m_PortEvents reference on CMiniportTopology:
     * PortTopology owns a strong reference to CMiniportTopology, so retaining Port
     * here creates a circular reference leak across PnP removal. CVc7AudAdapter holds
     * the sole IPortEvents reference and releases it in PrepareForStopOrRemove().
     */
    PPORTEVENTS pe = NULL;
    if (NT_SUCCESS(Port->QueryInterface(IID_IPortEvents, (PVOID *)&pe)) && pe != NULL) {
        m_Adapter->RegisterTopoPortEvents(m_PortId, pe);
        pe->Release();
    }

    return STATUS_SUCCESS;
}

STDMETHODIMP_(NTSTATUS)
CMiniportTopology::GetDescription(
    _Out_ PPCFILTER_DESCRIPTOR *Description
)
{
    if (Description == NULL) {
        return STATUS_INVALID_PARAMETER;
    }
    *Description = const_cast<PPCFILTER_DESCRIPTOR>(&g_Vc7TopoFilterDescriptor);
    return STATUS_SUCCESS;
}

STDMETHODIMP_(NTSTATUS)
CMiniportTopology::DataRangeIntersection(
    _In_ ULONG PinId,
    _In_ PKSDATARANGE DataRange,
    _In_ PKSDATARANGE MatchingDataRange,
    _In_ ULONG OutputBufferLength,
    _Out_writes_bytes_to_opt_(OutputBufferLength, *ResultantFormatLength) PVOID ResultantFormat,
    _Out_ PULONG ResultantFormatLength
)
{
    UNREFERENCED_PARAMETER(PinId);
    UNREFERENCED_PARAMETER(DataRange);
    UNREFERENCED_PARAMETER(MatchingDataRange);
    UNREFERENCED_PARAMETER(OutputBufferLength);
    UNREFERENCED_PARAMETER(ResultantFormat);
    UNREFERENCED_PARAMETER(ResultantFormatLength);
    return STATUS_NOT_IMPLEMENTED;
}

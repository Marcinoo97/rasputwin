/*
 * SPDX-License-Identifier: BSD-2-Clause-Patent
 *
 * Copyright (c) 2026, RasPutWin Project. All rights reserved.
 *
 * PortCls Adapter Driver Entry, Multi-Instance DMA0/DMA1 PnP Dispatch,
 * \Callback\RasPutWinVc7HdmiAudio Client Seam & Telemetry Provider.
 */

#include <initguid.h>
#include "vc7aud.h"

#define VC7AUD_FDO_EXT_MAGIC              0x454F4446UL /* 'FDOE' */

typedef struct _VC7AUD_FDO_EXT {
    ULONG          Magic;
    BOOLEAN        IsDma0NoOp;
    PDEVICE_OBJECT PhysicalDeviceObject;
    CVc7AudAdapter *Adapter;
} VC7AUD_FDO_EXT, *PVC7AUD_FDO_EXT;

static PDRIVER_DISPATCH g_PcPnpDispatch  = NULL;
static PDRIVER_UNLOAD   g_PcDriverUnload = NULL;

static __forceinline PVC7AUD_FDO_EXT
Vc7AudGetFdoExt(
    _In_ PDEVICE_OBJECT DeviceObject
)
{
    if (DeviceObject == NULL || DeviceObject->DeviceExtension == NULL) {
        return NULL;
    }
    return (PVC7AUD_FDO_EXT)((PUCHAR)DeviceObject->DeviceExtension + PORT_CLASS_DEVICE_EXTENSION_SIZE);
}

/* =========================================================================
 * Kernel Pool Operators (Strict POOL_FLAG_NON_PAGED + VC7AUD_POOL_TAG)
 * ========================================================================= */

PVOID __cdecl
operator new(
    size_t Size,
    POOL_TYPE PoolType
) noexcept
{
    UNREFERENCED_PARAMETER(PoolType);
    return ExAllocatePool2(POOL_FLAG_NON_PAGED, (Size != 0) ? Size : 1U, VC7AUD_POOL_TAG);
}

PVOID __cdecl
operator new(
    size_t Size,
    POOL_TYPE PoolType,
    ULONG Tag
) noexcept
{
    UNREFERENCED_PARAMETER(PoolType);
    UNREFERENCED_PARAMETER(Tag);
    return ExAllocatePool2(POOL_FLAG_NON_PAGED, (Size != 0) ? Size : 1U, VC7AUD_POOL_TAG);
}

void __cdecl
operator delete(
    PVOID Ptr
) noexcept
{
    if (Ptr != NULL) {
        ExFreePoolWithTag(Ptr, VC7AUD_POOL_TAG);
    }
}

void __cdecl
operator delete(
    PVOID Ptr,
    size_t Size
) noexcept
{
    UNREFERENCED_PARAMETER(Size);
    if (Ptr != NULL) {
        ExFreePoolWithTag(Ptr, VC7AUD_POOL_TAG);
    }
}

void __cdecl
operator delete(
    PVOID Ptr,
    ULONG Tag
) noexcept
{
    UNREFERENCED_PARAMETER(Tag);
    if (Ptr != NULL) {
        ExFreePoolWithTag(Ptr, VC7AUD_POOL_TAG);
    }
}

/* =========================================================================
 * CVc7AudAdapter Implementation
 * ========================================================================= */

CVc7AudAdapter::CVc7AudAdapter(
    _In_ PDEVICE_OBJECT DeviceObject,
    _In_ PDEVICE_OBJECT PhysicalDeviceObject
)
    : m_RefCount(1),
      m_Removing(0),
      m_HwShutdownDone(0),
      m_DeviceObject(DeviceObject),
      m_PhysicalDeviceObject(PhysicalDeviceObject),
      m_DmaRegs(NULL),
      m_DmaRegsLen(0),
      m_QpcFreqHz(0),
      m_ProviderIface(NULL),
      m_CallbackObj(NULL),
      m_CallbackReg(NULL),
      m_EldWorkItem(NULL),
      m_WorkPendingMask(0),
      m_WorkQueued(0)
{
    LARGE_INTEGER freq;
    freq.QuadPart = 0;
    (VOID)KeQueryPerformanceCounter(&freq);
    m_QpcFreqHz = (ULONGLONG)freq.QuadPart;

    KeInitializeSpinLock(&m_ProviderLock);
    KeInitializeSpinLock(&m_WorkLock);
    KeInitializeSpinLock(&m_EldLock);
    KeInitializeEvent(&m_WorkIdleEvent, NotificationEvent, TRUE);

    RtlZeroMemory(m_CachedEld, sizeof(m_CachedEld));
    RtlZeroMemory(m_TopoEvents, sizeof(m_TopoEvents));
    RtlZeroMemory(m_Dma, sizeof(m_Dma));

    for (ULONG p = 0; p < VC7_HDMI_MAX_PORTS; p++) {
        m_CachedEld[p].PortId = p;
        m_EldConfigId[p]      = 0UL;
        m_LastSinkKey[p]      = 0UL;
        m_Dma[p].Adapter      = this;
        m_Dma[p].PortId       = p;
        KeInitializeSpinLock(&m_Dma[p].StreamLock);
    }
}

CVc7AudAdapter::~CVc7AudAdapter()
{
    PrepareForStopOrRemove();
    ShutdownHardware();
}

ULONG
CVc7AudAdapter::AddRef()
{
    return (ULONG)InterlockedIncrement(&m_RefCount);
}

ULONG
CVc7AudAdapter::Release()
{
    ULONG count = (ULONG)InterlockedDecrement(&m_RefCount);
    if (count == 0) {
        delete this;
    }
    return count;
}

ULONG
CVc7AudAdapter::ComputeEldConfigId(
    _In_ const VC7_HDMI_ELD_INFO *Eld
)
{
    if (Eld == NULL || !Eld->Connected || !Eld->HasAudio || !Eld->IsHdmiSink) {
        return 0UL;
    }

    /*
     * Hash strictly jack presence & sink audio capabilities (excluding transient
     * display scanout fields PoweredOn & PixelClockHz so live modesets and DPMS D3
     * transitions never spuriously mutate KSJACK_DESCRIPTION3.ConfigId or tear down
     * active WASAPI/WaveRT streams).
     */
    VC7_HDMI_ELD_INFO canon = *Eld;
    canon.PoweredOn       = FALSE;
    canon.PixelClockHz    = 0UL;
    canon.DmaDreq         = 0UL;
    canon.MaiDataPhysAddr = 0ULL;

    const UCHAR *bytes = (const UCHAR *)&canon;
    ULONG hash = 2166136261UL;
    for (SIZE_T i = 0; i < sizeof(canon); i++) {
        hash ^= (ULONG)bytes[i];
        hash *= 16777619UL;
    }
    return (hash != 0UL) ? hash : 1UL;
}

ULONG
CVc7AudAdapter::ComputeSinkIdentityKey(
    _In_ const VC7_HDMI_ELD_INFO *Eld
)
{
    if (Eld == NULL || !Eld->Connected || !Eld->HasAudio || !Eld->IsHdmiSink) {
        return 0UL;
    }
    ULONG key = ((ULONG)Eld->ManufacturerId << 16) | (ULONG)Eld->ProductId;
    return (key != 0UL) ? key : 1UL;
}

static BOOLEAN
Vc7AudIsValidProviderIface(
    _In_opt_ const VC7_HDMI_AUDIO_INTERFACE *Iface
)
{
    return (Iface != NULL &&
            Iface->Magic == VC7_HDMI_AUDIO_INTERFACE_MAGIC &&
            Iface->Version == VC7_HDMI_AUDIO_INTERFACE_VERSION &&
            Iface->Size >= sizeof(VC7_HDMI_AUDIO_INTERFACE) &&
            Iface->AcquireRundown != NULL &&
            Iface->ReleaseRundown != NULL &&
            Iface->QueryPortEld != NULL &&
            Iface->SetupStream != NULL &&
            Iface->ControlStream != NULL) ? TRUE : FALSE;
}

VOID
CVc7AudAdapter::QueuePortEldRefresh(
    _In_ ULONG PortMask
)
{
    if (PortMask == 0UL) {
        return;
    }

    BOOLEAN shouldQueue = FALSE;
    PIO_WORKITEM workItem = NULL;
    KIRQL oldIrql;

    KeAcquireSpinLock(&m_WorkLock, &oldIrql);
    if (!IsRemoving() && m_EldWorkItem != NULL) {
        m_WorkPendingMask |= (LONG)PortMask;
        if (m_WorkQueued == 0) {
            m_WorkQueued = 1;
            KeClearEvent(&m_WorkIdleEvent);
            workItem = m_EldWorkItem;
            shouldQueue = TRUE;
        }
    }
    KeReleaseSpinLock(&m_WorkLock, oldIrql);

    if (shouldQueue && workItem != NULL) {
        IoQueueWorkItem(workItem, s_EldWorkItemRoutine, DelayedWorkQueue, this);
    }
}

_Use_decl_annotations_
VOID
CVc7AudAdapter::RefreshPortDeviceInterfaces(
    ULONG PortId
)
{
    if (PortId >= VC7_HDMI_MAX_PORTS || m_PhysicalDeviceObject == NULL || IsRemoving()) {
        return;
    }

    PCWSTR waveRef = (PortId == 0UL) ? L"WaveHdmi0" : L"WaveHdmi1";
    PCWSTR topoRef = (PortId == 0UL) ? L"TopoHdmi0" : L"TopoHdmi1";

    const struct {
        const GUID *Category;
        PCWSTR      RefName;
    } kBindings[5] = {
        { &KSCATEGORY_RENDER,   waveRef },
        { &KSCATEGORY_REALTIME, waveRef },
        { &KSCATEGORY_AUDIO,    waveRef },
        { &KSCATEGORY_TOPOLOGY, topoRef },
        { &KSCATEGORY_AUDIO,    topoRef }
    };

    for (ULONG pass = 0; pass < 2UL; pass++) {
        if (pass == 1UL) {
            LARGE_INTEGER delay;
            delay.QuadPart = -250000LL; /* 25 ms so AudioEndpointBuilder processes Removal before Arrival */
            (VOID)KeDelayExecutionThread(KernelMode, FALSE, &delay);
            if (IsRemoving()) {
                break;
            }
        }

        BOOLEAN enableState = (pass == 1UL) ? TRUE : FALSE;
        for (ULONG i = 0; i < 5UL; i++) {
            UNICODE_STRING refStr;
            UNICODE_STRING symLink = {};
            RtlInitUnicodeString(&refStr, kBindings[i].RefName);
            NTSTATUS st = IoRegisterDeviceInterface(
                m_PhysicalDeviceObject,
                kBindings[i].Category,
                &refStr,
                &symLink);
            if (NT_SUCCESS(st)) {
                (VOID)IoSetDeviceInterfaceState(&symLink, enableState);
                RtlFreeUnicodeString(&symLink);
            }
        }
    }
}

_Use_decl_annotations_
BOOLEAN
CVc7AudAdapter::AcquireProvider(
    const VC7_HDMI_AUDIO_INTERFACE **OutIface,
    PVOID *OutCtx
)
{
    *OutIface = NULL;
    *OutCtx   = NULL;

    KIRQL oldIrql;
    KeAcquireSpinLock(&m_ProviderLock, &oldIrql);
    const VC7_HDMI_AUDIO_INTERFACE *iface = m_ProviderIface;
    if (iface != NULL && iface->AcquireRundown != NULL) {
        PVOID ctx = iface->ProviderContext;
        if (iface->AcquireRundown(ctx)) {
            KeReleaseSpinLock(&m_ProviderLock, oldIrql);
            *OutIface = iface;
            *OutCtx   = ctx;
            return TRUE;
        }
    }
    KeReleaseSpinLock(&m_ProviderLock, oldIrql);
    return FALSE;
}

VOID
CVc7AudAdapter::ReleaseProvider(
    _In_ const VC7_HDMI_AUDIO_INTERFACE *Iface,
    _In_ PVOID Ctx
)
{
    if (Iface != NULL && Iface->ReleaseRundown != NULL) {
        Iface->ReleaseRundown(Ctx);
    }
}

VOID
CVc7AudAdapter::s_AudioCallbackRoutine(
    _In_opt_ PVOID CallbackContext,
    _In_opt_ PVOID Argument1,
    _In_opt_ PVOID Argument2
)
{
    CVc7AudAdapter *self = (CVc7AudAdapter *)CallbackContext;
    if (self != NULL) {
        self->OnAudioCallback((ULONG)(ULONG_PTR)Argument1, Argument2);
    }
}

VOID
CVc7AudAdapter::s_EldWorkItemRoutine(
    _In_ PDEVICE_OBJECT DeviceObject,
    _In_opt_ PVOID Context
)
{
    UNREFERENCED_PARAMETER(DeviceObject);
    CVc7AudAdapter *self = (CVc7AudAdapter *)Context;
    if (self == NULL) {
        return;
    }

    for (;;) {
        ULONG mask = 0UL;
        KIRQL oldIrql;

        KeAcquireSpinLock(&self->m_WorkLock, &oldIrql);
        if (self->IsRemoving() || self->m_WorkPendingMask == 0) {
            self->m_WorkPendingMask = 0;
            self->m_WorkQueued      = 0;
            KeSetEvent(&self->m_WorkIdleEvent, IO_NO_INCREMENT, FALSE);
            KeReleaseSpinLock(&self->m_WorkLock, oldIrql);
            return;
        }
        mask = (ULONG)self->m_WorkPendingMask;
        self->m_WorkPendingMask = 0;
        KeReleaseSpinLock(&self->m_WorkLock, oldIrql);

        self->RefreshEldAndNotify(mask);
    }
}

VOID
CVc7AudAdapter::OnAudioCallback(
    _In_ ULONG EventCode,
    _In_opt_ PVOID Arg2
)
{
    if (IsRemoving()) {
        return;
    }

    ULONG notifyPortMask = 0;

    switch (EventCode) {
    case Vc7AudioEventProviderArrival: {
        const VC7_HDMI_AUDIO_INTERFACE *iface = (const VC7_HDMI_AUDIO_INTERFACE *)Arg2;
        if (Vc7AudIsValidProviderIface(iface)) {
            KIRQL oldIrql;
            KeAcquireSpinLock(&m_ProviderLock, &oldIrql);
            m_ProviderIface = iface;
            KeReleaseSpinLock(&m_ProviderLock, oldIrql);
            notifyPortMask = 0x3UL;
        }
        break;
    }

    case Vc7AudioEventProviderDeparture: {
        KIRQL oldIrql;
        KeAcquireSpinLock(&m_ProviderLock, &oldIrql);
        if (m_ProviderIface != NULL &&
            (Arg2 == NULL || m_ProviderIface->ProviderContext == Arg2)) {
            m_ProviderIface = NULL;
        }
        KeReleaseSpinLock(&m_ProviderLock, oldIrql);
        notifyPortMask = 0x3UL;
        break;
    }

    case Vc7AudioEventEldOrHpdChanged:
    case Vc7AudioEventModeOrDpmsChanged: {
        ULONG portId = (ULONG)(ULONG_PTR)Arg2;
        if (portId < VC7_HDMI_MAX_PORTS) {
            notifyPortMask = (1UL << portId);
        } else {
            notifyPortMask = 0x3UL;
        }
        break;
    }

    default:
        break;
    }

    QueuePortEldRefresh(notifyPortMask);
}

_Use_decl_annotations_
VOID
CVc7AudAdapter::RefreshEldAndNotify(
    ULONG PortMask
)
{
    for (ULONG p = 0; p < VC7_HDMI_MAX_PORTS; p++) {
        if ((PortMask & (1UL << p)) == 0) {
            continue;
        }

        VC7_HDMI_ELD_INFO newEld;
        RtlZeroMemory(&newEld, sizeof(newEld));
        newEld.PortId = p;

        const VC7_HDMI_AUDIO_INTERFACE *iface = NULL;
        PVOID ctx = NULL;
        if (AcquireProvider(&iface, &ctx)) {
            (VOID)iface->QueryPortEld(ctx, p, &newEld);
            ReleaseProvider(iface, ctx);
        }

        ULONG newCfgId   = ComputeEldConfigId(&newEld);
        ULONG newSinkKey = ComputeSinkIdentityKey(&newEld);
        PPORTEVENTS portEventsToFire = NULL;
        BOOLEAN sinkIdentityChanged = FALSE;

        KIRQL oldIrql;
        KeAcquireSpinLock(&m_EldLock, &oldIrql);
        BOOLEAN jackOrCapsChanged = (m_EldConfigId[p] != newCfgId);
        m_CachedEld[p]   = newEld;
        m_EldConfigId[p] = newCfgId;
        if (newSinkKey != 0UL && m_LastSinkKey[p] != newSinkKey) {
            m_LastSinkKey[p] = newSinkKey;
            if (m_TopoEvents[p] != NULL) {
                sinkIdentityChanged = TRUE;
                jackOrCapsChanged   = TRUE;
            }
        }
        if (jackOrCapsChanged && m_TopoEvents[p] != NULL) {
            portEventsToFire = m_TopoEvents[p];
            portEventsToFire->AddRef();
        }
        KeReleaseSpinLock(&m_EldLock, oldIrql);

        if (portEventsToFire != NULL) {
            portEventsToFire->GenerateEventList(
                const_cast<GUID *>(&KSEVENTSETID_PinCapsChange),
                KSEVENT_PINCAPS_JACKINFOCHANGE,
                TRUE,
                VC7AUD_TOPO_PIN_HDMI,
                FALSE,
                ULONG(-1));
            portEventsToFire->GenerateEventList(
                const_cast<GUID *>(&KSEVENTSETID_PinCapsChange),
                KSEVENT_PINCAPS_JACKINFOCHANGE,
                FALSE,
                ULONG(-1),
                FALSE,
                ULONG(-1));
            portEventsToFire->Release();
        }

        if (sinkIdentityChanged) {
            RefreshPortDeviceInterfaces(p);
        }
    }
}

VOID
CVc7AudAdapter::GetCachedEld(
    _In_ ULONG PortId,
    _Out_ PVC7_HDMI_ELD_INFO OutEld,
    _Out_opt_ PULONG OutConfigId
)
{
    RtlZeroMemory(OutEld, sizeof(*OutEld));
    if (OutConfigId != NULL) {
        *OutConfigId = 1UL;
    }
    if (PortId >= VC7_HDMI_MAX_PORTS) {
        return;
    }

    KIRQL oldIrql;
    KeAcquireSpinLock(&m_EldLock, &oldIrql);
    *OutEld = m_CachedEld[PortId];
    if (OutConfigId != NULL) {
        *OutConfigId = m_EldConfigId[PortId];
    }
    KeReleaseSpinLock(&m_EldLock, oldIrql);
}

_Use_decl_annotations_
NTSTATUS
CVc7AudAdapter::QueryLiveOrCachedEld(
    ULONG PortId,
    PVC7_HDMI_ELD_INFO OutEld,
    PULONG OutConfigId
)
{
    if (PortId >= VC7_HDMI_MAX_PORTS || OutEld == NULL) {
        return STATUS_INVALID_PARAMETER;
    }

    const VC7_HDMI_AUDIO_INTERFACE *iface = NULL;
    PVOID ctx = NULL;
    if (AcquireProvider(&iface, &ctx)) {
        VC7_HDMI_ELD_INFO liveEld;
        RtlZeroMemory(&liveEld, sizeof(liveEld));
        NTSTATUS st = iface->QueryPortEld(ctx, PortId, &liveEld);
        ReleaseProvider(iface, ctx);

        if (NT_SUCCESS(st)) {
            ULONG cfgId   = ComputeEldConfigId(&liveEld);
            ULONG sinkKey = ComputeSinkIdentityKey(&liveEld);
            PPORTEVENTS portEventsToFire = NULL;
            BOOLEAN needSinkWork = FALSE;
            KIRQL oldIrql;
            KeAcquireSpinLock(&m_EldLock, &oldIrql);
            BOOLEAN jackOrCapsChanged = (m_EldConfigId[PortId] != cfgId);
            m_CachedEld[PortId]   = liveEld;
            m_EldConfigId[PortId] = cfgId;
            if (sinkKey != 0UL && m_LastSinkKey[PortId] != sinkKey && m_TopoEvents[PortId] != NULL) {
                needSinkWork = TRUE;
            }
            if (jackOrCapsChanged && m_TopoEvents[PortId] != NULL) {
                portEventsToFire = m_TopoEvents[PortId];
                portEventsToFire->AddRef();
            }
            KeReleaseSpinLock(&m_EldLock, oldIrql);

            if (portEventsToFire != NULL) {
                portEventsToFire->GenerateEventList(
                    const_cast<GUID *>(&KSEVENTSETID_PinCapsChange),
                    KSEVENT_PINCAPS_JACKINFOCHANGE,
                    TRUE,
                    VC7AUD_TOPO_PIN_HDMI,
                    FALSE,
                    ULONG(-1));
                portEventsToFire->GenerateEventList(
                    const_cast<GUID *>(&KSEVENTSETID_PinCapsChange),
                    KSEVENT_PINCAPS_JACKINFOCHANGE,
                    FALSE,
                    ULONG(-1),
                    FALSE,
                    ULONG(-1));
                portEventsToFire->Release();
            }

            if (needSinkWork) {
                QueuePortEldRefresh(1UL << PortId);
            }

            *OutEld = liveEld;
            if (OutConfigId != NULL) {
                *OutConfigId = cfgId;
            }
            return STATUS_SUCCESS;
        }
    }

    GetCachedEld(PortId, OutEld, OutConfigId);
    return STATUS_SUCCESS;
}

_Use_decl_annotations_
NTSTATUS
CVc7AudAdapter::DisplaySetupStream(
    ULONG PortId,
    const VC7_HDMI_AUDIO_STREAM_CFG *Cfg
)
{
    const VC7_HDMI_AUDIO_INTERFACE *iface = NULL;
    PVOID ctx = NULL;
    if (!AcquireProvider(&iface, &ctx)) {
        return STATUS_DEVICE_NOT_READY;
    }
    NTSTATUS status = iface->SetupStream(ctx, PortId, Cfg);
    ReleaseProvider(iface, ctx);
    return status;
}

_Use_decl_annotations_
NTSTATUS
CVc7AudAdapter::DisplayControlStream(
    ULONG PortId,
    BOOLEAN Start,
    BOOLEAN ResetFifo
)
{
    const VC7_HDMI_AUDIO_INTERFACE *iface = NULL;
    PVOID ctx = NULL;
    if (!AcquireProvider(&iface, &ctx)) {
        return STATUS_DEVICE_NOT_READY;
    }
    NTSTATUS status = iface->ControlStream(ctx, PortId, Start, ResetFifo);
    ReleaseProvider(iface, ctx);
    return status;
}

_Use_decl_annotations_
ULONG
CVc7AudAdapter::DisplayReadMaiStatus(
    ULONG PortId
)
{
    const VC7_HDMI_AUDIO_INTERFACE *iface = NULL;
    PVOID ctx = NULL;
    if (!AcquireProvider(&iface, &ctx)) {
        return 0UL;
    }
    ULONG val = (iface->ReadMaiStatus != NULL) ? iface->ReadMaiStatus(ctx, PortId) : 0UL;
    ReleaseProvider(iface, ctx);
    return val;
}

VOID
CVc7AudAdapter::RegisterTopoPortEvents(
    _In_ ULONG PortId,
    _In_opt_ PPORTEVENTS PortEvents
)
{
    if (PortId >= VC7_HDMI_MAX_PORTS) {
        return;
    }

    PPORTEVENTS oldPe = NULL;
    KIRQL oldIrql;
    KeAcquireSpinLock(&m_EldLock, &oldIrql);
    oldPe = m_TopoEvents[PortId];
    m_TopoEvents[PortId] = PortEvents;
    if (PortEvents != NULL) {
        PortEvents->AddRef();
    }
    KeReleaseSpinLock(&m_EldLock, oldIrql);

    if (oldPe != NULL) {
        oldPe->Release();
    }
}

NTSTATUS
CVc7AudAdapter::AddTopoEvent(
    _In_ ULONG PortId,
    _In_ PKSEVENT_ENTRY EventEntry
)
{
    if (PortId >= VC7_HDMI_MAX_PORTS || EventEntry == NULL) {
        return STATUS_INVALID_PARAMETER;
    }

    PPORTEVENTS pe = NULL;
    KIRQL oldIrql;
    KeAcquireSpinLock(&m_EldLock, &oldIrql);
    pe = m_TopoEvents[PortId];
    if (pe != NULL) {
        pe->AddRef();
    }
    KeReleaseSpinLock(&m_EldLock, oldIrql);

    if (pe == NULL) {
        return STATUS_UNSUCCESSFUL;
    }

    pe->AddEventToEventList(EventEntry);
    pe->Release();
    return STATUS_SUCCESS;
}

_Use_decl_annotations_
NTSTATUS
CVc7AudAdapter::Init(
    PRESOURCELIST ResourceList
)
{
    if (ResourceList == NULL || m_DeviceObject == NULL) {
        return STATUS_INVALID_PARAMETER;
    }

    PCM_PARTIAL_RESOURCE_DESCRIPTOR memDesc = ResourceList->FindTranslatedMemory(0);
    if (memDesc == NULL || memDesc->u.Memory.Length < BCM2712_DMA1_MMIO_LEN) {
        return STATUS_INSUFFICIENT_RESOURCES;
    }
    if (ResourceList->NumberOfInterrupts() < VC7_HDMI_MAX_PORTS) {
        return STATUS_INSUFFICIENT_RESOURCES;
    }

    /* Map strictly local channels 0 & 1 (0x200 bytes) so VPU channel 5 (+0x500) is unmapped */
    m_DmaRegsLen = BCM2712_DMA1_MMIO_LEN;
    m_DmaRegs = (PUCHAR)MmMapIoSpaceEx(
        memDesc->u.Memory.Start,
        m_DmaRegsLen,
        PAGE_READWRITE | PAGE_NOCACHE);
    if (m_DmaRegs == NULL) {
        m_DmaRegsLen = 0;
        return STATUS_INSUFFICIENT_RESOURCES;
    }

    for (ULONG p = 0; p < VC7_HDMI_MAX_PORTS; p++) {
        PCM_PARTIAL_RESOURCE_DESCRIPTOR intTrans   = ResourceList->FindTranslatedInterrupt(p);
        PCM_PARTIAL_RESOURCE_DESCRIPTOR intUntrans = ResourceList->FindUntranslatedInterrupt(p);
        NTSTATUS st = Vc7AudDmaConnectChannel(&m_Dma[p], this, p, m_DmaRegs, intTrans, intUntrans);
        if (!NT_SUCCESS(st)) {
            ShutdownHardware();
            return st;
        }
    }

    m_EldWorkItem = IoAllocateWorkItem(m_DeviceObject);
    if (m_EldWorkItem == NULL) {
        ShutdownHardware();
        return STATUS_INSUFFICIENT_RESOURCES;
    }

    UNICODE_STRING cbName;
    OBJECT_ATTRIBUTES oa;
    RtlInitUnicodeString(&cbName, VC7_HDMI_AUDIO_CALLBACK_NAME);
    InitializeObjectAttributes(
        &oa,
        &cbName,
        OBJ_CASE_INSENSITIVE | OBJ_PERMANENT,
        NULL,
        NULL);

    NTSTATUS status = ExCreateCallback(&m_CallbackObj, &oa, TRUE, TRUE);
    if (!NT_SUCCESS(status)) {
        m_CallbackObj = NULL;
        PrepareForStopOrRemove();
        ShutdownHardware();
        return status;
    }

    m_CallbackReg = ExRegisterCallback(m_CallbackObj, s_AudioCallbackRoutine, this);
    if (m_CallbackReg == NULL) {
        PrepareForStopOrRemove();
        ShutdownHardware();
        return STATUS_INSUFFICIENT_RESOURCES;
    }

    /* Query vc7km provider if already started before vc7aud */
    const VC7_HDMI_AUDIO_INTERFACE *queriedIface = NULL;
    ExNotifyCallback(
        m_CallbackObj,
        (PVOID)(ULONG_PTR)Vc7AudioEventQueryProvider,
        (PVOID)&queriedIface);

    if (Vc7AudIsValidProviderIface(queriedIface)) {
        KIRQL oldIrql;
        KeAcquireSpinLock(&m_ProviderLock, &oldIrql);
        m_ProviderIface = queriedIface;
        KeReleaseSpinLock(&m_ProviderLock, oldIrql);
    }

    RefreshEldAndNotify(0x3UL);
    return STATUS_SUCCESS;
}

_Use_decl_annotations_
VOID
CVc7AudAdapter::PrepareForStopOrRemove()
{
    /*
     * Must run BEFORE PortCls deletes m_DeviceObject on IRP_MN_REMOVE_DEVICE
     * so m_EldWorkItem is drained and freed while m_DeviceObject is still valid.
     */
    InterlockedExchange(&m_Removing, 1);

    if (m_CallbackReg != NULL) {
        ExUnregisterCallback(m_CallbackReg);
        m_CallbackReg = NULL;
    }
    if (m_CallbackObj != NULL) {
        ObDereferenceObject(m_CallbackObj);
        m_CallbackObj = NULL;
    }

    KIRQL oldIrql;
    KeAcquireSpinLock(&m_ProviderLock, &oldIrql);
    m_ProviderIface = NULL;
    KeReleaseSpinLock(&m_ProviderLock, oldIrql);

    KeAcquireSpinLock(&m_WorkLock, &oldIrql);
    m_WorkPendingMask = 0;
    KeReleaseSpinLock(&m_WorkLock, oldIrql);

    (VOID)KeWaitForSingleObject(&m_WorkIdleEvent, Executive, KernelMode, FALSE, NULL);

    /* Ensure the worker thread has released m_WorkLock after KeSetEvent before freeing m_EldWorkItem */
    KeAcquireSpinLock(&m_WorkLock, &oldIrql);
    PIO_WORKITEM workItem = m_EldWorkItem;
    m_EldWorkItem = NULL;
    KeReleaseSpinLock(&m_WorkLock, oldIrql);

    if (workItem != NULL) {
        IoFreeWorkItem(workItem);
    }

    for (ULONG p = 0; p < VC7_HDMI_MAX_PORTS; p++) {
        RegisterTopoPortEvents(p, NULL);
    }
}

_Use_decl_annotations_
VOID
CVc7AudAdapter::ShutdownHardware()
{
    if (InterlockedCompareExchange(&m_HwShutdownDone, 1, 0) != 0) {
        return;
    }

    for (ULONG p = 0; p < VC7_HDMI_MAX_PORTS; p++) {
        Vc7AudDmaDisconnectChannel(&m_Dma[p]);
    }
    KeFlushQueuedDpcs();

    if (m_DmaRegs != NULL) {
        MmUnmapIoSpace(m_DmaRegs, m_DmaRegsLen);
        m_DmaRegs    = NULL;
        m_DmaRegsLen = 0;
    }
}

VOID
CVc7AudAdapter::FillTelemetry(
    _Out_ PVC7AUD_TELEMETRY_V1 OutTel
)
{
    RtlZeroMemory(OutTel, sizeof(*OutTel));
    OutTel->Magic     = VC7AUD_TELEMETRY_MAGIC;
    OutTel->Version   = VC7AUD_TELEMETRY_VERSION;
    OutTel->Size      = sizeof(*OutTel);
    OutTel->QpcFreqHz = m_QpcFreqHz;

    KIRQL oldIrql;
    KeAcquireSpinLock(&m_ProviderLock, &oldIrql);
    OutTel->ProviderConnected = (m_ProviderIface != NULL) ? 1UL : 0UL;
    KeReleaseSpinLock(&m_ProviderLock, oldIrql);

    for (ULONG p = 0; p < VC7_HDMI_MAX_PORTS; p++) {
        PVC7AUD_PORT_TELEMETRY pt = &OutTel->Ports[p];
        PVC7AUD_DMA_CHANNEL ch    = &m_Dma[p];

        pt->PortId = p;

        VC7_HDMI_ELD_INFO eld;
        ULONG cfgId = 0;
        GetCachedEld(p, &eld, &cfgId);
        pt->JackConnected = (eld.Connected && eld.HasAudio) ? 1UL : 0UL;
        pt->JackConfigId  = cfgId;

        KeAcquireSpinLock(&ch->StreamLock, &oldIrql);
        CMiniportWaveRTStream *s = ch->ActiveStream;
        if (s != NULL) {
            pt->StreamState         = (ULONG)s->GetState();
            pt->ActiveRateHz        = s->GetRateHz();
            pt->ActiveChannels      = s->GetChannels();
            pt->ActiveValidBits     = s->GetValidBits();
            pt->ActiveContainerBits = s->GetContainerBits();
            pt->NotificationCount   = s->GetNotificationCount();
            pt->ScbCount            = s->GetScbCount();
            pt->ClientRingBytes     = s->GetClientRingBytes();
            pt->ShadowRingBytes     = s->GetShadowRingBytes();
            pt->ShadowPhysBase      = s->GetShadowPhys();
            pt->ScbPhysBase         = s->GetScbPhys();
        }
        if (ch->ChRegs != NULL) {
            pt->LiveDmaCs   = READ_REGISTER_NOFENCE_ULONG((volatile ULONG *)(ch->ChRegs + VC7_DMA4_CS));
            pt->LiveDmaCb   = READ_REGISTER_NOFENCE_ULONG((volatile ULONG *)(ch->ChRegs + VC7_DMA4_CB));
            pt->LiveDmaSrc  = READ_REGISTER_NOFENCE_ULONG((volatile ULONG *)(ch->ChRegs + VC7_DMA4_SRC));
            pt->LiveDmaSrci = READ_REGISTER_NOFENCE_ULONG((volatile ULONG *)(ch->ChRegs + VC7_DMA4_SRCI));
            pt->LiveDmaLen  = READ_REGISTER_NOFENCE_ULONG((volatile ULONG *)(ch->ChRegs + VC7_DMA4_LEN));
        }
        KeReleaseSpinLock(&ch->StreamLock, oldIrql);

        pt->LiveMaiStatus   = DisplayReadMaiStatus(p);
        pt->IrqCount        = (ULONGLONG)InterlockedCompareExchange64(&ch->IrqCount, 0, 0);
        pt->PeriodCount     = (ULONGLONG)InterlockedCompareExchange64(&ch->PeriodCount, 0, 0);
        pt->FormattedFrames = (ULONGLONG)InterlockedCompareExchange64(&ch->FormattedFrames, 0, 0);
        pt->UnderrunCount   = (ULONG)InterlockedCompareExchange(&ch->UnderrunCount, 0, 0);
        pt->DmaErrorCount   = (ULONG)InterlockedCompareExchange(&ch->DmaErrorCount, 0, 0);
        pt->LastDmaDebug    = (ULONG)InterlockedCompareExchange(&ch->LastDmaDebug, 0, 0);
        pt->MaxIsrUs        = (ULONG)InterlockedCompareExchange(&ch->MaxIsrUs, 0, 0);
        pt->MaxDpcUs        = (ULONG)InterlockedCompareExchange(&ch->MaxDpcUs, 0, 0);
    }
}

VOID
CVc7AudAdapter::ResetTelemetryStats()
{
    for (ULONG p = 0; p < VC7_HDMI_MAX_PORTS; p++) {
        PVC7AUD_DMA_CHANNEL ch = &m_Dma[p];
        InterlockedExchange(&ch->UnderrunCount, 0);
        InterlockedExchange(&ch->DmaErrorCount, 0);
        InterlockedExchange(&ch->LastDmaDebug, 0);
        InterlockedExchange(&ch->MaxIsrUs, 0);
        InterlockedExchange(&ch->MaxDpcUs, 0);
    }
}

/* =========================================================================
 * Shared KS Diagnostic Property Handler
 * ========================================================================= */

NTSTATUS
Vc7AudPropertyDiag(
    _In_ PPCPROPERTY_REQUEST PropertyRequest
)
{
    if (PropertyRequest == NULL || PropertyRequest->MajorTarget == NULL ||
        PropertyRequest->PropertyItem == NULL) {
        return STATUS_INVALID_PARAMETER;
    }

    CVc7AudAdapter *adapter = NULL;
    PMINIPORTWAVERT mpWave = NULL;
    PMINIPORTTOPOLOGY mpTopo = NULL;

    if (NT_SUCCESS(PropertyRequest->MajorTarget->QueryInterface(IID_IMiniportWaveRT, (PVOID *)&mpWave)) &&
        mpWave != NULL) {
        adapter = static_cast<CMiniportWaveRT *>(mpWave)->GetAdapter();
        mpWave->Release();
    } else if (NT_SUCCESS(PropertyRequest->MajorTarget->QueryInterface(IID_IMiniportTopology, (PVOID *)&mpTopo)) &&
               mpTopo != NULL) {
        adapter = static_cast<CMiniportTopology *>(mpTopo)->GetAdapter();
        mpTopo->Release();
    }

    if (adapter == NULL) {
        return STATUS_INVALID_PARAMETER;
    }

    ULONG propId = PropertyRequest->PropertyItem->Id;

    if ((PropertyRequest->Verb & KSPROPERTY_TYPE_BASICSUPPORT) != 0) {
        if (PropertyRequest->ValueSize == 0) {
            PropertyRequest->ValueSize = sizeof(ULONG);
            return STATUS_BUFFER_OVERFLOW;
        }
        if (PropertyRequest->ValueSize < sizeof(ULONG) || PropertyRequest->Value == NULL) {
            return STATUS_BUFFER_TOO_SMALL;
        }
        ULONG flags = KSPROPERTY_TYPE_BASICSUPPORT |
                      ((propId == KSPROPERTY_VC7AUD_DIAG_RESET_STATS) ? KSPROPERTY_TYPE_SET : KSPROPERTY_TYPE_GET);
        *(PULONG)PropertyRequest->Value = flags;
        PropertyRequest->ValueSize = sizeof(ULONG);
        return STATUS_SUCCESS;
    }

    if (propId == KSPROPERTY_VC7AUD_DIAG_RESET_STATS) {
        if ((PropertyRequest->Verb & KSPROPERTY_TYPE_SET) == 0) {
            return STATUS_INVALID_DEVICE_REQUEST;
        }
        adapter->ResetTelemetryStats();
        PropertyRequest->ValueSize = 0;
        return STATUS_SUCCESS;
    }

    if (propId == KSPROPERTY_VC7AUD_DIAG_TELEMETRY) {
        if ((PropertyRequest->Verb & KSPROPERTY_TYPE_GET) == 0) {
            return STATUS_INVALID_DEVICE_REQUEST;
        }
        const ULONG reqBytes = sizeof(VC7AUD_TELEMETRY_V1);
        if (PropertyRequest->ValueSize == 0) {
            PropertyRequest->ValueSize = reqBytes;
            return STATUS_BUFFER_OVERFLOW;
        }
        if (PropertyRequest->ValueSize < reqBytes || PropertyRequest->Value == NULL) {
            return STATUS_BUFFER_TOO_SMALL;
        }
        adapter->FillTelemetry((PVC7AUD_TELEMETRY_V1)PropertyRequest->Value);
        PropertyRequest->ValueSize = reqBytes;
        return STATUS_SUCCESS;
    }

    return STATUS_NOT_SUPPORTED;
}

/* =========================================================================
 * Subdevice Registration Helper & PortCls PnP Hooks
 * ========================================================================= */

static NTSTATUS
Vc7AudRegisterPortPair(
    _In_ PDEVICE_OBJECT DeviceObject,
    _In_ PIRP Irp,
    _In_ PRESOURCELIST ResourceList,
    _In_ CVc7AudAdapter *Adapter,
    _In_ ULONG PortId,
    _In_ PCWSTR WaveName,
    _In_ PCWSTR TopoName
)
{
    PPORT portWave = NULL;
    PPORT portTopo = NULL;
    CMiniportWaveRT *mpWave = NULL;
    CMiniportTopology *mpTopo = NULL;
    NTSTATUS status;

    status = PcNewPort(&portWave, CLSID_PortWaveRT);
    if (!NT_SUCCESS(status)) {
        goto Cleanup;
    }

    status = PcNewPort(&portTopo, CLSID_PortTopology);
    if (!NT_SUCCESS(status)) {
        goto Cleanup;
    }

    mpWave = new (NonPagedPoolNx) CMiniportWaveRT(Adapter, PortId);
    if (mpWave == NULL) {
        status = STATUS_INSUFFICIENT_RESOURCES;
        goto Cleanup;
    }

    mpTopo = new (NonPagedPoolNx) CMiniportTopology(Adapter, PortId);
    if (mpTopo == NULL) {
        status = STATUS_INSUFFICIENT_RESOURCES;
        goto Cleanup;
    }

    status = portWave->Init(
        DeviceObject,
        Irp,
        static_cast<PMINIPORTWAVERT>(mpWave),
        NULL,
        ResourceList);
    if (!NT_SUCCESS(status)) {
        goto Cleanup;
    }

    status = portTopo->Init(
        DeviceObject,
        Irp,
        static_cast<PMINIPORTTOPOLOGY>(mpTopo),
        NULL,
        ResourceList);
    if (!NT_SUCCESS(status)) {
        goto Cleanup;
    }

    status = PcRegisterSubdevice(
        DeviceObject,
        const_cast<PWSTR>(WaveName),
        static_cast<PUNKNOWN>(portWave));
    if (!NT_SUCCESS(status)) {
        goto Cleanup;
    }

    status = PcRegisterSubdevice(
        DeviceObject,
        const_cast<PWSTR>(TopoName),
        static_cast<PUNKNOWN>(portTopo));
    if (!NT_SUCCESS(status)) {
        goto Cleanup;
    }

    status = PcRegisterPhysicalConnection(
        DeviceObject,
        static_cast<PUNKNOWN>(portWave),
        VC7AUD_WAVE_PIN_BRIDGE,
        static_cast<PUNKNOWN>(portTopo),
        VC7AUD_TOPO_PIN_BRIDGE);

Cleanup:
    if (mpTopo != NULL) {
        mpTopo->Release();
    }
    if (mpWave != NULL) {
        mpWave->Release();
    }
    if (portTopo != NULL) {
        portTopo->Release();
    }
    if (portWave != NULL) {
        portWave->Release();
    }
    return status;
}

static
_IRQL_requires_max_(PASSIVE_LEVEL)
NTSTATUS
Vc7AudStartDevice(
    _In_ PDEVICE_OBJECT DeviceObject,
    _In_ PIRP Irp,
    _In_ PRESOURCELIST ResourceList
)
{
    if (DeviceObject == NULL || Irp == NULL || ResourceList == NULL) {
        return STATUS_INVALID_PARAMETER;
    }

    PVC7AUD_FDO_EXT fdoExt = Vc7AudGetFdoExt(DeviceObject);
    if (fdoExt == NULL) {
        return STATUS_INVALID_PARAMETER;
    }

    PDEVICE_OBJECT pdo = fdoExt->PhysicalDeviceObject;
    RtlZeroMemory(fdoExt, sizeof(*fdoExt));
    fdoExt->Magic                = VC7AUD_FDO_EXT_MAGIC;
    fdoExt->PhysicalDeviceObject = pdo;

    if (ResourceList->NumberOfMemories() == 0) {
        return STATUS_INSUFFICIENT_RESOURCES;
    }

    PCM_PARTIAL_RESOURCE_DESCRIPTOR memTrans   = ResourceList->FindTranslatedMemory(0);
    PCM_PARTIAL_RESOURCE_DESCRIPTOR memUntrans = ResourceList->FindUntranslatedMemory(0);
    ULONGLONG physBase = 0;
    if (memUntrans != NULL) {
        physBase = (ULONGLONG)memUntrans->u.Memory.Start.QuadPart;
    } else if (memTrans != NULL) {
        physBase = (ULONGLONG)memTrans->u.Memory.Start.QuadPart;
    }

    /*
     * _SB.DMA0 (0x1000010000, _UID=0): Lightweight pass-through FDO.
     * Succeeds IRP_MN_START_DEVICE cleanly without registering audio subdevices.
     */
    if (physBase == BCM2712_DMA0_PHYS_BASE) {
        fdoExt->IsDma0NoOp = TRUE;
        return STATUS_SUCCESS;
    }

    if (physBase != BCM2712_DMA1_PHYS_BASE || pdo == NULL) {
        return STATUS_DEVICE_CONFIGURATION_ERROR;
    }

    CVc7AudAdapter *adapter = new (NonPagedPoolNx) CVc7AudAdapter(DeviceObject, pdo);
    if (adapter == NULL) {
        return STATUS_INSUFFICIENT_RESOURCES;
    }

    NTSTATUS status = adapter->Init(ResourceList);
    if (!NT_SUCCESS(status)) {
        adapter->Release();
        return status;
    }

    status = Vc7AudRegisterPortPair(
        DeviceObject,
        Irp,
        ResourceList,
        adapter,
        0UL,
        L"WaveHdmi0",
        L"TopoHdmi0");
    if (!NT_SUCCESS(status)) {
        adapter->PrepareForStopOrRemove();
        adapter->ShutdownHardware();
        adapter->Release();
        return status;
    }

    status = Vc7AudRegisterPortPair(
        DeviceObject,
        Irp,
        ResourceList,
        adapter,
        1UL,
        L"WaveHdmi1",
        L"TopoHdmi1");
    if (!NT_SUCCESS(status)) {
        adapter->PrepareForStopOrRemove();
        adapter->ShutdownHardware();
        adapter->Release();
        return status;
    }

    fdoExt->Adapter = adapter;
    return STATUS_SUCCESS;
}

static
_Function_class_(DRIVER_ADD_DEVICE)
_IRQL_requires_(PASSIVE_LEVEL)
NTSTATUS
NTAPI
Vc7AudAddDevice(
    _In_ PDRIVER_OBJECT DriverObject,
    _In_ PDEVICE_OBJECT PhysicalDeviceObject
)
{
    NTSTATUS status = PcAddAdapterDevice(
        DriverObject,
        PhysicalDeviceObject,
        Vc7AudStartDevice,
        VC7AUD_MAX_MINIPORTS,
        PORT_CLASS_DEVICE_EXTENSION_SIZE + sizeof(VC7AUD_FDO_EXT));
    if (NT_SUCCESS(status) && DriverObject->DeviceObject != NULL) {
        PVC7AUD_FDO_EXT fdoExt = Vc7AudGetFdoExt(DriverObject->DeviceObject);
        if (fdoExt != NULL && fdoExt->PhysicalDeviceObject == NULL) {
            fdoExt->PhysicalDeviceObject = PhysicalDeviceObject;
        }
    }
    return status;
}

static
_Function_class_(DRIVER_DISPATCH)
_IRQL_requires_max_(DISPATCH_LEVEL)
NTSTATUS
NTAPI
Vc7AudDispatchPnp(
    _In_ PDEVICE_OBJECT DeviceObject,
    _In_ PIRP Irp
)
{
    PIO_STACK_LOCATION irpSp = IoGetCurrentIrpStackLocation(Irp);
    UCHAR minor = irpSp->MinorFunction;
    PVC7AUD_FDO_EXT fdoExt = Vc7AudGetFdoExt(DeviceObject);

    if (fdoExt != NULL && fdoExt->Magic == VC7AUD_FDO_EXT_MAGIC && !fdoExt->IsDma0NoOp) {
        if (minor == IRP_MN_SURPRISE_REMOVAL) {
            CVc7AudAdapter *adapter = fdoExt->Adapter;
            if (adapter != NULL) {
                adapter->PrepareForStopOrRemove();
            }
            NTSTATUS status = g_PcPnpDispatch(DeviceObject, Irp);
            if (adapter != NULL) {
                adapter->ShutdownHardware();
            }
            return status;
        }

        if (minor == IRP_MN_STOP_DEVICE || minor == IRP_MN_REMOVE_DEVICE) {
            CVc7AudAdapter *adapter = (CVc7AudAdapter *)InterlockedExchangePointer(
                (PVOID *)&fdoExt->Adapter,
                NULL);
            if (adapter != NULL) {
                /* Free work item & callback BEFORE PortCls may delete DeviceObject */
                adapter->PrepareForStopOrRemove();
            }

            NTSTATUS status = g_PcPnpDispatch(DeviceObject, Irp);
            /* Never dereference DeviceObject after IRP_MN_REMOVE_DEVICE */
            if (adapter != NULL) {
                adapter->ShutdownHardware();
                adapter->Release();
            }
            return status;
        }
    }

    return g_PcPnpDispatch(DeviceObject, Irp);
}

static
_Function_class_(DRIVER_UNLOAD)
_IRQL_requires_(PASSIVE_LEVEL)
VOID
NTAPI
Vc7AudDriverUnload(
    _In_ PDRIVER_OBJECT DriverObject
)
{
    if (g_PcDriverUnload != NULL) {
        g_PcDriverUnload(DriverObject);
    }
}

extern "C"
DRIVER_INITIALIZE DriverEntry;

extern "C"
_Use_decl_annotations_
NTSTATUS
DriverEntry(
    PDRIVER_OBJECT DriverObject,
    PUNICODE_STRING RegistryPath
)
{
    NTSTATUS status = PcInitializeAdapterDriver(
        DriverObject,
        RegistryPath,
        Vc7AudAddDevice);
    if (!NT_SUCCESS(status)) {
        return status;
    }

    g_PcPnpDispatch  = DriverObject->MajorFunction[IRP_MJ_PNP];
    g_PcDriverUnload = DriverObject->DriverUnload;

    DriverObject->MajorFunction[IRP_MJ_PNP] = Vc7AudDispatchPnp;
    DriverObject->DriverUnload              = Vc7AudDriverUnload;
    return STATUS_SUCCESS;
}

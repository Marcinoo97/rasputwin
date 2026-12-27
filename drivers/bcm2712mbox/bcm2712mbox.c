/*
 * RasPutWin - Broadcom BCM2712 VideoCore VII Property Mailbox Driver (bcm2712mbox.sys)
 *
 * Matches: ACPI\VEN_BRCM&DEV_2835, ACPI\BRCM2835
 * Provides thread-safe, EL3-CPPC-coexistent VideoCore VII Channel 8 property
 * transactions to both kernel-mode WDF drivers (GUID_BCM2712_MBOX_BUS_INTERFACE)
 * and user-mode diagnostic/management utilities (\\.\Bcm2712Mbox).
 *
 * Copyright (c) 2026, RasPutWin Project.
 * SPDX-License-Identifier: BSD-2-Clause-Patent
 */

#include <ntddk.h>
#include <wdf.h>
#include <wdmsec.h>
#include <intrin.h>
#include "../include/rasputwin_hw.h"

#define MBOX_READ_OFFSET        0x00UL
#define MBOX_PEEK_OFFSET        0x10UL
#define MBOX_STATUS_OFFSET      0x18UL
#define MBOX_WRITE_OFFSET       0x20UL

#define MBOX_STATUS_FULL        0x80000000UL
#define MBOX_STATUS_EMPTY       0x40000000UL
#define MBOX_CHAN_PROPERTY      8UL
#define MBOX_VPU_UNCACHED_BASE  0xC0000000UL
#define MBOX_DMA_ALLOC_SIZE     4096UL
#define MBOX_FAST_SPIN_ITERS    250UL
#define MBOX_SLEEP_POLL_ITERS   2500UL
#define MBOX_MAX_RETRIES        3UL
#define MBOX_ORPHAN_PEEK_LIMIT  64UL
#define MBOX_DMA_SETTLE_ITERS   5UL

typedef struct _MBOX_DEVICE_CONTEXT {
    PHYSICAL_ADDRESS    RegsPhys;
    PVOID               RegsVirt;
    SIZE_T              RegsLength;
    PVOID               DmaVirt;
    PHYSICAL_ADDRESS    DmaPhys;
    ULONG               DmaBusAddr;
    WDFWAITLOCK         TxWaitLock;
    BCM2712_MBOX_SUMMARY CachedSummary;
    BOOLEAN             ImmutableCached;
} MBOX_DEVICE_CONTEXT, *PMBOX_DEVICE_CONTEXT;

WDF_DECLARE_CONTEXT_TYPE_WITH_NAME(MBOX_DEVICE_CONTEXT, MboxGetContext);

DRIVER_INITIALIZE DriverEntry;
EVT_WDF_DRIVER_DEVICE_ADD MboxEvtDeviceAdd;
EVT_WDF_DEVICE_PREPARE_HARDWARE MboxEvtDevicePrepareHardware;
EVT_WDF_DEVICE_RELEASE_HARDWARE MboxEvtDeviceReleaseHardware;
EVT_WDF_IO_QUEUE_IO_DEVICE_CONTROL MboxEvtIoDeviceControl;

static __forceinline ULONG
MboxRegRead(_In_ PMBOX_DEVICE_CONTEXT Ctx, _In_ ULONG Offset)
{
    return READ_REGISTER_ULONG((volatile ULONG *)((PUCHAR)Ctx->RegsVirt + Offset));
}

static __forceinline VOID
MboxRegWrite(_In_ PMBOX_DEVICE_CONTEXT Ctx, _In_ ULONG Offset, _In_ ULONG Value)
{
    WRITE_REGISTER_ULONG((volatile ULONG *)((PUCHAR)Ctx->RegsVirt + Offset), Value);
}

/*
 * Word-wise 32-bit copy to/from MmNonCached DMA memory so ARM64 never triggers
 * an alignment fault even when mapped as Device-nGnRnE.
 */
static VOID
MboxCopyWordsToDma(_Out_writes_bytes_(ByteCount) volatile ULONG *DstDma, _In_reads_bytes_(ByteCount) const UCHAR *Src, _In_ ULONG ByteCount)
{
    ULONG words = ByteCount / sizeof(ULONG);
    for (ULONG i = 0; i < words; i++) {
        ULONG val = 0;
        RtlCopyMemory(&val, Src + (i * sizeof(ULONG)), sizeof(ULONG));
        WRITE_REGISTER_ULONG((volatile ULONG *)&DstDma[i], val);
    }
}

static VOID
MboxCopyWordsFromDma(_Out_writes_bytes_(ByteCount) UCHAR *Dst, _In_reads_bytes_(ByteCount) const volatile ULONG *SrcDma, _In_ ULONG ByteCount)
{
    ULONG words = ByteCount / sizeof(ULONG);
    for (ULONG i = 0; i < words; i++) {
        ULONG val = READ_REGISTER_ULONG((volatile ULONG *)&SrcDma[i]);
        RtlCopyMemory(Dst + (i * sizeof(ULONG)), &val, sizeof(ULONG));
    }
}

static BOOLEAN
MboxValidateTagChain(
    _In_reads_bytes_(BufferSize) const UCHAR *PropertyBuffer,
    _In_ ULONG BufferSize,
    _Out_ PULONG EndWordIdx
)
{
    const ULONG *words = (const ULONG *)PropertyBuffer;
    ULONG totalWords = BufferSize / sizeof(ULONG);
    ULONG idx = 2UL; /* skip [0]=total_bytes, [1]=status_code */

    *EndWordIdx = 0UL;
    while (idx < totalWords) {
        ULONG tag = words[idx];
        ULONG valBytes;
        ULONG valWords;

        if (tag == 0UL) {
            *EndWordIdx = idx;
            return TRUE;
        }
        if (idx + 3UL > totalWords) {
            return FALSE;
        }
        valBytes = words[idx + 1UL];
        if (valBytes > (BufferSize - ((idx + 3UL) * (ULONG)sizeof(ULONG)))) {
            return FALSE;
        }
        valWords = (valBytes + 3UL) / (ULONG)sizeof(ULONG);
        if (valWords >= (totalWords - (idx + 3UL))) {
            return FALSE; /* must leave at least 1 trailing word for 0x00000000 end-tag */
        }
        idx += 3UL + valWords;
    }
    return FALSE;
}

static NTSTATUS
MboxSubmitPropertyInternal(
    _In_ PVOID Context,
    _Inout_updates_bytes_(BufferSize) PVOID PropertyBuffer,
    _In_ ULONG BufferSize
)
{
    PMBOX_DEVICE_CONTEXT ctx = (PMBOX_DEVICE_CONTEXT)Context;
    volatile ULONG *dmaWords;
    ULONG expectedToken;
    ULONG endWordIdx = 0UL;
    ULONG tries;
    NTSTATUS status = STATUS_SUCCESS;

    if (ctx == NULL || PropertyBuffer == NULL) {
        return STATUS_INVALID_PARAMETER;
    }
    if (BufferSize < 24UL || BufferSize > (MBOX_DMA_ALLOC_SIZE - 64UL) || (BufferSize & 0x3UL) != 0UL) {
        return STATUS_INVALID_BUFFER_SIZE;
    }
    if (!MboxValidateTagChain((const UCHAR *)PropertyBuffer, BufferSize, &endWordIdx)) {
        return STATUS_INVALID_PARAMETER;
    }

    WdfWaitLockAcquire(ctx->TxWaitLock, NULL);

    if (ctx->RegsVirt == NULL || ctx->DmaVirt == NULL) {
        WdfWaitLockRelease(ctx->TxWaitLock);
        return STATUS_DEVICE_NOT_READY;
    }

    dmaWords = (volatile ULONG *)ctx->DmaVirt;
    expectedToken = (ctx->DmaBusAddr & ~0xFUL) | MBOX_CHAN_PROPERTY;

    /*
     * EL3 CPPC coexistence (BL31 shares Mailbox Channel 8 for ARM DVFS):
     *   1. Use non-destructive MBOX_PEEK before MBOX_READ so we never steal an
     *      in-flight EL3 response token from Mailbox 0 FIFO.
     *   2. If EL3 drains our expectedToken while servicing an ARM CPPC call,
     *      detect VPU completion directly via our private DMA buffer sentinel
     *      (dmaWords[1] transitioning from 0x00000000 to 0x80000000/0x80000001)
     *      after a brief FIFO settle window instead of stalling for a 250 ms timeout.
     *   3. Retry up to MBOX_MAX_RETRIES on genuine FIFO timeouts.
     */
    status = STATUS_IO_TIMEOUT;
    for (ULONG attempt = 0; attempt < MBOX_MAX_RETRIES; attempt++) {
        ULONG lastMismatchToken = 0UL;
        ULONG mismatchStreak = 0UL;
        ULONG dmaDoneStreak = 0UL;

        /* Copy validated request buffer into contiguous <1GB VPU DMA page */
        MboxCopyWordsToDma(dmaWords, (const UCHAR *)PropertyBuffer, BufferSize);
        /* Enforce request code = 0x00000000, total byte size, and explicit 0x00000000 end-tag sentinel */
        WRITE_REGISTER_ULONG((volatile ULONG *)&dmaWords[0], BufferSize);
        WRITE_REGISTER_ULONG((volatile ULONG *)&dmaWords[1], RPI_FIRMWARE_STATUS_REQUEST);
        WRITE_REGISTER_ULONG((volatile ULONG *)&dmaWords[endWordIdx], 0UL);

        /* Wait until Mailbox 1 write FIFO is not full */
        for (tries = 0; tries < (MBOX_FAST_SPIN_ITERS + MBOX_SLEEP_POLL_ITERS); tries++) {
            if ((MboxRegRead(ctx, MBOX_STATUS_OFFSET) & MBOX_STATUS_FULL) == 0UL) {
                break;
            }
            if (tries < MBOX_FAST_SPIN_ITERS) {
                KeStallExecutionProcessor(1);
            } else {
                LARGE_INTEGER delay;
                delay.QuadPart = -1000LL; /* 100 us */
                (VOID)KeDelayExecutionThread(KernelMode, FALSE, &delay);
            }
        }
        if (tries >= (MBOX_FAST_SPIN_ITERS + MBOX_SLEEP_POLL_ITERS)) {
            status = STATUS_IO_TIMEOUT;
            continue;
        }

        __dsb(_ARM64_BARRIER_SY);
        MboxRegWrite(ctx, MBOX_WRITE_OFFSET, expectedToken);
        __dsb(_ARM64_BARRIER_SY);

        /* Poll for matching 32-bit BusAddr|Channel response token (or EL3-drained DMA completion) */
        status = STATUS_IO_TIMEOUT;
        for (tries = 0; tries < (MBOX_FAST_SPIN_ITERS + MBOX_SLEEP_POLL_ITERS); tries++) {
            if ((MboxRegRead(ctx, MBOX_STATUS_OFFSET) & MBOX_STATUS_EMPTY) == 0UL) {
                ULONG peek = MboxRegRead(ctx, MBOX_PEEK_OFFSET);
                if (peek == expectedToken) {
                    (VOID)MboxRegRead(ctx, MBOX_READ_OFFSET);
                    __dsb(_ARM64_BARRIER_SY);
                    ULONG code = READ_REGISTER_ULONG((volatile ULONG *)&dmaWords[1]);
                    status = (code == RPI_FIRMWARE_STATUS_SUCCESS) ? STATUS_SUCCESS : STATUS_UNSUCCESSFUL;
                    break;
                }
                if (peek == lastMismatchToken) {
                    mismatchStreak++;
                    if (mismatchStreak >= MBOX_ORPHAN_PEEK_LIMIT) {
                        /* Stuck orphan token not claimed by EL3: pop once to unblock FIFO */
                        (VOID)MboxRegRead(ctx, MBOX_READ_OFFSET);
                        mismatchStreak = 0UL;
                        lastMismatchToken = 0UL;
                    }
                } else {
                    lastMismatchToken = peek;
                    mismatchStreak = 1UL;
                }
            }

            {
                ULONG dmaCode = READ_REGISTER_ULONG((volatile ULONG *)&dmaWords[1]);
                if (dmaCode != RPI_FIRMWARE_STATUS_REQUEST) {
                    dmaDoneStreak++;
                    if (dmaDoneStreak >= MBOX_DMA_SETTLE_ITERS) {
                        /* Re-check FIFO once in case token arrived on the final settle cycle */
                        if ((MboxRegRead(ctx, MBOX_STATUS_OFFSET) & MBOX_STATUS_EMPTY) == 0UL &&
                            MboxRegRead(ctx, MBOX_PEEK_OFFSET) == expectedToken) {
                            (VOID)MboxRegRead(ctx, MBOX_READ_OFFSET);
                        }
                        __dsb(_ARM64_BARRIER_SY);
                        dmaCode = READ_REGISTER_ULONG((volatile ULONG *)&dmaWords[1]);
                        status = (dmaCode == RPI_FIRMWARE_STATUS_SUCCESS) ? STATUS_SUCCESS : STATUS_UNSUCCESSFUL;
                        break;
                    }
                }
            }

            if (tries < MBOX_FAST_SPIN_ITERS) {
                KeStallExecutionProcessor(1);
            } else {
                LARGE_INTEGER delay;
                delay.QuadPart = -1000LL; /* 100 us */
                (VOID)KeDelayExecutionThread(KernelMode, FALSE, &delay);
            }
        }

        if (status != STATUS_IO_TIMEOUT) {
            break;
        }
    }

    if (NT_SUCCESS(status)) {
        MboxCopyWordsFromDma((UCHAR *)PropertyBuffer, dmaWords, BufferSize);
    }

    WdfWaitLockRelease(ctx->TxWaitLock);
    return status;
}

static NTSTATUS
MboxCacheImmutableInfo(_In_ PMBOX_DEVICE_CONTEXT Ctx)
{
    ULONG buf[26];
    NTSTATUS st;

    RtlZeroMemory(buf, sizeof(buf));
    buf[0]  = sizeof(buf);
    buf[1]  = RPI_FIRMWARE_STATUS_REQUEST;
    /* Tag 0: GET_FW_REV (1 word) */
    buf[2]  = RPI_FIRMWARE_TAG_GET_FW_REV;
    buf[3]  = 4UL;
    buf[4]  = 0UL;
    /* Tag 1: GET_BOARD_MODEL (1 word) */
    buf[6]  = RPI_FIRMWARE_TAG_GET_BOARD_MODEL;
    buf[7]  = 4UL;
    buf[8]  = 0UL;
    /* Tag 2: GET_BOARD_REV (1 word) */
    buf[10] = RPI_FIRMWARE_TAG_GET_BOARD_REV;
    buf[11] = 4UL;
    buf[12] = 0UL;
    /* Tag 3: GET_BOARD_SERIAL (2 words) */
    buf[14] = RPI_FIRMWARE_TAG_GET_BOARD_SERIAL;
    buf[15] = 8UL;
    buf[16] = 0UL;
    /* Tag 4: GET_MAX_CLOCK_RATE(ARM) (2 words) */
    buf[19] = RPI_FIRMWARE_TAG_GET_MAX_CLOCK_RATE;
    buf[20] = 8UL;
    buf[21] = 4UL;
    buf[22] = RPI_CLK_ID_ARM;
    /* End tag at buf[24] = 0 */

    st = MboxSubmitPropertyInternal(Ctx, buf, sizeof(buf));
    if (!NT_SUCCESS(st)) {
        return st;
    }

    Ctx->CachedSummary.FirmwareRevision = buf[5];
    Ctx->CachedSummary.BoardModel       = buf[9];
    Ctx->CachedSummary.BoardRevision    = buf[13];
    Ctx->CachedSummary.BoardSerial      = ((ULONGLONG)buf[18] << 32) | (ULONGLONG)buf[17];
    Ctx->CachedSummary.ArmMaxClockHz    = buf[23];
    Ctx->ImmutableCached                = TRUE;
    return STATUS_SUCCESS;
}

static NTSTATUS
MboxRefreshSummary(_In_ PMBOX_DEVICE_CONTEXT Ctx, _Out_ PBCM2712_MBOX_SUMMARY OutSummary)
{
    BCM2712_MBOX_SUMMARY sum;
    ULONG dynBuf[24];

    if (!Ctx->ImmutableCached) {
        (VOID)MboxCacheImmutableInfo(Ctx);
    }

    sum = Ctx->CachedSummary;

    /* Batch all 4 live dynamic telemetry tags into a single Channel 8 transaction */
    RtlZeroMemory(dynBuf, sizeof(dynBuf));
    dynBuf[0]  = sizeof(dynBuf);
    dynBuf[1]  = RPI_FIRMWARE_STATUS_REQUEST;
    /* Tag 0: GET_CLOCK_MEASURED(ARM) */
    dynBuf[2]  = RPI_FIRMWARE_TAG_GET_CLOCK_MEASURED;
    dynBuf[3]  = 8UL;
    dynBuf[4]  = 4UL;
    dynBuf[5]  = RPI_CLK_ID_ARM;
    /* Tag 1: GET_CLOCK_RATE(CORE) */
    dynBuf[7]  = RPI_FIRMWARE_TAG_GET_CLOCK_RATE;
    dynBuf[8]  = 8UL;
    dynBuf[9]  = 4UL;
    dynBuf[10] = RPI_CLK_ID_CORE;
    /* Tag 2: GET_TEMPERATURE(0) */
    dynBuf[12] = RPI_FIRMWARE_TAG_GET_TEMPERATURE;
    dynBuf[13] = 8UL;
    dynBuf[14] = 4UL;
    dynBuf[15] = 0UL;
    /* Tag 3: GET_THROTTLED(0) */
    dynBuf[17] = RPI_FIRMWARE_TAG_GET_THROTTLED;
    dynBuf[18] = 8UL;
    dynBuf[19] = 4UL;
    dynBuf[20] = 0UL;
    /* End tag at dynBuf[22] = 0 */

    if (NT_SUCCESS(MboxSubmitPropertyInternal(Ctx, dynBuf, sizeof(dynBuf)))) {
        sum.ArmClockHz     = dynBuf[6];
        sum.CoreClockHz    = dynBuf[11];
        sum.SocTempMilliC  = dynBuf[16];
        sum.ThrottledFlags = dynBuf[21];
    }

    if (sum.ArmClockHz == 0UL) {
        ULONG armBuf[8];
        RtlZeroMemory(armBuf, sizeof(armBuf));
        armBuf[0] = sizeof(armBuf);
        armBuf[1] = RPI_FIRMWARE_STATUS_REQUEST;
        armBuf[2] = RPI_FIRMWARE_TAG_GET_CLOCK_RATE;
        armBuf[3] = 8UL;
        armBuf[4] = 4UL;
        armBuf[5] = RPI_CLK_ID_ARM;
        if (NT_SUCCESS(MboxSubmitPropertyInternal(Ctx, armBuf, sizeof(armBuf)))) {
            sum.ArmClockHz = armBuf[6];
        }
    }

    *OutSummary = sum;
    return STATUS_SUCCESS;
}

_Use_decl_annotations_
NTSTATUS
MboxEvtDevicePrepareHardware(
    WDFDEVICE Device,
    WDFCMRESLIST ResourcesRaw,
    WDFCMRESLIST ResourcesTranslated
)
{
    UNREFERENCED_PARAMETER(ResourcesRaw);
    PMBOX_DEVICE_CONTEXT ctx = MboxGetContext(Device);
    ULONG count = WdfCmResourceListGetCount(ResourcesTranslated);
    BOOLEAN foundMem = FALSE;
    PHYSICAL_ADDRESS lowAddr, highAddr, boundAddr;

    for (ULONG i = 0; i < count; i++) {
        PCM_PARTIAL_RESOURCE_DESCRIPTOR desc = WdfCmResourceListGetDescriptor(ResourcesTranslated, i);
        if (desc != NULL && desc->Type == CmResourceTypeMemory && desc->u.Memory.Length >= 0x24) {
            ctx->RegsPhys   = desc->u.Memory.Start;
            ctx->RegsLength = desc->u.Memory.Length;
            ctx->RegsVirt   = MmMapIoSpaceEx(ctx->RegsPhys, ctx->RegsLength, PAGE_READWRITE | PAGE_NOCACHE);
            if (ctx->RegsVirt == NULL) {
                return STATUS_INSUFFICIENT_RESOURCES;
            }
            foundMem = TRUE;
            break;
        }
    }

    if (!foundMem) {
        return STATUS_DEVICE_CONFIGURATION_ERROR;
    }

    /* Allocate 4 KB contiguous non-cached DMA page in first 1 GB (< 0x40000000) */
    lowAddr.QuadPart   = 0ULL;
    highAddr.QuadPart  = 0x3FFFFFFFULL;
    boundAddr.QuadPart = 0ULL;
    ctx->DmaVirt = MmAllocateContiguousMemorySpecifyCache(
        MBOX_DMA_ALLOC_SIZE, lowAddr, highAddr, boundAddr, MmNonCached);
    if (ctx->DmaVirt == NULL) {
        MmUnmapIoSpace(ctx->RegsVirt, ctx->RegsLength);
        ctx->RegsVirt = NULL;
        return STATUS_INSUFFICIENT_RESOURCES;
    }

    ctx->DmaPhys = MmGetPhysicalAddress(ctx->DmaVirt);
    if (ctx->DmaPhys.QuadPart >= 0x40000000ULL || (ctx->DmaPhys.LowPart & 0xFUL) != 0) {
        MmFreeContiguousMemorySpecifyCache(ctx->DmaVirt, MBOX_DMA_ALLOC_SIZE, MmNonCached);
        ctx->DmaVirt = NULL;
        MmUnmapIoSpace(ctx->RegsVirt, ctx->RegsLength);
        ctx->RegsVirt = NULL;
        return STATUS_UNSUCCESSFUL;
    }

    ctx->DmaBusAddr = ctx->DmaPhys.LowPart | MBOX_VPU_UNCACHED_BASE;
    ctx->ImmutableCached = FALSE;

    BCM2712_MBOX_SUMMARY sum;
    (VOID)MboxCacheImmutableInfo(ctx);
    (VOID)MboxRefreshSummary(ctx, &sum);

    KdPrintEx((DPFLTR_IHVDRIVER_ID, DPFLTR_INFO_LEVEL,
        "RasPutWin bcm2712mbox: Ready! FW=0x%08x BoardRev=0x%06x Serial=0x%llx ARM=%uHz Temp=%umC\n",
        sum.FirmwareRevision, sum.BoardRevision, sum.BoardSerial, sum.ArmClockHz, sum.SocTempMilliC));

    return STATUS_SUCCESS;
}

_Use_decl_annotations_
NTSTATUS
MboxEvtDeviceReleaseHardware(
    WDFDEVICE Device,
    WDFCMRESLIST ResourcesTranslated
)
{
    UNREFERENCED_PARAMETER(ResourcesTranslated);
    PMBOX_DEVICE_CONTEXT ctx = MboxGetContext(Device);

    PVOID dmaVirt;
    PVOID regsVirt;

    WdfWaitLockAcquire(ctx->TxWaitLock, NULL);
    dmaVirt = ctx->DmaVirt;
    ctx->DmaVirt = NULL;
    regsVirt = ctx->RegsVirt;
    ctx->RegsVirt = NULL;
    WdfWaitLockRelease(ctx->TxWaitLock);

    if (dmaVirt != NULL) {
        MmFreeContiguousMemorySpecifyCache(dmaVirt, MBOX_DMA_ALLOC_SIZE, MmNonCached);
    }
    if (regsVirt != NULL) {
        MmUnmapIoSpace(regsVirt, ctx->RegsLength);
    }
    return STATUS_SUCCESS;
}

_Use_decl_annotations_
VOID
MboxEvtIoDeviceControl(
    WDFQUEUE Queue,
    WDFREQUEST Request,
    size_t OutputBufferLength,
    size_t InputBufferLength,
    ULONG IoControlCode
)
{
    WDFDEVICE device = WdfIoQueueGetDevice(Queue);
    PMBOX_DEVICE_CONTEXT ctx = MboxGetContext(device);
    NTSTATUS status = STATUS_INVALID_DEVICE_REQUEST;
    ULONG_PTR bytesReturned = 0;

    switch (IoControlCode) {
    case IOCTL_BCM2712_MBOX_GET_INFO: {
        PBCM2712_MBOX_SUMMARY outBuf = NULL;
        if (OutputBufferLength < sizeof(BCM2712_MBOX_SUMMARY)) {
            status = STATUS_BUFFER_TOO_SMALL;
            break;
        }
        status = WdfRequestRetrieveOutputBuffer(Request, sizeof(BCM2712_MBOX_SUMMARY), (PVOID *)&outBuf, NULL);
        if (NT_SUCCESS(status)) {
            status = MboxRefreshSummary(ctx, outBuf);
            if (NT_SUCCESS(status)) {
                bytesReturned = sizeof(BCM2712_MBOX_SUMMARY);
            }
        }
        break;
    }

    case IOCTL_BCM2712_MBOX_PROPERTY: {
        PVOID inBuf = NULL;
        PVOID outBuf = NULL;
        size_t len = (InputBufferLength < OutputBufferLength) ? InputBufferLength : OutputBufferLength;
        if (len < 24 || len > (MBOX_DMA_ALLOC_SIZE - 64) || (len & 0x3) != 0) {
            status = STATUS_INVALID_BUFFER_SIZE;
            break;
        }
        status = WdfRequestRetrieveInputBuffer(Request, len, &inBuf, NULL);
        if (!NT_SUCCESS(status)) {
            break;
        }
        status = WdfRequestRetrieveOutputBuffer(Request, len, &outBuf, NULL);
        if (!NT_SUCCESS(status)) {
            break;
        }
        if (outBuf != inBuf) {
            RtlCopyMemory(outBuf, inBuf, len);
        }
        status = MboxSubmitPropertyInternal(ctx, outBuf, (ULONG)len);
        if (NT_SUCCESS(status)) {
            bytesReturned = len;
        }
        break;
    }

    default:
        status = STATUS_INVALID_DEVICE_REQUEST;
        break;
    }

    WdfRequestCompleteWithInformation(Request, status, bytesReturned);
}

_Use_decl_annotations_
NTSTATUS
MboxEvtDeviceAdd(
    WDFDRIVER Driver,
    PWDFDEVICE_INIT DeviceInit
)
{
    UNREFERENCED_PARAMETER(Driver);
    NTSTATUS status;
    WDF_PNPPOWER_EVENT_CALLBACKS pnpCallbacks;
    WDF_OBJECT_ATTRIBUTES attrs;
    WDFDEVICE device;
    PMBOX_DEVICE_CONTEXT ctx;
    WDF_IO_QUEUE_CONFIG queueConfig;
    WDF_QUERY_INTERFACE_CONFIG qiConfig;
    BCM2712_MBOX_INTERFACE busIf;
    UNICODE_STRING symLink;

    WdfDeviceInitSetDeviceType(DeviceInit, FILE_DEVICE_RASPUTWIN_MBOX);
    WdfDeviceInitSetExclusive(DeviceInit, FALSE);
    WdfDeviceInitSetCharacteristics(DeviceInit, FILE_AUTOGENERATED_DEVICE_NAME, FALSE);
    status = WdfDeviceInitAssignSDDLString(DeviceInit, &SDDL_DEVOBJ_SYS_ALL_ADM_ALL);
    if (!NT_SUCCESS(status)) {
        return status;
    }

    WDF_PNPPOWER_EVENT_CALLBACKS_INIT(&pnpCallbacks);
    pnpCallbacks.EvtDevicePrepareHardware = MboxEvtDevicePrepareHardware;
    pnpCallbacks.EvtDeviceReleaseHardware = MboxEvtDeviceReleaseHardware;
    WdfDeviceInitSetPnpPowerEventCallbacks(DeviceInit, &pnpCallbacks);

    WDF_OBJECT_ATTRIBUTES_INIT_CONTEXT_TYPE(&attrs, MBOX_DEVICE_CONTEXT);
    status = WdfDeviceCreate(&DeviceInit, &attrs, &device);
    if (!NT_SUCCESS(status)) {
        return status;
    }

    ctx = MboxGetContext(device);

    {
        WDF_OBJECT_ATTRIBUTES lockAttrs;
        WDF_OBJECT_ATTRIBUTES_INIT(&lockAttrs);
        lockAttrs.ParentObject = device;
        status = WdfWaitLockCreate(&lockAttrs, &ctx->TxWaitLock);
        if (!NT_SUCCESS(status)) {
            return status;
        }
    }

    /* Default sequential queue with PowerManaged disabled so early WDDM PnP start never deadlocks */
    WDF_IO_QUEUE_CONFIG_INIT_DEFAULT_QUEUE(&queueConfig, WdfIoQueueDispatchSequential);
    queueConfig.PowerManaged       = WdfFalse;
    queueConfig.EvtIoDeviceControl = MboxEvtIoDeviceControl;
    status = WdfIoQueueCreate(device, &queueConfig, WDF_NO_OBJECT_ATTRIBUTES, WDF_NO_HANDLE);
    if (!NT_SUCCESS(status)) {
        return status;
    }

    /* Register kernel-mode QueryInterface for sibling BCM2712 drivers */
    RtlZeroMemory(&busIf, sizeof(busIf));
    busIf.InterfaceHeader.Size = sizeof(busIf);
    busIf.InterfaceHeader.Version = 1;
    busIf.InterfaceHeader.Context = ctx;
    busIf.InterfaceHeader.InterfaceReference = WdfDeviceInterfaceReferenceNoOp;
    busIf.InterfaceHeader.InterfaceDereference = WdfDeviceInterfaceDereferenceNoOp;
    busIf.SubmitProperty = MboxSubmitPropertyInternal;

    WDF_QUERY_INTERFACE_CONFIG_INIT(&qiConfig, (PINTERFACE)&busIf, &GUID_BCM2712_MBOX_BUS_INTERFACE, NULL);
    status = WdfDeviceAddQueryInterface(device, &qiConfig);
    if (!NT_SUCCESS(status)) {
        return status;
    }

    status = WdfDeviceCreateDeviceInterface(device, &GUID_DEVINTERFACE_BCM2712_MBOX, NULL);
    if (!NT_SUCCESS(status)) {
        return status;
    }

    RtlInitUnicodeString(&symLink, BCM2712_MBOX_SYMLINK_KERNEL);
    status = WdfDeviceCreateSymbolicLink(device, &symLink);
    if (!NT_SUCCESS(status)) {
        return status;
    }
    return STATUS_SUCCESS;
}

_Use_decl_annotations_
NTSTATUS
DriverEntry(
    PDRIVER_OBJECT DriverObject,
    PUNICODE_STRING RegistryPath
)
{
    WDF_DRIVER_CONFIG config;
    WDF_DRIVER_CONFIG_INIT(&config, MboxEvtDeviceAdd);
    return WdfDriverCreate(DriverObject, RegistryPath, WDF_NO_OBJECT_ATTRIBUTES, &config, WDF_NO_HANDLE);
}

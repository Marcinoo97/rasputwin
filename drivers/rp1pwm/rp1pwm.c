/*
 * RasPutWin - Raspberry Pi RP1 4-Channel PWM & Active Thermal Fan Driver (rp1pwm.sys)
 *
 * Matches: ACPI\VEN_RP1B&DEV_0007, ACPI\RP1B0007 (PWM0 = 40-pin Header, PWM1 = Pi 5 Cooling Fan)
 * Drives RP1 4-channel PWM hardware and runs an automatic closed-loop thermal fan
 * controller on PWM1 Channel 3 by reading BCM2712_AVS_RO_TEMP_STATUS (0x107d542200)
 * MMIO directly with zero runtime VideoCore VPU mailbox contention.
 *
 * Copyright (c) 2026, RasPutWin Project.
 * SPDX-License-Identifier: BSD-2-Clause-Patent
 */

#include <ntddk.h>
#include <wdf.h>
#include <wdmsec.h>
#include <intrin.h>
#include "../include/rasputwin_hw.h"

#define PWM_GLOBAL_CTRL                 0x000UL
#define PWM_CHANNEL_CTRL(ch)            (0x014UL + ((ch) * 16UL))
#define PWM_RANGE(ch)                   (0x018UL + ((ch) * 16UL))
#define PWM_DUTY(ch)                    (0x020UL + ((ch) * 16UL))
#define PWM_FAN_TACH_OFF                0x03CUL

#define PWM_CHAN_DEFAULT                ((1UL << 8) | (1UL << 0))
#define PWM_CHAN_POLARITY_INV           (1UL << 3)
#define PWM_GLOBAL_CHAN_EN(ch)          (1UL << (ch))
#define PWM_GLOBAL_SET_UPDATE           (1UL << 31)

#define RP1_PWM1_OFFSET_MASK            0x000FFFFFUL
#define RP1_PWM1_EXPECTED_OFF           0x0009C000UL
#define PI5_FAN_PWM_CHANNEL             3UL
#define PI5_FAN_DEFAULT_RANGE           2078UL
#define PI5_THERMAL_POLL_PERIOD_MS      2000UL

/*
 * BCM2712 Always-On AVS Ring-Oscillator Thermal Status Register (same register
 * used by \_TZ.TZ00._TMP in Ssdt.asl: T_mC = 450000 - 550 * (raw & 0x3FF)).
 */
#define BCM2712_AVS_RO_TEMP_STATUS_PA   0x107D542200ULL
#define BCM2712_AVS_RO_TEMP_VALID_MASK  0x00010400UL
#define BCM2712_AVS_RO_TEMP_CODE_MASK   0x000003FFUL
#define BCM2712_AVS_RO_TEMP_MAX_CODE    818UL

typedef struct _RP1_PWM_CONTEXT {
    WDFSPINLOCK      StateLock;
    PHYSICAL_ADDRESS RegsPhys;
    PVOID            RegsVirt;
    SIZE_T           RegsLength;
    PVOID            AvsTempVirt;
    BOOLEAN          IsFanController;
    BOOLEAN          SymLinkCreated;
    BOOLEAN          DutyInitialized;
    ULONG            FanRange;
    ULONG            CurrentState;
    ULONG            CurrentDutyPercent;
    ULONG            LastAvsRaw;
    ULONG            LastTempMilliC;
    ULONG            LastTachRaw;
    ULONGLONG        PollCount;
    WDFTIMER         ThermalTimer;
} RP1_PWM_CONTEXT, *PRP1_PWM_CONTEXT;

WDF_DECLARE_CONTEXT_TYPE_WITH_NAME(RP1_PWM_CONTEXT, Rp1PwmGetContext);

DRIVER_INITIALIZE DriverEntry;
EVT_WDF_DRIVER_DEVICE_ADD Rp1PwmEvtDeviceAdd;
EVT_WDF_DEVICE_PREPARE_HARDWARE Rp1PwmEvtDevicePrepareHardware;
EVT_WDF_DEVICE_RELEASE_HARDWARE Rp1PwmEvtDeviceReleaseHardware;
EVT_WDF_DEVICE_D0_ENTRY Rp1PwmEvtDeviceD0Entry;
EVT_WDF_DEVICE_D0_EXIT Rp1PwmEvtDeviceD0Exit;
EVT_WDF_TIMER Rp1PwmEvtThermalTimer;
EVT_WDF_IO_QUEUE_IO_DEVICE_CONTROL Rp1PwmEvtIoDeviceControl;

static __forceinline ULONG
PwmRead32(_In_ PRP1_PWM_CONTEXT Ctx, _In_ ULONG Offset)
{
    return READ_REGISTER_ULONG((volatile ULONG *)((PUCHAR)Ctx->RegsVirt + Offset));
}

static __forceinline VOID
PwmWrite32(_In_ PRP1_PWM_CONTEXT Ctx, _In_ ULONG Offset, _In_ ULONG Value)
{
    WRITE_REGISTER_ULONG((volatile ULONG *)((PUCHAR)Ctx->RegsVirt + Offset), Value);
}

static VOID
Rp1PwmSetChannelDutyPercent(_In_ PRP1_PWM_CONTEXT Ctx, _In_ ULONG Channel, _In_ ULONG DutyPercent)
{
    ULONG range, duty, ctrl, gctrl;

    if (Ctx->RegsVirt == NULL || Channel >= 4UL) {
        return;
    }
    if (DutyPercent > 100UL) {
        DutyPercent = 100UL;
    }
    if (Ctx->DutyInitialized && DutyPercent == Ctx->CurrentDutyPercent) {
        return;
    }

    range = Ctx->FanRange;
    if (range == 0UL || range > 0x00FFFFFFUL) {
        range = PwmRead32(Ctx, PWM_RANGE(Channel));
        if (range == 0UL || range > 0x00FFFFFFUL) {
            range = PI5_FAN_DEFAULT_RANGE;
        }
        Ctx->FanRange = range;
    }

    duty = (ULONG)(((ULONGLONG)range * (ULONGLONG)DutyPercent) / 100ULL);

    /* Always enforce trailing-edge M/S mode + inverted polarity per bcm2712-rpi-5-b.dts */
    ctrl = PWM_CHAN_DEFAULT | PWM_CHAN_POLARITY_INV;
    PwmWrite32(Ctx, PWM_CHANNEL_CTRL(Channel), ctrl);

    PwmWrite32(Ctx, PWM_RANGE(Channel), range);
    PwmWrite32(Ctx, PWM_DUTY(Channel), duty);

    gctrl = PwmRead32(Ctx, PWM_GLOBAL_CTRL);
    gctrl |= PWM_GLOBAL_CHAN_EN(Channel) | PWM_GLOBAL_SET_UPDATE;
    PwmWrite32(Ctx, PWM_GLOBAL_CTRL, gctrl);
    __dsb(_ARM64_BARRIER_SY);

    Ctx->CurrentDutyPercent = DutyPercent;
    Ctx->DutyInitialized = TRUE;
}

static BOOLEAN
Rp1PwmReadAvsTempMilliC(
    _In_ PRP1_PWM_CONTEXT Ctx,
    _Out_ PULONG OutRaw,
    _Out_ PULONG OutTempMilliC
)
{
    ULONG raw;
    ULONG code;

    if (Ctx->AvsTempVirt == NULL) {
        *OutRaw = 0;
        *OutTempMilliC = 0;
        return FALSE;
    }

    raw = READ_REGISTER_ULONG((volatile ULONG *)Ctx->AvsTempVirt);
    *OutRaw = raw;

    if (raw == 0xFFFFFFFFUL || (raw & BCM2712_AVS_RO_TEMP_VALID_MASK) == 0UL) {
        *OutTempMilliC = 0;
        return FALSE;
    }

    code = raw & BCM2712_AVS_RO_TEMP_CODE_MASK;
    if (code >= BCM2712_AVS_RO_TEMP_MAX_CODE) {
        *OutTempMilliC = 100UL;
    } else {
        *OutTempMilliC = 450000UL - (550UL * code);
    }

    return TRUE;
}

/*
 * Official Raspberry Pi 5 Thermal Trip Curve with 5.0 C Hysteresis (bcm2712-rpi-5-b.dts):
 *   State 0 (< 50.0 C)       :  30% (quiet baseline airflow)
 *   State 1 (50.0..60.0 C)   :  50% (tepid, drops below 45.0 C)
 *   State 2 (60.0..67.5 C)   :  70% (warm, drops below 55.0 C)
 *   State 3 (67.5..75.0 C)   :  88% (hot, drops below 62.5 C)
 *   State 4 (>= 75.0 C)      : 100% (vhot, drops below 70.0 C)
 */
static ULONG
Rp1PwmUpdateThermalState(_In_ PRP1_PWM_CONTEXT Ctx, _In_ ULONG TempMilliC)
{
    static const ULONG tripUp[4] = { 50000UL, 60000UL, 67500UL, 75000UL };
    static const ULONG duties[5] = { 30UL, 50UL, 70UL, 88UL, 100UL };
    const ULONG hystMilliC = 5000UL;
    ULONG state = Ctx->CurrentState;

    if (state > 4UL) {
        state = 4UL;
    }

    while (state < 4UL && TempMilliC >= tripUp[state]) {
        state++;
    }
    while (state > 0UL && TempMilliC < (tripUp[state - 1UL] - hystMilliC)) {
        state--;
    }

    Ctx->CurrentState = state;
    return duties[state];
}

static VOID
Rp1PwmSampleAndApplyLocked(_In_ PRP1_PWM_CONTEXT Ctx)
{
    ULONG raw = 0;
    ULONG tempMilliC = 0;

    if (!Ctx->IsFanController || Ctx->RegsVirt == NULL) {
        return;
    }

    Ctx->LastTachRaw = PwmRead32(Ctx, PWM_FAN_TACH_OFF);
    if (Rp1PwmReadAvsTempMilliC(Ctx, &raw, &tempMilliC) && tempMilliC > 0UL) {
        Ctx->LastAvsRaw = raw;
        Ctx->LastTempMilliC = tempMilliC;
        Rp1PwmSetChannelDutyPercent(Ctx, PI5_FAN_PWM_CHANNEL, Rp1PwmUpdateThermalState(Ctx, tempMilliC));
    } else {
        Ctx->LastAvsRaw = raw;
        /* Fail-safe cooling at 75% if AVS thermal status valid bit is not set */
        Rp1PwmSetChannelDutyPercent(Ctx, PI5_FAN_PWM_CHANNEL, 75UL);
    }

    Ctx->PollCount++;
}

_Use_decl_annotations_
VOID
Rp1PwmEvtThermalTimer(
    WDFTIMER Timer
)
{
    WDFDEVICE device = (WDFDEVICE)WdfTimerGetParentObject(Timer);
    PRP1_PWM_CONTEXT ctx = Rp1PwmGetContext(device);

    WdfSpinLockAcquire(ctx->StateLock);
    Rp1PwmSampleAndApplyLocked(ctx);
    WdfSpinLockRelease(ctx->StateLock);
}

_Use_decl_annotations_
NTSTATUS
Rp1PwmEvtDevicePrepareHardware(
    WDFDEVICE Device,
    WDFCMRESLIST ResourcesRaw,
    WDFCMRESLIST ResourcesTranslated
)
{
    UNREFERENCED_PARAMETER(ResourcesRaw);
    PRP1_PWM_CONTEXT ctx = Rp1PwmGetContext(Device);
    ULONG count = WdfCmResourceListGetCount(ResourcesTranslated);

    for (ULONG i = 0; i < count; i++) {
        PCM_PARTIAL_RESOURCE_DESCRIPTOR desc = WdfCmResourceListGetDescriptor(ResourcesTranslated, i);
        if (desc != NULL && desc->Type == CmResourceTypeMemory && desc->u.Memory.Length >= 0x60 && ctx->RegsVirt == NULL) {
            ctx->RegsPhys   = desc->u.Memory.Start;
            ctx->RegsLength = desc->u.Memory.Length;
            ctx->RegsVirt   = MmMapIoSpaceEx(ctx->RegsPhys, ctx->RegsLength, PAGE_READWRITE | PAGE_NOCACHE);
            if (ctx->RegsVirt == NULL) {
                return STATUS_INSUFFICIENT_RESOURCES;
            }
            break;
        }
    }

    if (ctx->RegsVirt == NULL) {
        return STATUS_DEVICE_CONFIGURATION_ERROR;
    }

    ctx->IsFanController = (((ULONG)ctx->RegsPhys.LowPart & RP1_PWM1_OFFSET_MASK) == RP1_PWM1_EXPECTED_OFF);
    if (ctx->IsFanController) {
        PHYSICAL_ADDRESS avsPa;
        avsPa.QuadPart = (LONGLONG)BCM2712_AVS_RO_TEMP_STATUS_PA;
        ctx->AvsTempVirt = MmMapIoSpaceEx(avsPa, sizeof(ULONG), PAGE_READONLY | PAGE_NOCACHE);
        if (ctx->AvsTempVirt == NULL) {
            MmUnmapIoSpace(ctx->RegsVirt, ctx->RegsLength);
            ctx->RegsVirt = NULL;
            return STATUS_INSUFFICIENT_RESOURCES;
        }

        ctx->FanRange = PwmRead32(ctx, PWM_RANGE(PI5_FAN_PWM_CHANNEL));
        if (ctx->FanRange == 0UL || ctx->FanRange > 0x00FFFFFFUL) {
            ctx->FanRange = PI5_FAN_DEFAULT_RANGE;
        }

        if (!ctx->SymLinkCreated) {
            UNICODE_STRING symLink;
            NTSTATUS symSt;
            RtlInitUnicodeString(&symLink, RP1_PWM_FAN_SYMLINK_KERNEL);
            symSt = WdfDeviceCreateSymbolicLink(Device, &symLink);
            if (NT_SUCCESS(symSt)) {
                ctx->SymLinkCreated = TRUE;
            } else {
                KdPrintEx((DPFLTR_IHVDRIVER_ID, DPFLTR_WARNING_LEVEL,
                    "RasPutWin rp1pwm: WdfDeviceCreateSymbolicLink failed (0x%08x)\n", symSt));
            }
        }
    }

    return STATUS_SUCCESS;
}

_Use_decl_annotations_
NTSTATUS
Rp1PwmEvtDeviceReleaseHardware(
    WDFDEVICE Device,
    WDFCMRESLIST ResourcesTranslated
)
{
    UNREFERENCED_PARAMETER(ResourcesTranslated);
    PRP1_PWM_CONTEXT ctx = Rp1PwmGetContext(Device);
    PVOID avsVirt;
    PVOID regsVirt;
    SIZE_T regsLen;

    WdfSpinLockAcquire(ctx->StateLock);
    avsVirt = ctx->AvsTempVirt;
    ctx->AvsTempVirt = NULL;
    regsVirt = ctx->RegsVirt;
    regsLen = ctx->RegsLength;
    ctx->RegsVirt = NULL;
    ctx->RegsLength = 0;
    WdfSpinLockRelease(ctx->StateLock);

    if (avsVirt != NULL) {
        MmUnmapIoSpace(avsVirt, sizeof(ULONG));
    }
    if (regsVirt != NULL) {
        MmUnmapIoSpace(regsVirt, regsLen);
    }

    return STATUS_SUCCESS;
}

_Use_decl_annotations_
NTSTATUS
Rp1PwmEvtDeviceD0Entry(
    WDFDEVICE Device,
    WDF_POWER_DEVICE_STATE PreviousState
)
{
    UNREFERENCED_PARAMETER(PreviousState);
    PRP1_PWM_CONTEXT ctx = Rp1PwmGetContext(Device);

    if (ctx->IsFanController && ctx->ThermalTimer != NULL) {
        WdfSpinLockAcquire(ctx->StateLock);
        ctx->DutyInitialized = FALSE;
        ctx->CurrentState    = 0UL;
        Rp1PwmSampleAndApplyLocked(ctx);
        WdfSpinLockRelease(ctx->StateLock);

        (VOID)WdfTimerStart(ctx->ThermalTimer, WDF_REL_TIMEOUT_IN_MS(PI5_THERMAL_POLL_PERIOD_MS));
    }
    return STATUS_SUCCESS;
}

_Use_decl_annotations_
NTSTATUS
Rp1PwmEvtDeviceD0Exit(
    WDFDEVICE Device,
    WDF_POWER_DEVICE_STATE TargetState
)
{
    UNREFERENCED_PARAMETER(TargetState);
    PRP1_PWM_CONTEXT ctx = Rp1PwmGetContext(Device);

    if (ctx->IsFanController && ctx->ThermalTimer != NULL) {
        WdfTimerStop(ctx->ThermalTimer, TRUE);
    }
    return STATUS_SUCCESS;
}

_Use_decl_annotations_
VOID
Rp1PwmEvtIoDeviceControl(
    WDFQUEUE Queue,
    WDFREQUEST Request,
    size_t OutputBufferLength,
    size_t InputBufferLength,
    ULONG IoControlCode
)
{
    UNREFERENCED_PARAMETER(InputBufferLength);
    PRP1_PWM_CONTEXT ctx = Rp1PwmGetContext(WdfIoQueueGetDevice(Queue));
    NTSTATUS status = STATUS_INVALID_DEVICE_REQUEST;
    ULONG_PTR bytesReturned = 0;

    if (!ctx->IsFanController) {
        WdfRequestComplete(Request, STATUS_INVALID_DEVICE_REQUEST);
        return;
    }

    switch (IoControlCode) {
    case IOCTL_RP1_PWM_GET_THERMAL_DIAG: {
        PRP1_PWM_THERMAL_DIAG diag = NULL;
        if (OutputBufferLength < sizeof(RP1_PWM_THERMAL_DIAG)) {
            status = STATUS_BUFFER_TOO_SMALL;
            break;
        }
        status = WdfRequestRetrieveOutputBuffer(Request, sizeof(RP1_PWM_THERMAL_DIAG), (PVOID *)&diag, NULL);
        if (NT_SUCCESS(status)) {
            ULONG liveRaw = 0;
            ULONG liveTempMilliC = 0;

            RtlZeroMemory(diag, sizeof(*diag));
            WdfSpinLockAcquire(ctx->StateLock);
            if (ctx->RegsVirt == NULL || ctx->AvsTempVirt == NULL) {
                WdfSpinLockRelease(ctx->StateLock);
                status = STATUS_DEVICE_NOT_READY;
                break;
            }
            (VOID)Rp1PwmReadAvsTempMilliC(ctx, &liveRaw, &liveTempMilliC);
            diag->Version            = RP1_PWM_THERMAL_DIAG_VERSION;
            diag->SensorSource       = RP1_PWM_SENSOR_AVS_MMIO;
            diag->AvsRaw             = liveRaw;
            diag->LiveTempMilliC     = liveTempMilliC;
            diag->LastTempMilliC     = ctx->LastTempMilliC;
            diag->CurrentDutyPercent = ctx->CurrentDutyPercent;
            diag->CurrentState       = ctx->CurrentState;
            diag->FanRange           = ctx->FanRange;
            diag->LastTachRaw        = ctx->LastTachRaw;
            diag->MboxSubmitCalls    = 0UL;
            diag->PollCount          = ctx->PollCount;
            WdfSpinLockRelease(ctx->StateLock);

            bytesReturned = sizeof(RP1_PWM_THERMAL_DIAG);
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
Rp1PwmEvtDeviceAdd(
    WDFDRIVER Driver,
    PWDFDEVICE_INIT DeviceInit
)
{
    UNREFERENCED_PARAMETER(Driver);
    NTSTATUS status;
    WDF_PNPPOWER_EVENT_CALLBACKS pnpCallbacks;
    WDF_OBJECT_ATTRIBUTES attrs;
    WDFDEVICE device;
    PRP1_PWM_CONTEXT ctx;
    WDF_OBJECT_ATTRIBUTES lockAttrs;
    WDF_IO_QUEUE_CONFIG queueConfig;
    WDF_TIMER_CONFIG timerConfig;
    WDF_OBJECT_ATTRIBUTES timerAttrs;

    WdfDeviceInitSetDeviceType(DeviceInit, FILE_DEVICE_RASPUTWIN_RP1PWM);
    WdfDeviceInitSetIoType(DeviceInit, WdfDeviceIoBuffered);
    WdfDeviceInitSetExclusive(DeviceInit, FALSE);
    WdfDeviceInitSetCharacteristics(DeviceInit, FILE_AUTOGENERATED_DEVICE_NAME, FALSE);
    status = WdfDeviceInitAssignSDDLString(DeviceInit, &SDDL_DEVOBJ_SYS_ALL_ADM_ALL);
    if (!NT_SUCCESS(status)) {
        return status;
    }

    WDF_PNPPOWER_EVENT_CALLBACKS_INIT(&pnpCallbacks);
    pnpCallbacks.EvtDevicePrepareHardware = Rp1PwmEvtDevicePrepareHardware;
    pnpCallbacks.EvtDeviceReleaseHardware = Rp1PwmEvtDeviceReleaseHardware;
    pnpCallbacks.EvtDeviceD0Entry         = Rp1PwmEvtDeviceD0Entry;
    pnpCallbacks.EvtDeviceD0Exit          = Rp1PwmEvtDeviceD0Exit;
    WdfDeviceInitSetPnpPowerEventCallbacks(DeviceInit, &pnpCallbacks);

    WDF_OBJECT_ATTRIBUTES_INIT_CONTEXT_TYPE(&attrs, RP1_PWM_CONTEXT);
    status = WdfDeviceCreate(&DeviceInit, &attrs, &device);
    if (!NT_SUCCESS(status)) {
        return status;
    }

    ctx = Rp1PwmGetContext(device);

    WDF_OBJECT_ATTRIBUTES_INIT(&lockAttrs);
    lockAttrs.ParentObject = device;
    status = WdfSpinLockCreate(&lockAttrs, &ctx->StateLock);
    if (!NT_SUCCESS(status)) {
        return status;
    }

    WDF_IO_QUEUE_CONFIG_INIT_DEFAULT_QUEUE(&queueConfig, WdfIoQueueDispatchParallel);
    queueConfig.EvtIoDeviceControl = Rp1PwmEvtIoDeviceControl;
    status = WdfIoQueueCreate(device, &queueConfig, WDF_NO_OBJECT_ATTRIBUTES, WDF_NO_HANDLE);
    if (!NT_SUCCESS(status)) {
        return status;
    }

    WDF_TIMER_CONFIG_INIT_PERIODIC(&timerConfig, Rp1PwmEvtThermalTimer, PI5_THERMAL_POLL_PERIOD_MS);
    timerConfig.TolerableDelay = 250;
    WDF_OBJECT_ATTRIBUTES_INIT(&timerAttrs);
    timerAttrs.ParentObject = device;

    status = WdfTimerCreate(&timerConfig, &timerAttrs, &ctx->ThermalTimer);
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
    WDF_DRIVER_CONFIG_INIT(&config, Rp1PwmEvtDeviceAdd);
    return WdfDriverCreate(DriverObject, RegistryPath, WDF_NO_OBJECT_ATTRIBUTES, &config, WDF_NO_HANDLE);
}

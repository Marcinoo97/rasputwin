/*
 * RasPutWin - Raspberry Pi 5 RP1 Southbridge PCIe Endpoint Driver (rp1bus.sys)
 *
 * Matches: PCI\VEN_1DE4&DEV_0001
 * Transiently maps the SYSINFO page of BAR1 to verify RP1_SYSINFO_CHIP_ID (0x20001927),
 * and ensures PCI Command Memory Space + Bus Master (0x0006) are active in D0Entry
 * so RP1 child ACPI devices (e.g. rp1eth DMA) operate reliably across power transitions.
 *
 * Copyright (c) 2026, RasPutWin Project.
 * SPDX-License-Identifier: BSD-2-Clause-Patent
 */
#include <ntddk.h>
#include <wdf.h>
#include "../include/rasputwin_hw.h"
#include <wdmguid.h>

#define RP1_SYSINFO_CHIP_ID_OFFSET  0x00000000UL
#define RP1_SYSINFO_MAP_SIZE        0x1000UL
#define PCI_COMMAND_OFFSET          0x04UL

typedef struct _RP1_DEVICE_CONTEXT {
    BUS_INTERFACE_STANDARD BusIf;
    BOOLEAN                HasBusIf;
} RP1_DEVICE_CONTEXT, *PRP1_DEVICE_CONTEXT;

WDF_DECLARE_CONTEXT_TYPE_WITH_NAME(RP1_DEVICE_CONTEXT, Rp1GetContext);

DRIVER_INITIALIZE DriverEntry;
EVT_WDF_DRIVER_DEVICE_ADD Rp1EvtDeviceAdd;
EVT_WDF_DEVICE_PREPARE_HARDWARE Rp1EvtDevicePrepareHardware;
EVT_WDF_DEVICE_RELEASE_HARDWARE Rp1EvtDeviceReleaseHardware;
EVT_WDF_DEVICE_D0_ENTRY Rp1EvtDeviceD0Entry;

_Use_decl_annotations_
NTSTATUS
Rp1EvtDevicePrepareHardware(
    WDFDEVICE Device,
    WDFCMRESLIST ResourcesRaw,
    WDFCMRESLIST ResourcesTranslated
)
{
    UNREFERENCED_PARAMETER(ResourcesRaw);
    PRP1_DEVICE_CONTEXT ctx = Rp1GetContext(Device);
    ULONG count = WdfCmResourceListGetCount(ResourcesTranslated);
    ULONG memIndex = 0;
    NTSTATUS status;
    BOOLEAN verified = FALSE;

    for (ULONG i = 0; i < count; i++) {
        PCM_PARTIAL_RESOURCE_DESCRIPTOR desc = WdfCmResourceListGetDescriptor(ResourcesTranslated, i);
        if (desc != NULL && desc->Type == CmResourceTypeMemory) {
            /* BAR0 = MSI-X table (4KB), BAR1 = 4MB RP1 Peripheral Space */
            if ((desc->u.Memory.Length >= 0x400000UL || memIndex == 1) &&
                desc->u.Memory.Length >= sizeof(ULONG)) {
                PHYSICAL_ADDRESS bar1Phys = desc->u.Memory.Start;
                SIZE_T bar1Length = desc->u.Memory.Length;
                ULONG chipId;
                PVOID sysInfoVirt;
                SIZE_T mapLen = (bar1Length < RP1_SYSINFO_MAP_SIZE)
                                ? bar1Length
                                : RP1_SYSINFO_MAP_SIZE;
                sysInfoVirt = MmMapIoSpaceEx(bar1Phys, mapLen, PAGE_READWRITE | PAGE_NOCACHE);
                if (sysInfoVirt == NULL) {
                    return STATUS_INSUFFICIENT_RESOURCES;
                }
                chipId = READ_REGISTER_ULONG((volatile ULONG *)((PUCHAR)sysInfoVirt + RP1_SYSINFO_CHIP_ID_OFFSET));
                MmUnmapIoSpace(sysInfoVirt, mapLen);

                if (chipId == 0xFFFFFFFFUL || chipId != RP1_C0_CHIP_ID) {
                    KdPrintEx((DPFLTR_IHVDRIVER_ID, DPFLTR_ERROR_LEVEL,
                        "RasPutWin rp1bus: Unexpected RP1 ChipId=0x%08x (expected 0x%08x)\n",
                        chipId, RP1_C0_CHIP_ID));
                    return STATUS_DEVICE_DATA_ERROR;
                }

                KdPrintEx((DPFLTR_IHVDRIVER_ID, DPFLTR_INFO_LEVEL,
                    "RasPutWin rp1bus: Verified BAR1 PA=0x%llx Len=0x%zx ChipId=0x%08x\n",
                    bar1Phys.QuadPart, bar1Length, chipId));
                verified = TRUE;
                break;
            }
            memIndex++;
        }
    }

    if (!verified) {
        return STATUS_DEVICE_CONFIGURATION_ERROR;
    }

    if (!ctx->HasBusIf) {
        RtlZeroMemory(&ctx->BusIf, sizeof(ctx->BusIf));
        status = WdfFdoQueryForInterface(
            Device,
            &GUID_BUS_INTERFACE_STANDARD,
            (PINTERFACE)&ctx->BusIf,
            sizeof(BUS_INTERFACE_STANDARD),
            1,
            NULL
        );
        if (NT_SUCCESS(status)) {
            if (ctx->BusIf.GetBusData != NULL && ctx->BusIf.SetBusData != NULL) {
                ctx->HasBusIf = TRUE;
            } else {
                if (ctx->BusIf.InterfaceDereference != NULL) {
                    ctx->BusIf.InterfaceDereference(ctx->BusIf.Context);
                }
                RtlZeroMemory(&ctx->BusIf, sizeof(ctx->BusIf));
            }
        }
        if (!ctx->HasBusIf) {
            KdPrintEx((DPFLTR_IHVDRIVER_ID, DPFLTR_WARNING_LEVEL,
                "RasPutWin rp1bus: GUID_BUS_INTERFACE_STANDARD unavailable (0x%08x)\n", status));
        }
    }

    return STATUS_SUCCESS;
}

_Use_decl_annotations_
NTSTATUS
Rp1EvtDeviceD0Entry(
    WDFDEVICE Device,
    WDF_POWER_DEVICE_STATE PreviousState
)
{
    UNREFERENCED_PARAMETER(PreviousState);
    PRP1_DEVICE_CONTEXT ctx = Rp1GetContext(Device);

    if (ctx->HasBusIf) {
        USHORT cmd = 0;
        ULONG readLen = ctx->BusIf.GetBusData(
            ctx->BusIf.Context,
            PCI_WHICHSPACE_CONFIG,
            &cmd,
            PCI_COMMAND_OFFSET,
            sizeof(cmd)
        );
        if (readLen == sizeof(cmd)) {
            USHORT desired = (USHORT)(cmd | PCI_ENABLE_MEMORY_SPACE | PCI_ENABLE_BUS_MASTER);
            if (desired != cmd) {
                USHORT readBack = 0;
                (VOID)ctx->BusIf.SetBusData(
                    ctx->BusIf.Context,
                    PCI_WHICHSPACE_CONFIG,
                    &desired,
                    PCI_COMMAND_OFFSET,
                    sizeof(desired)
                );
                /* Read back PCI_COMMAND to flush posted config write before child DMA starts */
                (VOID)ctx->BusIf.GetBusData(
                    ctx->BusIf.Context,
                    PCI_WHICHSPACE_CONFIG,
                    &readBack,
                    PCI_COMMAND_OFFSET,
                    sizeof(readBack)
                );
            }
        }
    }

    return STATUS_SUCCESS;
}

_Use_decl_annotations_
NTSTATUS
Rp1EvtDeviceReleaseHardware(
    WDFDEVICE Device,
    WDFCMRESLIST ResourcesTranslated
)
{
    UNREFERENCED_PARAMETER(ResourcesTranslated);
    PRP1_DEVICE_CONTEXT ctx = Rp1GetContext(Device);

    if (ctx->HasBusIf) {
        if (ctx->BusIf.InterfaceDereference != NULL) {
            ctx->BusIf.InterfaceDereference(ctx->BusIf.Context);
        }
        RtlZeroMemory(&ctx->BusIf, sizeof(ctx->BusIf));
        ctx->HasBusIf = FALSE;
    }
    return STATUS_SUCCESS;
}

_Use_decl_annotations_
NTSTATUS
Rp1EvtDeviceAdd(
    WDFDRIVER Driver,
    PWDFDEVICE_INIT DeviceInit
)
{
    UNREFERENCED_PARAMETER(Driver);
    WDF_PNPPOWER_EVENT_CALLBACKS pnpCallbacks;
    WDF_OBJECT_ATTRIBUTES attrs;
    WDFDEVICE device;

    WDF_PNPPOWER_EVENT_CALLBACKS_INIT(&pnpCallbacks);
    pnpCallbacks.EvtDevicePrepareHardware = Rp1EvtDevicePrepareHardware;
    pnpCallbacks.EvtDeviceReleaseHardware = Rp1EvtDeviceReleaseHardware;
    pnpCallbacks.EvtDeviceD0Entry         = Rp1EvtDeviceD0Entry;
    WdfDeviceInitSetPnpPowerEventCallbacks(DeviceInit, &pnpCallbacks);

    WDF_OBJECT_ATTRIBUTES_INIT_CONTEXT_TYPE(&attrs, RP1_DEVICE_CONTEXT);
    return WdfDeviceCreate(&DeviceInit, &attrs, &device);
}

_Use_decl_annotations_
NTSTATUS
DriverEntry(
    PDRIVER_OBJECT DriverObject,
    PUNICODE_STRING RegistryPath
)
{
    WDF_DRIVER_CONFIG config;
    WDF_DRIVER_CONFIG_INIT(&config, Rp1EvtDeviceAdd);
    return WdfDriverCreate(DriverObject, RegistryPath, WDF_NO_OBJECT_ATTRIBUTES, &config, WDF_NO_HANDLE);
}

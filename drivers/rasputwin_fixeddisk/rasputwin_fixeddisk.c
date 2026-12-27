/*
 * rasputwin_fixeddisk.c - Optional KMDF DiskDrive Upper Filter for Raspberry Pi 5
 *
 * Presents removable USB flash drives and microSD cards (RMB = 1) as fixed disks
 * (RemovableMedia = FALSE, MediaType = FixedMedia) so standard Windows Setup and
 * VDS allow partitioning/formatting and installation onto removable media when
 * explicitly loaded by the user via Setup's "Load driver" UI.
 *
 * Copyright (c) 2026, RasPutWin Project.
 * SPDX-License-Identifier: BSD-2-Clause-Patent
 */

#include <ntddk.h>
#include <wdf.h>
#include <ntdddisk.h>
#include <ntddstor.h>

#define FIXEDDISK_POOL_TAG  'kDxF'

DRIVER_INITIALIZE DriverEntry;
EVT_WDF_DRIVER_DEVICE_ADD FixedDiskEvtDeviceAdd;
EVT_WDF_DEVICE_D0_ENTRY FixedDiskEvtDeviceD0Entry;
EVT_WDF_IO_QUEUE_IO_DEVICE_CONTROL FixedDiskEvtIoDeviceControl;

static VOID
FixedDiskClearRemovableCharacteristics(
    _In_ WDFDEVICE Device
    )
{
    PDEVICE_OBJECT selfDev = WdfDeviceWdmGetDeviceObject(Device);
    if (selfDev != NULL) {
        selfDev->Characteristics &= ~FILE_REMOVABLE_MEDIA;
    }

    PDEVICE_OBJECT lowerDev = WdfDeviceWdmGetAttachedDevice(Device);
    if (lowerDev != NULL) {
        lowerDev->Characteristics &= ~FILE_REMOVABLE_MEDIA;
    }
}

static VOID
FixedDiskForwardAndForget(
    _In_ WDFREQUEST Request,
    _In_ WDFIOTARGET Target
    )
{
    WDF_REQUEST_SEND_OPTIONS opts;
    WDF_REQUEST_SEND_OPTIONS_INIT(&opts, WDF_REQUEST_SEND_OPTION_SEND_AND_FORGET);

    if (!WdfRequestSend(Request, Target, &opts)) {
        NTSTATUS status = WdfRequestGetStatus(Request);
        WdfRequestComplete(Request, status);
    }
}

static EVT_WDF_REQUEST_COMPLETION_ROUTINE FixedDiskQueryPropertyCompletion;
static EVT_WDF_REQUEST_COMPLETION_ROUTINE FixedDiskGeometryCompletion;
static EVT_WDF_REQUEST_COMPLETION_ROUTINE FixedDiskGeometryExCompletion;
static EVT_WDF_REQUEST_COMPLETION_ROUTINE FixedDiskHotplugCompletion;

_Use_decl_annotations_
static VOID
FixedDiskQueryPropertyCompletion(
    WDFREQUEST Request,
    WDFIOTARGET Target,
    PWDF_REQUEST_COMPLETION_PARAMS Params,
    WDFCONTEXT Context
    )
{
    UNREFERENCED_PARAMETER(Target);
    UNREFERENCED_PARAMETER(Context);

    NTSTATUS status = Params->IoStatus.Status;
    ULONG_PTR info  = Params->IoStatus.Information;

    const SIZE_T minDescBytes = RTL_SIZEOF_THROUGH_FIELD(STORAGE_DEVICE_DESCRIPTOR, RemovableMedia);

    if (NT_SUCCESS(status) && info >= minDescBytes) {
        PSTORAGE_DEVICE_DESCRIPTOR desc = NULL;
        SIZE_T outLen = 0;
        if (NT_SUCCESS(WdfRequestRetrieveOutputBuffer(Request, minDescBytes, (PVOID *)&desc, &outLen)) &&
            desc != NULL && desc->Size >= minDescBytes)
        {
            desc->RemovableMedia = FALSE;
        }
    }

    WdfRequestCompleteWithInformation(Request, status, info);
}

_Use_decl_annotations_
static VOID
FixedDiskGeometryCompletion(
    WDFREQUEST Request,
    WDFIOTARGET Target,
    PWDF_REQUEST_COMPLETION_PARAMS Params,
    WDFCONTEXT Context
    )
{
    UNREFERENCED_PARAMETER(Target);
    UNREFERENCED_PARAMETER(Context);

    NTSTATUS status = Params->IoStatus.Status;
    ULONG_PTR info  = Params->IoStatus.Information;

    if (NT_SUCCESS(status) && info >= sizeof(DISK_GEOMETRY)) {
        PDISK_GEOMETRY geom = NULL;
        SIZE_T outLen = 0;
        if (NT_SUCCESS(WdfRequestRetrieveOutputBuffer(Request, sizeof(DISK_GEOMETRY), (PVOID *)&geom, &outLen)) &&
            geom != NULL && geom->MediaType == RemovableMedia)
        {
            geom->MediaType = FixedMedia;
        }
    }

    WdfRequestCompleteWithInformation(Request, status, info);
}

_Use_decl_annotations_
static VOID
FixedDiskGeometryExCompletion(
    WDFREQUEST Request,
    WDFIOTARGET Target,
    PWDF_REQUEST_COMPLETION_PARAMS Params,
    WDFCONTEXT Context
    )
{
    UNREFERENCED_PARAMETER(Target);
    UNREFERENCED_PARAMETER(Context);

    NTSTATUS status = Params->IoStatus.Status;
    ULONG_PTR info  = Params->IoStatus.Information;

    const SIZE_T minGeomExBytes = RTL_SIZEOF_THROUGH_FIELD(DISK_GEOMETRY_EX, Geometry);

    if (NT_SUCCESS(status) && info >= minGeomExBytes) {
        PDISK_GEOMETRY_EX geomEx = NULL;
        SIZE_T outLen = 0;
        if (NT_SUCCESS(WdfRequestRetrieveOutputBuffer(Request, minGeomExBytes, (PVOID *)&geomEx, &outLen)) &&
            geomEx != NULL && geomEx->Geometry.MediaType == RemovableMedia)
        {
            geomEx->Geometry.MediaType = FixedMedia;
        }
    }

    WdfRequestCompleteWithInformation(Request, status, info);
}

_Use_decl_annotations_
static VOID
FixedDiskHotplugCompletion(
    WDFREQUEST Request,
    WDFIOTARGET Target,
    PWDF_REQUEST_COMPLETION_PARAMS Params,
    WDFCONTEXT Context
    )
{
    UNREFERENCED_PARAMETER(Target);
    UNREFERENCED_PARAMETER(Context);

    NTSTATUS status = Params->IoStatus.Status;
    ULONG_PTR info  = Params->IoStatus.Information;

    if (NT_SUCCESS(status) && info >= sizeof(STORAGE_HOTPLUG_INFO)) {
        PSTORAGE_HOTPLUG_INFO hp = NULL;
        SIZE_T outLen = 0;
        if (NT_SUCCESS(WdfRequestRetrieveOutputBuffer(Request, sizeof(STORAGE_HOTPLUG_INFO), (PVOID *)&hp, &outLen)) &&
            hp != NULL)
        {
            hp->MediaRemovable = FALSE;
        }
    }

    WdfRequestCompleteWithInformation(Request, status, info);
}

static VOID
FixedDiskForwardWithCompletion(
    _In_ WDFREQUEST Request,
    _In_ WDFIOTARGET Target,
    _In_ PFN_WDF_REQUEST_COMPLETION_ROUTINE CompletionRoutine
    )
{
    WdfRequestFormatRequestUsingCurrentType(Request);
    WdfRequestSetCompletionRoutine(Request, CompletionRoutine, NULL);

    if (!WdfRequestSend(Request, Target, WDF_NO_SEND_OPTIONS)) {
        NTSTATUS status = WdfRequestGetStatus(Request);
        WdfRequestComplete(Request, status);
    }
}

_Use_decl_annotations_
VOID
FixedDiskEvtIoDeviceControl(
    WDFQUEUE Queue,
    WDFREQUEST Request,
    size_t OutputBufferLength,
    size_t InputBufferLength,
    ULONG IoControlCode
    )
{
    UNREFERENCED_PARAMETER(OutputBufferLength);
    UNREFERENCED_PARAMETER(InputBufferLength);

    WDFDEVICE device  = WdfIoQueueGetDevice(Queue);
    WDFIOTARGET target = WdfDeviceGetIoTarget(device);

    switch (IoControlCode) {
    case IOCTL_STORAGE_QUERY_PROPERTY:
    {
        PSTORAGE_PROPERTY_QUERY query = NULL;
        SIZE_T inLen = 0;
        if (NT_SUCCESS(WdfRequestRetrieveInputBuffer(Request, sizeof(STORAGE_PROPERTY_QUERY), (PVOID *)&query, &inLen)) &&
            query != NULL &&
            query->PropertyId == StorageDeviceProperty &&
            query->QueryType == PropertyStandardQuery)
        {
            FixedDiskForwardWithCompletion(Request, target, FixedDiskQueryPropertyCompletion);
            return;
        }
        break;
    }

    case IOCTL_DISK_GET_DRIVE_GEOMETRY:
        FixedDiskForwardWithCompletion(Request, target, FixedDiskGeometryCompletion);
        return;

    case IOCTL_DISK_GET_DRIVE_GEOMETRY_EX:
        FixedDiskForwardWithCompletion(Request, target, FixedDiskGeometryExCompletion);
        return;

    case IOCTL_STORAGE_GET_HOTPLUG_INFO:
        FixedDiskForwardWithCompletion(Request, target, FixedDiskHotplugCompletion);
        return;

    default:
        break;
    }

    FixedDiskForwardAndForget(Request, target);
}

_Use_decl_annotations_
NTSTATUS
FixedDiskEvtDeviceD0Entry(
    WDFDEVICE Device,
    WDF_POWER_DEVICE_STATE PreviousState
    )
{
    UNREFERENCED_PARAMETER(PreviousState);
    FixedDiskClearRemovableCharacteristics(Device);
    return STATUS_SUCCESS;
}

_Use_decl_annotations_
NTSTATUS
FixedDiskEvtDeviceAdd(
    WDFDRIVER Driver,
    PWDFDEVICE_INIT DeviceInit
    )
{
    UNREFERENCED_PARAMETER(Driver);

    WdfFdoInitSetFilter(DeviceInit);

    WDF_PNPPOWER_EVENT_CALLBACKS pnpCallbacks;
    WDF_PNPPOWER_EVENT_CALLBACKS_INIT(&pnpCallbacks);
    pnpCallbacks.EvtDeviceD0Entry = FixedDiskEvtDeviceD0Entry;
    WdfDeviceInitSetPnpPowerEventCallbacks(DeviceInit, &pnpCallbacks);

    WDFDEVICE device = NULL;
    NTSTATUS status = WdfDeviceCreate(&DeviceInit, WDF_NO_OBJECT_ATTRIBUTES, &device);
    if (!NT_SUCCESS(status)) {
        return status;
    }

    FixedDiskClearRemovableCharacteristics(device);

    WDF_IO_QUEUE_CONFIG qCfg;
    WDF_IO_QUEUE_CONFIG_INIT_DEFAULT_QUEUE(&qCfg, WdfIoQueueDispatchParallel);
    qCfg.PowerManaged       = WdfFalse;
    qCfg.EvtIoDeviceControl = FixedDiskEvtIoDeviceControl;

    status = WdfIoQueueCreate(device, &qCfg, WDF_NO_OBJECT_ATTRIBUTES, WDF_NO_HANDLE);
    return status;
}

_Use_decl_annotations_
NTSTATUS
DriverEntry(
    PDRIVER_OBJECT DriverObject,
    PUNICODE_STRING RegistryPath
    )
{
    WDF_DRIVER_CONFIG cfg;
    WDF_DRIVER_CONFIG_INIT(&cfg, FixedDiskEvtDeviceAdd);
    cfg.DriverPoolTag = FIXEDDISK_POOL_TAG;

    return WdfDriverCreate(DriverObject, RegistryPath, WDF_NO_OBJECT_ATTRIBUTES, &cfg, WDF_NO_HANDLE);
}
